#include "AssetEditor.hpp"

#include "QtConvert.hpp"

#include "viewer/core/AddOns.hpp"
#include "viewer/core/Pack.hpp"
#include "viewer/core/RandomAccessFile.hpp"

#include <algorithm>
#include <chrono>
#include <set>
#include <thread>
#include <unordered_map>

#include <QDir>
#include <QFileInfo>
#include <QLocale>
#include <QObject>
#include <QtConcurrent/QtConcurrentRun>

namespace viewer::app {

namespace {

QString tr(const char* text)
{
    return QObject::tr(text);
}

/// An edit that failed with `error`.
EditResult failed(EditResult::Kind kind, const Error& error)
{
    EditResult result;
    result.kind = kind;
    result.error = toQString(error.message);
    return result;
}

/// Copies a file or folder; what is there already stays.
Result<void> copyOnDisk(const std::filesystem::path& from, const std::filesystem::path& to)
{
    std::error_code ec;
    std::filesystem::create_directories(to.parent_path(), ec);
    const std::uint64_t needed = std::filesystem::is_directory(from, ec) ? 0 : std::filesystem::file_size(from, ec);
    if (const auto space = std::filesystem::space(to.parent_path(), ec); !ec && space.available < needed)
        return fail(ErrorCode::Io, "{}",
                    tr("There is no room for %1 on that disk.").arg(toQString(from.filename())).toStdString());
    std::filesystem::copy(from, to, std::filesystem::copy_options::recursive, ec);
    if (ec)
        return fail(ErrorCode::Io, "{}",
                    tr("Couldn't copy %1: %2")
                        .arg(QDir::toNativeSeparators(toQString(from)), QString::fromStdString(ec.message()))
                        .toStdString());
    return {};
}

/// An ArchivePlan for a folder that is on the disk itself.
Result<ReplaceReport> changeOnDisk(const std::filesystem::path& folder, const ArchivePlan& plan, const ContentRegistry& content)
{
    std::vector<std::filesystem::path> copied;
    for (const std::filesystem::path& source : plan.sources) {
        const std::filesystem::path target = folder / source.filename();
        if (auto ok = copyOnDisk(source, target); !ok)
            return std::unexpected(ok.error());
        std::error_code ec;
        copied.push_back(target);
        for (std::filesystem::recursive_directory_iterator it(target, ec), end; !ec && it != end; it.increment(ec))
            copied.push_back(it->path());
    }
    if (std::ranges::any_of(plan.changes, [](const ArchiveChange& change) { return change.kind == ArchiveChange::Kind::Rename || change.kind == ArchiveChange::Kind::Remove; }))
        return fail(ErrorCode::Unsupported, "{}", tr("Files on the disk are renamed and deleted in Windows Explorer.").toStdString());
    auto report = pack::change(PlaceChange{folder, plan.changes}, content);
    if (report)
        for (const std::filesystem::path& list : content.keepLists(copied, report->warnings))
            report->along.push_back(toQString(list.filename()).toStdString());
    return report;
}

/// " · with it: red.wbl": what had to change along with something else.
QString alongText(const ReplaceReport& report)
{
    QStringList names;
    for (const std::string& file : report.along)
        if (const QString name = QFileInfo(toQString(file)).fileName(); !names.contains(name))
            names << name;
    return names.isEmpty() ? QString() : QStringLiteral("  ·  ") + tr("with it: %1").arg(names.join(QStringLiteral(", ")));
}

std::unexpected<Error> cannotReplace(const VfsNode& node)
{
    const std::string lock = Vfs::lockReason(node);
    return fail(ErrorCode::Unsupported, "{}", lock.empty() ? tr("This item can't be replaced.").toStdString() : lock + '.');
}

/// The first folder on the way from `folder` to `place`, or nothing when that lies somewhere else.
std::filesystem::path firstBelow(const std::filesystem::path& folder, const std::filesystem::path& place)
{
    const auto inside = folder.empty() ? std::filesystem::path() : place.lexically_relative(folder);
    return inside.empty() || *inside.begin() == ".." || *inside.begin() == "." ? std::filesystem::path() : folder / *inside.begin();
}

/// The folder of the add-on that `node` is or lies in. Nothing: it belongs to none, or that is a single file.
std::filesystem::path addOnFolder(const Session& session, const VfsNode& node)
{
    const AddOnTools* tools = session.game ? session.game->addOnTools() : nullptr;
    if (!tools || archiveOf(node))
        return {};
    std::error_code ec;
    const std::filesystem::path place = node.isFile() ? Vfs::editTarget(node) : diskFolderOf(session, node);
    if (!firstBelow(session.source, place).empty()) { // in the game: everything in its folder for add-ons
        const std::filesystem::path addOn = firstBelow(tools->folder(session.source), place);
        return std::filesystem::is_directory(addOn, ec) ? addOn : std::filesystem::path();
    }
    for (const VfsNode* at = node.isFile() ? node.parent() : &node; at; at = at->parent()) { // anywhere else: what looks like one
        std::vector<std::string> names;
        for (const auto& child : at->children())
            names.push_back(child->name());
        if (tools->isAddOn(names))
            return diskFolderOf(session, *at);
    }
    return {};
}

/// Where the folder "backup" of an add-on is: in the game, or beside an add-on that lies outside of it. So nothing of it gets into the add-on.
std::filesystem::path addOnBackupRoot(const std::filesystem::path& addOn, const std::filesystem::path& install)
{
    return firstBelow(install, addOn).empty() ? addOn.parent_path() : install;
}

} // namespace

Result<ReplacePlan> planReplace(const Session& session, const VfsNode& node, const QString& file)
{
    if (!Vfs::canReplace(node))
        return cannotReplace(node);

    const QString targetExt = toQString(extensionOf(node.name()));
    const QString sourceExt = QFileInfo(file).suffix().toLower();
    if (targetExt != sourceExt) {
        return fail(ErrorCode::InvalidFormat, "{}",
                    tr("File types must match: %1 is a .%2 file, but %3 is .%4.")
                        .arg(toQString(node.name()), targetExt, QFileInfo(file).fileName(),
                             sourceExt.isEmpty() ? tr("(no extension)") : sourceExt)
                        .toStdString());
    }

    auto data = readFile(toPath(file));
    if (!data)
        return std::unexpected(data.error());
    return planReplaceData(session, node, std::move(*data), file);
}

Result<ReplacePlan> planReplaceData(const Session& session, const VfsNode& node, ByteBuffer data,
                                    const QString& sourceName)
{
    if (!Vfs::canReplace(node))
        return cannotReplace(node);

    ReplacePlan plan;
    plan.node = &node;
    plan.sourceFile = sourceName;
    plan.data = std::move(data);

    if (node.archive())
        if (const std::string why = node.archive()->refusal(node.entryIndex(), plan.data); !why.empty())
            return fail(ErrorCode::InvalidFormat, "{}", why);

    // If we know how to decode this type, make sure the new file decodes too —
    // catches e.g. a renamed PNG pretending to be a .texture.
    const std::string ext = extensionOf(node.name());
    if (const ImageDecoder* decoder = session.content.findImageDecoder(ext, plan.data)) {
        if (auto img = decoder->decode(plan.data); !img)
            plan.warning = tr("The new file doesn't decode as a valid %1 (%2).")
                               .arg(toQString(decoder->name()), toQString(img.error().message));
    } else if (const StructureParser* parser = session.content.findStructureParser(ext, plan.data); !parser) {
        // The original parsed as a structured file but the replacement doesn't.
        if (auto original = session.vfs.readStart(node))
            if (session.content.findStructureParser(ext, *original))
                plan.warning = tr("The new file doesn't have the internal structure the original has.");
    }
    return plan;
}

std::filesystem::path backupTarget(const VfsNode& node)
{
    if (node.kind() == VfsNode::Kind::Archive)
        return node.diskPath();
    if (node.isFile())
        return Vfs::editTarget(node);
    // A folder inside an archive is protected by that archive's backup.
    for (const VfsNode* n = node.parent(); n; n = n->parent())
        if (n->kind() == VfsNode::Kind::Archive)
            return n->diskPath();
    return {};
}

std::filesystem::path backupRoot(const Session& session, const VfsNode& node)
{
    const auto addOn = addOnFolder(session, node);
    return addOn.empty() ? session.vfs.backupRoot() : addOnBackupRoot(addOn, session.vfs.backupRoot());
}

std::filesystem::path backupOf(const Session& session, const VfsNode& node)
{
    const auto target = backupTarget(node);
    return target.empty() ? std::filesystem::path{} : findBackup(target, backupRoot(session, node));
}

bool hasBackup(const Session& session, const VfsNode& node)
{
    return !backupOf(session, node).empty();
}

bool hasBackup(const Session& session, const std::filesystem::path& file)
{
    std::filesystem::path root = session.vfs.backupRoot();
    for (const auto& extra : session.extras)
        if (const VfsNode* node = extra->vfs->closestOnDisk(file))
            root = backupRoot(session, *node);
    return !findBackup(file, root).empty();
}

bool BackupUnit::isBackedUp() const
{
    return std::ranges::none_of(files, [this](const std::filesystem::path& file) { return findBackup(file, root).empty(); });
}

BackupUnit backupUnit(const Session& session, const VfsNode& node)
{
    if (const auto addOn = addOnFolder(session, node); !addOn.empty())
        return addOnUnit(addOn, session.vfs.backupRoot());
    const auto file = backupTarget(node);
    return file.empty() ? BackupUnit{} : BackupUnit{toQString(file.filename()), file, session.vfs.backupRoot(), {file}};
}

BackupUnit addOnUnit(const std::filesystem::path& place, const std::filesystem::path& install)
{
    BackupUnit unit{toQString(place.filename()), place, addOnBackupRoot(place, install), {}};
    std::error_code ec;
    if (std::filesystem::is_regular_file(place, ec))
        unit.files.push_back(place);
    for (std::filesystem::recursive_directory_iterator it(place, std::filesystem::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec))
        if (it->is_regular_file(ec))
            unit.files.push_back(it->path());
    return unit;
}

QString backupDisplayName(const Session& session, const std::filesystem::path& backup)
{
    const std::filesystem::path& root = session.vfs.backupRoot();
    const auto rel = root.empty() ? std::filesystem::path{} : backup.lexically_relative(root);
    return QDir::toNativeSeparators(
        toQString(!rel.empty() && *rel.begin() != ".." ? rel : backup));
}

bool restoresSingleFile(const VfsNode& node) noexcept
{
    return node.isFile() && node.archive() && node.archive()->canReplace(); // (a locked archive only goes back as a whole)
}

EditResult backUp(const BackupUnit& unit)
{
    EditResult result;
    result.kind = EditResult::Kind::Backup;
    for (const std::filesystem::path& file : unit.files)
        if (auto backup = ensureBackup(file, unit.root); !backup)
            return failed(result.kind, backup.error());
    const bool isFile = unit.files.size() == 1 && unit.files.front() == unit.place;
    const std::filesystem::path backup = isFile ? findBackup(unit.place, unit.root) : backupPathFor(unit.place, unit.root);
    result.summary = QObject::tr("Backed up %1 to %2").arg(unit.name, QDir::toNativeSeparators(toQString(backup)));
    return result;
}

QFuture<EditResult> startBackup(BackupUnit unit)
{
    return QtConcurrent::run([unit = std::move(unit)] { return backUp(unit); });
}

WriteProgress& editProgress()
{
    static WriteProgress progress;
    return progress;
}

QFuture<EditResult> startReplace(std::shared_ptr<Session> session, ReplacePlan plan)
{
    return QtConcurrent::run([session = std::move(session), plan = std::move(plan)] {
        const CountedWriting counted(editProgress());
        EditResult result;
        result.kind = EditResult::Kind::Replace;
        result.files = {Vfs::editTarget(*plan.node)};
        auto report = session->vfs.replace(*plan.node, plan.data);
        if (!report) {
            result.error = toQString(report.error().message);
            return result;
        }
        const QLocale locale;
        result.summary = QObject::tr("Replaced %1 with %2 (%3, stored as %4)")
                             .arg(toQString(plan.node->name()), QFileInfo(plan.sourceFile).fileName(),
                                  locale.formattedDataSize(static_cast<qint64>(plan.data.size())),
                                  toQString(report->storage))
                         + alongText(*report);
        for (const auto& w : report->warnings)
            result.warnings << toQString(w);
        return result;
    });
}

BatchReplace planBatchReplace(const VfsNode& target, const std::filesystem::path& folder)
{
    BatchReplace batch;
    std::unordered_map<std::string, const VfsNode*> byPath; // lower-case path below `target`
    for (const VfsNode* file : Vfs::collectFiles(target))
        if (Vfs::canReplace(*file))
            byPath.emplace(toLower(file->pathRelativeTo(&target)), file);
    const std::string ownName = toLower(target.name()) + '/';

    std::set<std::filesystem::path> targets;
    std::error_code ec;
    for (auto it = std::filesystem::recursive_directory_iterator(folder, ec);
         !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
        if (!it->is_regular_file(ec))
            continue;
        const auto relative = it->path().lexically_relative(folder);
        std::string key = toLower(std::string(reinterpret_cast<const char*>(relative.generic_u8string().c_str())));
        auto found = byPath.find(key);
        if (found == byPath.end() && key.starts_with(ownName))
            found = byPath.find(key.substr(ownName.size()));
        if (found == byPath.end()) {
            batch.unmatched << QDir::toNativeSeparators(toQString(relative));
            continue;
        }
        batch.items.push_back({found->second, QDir::cleanPath(toQString(it->path()))});
        targets.insert(Vfs::editTarget(*found->second));
    }
    std::ranges::sort(batch.items, [](const BatchReplace::Item& a, const BatchReplace::Item& b) {
        return a.node->virtualPath() < b.node->virtualPath();
    });
    batch.targets.assign(targets.begin(), targets.end());
    return batch;
}

QFuture<EditResult> startBatchReplace(std::shared_ptr<Session> session, BatchReplace batch)
{
    return QtConcurrent::run([session = std::move(session), batch = std::move(batch)] {
        const CountedWriting counted(editProgress());
        EditResult result;
        result.kind = EditResult::Kind::Replace;
        result.files = batch.targets;
        int replaced = 0;
        int same = 0;
        QStringList skipped;
        std::set<std::string> notes; // archive warnings (signed archives), once each
        for (const auto& item : batch.items) {
            const QString name = toQString(item.node->virtualPath());
            auto plan = planReplace(*session, *item.node, item.sourceFile);
            if (!plan) {
                skipped << QStringLiteral("%1: %2").arg(name, toQString(plan.error().message));
                continue;
            }
            if (!plan->warning.isEmpty()) {
                skipped << QStringLiteral("%1: %2").arg(name, plan->warning);
                continue;
            }
            if (auto current = session->vfs.read(*item.node); current && *current == plan->data) {
                ++same;
                continue;
            }
            auto report = session->vfs.replace(*item.node, plan->data);
            if (!report) {
                skipped << QStringLiteral("%1: %2").arg(name, toQString(report.error().message));
                continue;
            }
            ++replaced;
            notes.insert(report->warnings.begin(), report->warnings.end());
        }
        if (replaced == 0 && skipped.isEmpty())
            result.unchanged = true;
        result.summary = QObject::tr("Replaced %n file(s) from the folder", nullptr, replaced);
        if (same > 0)
            result.summary += QObject::tr(" · %n already the same", nullptr, same);
        if (!skipped.isEmpty()) {
            result.summary += QObject::tr(" · %n skipped", nullptr, static_cast<int>(skipped.size()));
            QString list = QObject::tr("Not replaced:");
            for (qsizetype i = 0; i < std::min<qsizetype>(skipped.size(), 15); ++i)
                list += QStringLiteral("\n• ") + skipped[i];
            if (skipped.size() > 15)
                list += QObject::tr("\n… and %n more", nullptr, static_cast<int>(skipped.size() - 15));
            result.warnings << list;
        }
        for (const auto& note : notes)
            result.warnings << toQString(note);
        return result;
    });
}

QFuture<EditResult> startRestore(std::filesystem::path target, std::filesystem::path root, std::weak_ptr<const Session> opened)
{
    return QtConcurrent::run([target = std::move(target), root = std::move(root), opened = std::move(opened)] {
        // Whoever is still reading something of it keeps the file open. That doesn't take long, but the window shouldn't wait for it.
        for (int i = 0; i < 1200 && !opened.expired(); ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        EditResult result;
        result.kind = EditResult::Kind::Restore;
        if (auto ok = restoreBackup(target, root); !ok)
            result.error = toQString(ok.error().message);
        else
            result.summary = QObject::tr("Restored the original %1").arg(toQString(target.filename()));
        return result;
    });
}

QFuture<EditResult> startRestoreFile(std::shared_ptr<Session> session, const VfsNode* node)
{
    return QtConcurrent::run([session = std::move(session), node] {
        EditResult result;
        result.kind = EditResult::Kind::Restore;
        const auto fail = [&](const QString& message) {
            result.error = message;
            return result;
        };
        if (!node || !restoresSingleFile(*node))
            return fail(QObject::tr("Only a file inside an archive can be restored on its own."));
        result.files = {Vfs::editTarget(*node)};
        const std::filesystem::path backup = backupOf(*session, *node);
        auto data = session->vfs.readBackup(*node, session->content);
        if (!data)
            return fail(toQString(data.error().message));
        if (auto current = session->vfs.read(*node); current && *current == *data) {
            result.summary = QObject::tr("%1 is already the original").arg(toQString(node->name()));
            result.unchanged = true;
            return result;
        }
        auto report = session->vfs.replace(*node, *data);
        if (!report)
            return fail(toQString(report.error().message));
        result.summary = QObject::tr("Restored the original %1 from %2")
                             .arg(toQString(node->name()), backupDisplayName(*session, backup));
        for (const auto& w : report->warnings)
            result.warnings << toQString(w);
        return result;
    });
}

// ---- Changing what archives hold ------------------------------------------------------------

const VfsNode* archiveOf(const VfsNode& node) noexcept
{
    return node.kind() == VfsNode::Kind::Archive ? &node : node.container();
}

std::filesystem::path diskFolderOf(const Session& session, const VfsNode& node)
{
    for (const auto& extra : session.extras)
        if (extra->vfs->contains(node))
            return extra->vfs->folderOnDisk(node);
    return session.vfs.folderOnDisk(node);
}

bool canAddTo(const Session& session, const VfsNode& node)
{
    return !node.isFile() && (Vfs::canChange(node) || !diskFolderOf(session, node).empty());
}

bool canRename(const VfsNode& node) noexcept
{
    return node.container() && node.parent() && Vfs::canChange(*node.parent());
}

std::vector<std::filesystem::path> writtenBy(const Session& session, const ArchivePlan& plan)
{
    if (const VfsNode* archive = archiveOf(*plan.folder))
        return {archive->diskPath()};
    return writtenBy(LinkedChange{.own = {diskFolderOf(session, *plan.folder), plan.changes}, .along = {}, .done = {}});
}

QFuture<EditResult> startArchiveChange(std::shared_ptr<Session> session, ArchivePlan plan)
{
    return QtConcurrent::run([session = std::move(session), plan = std::move(plan)]() mutable {
        const CountedWriting counted(editProgress());
        EditResult result;
        result.summary = plan.done;
        if (const auto onDisk = diskFolderOf(*session, *plan.folder); !onDisk.empty()) {
            result.files = {onDisk};
            const auto report = changeOnDisk(onDisk, plan, session->content);
            if (!report)
                return failed(result.kind, report.error());
            result.summary += alongText(*report);
            for (const auto& w : report->warnings)
                result.warnings << toQString(w);
            return result;
        }
        result.files = {archiveOf(*plan.folder)->diskPath()};
        if (!plan.sources.empty()) {
            auto files = pack::files(plan.sources, {}, session->content);
            if (!files)
                return failed(result.kind, files.error());
            std::ranges::move(*files, std::back_inserter(plan.changes));
        }
        auto report = session->vfs.change(*plan.folder, std::move(plan.changes));
        if (!report)
            return failed(result.kind, report.error());
        result.summary += alongText(*report);
        for (const auto& w : report->warnings)
            result.warnings << toQString(w);
        return result;
    });
}

std::vector<std::filesystem::path> writtenBy(const LinkedChange& change)
{
    std::vector<std::filesystem::path> files;
    const auto add = [&files](const std::filesystem::path& file) {
        if (!std::ranges::contains(files, file))
            files.push_back(file);
    };
    const auto look = [&add](const PlaceChange& part) {
        std::error_code ec;
        if (part.changes.empty())
            return;
        if (!std::filesystem::is_directory(part.place, ec)) {
            add(part.place);
            return;
        }
        for (const ArchiveChange& one : part.changes)
            if (const auto file = part.place / sanitizeRelativePath(one.path); std::filesystem::is_regular_file(file, ec))
                add(file);
    };
    look(change.own);
    std::ranges::for_each(change.along, look);
    return files;
}

QFuture<EditResult> startLinkedChange(std::shared_ptr<Session> session, LinkedChange change)
{
    return QtConcurrent::run([session = std::move(session), change = std::move(change)]() mutable {
        const CountedWriting counted(editProgress());
        EditResult result;
        result.summary = change.done;
        // The one it is all about comes last: it can be large, and what comes last never has to be taken back. An archive is
        // changed only once, with all that belongs into it.
        std::vector<PlaceChange> changes = std::move(change.along);
        if (!change.own.changes.empty()) {
            const auto same = std::ranges::find(changes, change.own.place, &PlaceChange::place);
            if (same != changes.end()) {
                change.own.changes.insert(change.own.changes.begin(), std::make_move_iterator(same->changes.begin()), std::make_move_iterator(same->changes.end()));
                changes.erase(same);
            }
            changes.push_back(std::move(change.own));
        }
        for (const PlaceChange& one : changes)
            result.files.push_back(one.place);
        const auto report = pack::change(std::span(changes), session->content);
        if (!report)
            return failed(result.kind, report.error());
        result.summary += alongText(*report);
        for (const auto& w : report->warnings)
            result.warnings << toQString(w);
        return result;
    });
}

QFuture<EditResult> startModCopy(std::filesystem::path original, std::filesystem::path copy)
{
    return QtConcurrent::run([original = std::move(original), copy = std::move(copy)] {
        EditResult result;
        result.files = {copy};
        if (auto ok = copyOnDisk(original, copy); !ok) {
            std::error_code ec;
            std::filesystem::remove(copy, ec); // half a copy is worse than none
            return failed(result.kind, ok.error());
        }
        std::error_code ec; // game files are often read-only
        std::filesystem::permissions(copy, std::filesystem::perms::owner_write, std::filesystem::perm_options::add, ec);
        result.summary = QObject::tr("Copied %1 to %2 — change it there")
                             .arg(toQString(original.filename()),
                                  QDir::toNativeSeparators(toQString(copy.parent_path())));
        return result;
    });
}

QFuture<EditResult> startCompact(std::shared_ptr<Session> session, const VfsNode* archive)
{
    return QtConcurrent::run([session = std::move(session), archive] {
        const CountedWriting counted(editProgress());
        EditResult result;
        result.files = {archive->diskPath()};
        const ScopedWritable writable(archive->diskPath());
        if (!writable.status())
            return failed(result.kind, writable.status().error());
        auto report = archive->archive()->compact();
        if (!report)
            return failed(result.kind, report.error());
        result.summary = QObject::tr("Tidied up %1: %2").arg(toQString(archive->name()), toQString(report->storage));
        return result;
    });
}

QFuture<EditResult> startSaveArchive(std::shared_ptr<Session> session, const VfsNode* archive,
                                     std::filesystem::path file)
{
    return QtConcurrent::run([session = std::move(session), archive, file = std::move(file)] {
        EditResult result;
        result.kind = EditResult::Kind::SaveCopy;
        result.summary = QObject::tr("Saved %1").arg(QDir::toNativeSeparators(toQString(file)));
        if (!archive->isNestedArchive()) {
            std::error_code ec;
            if (std::filesystem::equivalent(archive->diskPath(), file, ec))
                return failed(result.kind, {ErrorCode::Io, tr("That is the archive itself.").toStdString()});
            std::filesystem::remove(file, ec); // the save dialog asked whether to overwrite it
            if (auto ok = copyOnDisk(archive->diskPath(), file); !ok)
                return failed(result.kind, ok.error());
            return result;
        }
        auto data = Vfs::readWhole(*archive);
        if (!data)
            return failed(result.kind, data.error());
        if (auto ok = writeFile(file, *data); !ok)
            return failed(result.kind, ok.error());
        return result;
    });
}

} // namespace viewer::app
