#include "MainWindow.hpp"

#include "BackupBanner.hpp"
#include "Background.hpp"
#include "FolderView.hpp"
#include "Icons.hpp"
#include "QtConvert.hpp"
#include "SettingsDialog.hpp"
#include "SoundBanks.hpp"
#include "TextEditorWindow.hpp"
#include "VfsModel.hpp"

#include "viewer/core/RandomAccessFile.hpp"

#include <QApplication>
#include <QDir>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QProgressBar>
#include <QPushButton>
#include <QSettings>
#include <QStatusBar>
#include <QTreeView>

#include <algorithm>

/// The part of the main window that changes what archives hold: adding, renaming and deleting files, new
/// folders and archives, and the copy of a game's own archive that is changed instead of the original.

namespace viewer::app {

namespace {

QString sizeOnDisk(const std::filesystem::path& file)
{
    std::error_code ec;
    const auto bytes = std::filesystem::file_size(file, ec);
    return ec ? QString() : QLocale().formattedDataSize(static_cast<qint64>(bytes), 1, QLocale::DataSizeTraditionalFormat);
}

/// `names` as a list for a message, the first few of them.
QString bulletList(const QStringList& names)
{
    constexpr int kShown = 8;
    QString text;
    for (const QString& name : names.mid(0, kShown))
        text += QStringLiteral("<br>• ") + name.toHtmlEscaped();
    if (names.size() > kShown)
        text += QObject::tr("<br>… and %n more", nullptr, static_cast<int>(names.size()) - kShown);
    return text;
}

/// Files that a dragged or picked file or folder consists of.
int countFiles(const QString& path)
{
    const QFileInfo info(path);
    if (!info.isDir())
        return 1;
    int count = 0;
    std::error_code ec;
    for (std::filesystem::recursive_directory_iterator it(toPath(path), ec), end; !ec && it != end; it.increment(ec))
        if (it->is_regular_file(ec))
            ++count;
    return count;
}

/// Why `name` can't be the name of something new in `folder` (empty: it can). `itself` is being renamed.
QString nameProblem(const VfsNode& folder, const QString& name, const VfsNode* itself = nullptr)
{
    if (name.isEmpty())
        return QObject::tr("Type a name.");
    for (const QChar c : name)
        if (QStringLiteral("<>:\"/\\|?*").contains(c) || c.unicode() < 32)
            return QObject::tr("A name can't contain any of  < > : \" / \\ | ? *");
    if (const VfsNode* there = folder.child(name.toStdString()); there && there != itself)
        return QObject::tr("There is something called %1 here already.").arg(name);
    return {};
}

} // namespace

// ---- Actions ------------------------------------------------------------------------------------

void MainWindow::buildArchiveActions()
{
    using TI = QIcon::ThemeIcon;
    const auto make = [this](const QIcon& icon, const QString& text, const QString& tip, auto slot) {
        auto* action = new QAction(icon, text, this);
        action->setStatusTip(tip);
        connect(action, &QAction::triggered, this, slot);
        return action;
    };
    ArchiveActions& a = m_archiveActions;
    a.addFiles = make(icons::theme(TI::ListAdd, QStyle::SP_FileIcon), tr("&Add Files…"),
                      tr("Put files from your disk into the open folder or archive, as they are. (You can also drag them in.)"),
                      [this] { addFiles(/*folder=*/false); });
    a.addFolder = make(icons::theme(TI::FolderOpen, QStyle::SP_DirIcon), tr("Add Fol&der…"),
                       tr("Put a folder with everything in it into the open folder or archive, as it is"),
                       [this] { addFiles(/*folder=*/true); });
    a.newFolder = make(icons::theme(TI::FolderNew, QStyle::SP_FileDialogNewFolder), tr("&New Folder…"),
                       tr("Make an empty folder here. Needs Edit Mode."), [this] { makeNew(/*archive=*/false); });
    a.newFolder->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_N));
    a.newArchive = make(icons::theme(TI::DocumentNew, QStyle::SP_FileIcon), tr("Ne&w Archive…"),
                        tr("Make an empty archive here. Needs Edit Mode."), [this] { makeNew(/*archive=*/true); });
    a.rename = make(icons::theme(TI::EditSelectAll, QStyle::SP_FileDialogDetailedView), tr("Rena&me…"),
                    tr("Give the selected file or folder another name. Needs Edit Mode."), [this] { renameSelected(); });
    a.rename->setShortcut(QKeySequence(Qt::Key_F2));
    a.remove = make(icons::theme(TI::EditDelete, QStyle::SP_TrashIcon), tr("De&lete…"),
                    tr("Take the selected files and folders out of the archive. Needs Edit Mode."),
                    [this] { deleteSelected(); });
    a.remove->setShortcut(QKeySequence(QKeySequence::Delete));
    a.copyToMods = make(icons::theme(TI::EditCopy, QStyle::SP_FileIcon), tr("Copy to mods Folde&r"),
                        tr("Copy the game's own archive to where a changed one belongs, and go there"), [this] {
                            if (const auto nodes = selectedNodes(); nodes.size() == 1)
                                goToModCopy(nodes.front());
                        });
    a.tidyUp = make(icons::theme(TI::EditClear, QStyle::SP_BrowserReload), tr("Tid&y Up Archive…"),
                    tr("Write the archive anew without the gaps that changes leave in it, so that it gets smaller. "
                       "Needs Edit Mode."),
                    [this] { tidyUpArchive(); });
    a.saveArchive = make(icons::theme(TI::DocumentSaveAs, QStyle::SP_DialogSaveButton), tr("Save Archive &As…"),
                         tr("Save the archive as one file (Extract Selected takes out what is in it)"),
                         [this] { saveArchive(); });
}

