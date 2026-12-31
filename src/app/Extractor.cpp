#include "Extractor.hpp"

#include "QtConvert.hpp"
#include "SettingsDialog.hpp"

#include <QPromise>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>
#include <atomic>
#include <map>
#include <mutex>
#include <ranges>
#include <shared_mutex>
#include <thread>
#include <unordered_set>

namespace viewer::app {

namespace {

constexpr qsizetype kMostLines = 200; ///< Of errors and problems.

/// The folder around all of `nodes`.
const VfsNode* folderAround(const std::vector<const VfsNode*>& nodes)
{
    const VfsNode* around = nodes.front()->parent();
    const auto isIn = [&around](const VfsNode* node) {
        while (node && node != around)
            node = node->parent();
        return node == around;
    };
    while (around && !std::ranges::all_of(nodes, isIn))
        around = around->parent();
    return around;
}

/// The files of a selection, and those archives that `isOneThing` says stay whole.
std::vector<exporting::Item> itemsOf(const std::vector<const VfsNode*>& selection, const auto& isOneThing)
{
    std::vector<exporting::Item> items;
    std::unordered_set<const VfsNode*> seen; // a file may be selected and inside a selected folder
    std::map<std::string, int> paths;
    bool isClear = true;
    for (const VfsNode* root : selection) {
        std::vector<const VfsNode*> stack{root};
        while (!stack.empty()) {
            const VfsNode* node = stack.back();
            stack.pop_back();
            if (!isOneThing(*node)) {
                for (const auto& child : node->children() | std::views::reverse)
                    stack.push_back(child.get());
            } else if (seen.insert(node).second) {
                items.push_back({node, node->pathRelativeTo(root->parent()), {}, {}});
                isClear = ++paths[toLower(items.back().relativePath)] == 1 && isClear;
            }
        }
    }
    // Files that a search found can come from several folders and be called the same: then the folders come along.
    if (!isClear) {
        const VfsNode* around = folderAround(selection);
        for (exporting::Item& item : items)
            item.relativePath = item.node->pathRelativeTo(around);
    }
    return items;
}

} // namespace

std::vector<exporting::Item> planExtraction(const std::vector<const VfsNode*>& selection)
{
    auto items = itemsOf(selection, [](const VfsNode& node) { return node.isFile(); });
    exporting::setTargets(items, {});
    return items;
}

std::vector<exporting::Item> planExport(const Session& session, const std::vector<const VfsNode*>& selection, Progress& progress)
{
    auto items = itemsOf(selection, [&](const VfsNode& node) {
        return node.isFile() || (node.isBundle() && exporting::look(session.vfs, session.content, node).kind == exporting::Kind::Model);
    });
    progress.total = static_cast<int>(items.size());
    for (exporting::Item& item : items) {
        if (progress.isCancelled)
            return {};
        item.found = exporting::look(session.vfs, session.content, *item.node);
        ++progress.done;
    }
    exporting::leaveOutDoubles(items);
    return items;
}

std::vector<std::size_t> alreadyThere(const std::vector<exporting::Item>& items, const std::filesystem::path& folder)
{
    std::vector<std::size_t> there;
    std::error_code ec;
    if (!std::filesystem::exists(folder, ec))
        return there;
    for (std::size_t i = 0; i < items.size(); ++i) {
        const auto place = folder / items[i].target;
        if (std::filesystem::is_directory(place, ec) ? !std::filesystem::is_empty(place, ec) : std::filesystem::exists(place, ec))
            there.push_back(i);
    }
    return there;
}

QFuture<ExtractSummary> startWriting(std::shared_ptr<Session> session, std::vector<exporting::Item> items, std::filesystem::path folder,
                                     exporting::Formats formats)
{
    // Plain copies keep the disk busy. Converting can take far more memory than the file has (the textures and shapes of a level):
    // fewer at a time, and those of 4 MB or more on their own.
    const auto isConverted = [](const exporting::Item& item) { return item.found.kind != exporting::Kind::Plain; };
    const AppSettings settings = AppSettings::load();
    const int most = std::ranges::any_of(items, isConverted) ? settings.exportThreads : settings.extractThreads;
    constexpr std::uint64_t kLarge = 4ull << 20;

    return QtConcurrent::run([session = std::move(session), items = std::move(items), folder = std::move(folder), formats = std::move(formats), most,
                              isConverted](QPromise<ExtractSummary>& promise) {
        ExtractSummary summary;
        promise.setProgressRange(0, static_cast<int>(items.size()));
        std::mutex mutex;            // guards the summary and the report
        std::shared_mutex exclusive; // large ones take it alone, the rest share it
        std::atomic<std::size_t> next{0};
        int finished = 0;

        const auto writeOne = [&](const exporting::Item& item) {
            std::unique_lock alone(exclusive, std::defer_lock);
            std::shared_lock together(exclusive, std::defer_lock);
            if (isConverted(item) && item.node->size() >= kLarge)
                alone.lock();
            else
                together.lock();
            return exporting::write(session->vfs, session->content, item, folder, formats);
        };
        const auto worker = [&] {
            for (std::size_t i; (i = next.fetch_add(1)) < items.size();) {
                if (promise.isCanceled())
                    return;
                const exporting::Item& item = items[i];
                const auto written = writeOne(item);
                const std::lock_guard lock(mutex);
                const QString name = toQString(item.relativePath);
                if (written) {
                    ++summary.done;
                    summary.converted += written->isConverted;
                    summary.written += static_cast<int>(written->files.size());
                    summary.bytes += item.node->size();
                    if (summary.first.empty() && !written->files.empty())
                        summary.first = written->files.front();
                    for (const std::string& problem : written->problems)
                        if (summary.problems.size() < kMostLines)
                            summary.problems << QStringLiteral("%1: %2").arg(name, toQString(problem));
                } else {
                    ++summary.failed;
                    if (summary.errors.size() < kMostLines)
                        summary.errors << QStringLiteral("%1: %2").arg(name, toQString(written.error().message));
                }
                promise.setProgressValueAndText(++finished, toQString(item.node->name()));
            }
        };
        {
            std::vector<std::jthread> pool;
            for (int t = 1; t < std::min(most, static_cast<int>(items.size())); ++t)
                pool.emplace_back(worker);
            worker(); // this thread works too
        } // (waits for the others)
        summary.canceled = promise.isCanceled() && finished < static_cast<int>(items.size());
        promise.addResult(summary);
    });
}

} // namespace viewer::app
