#include "Guides.hpp"

#include "Place.hpp"
#include "Tables.hpp"
#include "Words.hpp"

#include "viewer/core/FileTypes.hpp"
#include "viewer/core/RandomAccessFile.hpp"

#include <algorithm>
#include <ranges>

namespace viewer::mcp {

namespace fs = std::filesystem;

namespace {

constexpr std::string_view kIntroduction = "readme";

struct Text {
    std::string description;
    std::string body;
};

/// The file without its heading (the lines between two "---" at the start).
Result<Text> readText(const fs::path& file)
{
    auto data = readFile(file);
    if (!data)
        return std::unexpected(data.error());
    std::string all(reinterpret_cast<const char*>(data->data()), data->size());
    std::erase(all, '\r');
    Text text;
    if (all.starts_with("---\n")) {
        const std::size_t end = all.find("\n---\n", 3);
        if (end != std::string::npos) {
            constexpr std::string_view kKey = "description:";
            for (const auto part : std::views::split(std::string_view(all).substr(4, end - 4), '\n')) {
                std::string_view line(part.begin(), part.end());
                if (!line.starts_with(kKey))
                    continue;
                line.remove_prefix(std::min(line.find_first_not_of(' ', kKey.size()), line.size()));
                text.description = line;
            }
            all.erase(0, end + 5);
        }
    }
    all.erase(0, all.find_first_not_of('\n'));
    text.body = std::move(all);
    return text;
}

std::string withFolder(std::string text, const fs::path& folder)
{
    constexpr std::string_view kMark = "{agents}";
    const std::string path = utf8(fs::path(folder).make_preferred());
    for (std::size_t at = text.find(kMark); at != std::string::npos; at = text.find(kMark, at + path.size()))
        text.replace(at, kMark.size(), path);
    return text;
}

} // namespace

std::vector<Guide> guidesIn(const fs::path& folder)
{
    std::vector<Guide> guides;
    std::error_code ec;
    fs::recursive_directory_iterator it(folder, fs::directory_options::skip_permission_denied, ec);
    for (; !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        std::error_code ignored;
        if (it->is_directory(ignored)) {
            // (".git": the folder can be a repository of its own.)
            if (it->path().filename().native().front() == '.')
                it.disable_recursion_pending();
            continue;
        }
        if (extensionOf(it->path()) != "md")
            continue;
        const std::string name = utf8(it->path().lexically_relative(folder).replace_extension().generic_string());
        if (toLower(name) == kIntroduction)
            continue;
        auto text = readText(it->path());
        // (The add-ons among the tools have notes of their own, without a heading.)
        if (text && (!text->description.empty() || !name.starts_with("tools/")))
            guides.push_back({name, std::move(text->description), it->path()});
    }
    std::ranges::sort(guides, {}, &Guide::name);
    return guides;
}

Result<std::string> guideList(const fs::path& folder)
{
    const std::vector<Guide> guides = guidesIn(folder);
    if (guides.empty())
        return fail(ErrorCode::NotFound, "no guides found ({})",
                    folder.empty() ? "26Viewer's \"agents\" folder is missing" : utf8(folder));
    std::string out;
    if (auto introduction = readText(folder / "README.md"))
        out = withFolder(std::move(introduction->body), folder) + "\n";
    out += "Guides (read one with the guide tool, by its name):\n";
    std::string group;
    for (const Guide& guide : guides) {
        const std::string of = guide.name.substr(0, guide.name.rfind('/') + 1);
        if (of != group)
            out += "\n";
        group = of;
        out += std::format("  {} — {}\n", guide.name, guide.description);
    }
    return out;
}

Result<std::string> guideText(const fs::path& folder, std::string_view name)
{
    std::string wanted = toLower(name);
    std::ranges::replace(wanted, '\\', '/');
    if (wanted.ends_with(".md"))
        wanted.resize(wanted.size() - 3);
    const std::vector<Guide> guides = guidesIn(folder);
    std::vector<const Guide*> hits;
    for (const Guide& guide : guides) {
        const std::string has = toLower(guide.name);
        if (has == wanted) {
            hits = {&guide};
            break;
        }
        if (has.ends_with("/" + wanted))
            hits.push_back(&guide);
    }
    if (hits.size() != 1) {
        std::string names;
        for (const Guide& guide : guides)
            if (hits.empty() || std::ranges::contains(hits, &guide))
                names += "\n  " + guide.name;
        return fail(ErrorCode::NotFound, "{} '{}'. {}{}", hits.empty() ? "there is no guide" : "several guides are called",
                    name, hits.empty() ? "These exist:" : "Which one?", names);
    }
    auto text = readText(hits.front()->file);
    if (!text)
        return std::unexpected(text.error());
    return withFolder(std::move(text->body), folder);
}

Result<std::string> searchGuides(const fs::path& folder, std::string_view asked, std::string_view game,
                                 std::string_view within)
{
    const std::vector<std::string> words = wordsOf(asked);
    if (words.empty())
        return fail(ErrorCode::InvalidFormat, "find is empty");
    constexpr std::size_t kMost = 40;     // places shown
    constexpr std::size_t kMostLines = 4; // of one paragraph
    constexpr std::size_t kLongLine = 240;
    const auto shortened = [](std::string line) {
        if (line.size() > kLongLine) {
            line.resize(line.rfind(' ', kLongLine));
            line += " …";
        }
        return line;
    };
    const auto anyOf = [&](std::string_view line) {
        const std::string lower = toLower(line);
        return std::ranges::any_of(words, [&](const std::string& word) { return lower.contains(word); });
    };
    struct Hit {
        bool ofGame;
        std::string text;
    };
    std::vector<Hit> hits;
    std::vector<std::size_t> single(words.size()); // in how many places each word is by itself
    const auto count = [&](std::string_view text) {
        const std::string lower = toLower(text);
        for (std::size_t i = 0; i < words.size(); ++i)
            single[i] += lower.contains(words[i]);
        return holdsAll(text, words);
    };
    const std::string own = std::string(game) + "/";
    const auto wanted = [&](const std::string& name) { return toLower(name).starts_with(toLower(within)); };

    for (const Guide& guide : guidesIn(folder)) {
        const auto text = readText(guide.file);
        if (!text || !wanted(guide.name))
            continue;
        if (count(guide.name + " " + text->description))
            hits.push_back({guide.name.starts_with(own), std::format("guide {} — {}\n", guide.name, shortened(text->description))});
        std::string paragraph;
        const auto end = [&] {
            if (count(paragraph)) {
                std::string shown;
                std::size_t lines = 0;
                for (const auto part : std::views::split(paragraph, '\n'))
                    if (const std::string line(part.begin(), part.end()); anyOf(line) && lines++ < kMostLines)
                        shown += "  " + shortened(line) + "\n";
                hits.push_back({guide.name.starts_with(own), std::format("guide {}:\n{}", guide.name, shown)});
            }
            paragraph.clear();
        };
        for (const auto part : std::views::split(text->body, '\n')) {
            const std::string line(part.begin(), part.end());
            if (line.empty())
                end();
            else
                paragraph += line + "\n";
        }
        end();
    }
    for (const auto& [name, file] : tablesIn(folder)) {
        const auto data = readFile(file);
        if (!data || !wanted(name))
            continue;
        const auto table = parseTable(name, {reinterpret_cast<const char*>(data->data()), data->size()});
        if (!table)
            continue; // the tool "reference" says what is wrong with it
        for (const auto& row : table->rows) {
            std::string whole, shown;
            for (std::size_t c = 0; c < row.size(); ++c) {
                whole += row[c] + "\n";
                if (c > 0 && anyOf(row[c]))
                    shown += std::format("  {}: {}\n", table->columns[c], shortened(row[c]));
            }
            if (count(whole))
                hits.push_back({name.starts_with(own), std::format("table {}, row \"{}\"\n{}", name, row.front(), shown)});
        }
    }
    if (hits.empty()) {
        std::string each;
        for (std::size_t i = 0; i < words.size(); ++i)
            each += std::format("{}\"{}\" {}", i ? ", " : "", words[i], single[i]);
        return fail(ErrorCode::NotFound, "no paragraph and no row holds all of these words. Places with one of them: {}. "
                                         "Try fewer, shorter or other words",
                    each);
    }
    std::ranges::stable_partition(hits, &Hit::ofGame);
    std::string out = std::format("{} place(s){}. Read the guide, or look the row up with reference.\n\n", hits.size(),
                                  hits.size() > kMost ? std::format(", the first {} here; say more words to find fewer", kMost) : "");
    for (const Hit& hit : hits | std::views::take(kMost))
        out += hit.text;
    return withFolder(std::move(out), folder);
}

} // namespace viewer::mcp
