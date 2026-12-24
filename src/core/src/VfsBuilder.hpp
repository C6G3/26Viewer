#pragma once

#include "viewer/core/Vfs.hpp"

#include <optional>

namespace viewer {

/// Builds nodes from what is on the disk: the tree itself when a folder is mounted, or a new part beside
/// it, with only what is different from the tree (Vfs::look).
struct Vfs::Builder {
    const ContentRegistry& content;
    const MountOptions& options;
    MountReport& report;
    std::vector<std::unique_ptr<Archive>>& archives;
    std::unordered_map<const VfsNode*, std::string>& unreadable;
    std::string above; ///< The path of the folder that is read, for messages.

    // Only for look()
    std::unordered_set<const VfsNode*>* same = nullptr; ///< Gets the nodes that stand for one that didn't change.
    const VfsNode* readAgain = nullptr;                 ///< An archive that is read even if it looks the same.
    std::vector<std::filesystem::path>* unfinished = nullptr; ///< Gets the archives somebody is still writing.

    bool stopped = false; ///< MountOptions::onArchive said so.

    /// Reads a folder of the disk into `folder`. `before` is the same folder in the tree, if it is there:
    /// what didn't change since is only marked in `same`, and without `deep` that goes for every folder in
    /// it. `top`: this is the mounted folder itself.
    void readFolder(VfsNode& folder, const std::filesystem::path& directory, const VfsNode* before, bool deep, bool top);
    /// One file of the disk: an archive with what it holds, or a plain file. Null for an unfinished archive, or when stopped.
    VfsNode* addFile(VfsNode& folder, const std::filesystem::directory_entry& entry);
    /// Fills `archiveNode` with what `archive` holds, archives inside it included.
    void populate(VfsNode& archiveNode, const Archive& archive);

private:
    /// `file` is called like an archive, but is none.
    void cantOpen(const VfsNode& file, Error error);
};

/// Whether a file or archive on the disk still has the size and the date the tree knows.
[[nodiscard]] bool looksTheSame(const VfsNode& node, const std::filesystem::directory_entry& entry);
/// The order of the tree: folders and archives first, then by name in any case. As with strcmp.
[[nodiscard]] int compareNodes(const VfsNode& a, const VfsNode& b);

} // namespace viewer
