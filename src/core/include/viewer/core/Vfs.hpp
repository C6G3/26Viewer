#pragma once

#include "viewer/core/Archive.hpp"
#include "viewer/core/ContentRegistry.hpp"

#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace viewer {

/// One node of the virtual file system shown in the browser tree.
///
/// The tree mirrors the game's install folder; every recognised archive
/// becomes an expandable node holding its own contents, so loose files and
/// packed files are browsed the same way.
class VfsNode {
public:
    enum class Kind { Folder, Archive, File };

    [[nodiscard]] Kind kind() const noexcept { return m_kind; }
    [[nodiscard]] bool isFile() const noexcept { return m_kind == Kind::File; }
    [[nodiscard]] bool isContainer() const noexcept { return m_kind != Kind::File; }
    /// An archive that is one thing to look at, see Archive::isBundle. It can be read like a file.
    [[nodiscard]] bool isBundle() const noexcept { return m_kind == Kind::Archive && m_archive && m_archive->isBundle(); }
    /// Whether Vfs::read() gives something to decode: a file or a bundle.
    [[nodiscard]] bool isReadable() const noexcept { return isFile() || isBundle(); }
    [[nodiscard]] const std::string& name() const noexcept { return m_name; }
    [[nodiscard]] VfsNode* parent() const noexcept { return m_parent; }
    [[nodiscard]] const std::vector<std::unique_ptr<VfsNode>>& children() const noexcept { return m_children; }
    [[nodiscard]] std::size_t row() const noexcept { return m_row; }

    /// File size (uncompressed); for containers, the total of all files below.
    [[nodiscard]] std::uint64_t size() const noexcept { return m_size; }
    [[nodiscard]] std::uint64_t packedSize() const noexcept { return m_packedSize; }
    [[nodiscard]] std::size_t fileCount() const noexcept { return m_fileCount; }
    [[nodiscard]] const auto& modified() const noexcept { return m_modified; }

    /// The archive this node lives in (or, for Archive nodes, the archive itself).
    [[nodiscard]] const Archive* archive() const noexcept { return m_archive; }
    [[nodiscard]] std::size_t entryIndex() const noexcept { return m_entryIndex; }
    /// On-disk location for loose files and archive nodes; empty otherwise. An archive
    /// inside another one has the location of the file on disk that holds both.
    [[nodiscard]] const std::filesystem::path& diskPath() const noexcept { return m_diskPath; }
    /// The archive around this node (for an Archive node, the one it lies in), or null for what is
    /// on the disk itself.
    [[nodiscard]] const VfsNode* container() const noexcept;
    /// True for an archive that lies in another archive.
    [[nodiscard]] bool isNestedArchive() const noexcept { return m_kind == Kind::Archive && container() != nullptr; }

    /// "cache/root.pak/models/a.model"
    [[nodiscard]] std::string virtualPath() const;
    /// Path relative to an ancestor (used to lay out extracted files).
    [[nodiscard]] std::string pathRelativeTo(const VfsNode* ancestor) const;
    /// The child with this name (in any case), or null.
    [[nodiscard]] VfsNode* child(std::string_view name) const;

private:
    friend class Vfs;

    Kind m_kind = Kind::Folder;
    std::string m_name;
    VfsNode* m_parent = nullptr;
    std::vector<std::unique_ptr<VfsNode>> m_children;
    /// Lowercase name -> child. Made for nodes that have children: a game can have
    /// hundreds of thousands of files.
    std::unique_ptr<std::unordered_map<std::string, VfsNode*>> m_lookup;
    std::size_t m_row = 0;

    std::uint64_t m_size = 0;
    std::uint64_t m_packedSize = 0;
    std::size_t m_fileCount = 0;
    std::optional<std::chrono::system_clock::time_point> m_modified;

    const Archive* m_archive = nullptr;
    std::size_t m_entryIndex = 0;
    std::filesystem::path m_diskPath;
};