void MainWindow::addArchiveActions(QMenu* menu, bool onlyEnabled) const
{
    const ArchiveActions& a = m_archiveActions;
    const QList<QList<QAction*>> groups{
        {a.addFiles, a.addFolder, a.newFolder, a.newArchive}, {a.rename, a.remove}, {a.copyToMods, a.tidyUp, a.saveArchive}};
    for (const QList<QAction*>& group : groups) {
        menu->addSeparator(); // several in a row show as one
        for (QAction* action : group)
            if (!onlyEnabled || action->isEnabled())
                menu->addAction(action);
    }
}

void MainWindow::updateArchiveActions(bool busy, const std::vector<const VfsNode*>& nodes)
{
    ArchiveActions& a = m_archiveActions;
    const VfsNode* single = nodes.size() == 1 ? nodes.front() : nullptr;
    const VfsNode* archive = single ? archiveOf(*single) : nullptr;
    const bool ready = m_session && !busy;
    const VfsNode* place = ready ? addTarget() : nullptr;
    a.addFiles->setEnabled(place != nullptr); // (these turn Edit Mode on themselves)
    a.addFolder->setEnabled(place != nullptr);
    const VfsNode* target = m_editMode ? place : nullptr;
    const bool canMakeArchive = target && std::ranges::any_of(m_session->content.archiveFormats(), [](const auto& f) {
        return f->emptyArchive().has_value();
    });
    a.newFolder->setEnabled(target != nullptr);
    a.newArchive->setEnabled(canMakeArchive);
    a.rename->setEnabled(ready && m_editMode && single && canRename(*single));
    a.remove->setEnabled(ready && m_editMode && !nodes.empty()
                         && std::ranges::all_of(nodes, [](const VfsNode* node) { return canRename(*node); }));
    const std::filesystem::path copy = ready && archive ? modCopyOf(*archive) : std::filesystem::path{};
    a.copyToMods->setEnabled(!copy.empty() && archive->archive()->canChange());
    std::error_code ec;
    a.copyToMods->setText(!copy.empty() && std::filesystem::exists(copy, ec) ? tr("Go to the Copy in mods")
                                                                            : tr("Copy to mods Folde&r"));
    const bool isArchive = ready && single && single->kind() == VfsNode::Kind::Archive;
    a.tidyUp->setEnabled(isArchive && m_editMode && !single->isNestedArchive() && single->archive()->canChange());
    a.saveArchive->setEnabled(isArchive);
}

