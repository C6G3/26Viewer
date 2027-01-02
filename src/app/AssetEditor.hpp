#pragma once

#include "Session.hpp"

#include "viewer/core/SoundPlayers.hpp"
#include "viewer/core/WriteProgress.hpp"

#include <QFuture>
#include <QString>
#include <QStringList>

#include <filesystem>
#include <memory>

namespace viewer::app {

/// Outcome of a background edit operation.
struct EditResult {
    enum class Kind { Replace, Restore, Backup, SaveCopy };
    Kind kind = Kind::Replace;
    QString error;   ///< Empty on success.
    QString summary; ///< One line for the status bar.
    QStringList warnings;
    bool unchanged = false; ///< Nothing needed writing (e.g. the file already was the original).
    std::vector<std::filesystem::path> files; ///< What was written on the disk: archives, files, folders that got files.
};

/// A replacement the user has picked and that passed validation.
struct ReplacePlan {
    const VfsNode* node = nullptr;
    QString sourceFile;
    ByteBuffer data;
    QString warning; ///< Non-fatal concern to confirm (e.g. "doesn't decode as a texture").
    QStringList notes; ///< Extra facts shown when confirming (e.g. "3 sounds replaced, 40 kept").
};

/// Checks that `file` can replace `node`: same extension, readable, and — when
/// the type has a decoder — that the new file actually decodes. Returns the
/// plan, or an error message suitable for showing to the user.
Result<ReplacePlan> planReplace(const Session& session, const VfsNode& node, const QString& file);

/// The same checks for new contents already in memory (e.g. text edited in
/// the editor); `sourceName` describes where they came from.
Result<ReplacePlan> planReplaceData(const Session& session, const VfsNode& node, ByteBuffer data,
                                    const QString& sourceName);

/// Replace from Folder: the files of a folder laid out like part of the tree,
/// each matched to the file at the same path (letter case ignored).
struct BatchReplace {
    struct Item {
        const VfsNode* node = nullptr;
        QString sourceFile;
    };
    std::vector<Item> items;
    QStringList unmatched;  ///< Files in the folder with no counterpart (relative paths).
    std::vector<std::filesystem::path> targets; ///< Archives / loose files that will change, once each.
};

/// Matches the files under `folder` to the replaceable files under `target`.
/// A top folder named like `target` (an extracted copy of it) is looked into.
/// Only paths are compared here; contents are checked when the job runs.
[[nodiscard]] BatchReplace planBatchReplace(const VfsNode& target, const std::filesystem::path& folder);

/// Writes a batch on a worker thread: each file that passes the planReplace
/// checks. Files identical to what is there now are left alone (each
/// replacement adds its data to the archive); files that don't decode like the
/// original are skipped and listed.
QFuture<EditResult> startBatchReplace(std::shared_ptr<Session> session, BatchReplace batch);

// ---- Backups ----
//
// A backup is made when the user asks for one ("Back Up Now" in the red banner), and never by a change.

/// The file on disk whose backup protects `node`: its archive, the archive
/// itself for archive nodes, or the loose file. Empty for folders on disk.
[[nodiscard]] std::filesystem::path backupTarget(const VfsNode& node);
/// The folder around the folder "backup" with the backup of `node`: the game's, or that of an add-on which lies outside of it.
[[nodiscard]] std::filesystem::path backupRoot(const Session& session, const VfsNode& node);

/// The backup of `node`'s backup target (in "<game>/backup", or an older
/// ".bak" beside it), or empty when there is none.
[[nodiscard]] std::filesystem::path backupOf(const Session& session, const VfsNode& node);
[[nodiscard]] bool hasBackup(const Session& session, const VfsNode& node);
/// The same for a file on the disk that a change writes to.
[[nodiscard]] bool hasBackup(const Session& session, const std::filesystem::path& file);

/// What is backed up together: an archive, a file on the disk, or an add-on that is a folder, with everything in it.
struct BackupUnit {
    QString name;                             ///< "root.pak", "roadster"
    std::filesystem::path place;              ///< The file, or the folder of the add-on.
    std::filesystem::path root;               ///< See backupRoot().
    std::vector<std::filesystem::path> files; ///< Empty: there is nothing that can be backed up.