struct MountOptions {
    /// Directory names (lowercase) skipped while scanning.
    std::vector<std::string> ignoredDirectories;
    /// See Game::loadOrder.
    std::function<int(std::string_view virtualPath)> loadOrder;
    /// Called for each archive as it is opened; return false to cancel.
    std::function<bool(const std::filesystem::path&)> onArchive;
};

struct MountReport {
    std::size_t archives = 0;
    std::size_t files = 0;
    std::vector<Error> warnings; ///< Archives that failed to open, etc.
};

/// What Vfs::look() found on the disk that isn't in the tree yet. It is put there by Vfs::update().
class VfsChanges {
public:
    [[nodiscard]] bool empty() const noexcept { return !m_fresh; }
    /// What went wrong while looking: a folder that isn't there any more, an archive that doesn't open.
    [[nodiscard]] const std::vector<Error>& warnings() const noexcept { return m_warnings; }
    /// Archives that another program is still writing. The tree keeps what it has; look again a little later.
    [[nodiscard]] const std::vector<std::filesystem::path>& unfinished() const noexcept { return m_unfinished; }

private:
    friend class Vfs;
    VfsNode* m_node = nullptr;                 ///< A folder on the disk or an archive, as the tree has it…
    std::unique_ptr<VfsNode> m_fresh;          ///< …and as it is now. Empty when nothing is different.
    std::unordered_set<const VfsNode*> m_same; ///< Nodes of `m_fresh` that only stand for one in the tree.
    std::vector<std::unique_ptr<Archive>> m_archives;
    std::unordered_map<const VfsNode*, std::string> m_unreadable;
    std::vector<Error> m_warnings;
    std::vector<std::filesystem::path> m_unfinished;
};

/// Is told about every step of Vfs::update(), so that a view of the tree can follow.
class VfsListener {
public:
    virtual ~VfsListener() = default;
    /// `count` nodes come into `parent`, the first at row `first`. Called before; after it, inserted().
    virtual void aboutToInsert(const VfsNode& /*parent*/, std::size_t /*first*/, std::size_t /*count*/) {}
    virtual void inserted() {}
    virtual void aboutToRemove(const VfsNode& /*parent*/, std::size_t /*first*/, std::size_t /*count*/) {}
    virtual void removed() {}
    /// Another name (in capitals only), size, date or number of files.
    virtual void changed(const VfsNode& /*node*/) {}
};

/// What Vfs::update() did.
struct VfsUpdate {
    std::vector<const VfsNode*> changed; ///< Files that were in the tree before and have new contents.
    std::size_t added = 0;               ///< Files.
    std::size_t removed = 0;
    /// What was taken out of the tree and the archives nobody needs any more. They live until this object does,
    /// so pointers to them can still be compared and asked for their names (see Vfs::contains).
    std::vector<std::unique_ptr<VfsNode>> oldNodes;
    std::vector<std::unique_ptr<Archive>> oldArchives;

    [[nodiscard]] bool nothing() const noexcept { return changed.empty() && added == 0 && removed == 0; }
};

/// Owns opened archives and the browsable node tree built from them.
class Vfs {
public:
    Vfs();
    ~Vfs();
    Vfs(const Vfs&) = delete;
    Vfs& operator=(const Vfs&) = delete;

    [[nodiscard]] const VfsNode& root() const noexcept { return *m_root; }

    /// Scans `directory`: loose files become File nodes, recognised archives
    /// become Archive nodes with their contents mounted beneath.
    MountReport mountDirectory(const std::filesystem::path& directory, const ContentRegistry& content,
                               const MountOptions& options = {});

    /// Mounts a single archive file at the top level.
    Result<const VfsNode*> mountArchive(const std::filesystem::path& file, const ContentRegistry& content);
    /// Mounts any single file there, to look at it. (An archive that doesn't open, too.)
    Result<const VfsNode*> mountFile(const std::filesystem::path& file, const ContentRegistry& content);