void MainWindow::startEdit(const QString& message, const QString& select, const QFuture<EditResult>& job)
{
    m_pendingSelect = select;
    m_statusLabel->setText(message);
    m_progress->setRange(0, 0);
    m_progress->show();
    QApplication::setOverrideCursor(Qt::BusyCursor);
    m_editWatcher->setFuture(job);
    updateActions();
}

// ---- The game's own archives ----------------------------------------------------------------------

std::filesystem::path MainWindow::modCopyOf(const VfsNode& node) const
{
    const VfsNode* archive = archiveOf(node);
    if (!m_session || !archive)
        return {};
    // The game that was opened, or else the one whose folder the archive lies in.
    const Game* game = m_session->game;
    std::filesystem::path install = m_session->source;
    const auto isInside = [&](const std::filesystem::path& folder) {
        const auto inside = archive->diskPath().lexically_relative(folder);
        return !inside.empty() && *inside.begin() != "..";
    };
    if (!game || !isInside(install)) {
        game = nullptr;
        install = archive->diskPath().parent_path();
        while (!(game = m_games.detect(install)) && install.has_relative_path())
            install = install.parent_path();
    }
    const auto copy = game ? game->modCopyOf(install, archive->diskPath()) : std::nullopt;
    return copy.value_or(std::filesystem::path{});
}

void MainWindow::goToModCopy(const VfsNode* node, QWidget* asked)
{
    const VfsNode* archive = m_session && node ? archiveOf(*node) : nullptr;
    const std::filesystem::path copy = archive ? modCopyOf(*archive) : std::filesystem::path{};
    if (copy.empty() || m_editWatcher->isRunning() || m_loadWatcher->isRunning())
        return;
    // The same place inside the copy.
    const VfsNode* onDisk = archive;
    while (const VfsNode* around = onDisk->container())
        onDisk = around;
    const std::string inside = node == onDisk ? std::string{} : node->pathRelativeTo(onDisk);
    const auto below = copy.lexically_relative(m_session->source);
    const bool isInSession = !below.empty() && *below.begin() != "..";
    const QString location = toQString(below).replace(QLatin1Char('\\'), QLatin1Char('/')) + QLatin1Char('/')
                             + toQString(inside);

    auto* editor = qobject_cast<TextEditorWindow*>(asked); // its text goes into the copy then

    std::error_code ec;
    if (std::filesystem::exists(copy, ec)) {
        if (!isInSession) {
            openArchive(copy);
        } else if (!selectPath(location, /*openFile=*/false)) {
            QMessageBox::information(this, tr("Copy to mods Folder"),
                                     tr("%1 is there, but %2 isn't in it.")
                                         .arg(QDir::toNativeSeparators(toQString(copy)), toQString(node->name())));
        } else if (editor) {
            editor->setLocation(location);
            editor->rebind(m_session, findLocation(location));
            editor->statusBar()->showMessage(tr("This is the copy in mods now — save again."));
        }
        return;
    }
    const QString name = toQString(onDisk->name());
    if (QMessageBox::question(this, tr("Copy to mods Folder"),
                              tr("Copy %1 (%2) to %3?\n\nThe game takes the copy instead of the original when a mod "
                                 "loader such as OpenIV.asi is installed. The original stays as it is.")
                                  .arg(name, sizeOnDisk(onDisk->diskPath()),
                                       QDir::toNativeSeparators(toQString(copy.parent_path()))),
                              QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Yes)
        != QMessageBox::Yes)
        return;
    if (!isInSession) // shown alongside when it's there
        m_openAfterEdit = copy;
    else if (editor)
        editor->setLocation(location);
    startEdit(tr("Copying %1…").arg(name), isInSession ? location : locationOf(node),
              startModCopy(onDisk->diskPath(), copy));
}