    [[nodiscard]] bool isBackedUp() const;
};
/// The one that `node` is or belongs to. Without files for any other folder on the disk.
[[nodiscard]] BackupUnit backupUnit(const Session& session, const VfsNode& node);
/// An add-on, a folder or a file, of the game in `install`. It can also lie outside of that.
[[nodiscard]] BackupUnit addOnUnit(const std::filesystem::path& place, const std::filesystem::path& install);

/// `backup` as shown to the user: relative to the game folder ("backup\cache\root.pak").
[[nodiscard]] QString backupDisplayName(const Session& session, const std::filesystem::path& backup);

/// True when Restore Original puts back just this one file (taken from the
/// backup of its archive) rather than a whole archive or loose file.
[[nodiscard]] bool restoresSingleFile(const VfsNode& node) noexcept;

/// Copies the files of `unit` into the backup folder (never overwrites an existing backup).
[[nodiscard]] EditResult backUp(const BackupUnit& unit);
/// The same on a worker thread.
QFuture<EditResult> startBackup(BackupUnit unit);

/// How far the change that is being made is with its writing. There is only one at a time.
[[nodiscard]] WriteProgress& editProgress();

/// Writes the replacement on a worker thread (encode → write).
QFuture<EditResult> startReplace(std::shared_ptr<Session> session, ReplacePlan plan);

/// Copies the backup over the archive / loose file on a worker thread. `opened`, the session that used it, has been closed by the
/// windows; it waits until the last job in the background has let go of it, too.
QFuture<EditResult> startRestore(std::filesystem::path target, std::filesystem::path root, std::weak_ptr<const Session> opened);

/// Puts back one file inside an archive as it is in the archive's backup,
/// on a worker thread (the rest of the archive keeps its changes).
QFuture<EditResult> startRestoreFile(std::shared_ptr<Session> session, const VfsNode* node);

// ---- Changing what archives hold ----

/// Files put into, renamed in or taken out of an archive, or put into a folder on the disk.
struct ArchivePlan {
    const VfsNode* folder = nullptr;            ///< The archive, or a folder in it or on the disk.
    std::vector<std::filesystem::path> sources; ///< Files and folders from the disk that go into it.
    std::vector<ArchiveChange> changes;         ///< Anything else; their paths start at `folder`.
    QString done;                               ///< What the status bar says afterwards.
};
/// What it writes to on the disk: the archive, or in a folder on the disk the files that are there already.
[[nodiscard]] std::vector<std::filesystem::path> writtenBy(const Session& session, const ArchivePlan& plan);

/// The archive that `node` is or lies in; null for what is on the disk itself.
[[nodiscard]] const VfsNode* archiveOf(const VfsNode& node) noexcept;
/// The folder on the disk that `node` stands for; empty for archives and folders in them.
[[nodiscard]] std::filesystem::path diskFolderOf(const Session& session, const VfsNode& node);
/// True if files can be put into `node`.
[[nodiscard]] bool canAddTo(const Session& session, const VfsNode& node);
/// True if `node` can be renamed, or taken out of the archive it lies in.
[[nodiscard]] bool canRename(const VfsNode& node) noexcept;

QFuture<EditResult> startArchiveChange(std::shared_ptr<Session> session, ArchivePlan plan);

/// Changes in several files that belong together: a bank of sounds and what plays them, say. All of them are made, or none.
struct LinkedChange {
    PlaceChange own;                ///< The one that all is about. It can be empty.
    std::vector<PlaceChange> along; ///< What has to follow, also in the same place.
    QString done;                   ///< What the status bar says afterwards.
};
/// What it writes to on the disk: archives, and in folders the files that are there already.
[[nodiscard]] std::vector<std::filesystem::path> writtenBy(const LinkedChange& change);
QFuture<EditResult> startLinkedChange(std::shared_ptr<Session> session, LinkedChange change);
/// Copies a game's own archive to where a changed one belongs (see Game::modCopyOf).
QFuture<EditResult> startModCopy(std::filesystem::path original, std::filesystem::path copy);
/// Writes the archive anew without the gaps that changes left in it.
QFuture<EditResult> startCompact(std::shared_ptr<Session> session, const VfsNode* archive);
/// Saves an archive as a file of its own, also one that lies in another archive.
QFuture<EditResult> startSaveArchive(std::shared_ptr<Session> session, const VfsNode* archive,
                                     std::filesystem::path file);

} // namespace viewer::app