    // Keeping up with the disk. Looking takes a while and only reads the tree, so it can run beside other
    // readers. Updating is quick, but nobody else may use the tree meanwhile. Nodes that are still there stay the
    // same objects; what is gone lives on in VfsUpdate.

    /// Finds out what is different on the disk at `node`: a folder there (with `deep`, also the folders in it) or
    /// an archive. For anything inside an archive, that is the archive on the disk. A file counts as changed when
    /// it has another size or date; with `force`, an archive at `node` is read again in any case.
    [[nodiscard]] VfsChanges look(const VfsNode& node, const ContentRegistry& content, bool deep = true,
                                  bool force = false) const;
    /// Puts into the tree what look() found.
    VfsUpdate update(VfsChanges changes, VfsListener& listener);
    /// True if `node` is in this tree (and not taken out by update()).
    [[nodiscard]] bool contains(const VfsNode& node) const noexcept;
    /// Where a folder outside of archives is on the disk; empty for everything else.
    [[nodiscard]] std::filesystem::path folderOnDisk(const VfsNode& node) const;
    /// The file, archive or folder at a place on the disk; when the tree doesn't have it, the closest folder around
    /// it that it has. Null for places this tree has nothing to do with.
    [[nodiscard]] const VfsNode* closestOnDisk(const std::filesystem::path& place) const;
    /// How many archives are open, those in other archives included.
    [[nodiscard]] std::size_t archiveCount() const noexcept { return m_archives.size(); }
    /// The folder this tree shows; empty for an archive or a file that was opened on its own.
    [[nodiscard]] const std::filesystem::path& directory() const noexcept { return m_directory; }
    /// Files that are called like archives but don't open as one, and why. They are in the tree as plain files.
    [[nodiscard]] std::vector<std::string> unreadableArchives() const;

    /// Reads a file node, or a bundle's own bytes. Reads at most `limit` bytes of loose files (archive
    /// entries are always read whole because they are compressed).
    [[nodiscard]] Result<ByteBuffer> read(const VfsNode& node, std::uint64_t limit = UINT64_MAX) const;

    /// The first bytes of a file or a bundle, to tell what it is: quick for large packed ones, too.
    [[nodiscard]] Result<ByteBuffer> readStart(const VfsNode& node, std::size_t count = 4096) const;

    /// The file with this name (in any case) anywhere in the tree; of several the one the game uses. Null: none.
    [[nodiscard]] const VfsNode* findByName(std::string_view name) const;
    /// All files with this name, the one the game uses last.
    [[nodiscard]] std::vector<const VfsNode*> findAllByName(std::string_view name) const;

    /// Lets a decompiler read the files around `node` (folders are looked up
    /// in the archive holding it, or from the top of the tree for loose files).
    /// The context must not outlive this Vfs.
    [[nodiscard]] DecompileContext decompileContext(const VfsNode& node) const;

    /// Lets a game's hash tool look through every open archive (and the game
    /// folder). The context must not outlive this Vfs.
    [[nodiscard]] HashToolContext hashToolContext() const;

    /// Random access to a file node or a bundle's own bytes (big containers: read only what's needed).
    /// The source must not outlive this Vfs.
    [[nodiscard]] static Result<std::shared_ptr<const ByteSource>> source(const VfsNode& node);

    /// Every file node at or beneath `node`, in tree order.
    [[nodiscard]] static std::vector<const VfsNode*> collectFiles(const VfsNode& node);
    /// The same, with each bundle before the files in it: everything that can be read and shown.
    [[nodiscard]] static std::vector<const VfsNode*> collectReadable(const VfsNode& node);

    /// True if replace() can work on this node (loose file, or an entry of an
    /// archive format that supports writing).
    [[nodiscard]] static bool canReplace(const VfsNode& node) noexcept;
    /// Why the archive that is or holds `node` stays as it is (Archive::lockReason), or nothing.
    [[nodiscard]] static std::string lockReason(const VfsNode& node);