bool MainWindow::settleOriginal(const VfsNode* node, QWidget* parent)
{
    const VfsNode* archive = node ? archiveOf(*node) : nullptr;
    const QString warning = archive ? toQString(archive->archive()->changeWarning()) : QString();
    if (warning.isEmpty() || m_changeableOriginals.contains(archive->diskPath()))
        return true;
    const std::filesystem::path copy = modCopyOf(*archive);
    std::error_code ec;
    const bool exists = !copy.empty() && std::filesystem::exists(copy, ec);
    QMessageBox box(QMessageBox::Warning, toQString(archive->diskPath().filename()),
                    QStringLiteral("<b>%1</b><br><br>%2")
                        .arg(toQString(archive->diskPath().filename()).toHtmlEscaped(), warning.toHtmlEscaped()),
                    QMessageBox::Cancel, parent);
    QPushButton* useCopy = nullptr;
    if (!copy.empty())
        useCopy = box.addButton(exists ? tr("Go to the Copy in mods") : tr("Copy to mods Folder"), QMessageBox::AcceptRole);
    QPushButton* change = box.addButton(tr("Change the Original"), QMessageBox::DestructiveRole);
    if (useCopy)
        box.setDefaultButton(useCopy);
    else
        box.setDefaultButton(QMessageBox::Cancel);
    box.exec();
    if (box.clickedButton() == change) {
        m_changeableOriginals.insert(archive->diskPath());
        return true;
    }
    if (useCopy && box.clickedButton() == useCopy)
        goToModCopy(node, parent);
    return false;
}

std::optional<std::vector<std::filesystem::path>> MainWindow::confirmChanges(const std::vector<std::filesystem::path>& files, const QString& title,
                                                                             const QString& question, const QString& verb, QWidget* parent)
{
    std::vector<std::filesystem::path> unsafe;
    QStringList backups, names;
    for (const std::filesystem::path& file : files) {
        if (const auto backup = findBackup(file, m_session->vfs.backupRoot()); !backup.empty()) {
            backups << backupDisplayName(*m_session, backup);
        } else {
            unsafe.push_back(file);
            names << placeName(file);
        }
    }
    QMessageBox box(QMessageBox::Question, title, QString(), QMessageBox::Cancel, parent ? parent : this);
    QString text = question;
    QPushButton* go = nullptr;
    QPushButton* backupAndGo = nullptr;
    if (unsafe.empty()) {
        if (backups.size() == 1)
            text += tr("<br><br>The original is backed up in %1.").arg(backups.front().toHtmlEscaped());
        else if (!backups.isEmpty())
            text += tr("<br><br>The originals of these files are backed up.");
        go = box.addButton(verb, QMessageBox::AcceptRole);
    } else {
        box.setIcon(QMessageBox::Warning);
        text += (names.size() == 1 ? tr("<br><br><b style='color:#C42B1C'>%1 is not backed up — this change can't be undone.</b>")
                                   : tr("<br><br><b style='color:#C42B1C'>These are not backed up, so that the change can't be undone: %1</b>"))
                    .arg(names.join(QStringLiteral(", ")).toHtmlEscaped());
        backupAndGo = box.addButton(tr("Back Up && %1").arg(verb), QMessageBox::AcceptRole);
        go = box.addButton(tr("%1 Without Backup").arg(verb), QMessageBox::DestructiveRole);
    }
    box.setText(text);
    box.setDefaultButton(backupAndGo ? backupAndGo : go);
    box.exec();
    if (backupAndGo && box.clickedButton() == backupAndGo)
        return unsafe;
    if (box.clickedButton() == go)
        return std::vector<std::filesystem::path>{};
    return std::nullopt;
}

std::optional<bool> MainWindow::confirmArchiveChange(const VfsNode* node, const QString& title, const QString& question,
                                                     const QString& verb, QWidget* parent)
{
    const VfsNode* archive = archiveOf(*node);
    const auto toBackUp = confirmChanges(archive ? std::vector{archive->diskPath()} : std::vector<std::filesystem::path>{}, title, question, verb, parent);
    return toBackUp ? std::optional(!toBackUp->empty()) : std::nullopt;
}

