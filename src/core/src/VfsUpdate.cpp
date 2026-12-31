// Keeping the tree up to date with the disk: Vfs::look() finds what is different, Vfs::update() puts it in.

#include "VfsBuilder.hpp"

#include <algorithm>
#include <iterator>
#include <tuple>

namespace viewer {

namespace fs = std::filesystem;

namespace {

fs::path toPath(std::string_view text)
{
    return {std::u8string(reinterpret_cast<const char8_t*>(text.data()), text.size())};
}

std::string toText(const fs::path& path)
{
    const auto text = path.u8string();
    return {reinterpret_cast<const char*>(text.data()), text.size()};
}

/// Whether a folder just read has other things in it than the one in the tree.
bool isDifferent(const VfsNode& before, const VfsNode& now, const std::unordered_set<const VfsNode*>& same)
{
    if (before.children().size() != now.children().size())
        return true;
    return std::ranges::any_of(now.children(), [&](const auto& child) {
        if (same.contains(child.get()))
            return false;
        const VfsNode* known = before.child(child->name());
        return !known || known->kind() != VfsNode::Kind::Folder || child->kind() != VfsNode::Kind::Folder
               || isDifferent(*known, *child, same);
    });
}

std::uint64_t stampOf(const VfsNode& file)
{
    return file.archive() ? file.archive()->entries()[file.entryIndex()].stamp : 0;
}

} // namespace

bool Vfs::contains(const VfsNode& node) const noexcept
{
    const VfsNode* top = &node;
    while (top->parent())
        top = top->parent();
    return top == m_root.get();
}

fs::path Vfs::folderOnDisk(const VfsNode& node) const
{
    if (m_directory.empty() || node.kind() != VfsNode::Kind::Folder || node.container() || !contains(node))
        return {};
    return node.parent() ? m_directory / toPath(node.virtualPath()) : m_directory;
}

const VfsNode* Vfs::closestOnDisk(const fs::path& place) const
{
    if (m_directory.empty()) { // an archive or a file on its own, whose folder isn't part of the tree
        const VfsNode* archive = m_root->children().empty() ? nullptr : m_root->children().front().get();
        const bool isHere = archive && (place == archive->diskPath() || place == archive->diskPath().parent_path());
        return isHere ? archive : nullptr;
    }
    const fs::path inside = place.lexically_normal().lexically_relative(m_directory.lexically_normal());
    if (inside.empty() || *inside.begin() == "..")
        return nullptr;
    const VfsNode* node = m_root.get();
    for (const fs::path& part : inside) {
        const VfsNode* next = node->kind() == VfsNode::Kind::Folder ? node->child(toText(part)) : nullptr;
        if (next)
            node = next;
        else if (part != ".")
            break;
    }
    return node;
}

std::vector<std::string> Vfs::unreadableArchives() const
{
    std::vector<std::pair<std::string, std::string>> found; // by their place in the tree
    for (const auto& [node, why] : m_unreadable)
        found.emplace_back(node->virtualPath(), why);
    std::ranges::sort(found);
    std::vector<std::string> out;
    for (auto& [path, why] : found)
        out.push_back(std::move(why));
    return out;
}

// ---- Looking ---------------------------------------------------------------------------------------------

VfsChanges Vfs::look(const VfsNode& at, const ContentRegistry& content, bool deep, bool force) const
{
    VfsChanges changes;
    // What is in an archive changes with the archive on the disk, a file with the folder it is in.
    const VfsNode* node = &at;
    const VfsNode* archive = nullptr;
    for (const VfsNode* n = &at; n; n = n->parent())
        if (n->kind() == VfsNode::Kind::Archive)
            archive = n;
    if (!archive && m_directory.empty() && !m_root->children().empty())
        archive = m_root->children().front().get(); // the only thing there is
    if (archive || node->isFile()) {
        node = archive ? archive->parent() : node->parent();
        deep = false;
    }
    if (!node)
        return changes;

    MountReport report;
    changes.m_fresh = std::make_unique<VfsNode>();
    VfsNode& fresh = *changes.m_fresh;
    Builder builder{.content = content, .options = m_options, .report = report, .archives = changes.m_archives,
                    .unreadable = changes.m_unreadable, .above = node->virtualPath(), .same = &changes.m_same,
                    .readAgain = force ? archive : nullptr, .unfinished = &changes.m_unfinished};
    std::error_code ec;

    if (m_directory.empty()) { // an archive or a file that was opened on its own: its folder isn't part of the tree
        if (!archive)
            return {};
        const fs::directory_entry entry(archive->diskPath(), ec);
        const VfsNode* now = nullptr;
        if (!entry.is_regular_file(ec))
            changes.m_warnings.push_back({ErrorCode::NotFound, "'" + archive->name() + "' isn't there any more"});
        else if (force || !looksTheSame(*archive, entry))
            now = builder.addFile(fresh, entry);
        std::ranges::move(report.warnings, std::back_inserter(changes.m_warnings));
        if (!now || now->kind() != archive->kind()) { // the tree keeps what it has
            changes.m_fresh.reset();
            return changes;
        }
        finalize(fresh);
        changes.m_node = const_cast<VfsNode*>(node);
        return changes;
    }

    // A folder that is gone shows in the one around it.
    fs::path directory = folderOnDisk(*node);
    while (node->parent() && !fs::is_directory(directory, ec)) {
        node = node->parent();
        directory = directory.parent_path();
        deep = false;
    }
    if (!fs::is_directory(directory, ec)) {
        changes.m_warnings.push_back({ErrorCode::NotFound, "'" + toText(directory) + "' isn't there any more"});
        changes.m_fresh.reset();
        return changes;
    }
    builder.above = node->virtualPath();
    builder.readFolder(fresh, directory, node, deep, node == m_root.get());
    std::ranges::move(report.warnings, std::back_inserter(changes.m_warnings));
    if (isDifferent(*node, fresh, changes.m_same)) {
        finalize(fresh);
        changes.m_node = const_cast<VfsNode*>(node);
    } else {
        changes.m_fresh.reset();
    }
    return changes;
}

// ---- Updating --------------------------------------------------------------------------------------------

/// Puts new parts into a tree. Both have their children in the same order, so they are gone through side by side.
class Vfs::Merger {
public:
    Merger(Vfs& vfs, VfsChanges& changes, VfsListener& listener, VfsUpdate& done) noexcept
        : m_vfs(vfs), m_changes(changes), m_listener(listener), m_done(done)
    {
    }