    /// The file on disk that replace()/restore change for this node: the
    /// archive containing it, or the loose file itself.
    [[nodiscard]] static std::filesystem::path editTarget(const VfsNode& node);

    /// The folder backups are kept under (see backupPathFor): the mounted
    /// directory, or the folder of a lone archive, unless set otherwise.
    [[nodiscard]] const std::filesystem::path& backupRoot() const noexcept { return m_backupRoot; }
    /// For a lone archive that belongs to a game install: that install's folder.
    void setBackupRoot(std::filesystem::path root) { m_backupRoot = std::move(root); }

    /// What `node` held when its archive (or the loose file) was backed up,
    /// read from that backup — to put back one file of a changed archive.
    [[nodiscard]] Result<ByteBuffer> readBackup(const VfsNode& node, const ContentRegistry& content) const;

    /// Replaces a file's contents on disk while keeping its name. Does NOT
    /// back up — call ensureBackup(editTarget(node), backupRoot()) first if wanted (the app
    /// leaves that choice to the user). The mounted tree is stale afterwards:
    /// mount again to see the change. ReplaceReport::backup names an existing
    /// backup, if there is one.
    Result<ReplaceReport> replace(const VfsNode& node, ByteSpan data) const;

    /// True if files can be added to `folder`, or `node` renamed or removed: the archive
    /// holding it can do that.
    [[nodiscard]] static bool canChange(const VfsNode& node) noexcept;
    /// Makes changes in the archive that is or holds `folder`. Their paths are relative to `folder`.
    /// As with replace(): no backup is made, and the tree is stale afterwards.
    Result<ReplaceReport> change(const VfsNode& folder, std::vector<ArchiveChange> changes) const;
    /// The change that renames / removes `node`, for change(*node.parent(), …).
    [[nodiscard]] static ArchiveChange renaming(const VfsNode& node, std::string name);
    [[nodiscard]] static ArchiveChange removing(const VfsNode& node);

    /// An archive as a file: the one on disk, or the one inside another archive.
    [[nodiscard]] static Result<ByteBuffer> readWhole(const VfsNode& node);

private:
    /// What a part of the tree is built with: the tree itself when mounting, a new part beside it in look().
    struct Builder;
    class Merger;

    static VfsNode* addChild(VfsNode& parent, std::string_view name, VfsNode::Kind kind);
    static VfsNode* ensureFolder(VfsNode& parent, std::string_view relativePath);
    static void finalize(VfsNode& node);
    /// Size and number of files of a folder or archive, from its children.
    static void addUp(VfsNode& node);

    std::unique_ptr<VfsNode> m_root;
    std::vector<std::unique_ptr<Archive>> m_archives;
    std::filesystem::path m_directory;
    MountOptions m_options;
    const ContentRegistry* m_content = nullptr; ///< What it was mounted with, which lives longer than this.
    std::unordered_map<const VfsNode*, std::string> m_unreadable;
    std::filesystem::path m_backupRoot;
    /// All files by the hash of their name; made when the first one is looked for.
    mutable std::unique_ptr<std::once_flag> m_namesOnce = std::make_unique<std::once_flag>();
    mutable std::vector<std::pair<std::size_t, const VfsNode*>> m_names;
};

/// Removes "..", drive letters and leading slashes so an archive entry can
/// never be written outside the chosen output folder.
[[nodiscard]] std::filesystem::path sanitizeRelativePath(std::string_view path);

/// Where the text of the decompiled file `node` is exported, given where the
/// file itself would go: "car.bin" → "car.txt". When its folder has other files
/// called "car" as well, which would all become car.txt, it keeps its extension:
/// "car.bin.txt".
[[nodiscard]] std::filesystem::path textPath(const VfsNode& node, std::filesystem::path path);

} // namespace viewer