QString MainWindow::placeName(const std::filesystem::path& place) const
{
    for (const std::filesystem::path& root : {m_session->source, m_session->vfs.backupRoot()}) // the open game, or the one around an archive
        if (const auto inside = place.lexically_relative(root); !inside.empty() && *inside.begin() != ".." && *inside.begin() != ".")
            return QDir::toNativeSeparators(toQString(inside));
    return QDir::toNativeSeparators(toQString(place.parent_path().filename() / place.filename()));
}

void MainWindow::makeLinkedChange(const VfsNode* node, LinkedChange change, const LinkedQuestion& question, QWidget* parent)
{
    if (!settleOriginal(node, parent))
        return;
    QStringList others;
    for (const PlaceChange& part : change.along) {
        QStringList files;
        for (const ArchiveChange& one : part.changes)
            files << QFileInfo(toQString(one.path)).fileName();
        constexpr int kMost = 4;
        others << tr("%1 in %2").arg(files.mid(0, kMost).join(QStringLiteral(", ")) + (files.size() > kMost ? QStringLiteral("…") : QString()), placeName(part.place));
    }
    QString text = question.text;
    if (!others.isEmpty())
        text += tr("<br><br>What follows:") + bulletList(others);
    auto toBackUp = confirmChanges(writtenBy(change), question.title, text, question.title, parent);
    if (!toBackUp)
        return;
    change.toBackUp = std::move(*toBackUp);
    startEdit(tr("Writing %1…").arg(toQString(node->name())), question.select, startLinkedChange(m_session, std::move(change)));
}

// ---- Adding ---------------------------------------------------------------------------------------

const VfsNode* MainWindow::addTarget() const
{
    if (!m_session)
        return nullptr;
    const auto nodes = selectedNodes();
    const VfsNode* folder = nodes.size() == 1 && nodes.front()->isContainer() ? nodes.front() : m_folderView->folder();
    return folder && canAddTo(*m_session, *folder) ? folder : nullptr;
}

void MainWindow::addFiles(bool folder)
{
    const VfsNode* target = isReadyForChange() ? addTarget() : nullptr;
    if (!target || !ensureEditMode())
        return;
    const QString where = m_model->isRoot(target) ? m_session->title() : toQString(target->name());
    QSettings settings;
    const QString lastFolder = settings.value("paths/lastAddDir", settings.value("paths/lastReplaceDir")).toString();
    QStringList picked;
    if (folder) {
        if (const QString path = QFileDialog::getExistingDirectory(this, tr("Add a folder to %1").arg(where), lastFolder);
            !path.isEmpty())
            picked << path;
    } else {
        picked = QFileDialog::getOpenFileNames(this, tr("Add files to %1").arg(where), lastFolder);
    }
    if (picked.isEmpty())
        return;
    settings.setValue("paths/lastAddDir", QFileInfo(picked.front()).absolutePath());
    addToFolder(target, picked);
}