    /// Makes `node` hold what `fresh` holds.
    void mergeChildren(VfsNode& node, VfsNode& fresh)
    {
        auto& ours = node.m_children;
        auto& theirs = fresh.m_children;
        // Stands for something that was in the tree when it was looked at, and isn't now.
        const auto isLeftOver = [&](std::size_t j) { return m_changes.m_same.contains(theirs[j].get()); };
        bool otherNames = false;
        std::size_t i = 0, j = 0;
        while (i < ours.size() || j < theirs.size()) {
            const int order = i == ours.size() ? 1 : j == theirs.size() ? -1 : compareNodes(*ours[i], *theirs[j]);
            if (order == 0 && ours[i]->m_kind == theirs[j]->m_kind) {
                if (!isLeftOver(j))
                    mergeNode(*ours[i], *theirs[j]);
                ++i;
                ++j;
            } else if (order <= 0) {
                std::size_t end = i + 1;
                while (order < 0 && end < ours.size() && (j == theirs.size() || compareNodes(*ours[end], *theirs[j]) < 0))
                    ++end;
                takeOut(node, i, end - i);
                otherNames = true;
            } else if (isLeftOver(j)) {
                ++j;
            } else {
                std::size_t end = j + 1;
                while (end < theirs.size() && !isLeftOver(end)
                       && (i == ours.size() || compareNodes(*theirs[end], *ours[i]) < 0))
                    ++end;
                putIn(node, i, std::span(theirs).subspan(j, end - j));
                i += end - j;
                j = end;
                otherNames = true;
            }
        }
        if (otherNames) {
            node.m_lookup = std::make_unique<std::unordered_map<std::string, VfsNode*>>();
            for (const auto& child : ours)
                (*node.m_lookup)[toLower(child->m_name)] = child.get();
        }
    }

    /// Adds up `node` and everything around it.
    void addUpFrom(VfsNode* node)
    {
        for (; node; node = node->m_parent) {
            const auto before = totals(*node);
            addUp(*node);
            if (totals(*node) != before)
                m_listener.changed(*node);
        }
    }

    [[nodiscard]] bool isUnused(const Archive* archive) const { return m_unused.contains(archive); }

private:
    [[nodiscard]] static std::tuple<std::uint64_t, std::uint64_t, std::size_t> totals(const VfsNode& node)
    {
        return {node.m_size, node.m_packedSize, node.m_fileCount};
    }