void MainWindow::addToFolder(const VfsNode* folder, const QStringList& paths)
{
    if (!m_session || !folder || !m_editMode || !canAddTo(*m_session, *folder) || m_editWatcher->isRunning()
        || m_loadWatcher->isRunning() || !settleOriginal(folder, this))
        return;
    ArchivePlan plan{.folder = folder, .sources = {}, .changes = {}, .done = {}, .backupFirst = false};
    QStringList names;
    QStringList there;
    int count = 0;
    for (const QString& path : paths) {
        const QString name = QFileInfo(path).fileName();
        plan.sources.push_back(toPath(QDir::cleanPath(path)));
        names << name;
        count += countFiles(path);
        if (folder->child(name.toStdString()))
            there << name;
    }
    const QString where = m_model->isRoot(folder) ? m_session->title() : toQString(folder->name());
    if (!archiveOf(*folder) && !there.isEmpty()) {
        QMessageBox::information(this, tr("Add Files"),
                                 tr("These are in %1 already. Use Replace for a file, or delete the old one in Windows "
                                    "Explorer first:%2")
                                     .arg(where.toHtmlEscaped(), bulletList(there)));
        return;
    }
    QString question = tr("Add <b>%n file(s)</b> to <b>%1</b>?", nullptr, count).arg(where.toHtmlEscaped())
                       + QStringLiteral("<br>") + bulletList(names);
    if (!there.isEmpty())
        question += tr("<br><br>⚠ Already here, so the new ones take their place:") + bulletList(there);
    const auto backup = confirmArchiveChange(folder, tr("Add Files"), question, tr("Add"));
    if (!backup)
        return;
    plan.backupFirst = *backup;
    plan.done = tr("Added %n file(s) to %1", nullptr, count).arg(where);
    // One new file: show it selected afterwards.
    const QString location = locationOf(folder);
    const QString select = paths.size() == 1 && !QFileInfo(paths.front()).isDir()
                               ? location + QLatin1Char('/') + names.front()
                               : location;
    startEdit(tr("Adding %n file(s)…", nullptr, count), select, startArchiveChange(m_session, std::move(plan)));
}

void MainWindow::makeNew(bool archive)
{
    const VfsNode* folder = addTarget();
    if (!folder || m_editWatcher->isRunning() || !settleOriginal(folder, this))
        return;
    ArchiveChange change{.kind = ArchiveChange::Kind::AddFolder, .path = {}, .name = {}, .data = {}};
    QString extension;
    if (archive) {
        change.kind = ArchiveChange::Kind::Write;
        for (const auto& format : m_session->content.archiveFormats()) {
            if (auto empty = format->emptyArchive(); empty && extension.isEmpty()) {
                change.data = std::move(*empty);
                extension = QLatin1Char('.') + toQString(format->extensions().front());
            }
        }
        if (extension.isEmpty())
            return;
    }
    const QString title = archive ? tr("New Archive") : tr("New Folder");
    QString name = archive ? tr("new") + extension : tr("new folder");
    for (;;) {
        bool ok = false;
        name = QInputDialog::getText(this, title, tr("Name:"), QLineEdit::Normal, name, &ok).trimmed();
        if (!ok)
            return;
        if (!name.isEmpty() && !name.endsWith(extension, Qt::CaseInsensitive))
            name += extension;
        const QString problem = nameProblem(*folder, name);
        if (problem.isEmpty())
            break;
        QMessageBox::information(this, title, problem);
    }
    const auto backup =
        archiveOf(*folder) ? confirmArchiveChange(folder, title,
                                                  tr("Make <b>%1</b> in <b>%2</b>?")
                                                      .arg(name.toHtmlEscaped(), toQString(folder->name()).toHtmlEscaped()),
                                                  tr("Make"))
                           : std::optional(false);
    if (!backup)
        return;
    change.path = name.toStdString();
    ArchivePlan plan{.folder = folder, .sources = {}, .changes = {}, .done = tr("Made %1").arg(name), .backupFirst = *backup};
    plan.changes.push_back(std::move(change));
    const QString location = locationOf(folder);
    startEdit(tr("Making %1…").arg(name), location.isEmpty() ? name : location + QLatin1Char('/') + name,
              startArchiveChange(m_session, std::move(plan)));
}

// ---- Renaming and deleting ----------------------------------------------------------------------------

void MainWindow::renameSelected()
{
    const auto nodes = selectedNodes();
    if (!m_session || !m_editMode || nodes.size() != 1 || !canRename(*nodes.front()) || m_editWatcher->isRunning()
        || m_loadWatcher->isRunning() || !settleOriginal(nodes.front(), this))
        return;
    const VfsNode* node = nodes.front();
    const QString oldName = toQString(node->name());
    QString name = oldName;
    for (;;) {
        QInputDialog dialog(this);
        dialog.setWindowTitle(tr("Rename"));
        dialog.setLabelText(tr("New name for %1:").arg(oldName));
        dialog.setTextValue(name);
        if (auto* edit = dialog.findChild<QLineEdit*>(); edit && node->isFile()) // the extension stays, usually
            QMetaObject::invokeMethod(
                edit, [edit, name] { edit->setSelection(0, static_cast<int>(QFileInfo(name).completeBaseName().size())); },
                Qt::QueuedConnection);
        if (dialog.exec() != QDialog::Accepted)
            return;
        name = dialog.textValue().trimmed();
        if (name == oldName)
            return;
        const QString problem = nameProblem(*node->parent(), name, node);
        if (problem.isEmpty())
            break;
        QMessageBox::information(this, tr("Rename"), problem);
    }
    if (const SoundBankFormat* format = node->isFile() ? bankFormat(*m_session, *node) : nullptr; format && format->canAdd()) {
        renameBank(node, name);
        return;
    }
    QString question = tr("Rename <b>%1</b> to <b>%2</b>?").arg(oldName.toHtmlEscaped(), name.toHtmlEscaped());
    if (node->isFile() && QFileInfo(name).suffix().compare(QFileInfo(oldName).suffix(), Qt::CaseInsensitive) != 0)
        question += tr("<br><br>⚠ The file gets another extension: the game may not know what to do with it.");
    const auto backup = confirmArchiveChange(node, tr("Rename"), question, tr("Rename"));
    if (!backup)
        return;
    ArchivePlan plan{.folder = node->parent(),
                     .sources = {},
                     .changes = {},
                     .done = tr("Renamed %1 to %2").arg(oldName, name),
                     .backupFirst = *backup};
    plan.changes.push_back(Vfs::renaming(*node, name.toStdString()));
    startEdit(tr("Renaming %1…").arg(oldName), locationOf(node->parent()) + QLatin1Char('/') + name,
              startArchiveChange(m_session, std::move(plan)));
}

void MainWindow::renameBank(const VfsNode* node, const QString& name)
{
    const QString before = toQString(node->name());
    auto session = m_session;
    auto rename = runBusy<Result<BankRename>>(this, tr("Preparing %1…").arg(before),
                                              [session, reading = session->reading, node, name] { return planBankRename(*session, *node, name); });
    if (!rename) {
        QMessageBox::warning(this, tr("Rename"), toQString(rename.error().message));
        return;
    }
    makeLinkedChange(node, {.own = std::move(rename->own), .along = std::move(rename->along), .toBackUp = {}, .done = tr("Renamed %1 to %2").arg(before, name)},
                     {.title = tr("Rename"),
                      .text = tr("Rename <b>%1</b> to <b>%2</b>?").arg(before.toHtmlEscaped(), name.toHtmlEscaped()),
                      .select = locationOf(node->parent()) + QLatin1Char('/') + name},
                     this);
}