    /// `node` is still there; `fresh` says what it is like now.
    void mergeNode(VfsNode& node, VfsNode& fresh)
    {
        const auto before = totals(node);
        const bool renewed = node.isFile() && (totals(node) != totals(fresh) || node.m_modified != fresh.m_modified
                                               || stampOf(node) != stampOf(fresh));
        const bool looksOther = node.m_name != fresh.m_name || node.m_modified != fresh.m_modified;
        if (node.m_kind == VfsNode::Kind::Archive && node.m_archive != fresh.m_archive)
            m_unused.insert(node.m_archive);
        if (const auto it = m_changes.m_unreadable.find(&fresh); it != m_changes.m_unreadable.end()) {
            m_vfs.m_unreadable[&node] = std::move(it->second);
            m_changes.m_unreadable.erase(it);
        } else {
            m_vfs.m_unreadable.erase(&node);
        }

        node.m_name = std::move(fresh.m_name);
        node.m_archive = fresh.m_archive;
        node.m_entryIndex = fresh.m_entryIndex;
        node.m_diskPath = std::move(fresh.m_diskPath);
        node.m_modified = fresh.m_modified;
        if (node.isFile() || node.m_kind == VfsNode::Kind::Archive)
            node.m_packedSize = fresh.m_packedSize;
        if (node.isFile()) {
            node.m_size = fresh.m_size;
        } else {
            mergeChildren(node, fresh);
            addUp(node);
        }
        if (renewed)
            m_done.changed.push_back(&node);
        if (looksOther || totals(node) != before)
            m_listener.changed(node);
    }

    void takeOut(VfsNode& node, std::size_t first, std::size_t count)
    {
        m_listener.aboutToRemove(node, first, count);
        const auto begin = node.m_children.begin() + static_cast<std::ptrdiff_t>(first);
        const auto end = begin + static_cast<std::ptrdiff_t>(count);
        std::vector<std::unique_ptr<VfsNode>> out(std::make_move_iterator(begin), std::make_move_iterator(end));
        node.m_children.erase(begin, end);
        number(node, first);
        m_listener.removed();
        for (auto& gone : out) {
            gone->m_parent = nullptr;
            m_done.removed += gone->m_fileCount;
            letGo(*gone);
            m_done.oldNodes.push_back(std::move(gone));
        }
    }

    void putIn(VfsNode& node, std::size_t at, std::span<std::unique_ptr<VfsNode>> added)
    {
        m_listener.aboutToInsert(node, at, added.size());
        for (const auto& child : added) {
            child->m_parent = &node;
            m_done.added += child->m_fileCount;
        }
        node.m_children.insert(node.m_children.begin() + static_cast<std::ptrdiff_t>(at),
                               std::make_move_iterator(added.begin()), std::make_move_iterator(added.end()));
        number(node, at);
        m_listener.inserted();
    }

    static void number(VfsNode& node, std::size_t from)
    {
        for (std::size_t row = from; row < node.m_children.size(); ++row)
            node.m_children[row]->m_row = row;
    }

    /// Nothing in the tree needs the archives of `gone` any more.
    void letGo(const VfsNode& gone)
    {
        if (gone.m_kind == VfsNode::Kind::Archive)
            m_unused.insert(gone.m_archive);
        m_vfs.m_unreadable.erase(&gone);
        for (const auto& child : gone.m_children)
            letGo(*child);
    }

    Vfs& m_vfs;
    VfsChanges& m_changes;
    VfsListener& m_listener;
    VfsUpdate& m_done;
    std::unordered_set<const Archive*> m_unused;
};

VfsUpdate Vfs::update(VfsChanges changes, VfsListener& listener)
{
    VfsUpdate done;
    if (changes.empty() || !contains(*changes.m_node)) // another update may have taken it out
        return done;
    Merger merger(*this, changes, listener, done);
    merger.mergeChildren(*changes.m_node, *changes.m_fresh);
    merger.addUpFrom(changes.m_node);

    m_unreadable.merge(changes.m_unreadable);
    std::ranges::move(changes.m_archives, std::back_inserter(m_archives));
    const auto old = std::ranges::stable_partition(m_archives, [&](const auto& a) { return !merger.isUnused(a.get()); });
    std::ranges::move(old, std::back_inserter(done.oldArchives));
    m_archives.erase(old.begin(), old.end());
    m_names.clear();
    m_namesOnce = std::make_unique<std::once_flag>();
    return done;
}

} // namespace viewer