void MainWindow::deleteSelected()
{
    const auto nodes = selectedNodes();
    if (!m_session || !m_editMode || nodes.empty() || m_editWatcher->isRunning() || m_loadWatcher->isRunning()
        || !std::ranges::all_of(nodes, [](const VfsNode* node) { return canRename(*node); }))
        return;
    // Search results can lie in several archives; each has its own backup, so one at a time.
    const VfsNode* archive = nodes.front()->container();
    if (!std::ranges::all_of(nodes, [archive](const VfsNode* node) { return node->container() == archive; })) {
        QMessageBox::information(this, tr("Delete"), tr("The selected files lie in several archives. Select files of one."));
        return;
    }
    if (!settleOriginal(nodes.front(), this))
        return;
    ArchivePlan plan{.folder = archive, .sources = {}, .changes = {}, .done = {}, .backupFirst = false};
    QStringList names;
    std::size_t files = 0;
    for (const VfsNode* node : nodes) {
        // A folder takes what is in it along.
        if (std::ranges::any_of(nodes, [node](const VfsNode* other) {
                for (const VfsNode* up = node->parent(); up; up = up->parent())
                    if (up == other)
                        return true;
                return false;
            }))
            continue;
        ArchiveChange change = Vfs::removing(*node);
        change.path = node->pathRelativeTo(archive);
        plan.changes.push_back(std::move(change));
        names << (node->isContainer() && node->fileCount() > 0
                      ? tr("%1 (%n file(s))", nullptr, static_cast<int>(node->fileCount())).arg(toQString(node->name()))
                      : toQString(node->name()));
        files += std::max<std::size_t>(node->fileCount(), 1);
    }
    QString question = tr("Take these out of <b>%1</b>?").arg(toQString(archive->name()).toHtmlEscaped()) + QStringLiteral("<br>") + bulletList(names);
    QStringList inUse; // banks that something plays from: the first few are enough to know
    for (const VfsNode* node : nodes)
        if (node->isFile() && inUse.size() < 5)
            if (const auto played = soundPlayers(*m_session, *node); played && !played->players.empty())
                inUse << tr("%1, for %2").arg(toQString(node->name()), QFileInfo(toQString(played->players.front().file)).fileName());
    if (!inUse.isEmpty())
        question += tr("<br><br>⚠ The game still plays sounds from these, and may stop working without them:") + bulletList(inUse);
    const auto backup = confirmArchiveChange(archive, tr("Delete"), question, tr("Delete"));
    if (!backup)
        return;
    plan.backupFirst = *backup;
    plan.done = tr("Deleted %n file(s) from %1", nullptr, static_cast<int>(files)).arg(toQString(archive->name()));
    startEdit(tr("Deleting…"), locationOf(nodes.front()->parent()), startArchiveChange(m_session, std::move(plan)));
}

// ---- Whole archives -------------------------------------------------------------------------------------

void MainWindow::tidyUpArchive()
{
    const auto nodes = selectedNodes();
    if (!m_session || !m_editMode || nodes.size() != 1 || nodes.front()->kind() != VfsNode::Kind::Archive
        || nodes.front()->isNestedArchive() || m_editWatcher->isRunning() || m_loadWatcher->isRunning())
        return;
    const VfsNode* archive = nodes.front();
    const std::uint64_t wasted = archive->archive()->wastedBytes();
    const QString name = toQString(archive->name());
    if (wasted == 0) {
        QMessageBox::information(this, tr("Tidy Up Archive"), tr("%1 has no gaps: nothing to tidy up.").arg(name));
        return;
    }
    if (!settleOriginal(archive, this))
        return;
    const auto backup = confirmArchiveChange(
        archive, tr("Tidy Up Archive"),
        tr("Write <b>%1</b> anew without the gaps in it?<br><br>It gets %2 smaller (now %3). What is in it stays the same.")
            .arg(name.toHtmlEscaped(),
                 QLocale().formattedDataSize(static_cast<qint64>(wasted), 1, QLocale::DataSizeTraditionalFormat),
                 sizeOnDisk(archive->diskPath())),
        tr("Tidy Up"));
    if (backup)
        startEdit(tr("Tidying up %1…").arg(name), locationOf(archive), startCompact(m_session, archive, *backup));
}

void MainWindow::saveArchive()
{
    const auto nodes = selectedNodes();
    if (!m_session || nodes.size() != 1 || nodes.front()->kind() != VfsNode::Kind::Archive || m_editWatcher->isRunning())
        return;
    const VfsNode* archive = nodes.front();
    const QString name = toQString(archive->name());
    const QString extension = QFileInfo(name).suffix();
    const QString file = QFileDialog::getSaveFileName(this, tr("Save %1 as").arg(name),
                                                      QDir(AppSettings::startFolder()).filePath(name),
                                                      tr("%1 files (*.%2)").arg(extension.toUpper(), extension));
    if (file.isEmpty())
        return;
    QSettings().setValue("paths/lastExtractDir", QFileInfo(file).absolutePath());
    startEdit(tr("Saving %1…").arg(name), {}, startSaveArchive(m_session, archive, toPath(file)));
}

} // namespace viewer::app
