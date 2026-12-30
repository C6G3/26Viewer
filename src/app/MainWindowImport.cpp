#include "MainWindow.hpp"

#include "Exporter.hpp"
#include "FolderView.hpp"
#include "Icons.hpp"
#include "ImportExportDialogs.hpp"
#include "MediaFiles.hpp"
#include "PreviewWindow.hpp"
#include "QtConvert.hpp"
#include "SoundBanks.hpp"
#include "SoundDialogs.hpp"
#include "TextureBrowser.hpp"
#include "VfsModel.hpp"
#include "preview/PreviewPane.hpp"

#include <QApplication>
#include <QEventLoop>
#include <QFileDialog>
#include <QFileInfo>
#include <QMenu>
#include <QMessageBox>
#include <QProgressDialog>
#include <QSettings>
#include <QTimer>
#include <QToolButton>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>

/// The part of the main window that takes in files of the user's: it converts them into what the game needs (Import), and finds
/// out what to do with files that are dropped somewhere.

namespace viewer::app {

namespace {

QString lastImportFolder()
{
    const QSettings settings;
    return settings.value("paths/lastImportDir", settings.value("paths/lastExtractDir")).toString();
}

void rememberImportFolder(const QString& folder)
{
    QSettings().setValue("paths/lastImportDir", folder);
}

/// "A, B and 3 more"
QString shortList(const QStringList& names, qsizetype most = 5)
{
    QString text = names.mid(0, most).join(QStringLiteral(", "));
    if (names.size() > most)
        text += QObject::tr(" and %n more", nullptr, static_cast<int>(names.size() - most));
    return text;
}

QString bullets(const QStringList& lines, qsizetype most = 10)
{
    QString text;
    for (const QString& line : lines.mid(0, most))
        text += QStringLiteral("<br>• ") + line.toHtmlEscaped();
    if (lines.size() > most)
        text += QObject::tr("<br>… and %n more", nullptr, static_cast<int>(lines.size() - most));
    return text;
}

MediaKind mediaFor(ImportKind kind)
{
    switch (kind) {
    case ImportKind::SoundBank: return MediaKind::Sound;
    case ImportKind::Texture:
    case ImportKind::TextureDictionary: return MediaKind::Picture;
    case ImportKind::None: break;
    }
    return MediaKind::Other;
}

} // namespace

// ---- Actions ------------------------------------------------------------------------------------

void MainWindow::buildImportActions()
{
    using TI = QIcon::ThemeIcon;
    const auto choose = [this](bool folder) {
        const auto nodes = selectedNodes();
        chooseImport(nodes.size() == 1 ? nodes.front() : m_folderView->folder(), folder);
    };
    const QIcon icon = icons::theme(TI::DocumentOpen, QStyle::SP_DialogOpenButton);
    const QString what = tr("Songs go into a sound bank and pictures into textures, converted into what the game needs. "
                            "Anything else goes in as it is.");
    m_import.files = new QAction(icon, tr("Import &Files…"), this);
    m_import.files->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_I));
    m_import.files->setStatusTip(what);
    connect(m_import.files, &QAction::triggered, this, [choose] { choose(false); });
    m_import.folder = new QAction(icons::theme(TI::FolderOpen, QStyle::SP_DirIcon), tr("Import Fo&lder…"), this);
    m_import.folder->setStatusTip(what);
    connect(m_import.folder, &QAction::triggered, this, [choose] { choose(true); });
    m_import.menu = new QMenu(tr("&Import"), this);
    m_import.menu->setIcon(icon);
    m_import.menu->addAction(m_import.files);
    m_import.menu->addAction(m_import.folder);

    const auto button = [this](const QIcon& picture, const QString& text, const QString& tip, QMenu* menu) {
        auto* made = new QToolButton(this);
        made->setIcon(picture);
        made->setText(text);
        made->setToolTip(tip);
        made->setStatusTip(tip);
        made->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        made->setPopupMode(QToolButton::MenuButtonPopup);
        made->setMenu(menu);
        return made;
    };
    m_import.button = button(icon, tr("Import…"), what, m_import.menu);
    connect(m_import.button, &QToolButton::clicked, m_import.files, &QAction::trigger);
    auto* add = new QMenu(this);
    add->addAction(m_archiveActions.addFiles);
    add->addAction(m_archiveActions.addFolder);
    m_import.add = button(icons::theme(TI::ListAdd, QStyle::SP_FileIcon), tr("Add…"),
                          tr("Put files of any kind into the open folder or archive, as they are"), add);
    connect(m_import.add, &QToolButton::clicked, m_archiveActions.addFiles, &QAction::trigger);
}

void MainWindow::updateImportActions(bool busy, const std::vector<const VfsNode*>& nodes)
{
    const bool canImport = m_session && !busy && (nodes.size() == 1 || m_folderView->folder());
    m_import.files->setEnabled(canImport);
    m_import.folder->setEnabled(canImport);
    m_import.button->setEnabled(canImport);
    m_import.add->setEnabled(m_archiveActions.addFiles->isEnabled());
}

bool MainWindow::ensureEditMode()
{
    if (!m_editMode)
        setEditMode(true); // asks first
    return m_editMode;
}

bool MainWindow::isReadyForChange() const
{
    return m_session && !m_editWatcher->isRunning() && !m_loadWatcher->isRunning();
}

// ---- Import -------------------------------------------------------------------------------------

void MainWindow::chooseImport(const VfsNode* node, bool folder, QWidget* dialogParent)
{
    if (!isReadyForChange() || !node)
        return;
    QWidget* parent = dialogParent ? dialogParent : this;
    const ImportKind kind = importKind(*m_session, *node);
    if (kind == ImportKind::None && node->isFile())
        node = node->parent();
    const QString title = tr("Import into %1").arg(m_model->isRoot(node) ? m_session->title() : toQString(node->name()));
    QStringList picked;
    if (folder) {
        if (const QString path = QFileDialog::getExistingDirectory(parent, title, lastImportFolder()); !path.isEmpty())
            picked << path;
    } else if (kind == ImportKind::Texture) { // one is enough
        if (const QString file = QFileDialog::getOpenFileName(parent, title, lastImportFolder(), mediaFilter(mediaFor(kind))); !file.isEmpty())
            picked << file;
    } else {
        picked = QFileDialog::getOpenFileNames(parent, title, lastImportFolder(), mediaFilter(mediaFor(kind)));
    }
    if (picked.isEmpty())
        return;
    rememberImportFolder(folder ? picked.front() : QFileInfo(picked.front()).absolutePath());
    importInto(node, picked, parent);
}

void MainWindow::importInto(const VfsNode* node, const QStringList& paths, QWidget* dialogParent)
{
    if (!isReadyForChange() || !node || paths.isEmpty())
        return;
    QWidget* parent = dialogParent ? dialogParent : this;
    const ImportKind kind = importKind(*m_session, *node);
    if (kind == ImportKind::None) {
        importIntoFolder(node->isFile() ? node->parent() : node, paths, parent);
        return;
    }
    const QFileInfo first(paths.front());
    if (paths.size() == 1 && first.isFile() && first.suffix().compare(toQString(extensionOf(node->name())), Qt::CaseInsensitive) == 0) {
        if (ensureEditMode()) // nothing to convert
            replaceNode(node, paths.front(), parent);
        return;
    }
    // Of a folder, what can be used. Files that the user picked are tried in any case.
    QStringList files;
    for (const QString& path : paths)
        files << (QFileInfo(path).isDir() ? mediaFiles({path}, mediaFor(kind)) : QStringList{path});
    if (files.isEmpty()) {
        QMessageBox::information(parent, tr("Import"),
                                 kind == ImportKind::SoundBank ? tr("There are no songs or other sounds in %1.").arg(first.fileName())
                                                               : tr("There are no pictures in %1.").arg(first.fileName()));
        return;
    }
    if (const QString lock = toQString(Vfs::lockReason(*node)); !lock.isEmpty()) {
        QMessageBox::information(parent, tr("Import"), lock + QLatin1Char('.'));
        return;
    }
    if (!ensureEditMode())
        return;
    if (kind == ImportKind::SoundBank)
        importSounds(node, files, parent);
    else if (kind == ImportKind::Texture)
        importPicture(node, files, parent);
    else
        importTextures(node, files, parent);
}

void MainWindow::importSounds(const VfsNode* node, const QStringList& files, QWidget* parent)
{
    const QString name = toQString(node->name());
    const int count = static_cast<int>(files.size());
    const auto progress = std::make_shared<Progress>();
    auto session = m_session; // kept alive while the worker runs
    auto edit = runBusy<Result<BankEdit>>(
        parent, count == 1 ? tr("Converting %1…").arg(QFileInfo(files.front()).fileName()) : tr("Converting %n sound(s) for %1…", nullptr, count).arg(name),
        [session, reading = session->reading, node, files, progress] { return planBankImport(*session, *node, files, *progress); }, progress);
    if (progress->isCancelled)
        return;
    const QString source = count == 1 ? QFileInfo(files.front()).fileName() : tr("%n sound file(s)", nullptr, count);
    confirmSounds(node, std::move(edit),
                  {.verb = tr("Import"),
                   .text = tr("Import <b>%1</b> into <b>%2</b>?").arg(source.toHtmlEscaped(), name.toHtmlEscaped()),
                   .done = tr("Imported %1 into %2").arg(source, name),
                   .source = source},
                  parent);
}

void MainWindow::changeSounds(PreviewWindow* window, SoundAction action, const QList<int>& chosen)
{
    const VfsNode* node = window ? window->node() : nullptr;
    const auto contents = window ? window->pane()->sounds() : nullptr;
    if (!isReadyForChange() || !node || !contents || chosen.isEmpty() || importKind(*m_session, *node) != ImportKind::SoundBank)
        return;
    if (const QString lock = toQString(Vfs::lockReason(*node)); !lock.isEmpty()) {
        QMessageBox::information(window, tr("Sounds"), lock + QLatin1Char('.'));
        return;
    }
    if (!ensureEditMode())
        return;
    const std::vector<std::size_t> sounds(chosen.begin(), chosen.end());
    const std::size_t first = sounds.front();
    const auto nameOf = [&contents](std::size_t sound) { return toQString(contents->bank->sounds()[sound].name); };
    const QString bank = toQString(node->name()).toHtmlEscaped();
    const QString what = sounds.size() == 1 ? nameOf(first) : tr("%n sound(s)", nullptr, static_cast<int>(sounds.size()));
    SoundQuestion question;
    std::function<Result<BankEdit>(const Session&, const VfsNode&)> plan;
    switch (action) {
    case SoundAction::Replace: {
        const QString file = QFileDialog::getOpenFileName(window, tr("Replace the sound with…"), lastImportFolder(), mediaFilter(MediaKind::Sound));
        if (file.isEmpty())
            return;
        rememberImportFolder(QFileInfo(file).absolutePath());
        const QString source = QFileInfo(file).fileName();
        question = {.verb = tr("Replace"),
                    .text = tr("Replace <b>%1</b> in <b>%2</b> with <b>%3</b>?").arg(what.toHtmlEscaped(), bank, source.toHtmlEscaped()),
                    .done = tr("Replaced %1 with %2").arg(what, source),
                    .source = source};
        plan = [first, file](const Session& s, const VfsNode& n) { return planSoundReplace(s, n, first, file); };
        break;
    }
    case SoundAction::Rename: {
        const QString name = askSoundName(window, *contents, first);
        if (name.isEmpty())
            return;
        question = {.verb = tr("Rename"),
                    .text = tr("Rename <b>%1</b> to <b>%2</b>?").arg(what.toHtmlEscaped(), name.toHtmlEscaped()),
                    .done = tr("Renamed %1 to %2").arg(what, name),
                    .source = {}};
        plan = [first, name](const Session& s, const VfsNode& n) { return planSoundRename(s, n, first, name); };
        break;
    }
    case SoundAction::Remove: {
        const auto substitutes = askSubstitutes(window, *contents, sounds);
        if (!substitutes)
            return;
        question = {.verb = tr("Delete"),
                    .text = tr("Take <b>%1</b> out of <b>%2</b>?").arg(what.toHtmlEscaped(), bank),
                    .done = tr("Deleted %1").arg(what),
                    .source = {}};
        for (const auto& [sound, instead] : *substitutes)
            if (!contents->playersOf(sound).empty())
                question.facts << tr("instead of %1 the game plays %2").arg(nameOf(sound), instead ? nameOf(*instead) : tr("silence"));
        plan = [substitutes](const Session& s, const VfsNode& n) { return planSoundRemoval(s, n, *substitutes); };
        break;
    }
    case SoundAction::Use: {
        const auto use = askSoundUse(window, *contents, sounds);
        if (!use)
            return;
        question = {.verb = tr("Use in Game"),
                    .text = use->instead ? tr("Have the game play <b>%1</b> instead of <b>%2</b>?").arg(what.toHtmlEscaped(), nameOf(*use->instead).toHtmlEscaped())
                                         : tr("Add <b>%1</b> to the game's music?").arg(what.toHtmlEscaped()),
                    .done = use->instead ? tr("The game plays %1 now").arg(what) : tr("%1 is in the game's music now").arg(what),
                    .source = {}};
        plan = [sounds, use](const Session& s, const VfsNode& n) {
            return use->instead ? planSoundUse(s, n, sounds.front(), *use->instead) : planSongsUse(s, n, sounds);
        };
        break;
    }
    }
    if (!isReadyForChange() || window->node() != node) // (a dialog was open)
        return;
    auto session = m_session;
    auto edit = runBusy<Result<BankEdit>>(window, tr("Preparing %1…").arg(what), [session, reading = session->reading, node, plan] { return plan(*session, *node); });
    confirmSounds(node, std::move(edit), question, window);
}

void MainWindow::confirmSounds(const VfsNode* node, Result<BankEdit> edit, const SoundQuestion& question, QWidget* parent)
{
    if (!edit) {
        QMessageBox::warning(parent, question.verb, toQString(edit.error().message));
        return;
    }
    QStringList facts = question.facts;
    if (edit->replaced > 0 && !question.source.isEmpty())
        facts << tr("%n sound(s) replaced", nullptr, edit->replaced);
    if (!edit->added.isEmpty()) {
        facts << tr("%n new sound(s): %1", nullptr, static_cast<int>(edit->added.size())).arg(shortList(edit->added));
        if (!edit->notJoined.isEmpty())
            facts << tr("they can't join the game's music, so they are yellow in the list: %1").arg(edit->notJoined);
        else if (edit->joined == 0 && soundPlayers(*m_session, *node))
            facts << tr("the game doesn't play new sounds by itself: they are yellow in the list, with a button for that");
    }
    if (!edit->known.isEmpty())
        facts << tr("%n song(s) in the bank already, and staying as they are", nullptr, static_cast<int>(edit->known.size()));
    if (edit->joined > 0)
        facts << tr("%n song(s) join the game's music", nullptr, edit->joined);
    QString problems;
    if (!edit->failed.isEmpty())
        problems = tr("%n file(s) couldn't be used: %1", nullptr, static_cast<int>(edit->failed.size())).arg(edit->failed.mid(0, 3).join(QStringLiteral("; ")));

    if (const VfsNode* archive = node->container(); archive && archive->isNestedArchive()) { // (such banks have nothing along with them)
        auto plan = planReplaceData(*m_session, *node, std::move(edit->data), question.source);
        if (!plan) {
            QMessageBox::warning(parent, question.verb, toQString(plan.error().message));
            return;
        }
        plan->notes = facts << tr("%n other sound(s) stay as they were", nullptr, edit->kept);
        plan->warning = problems;
        confirmAndReplace(std::move(*plan), /*edited=*/false, parent);
        return;
    }
    QString text = question.text;
    if (!facts.isEmpty())
        text += QStringLiteral("<br>") + bullets(facts);
    if (!problems.isEmpty())
        text += QStringLiteral("<br><br>⚠ ") + problems.toHtmlEscaped();
    makeLinkedChange(node, {.own = ownChange(*node, *edit), .along = std::move(edit->along), .toBackUp = {}, .done = question.done},
                     {.title = question.verb, .text = text, .select = locationOf(node)}, parent);
}

void MainWindow::importPicture(const VfsNode* node, const QStringList& files, QWidget* parent)
{
    // Of several, the one that is called like the texture.
    const QString name = toQString(node->name());
    const auto named = std::ranges::find_if(files, [&](const QString& file) {
        return QFileInfo(file).completeBaseName().compare(QFileInfo(name).completeBaseName(), Qt::CaseInsensitive) == 0;
    });
    if (files.size() > 1 && named == files.end()) {
        QMessageBox::information(parent, tr("Import"), tr("%1 is one texture, and none of the pictures is called %2.").arg(name, QFileInfo(name).completeBaseName()));
        return;
    }
    const QString file = files.size() == 1 ? files.front() : *named;
    const QString fileName = QFileInfo(file).fileName();
    auto session = m_session;
    auto target = textureTarget(*session, *node);
    if (!target) {
        QMessageBox::warning(parent, tr("Import"), toQString(target.error().message));
        return;
    }
    auto picture = loadPicture(toPath(file));
    if (!picture) {
        QMessageBox::warning(parent, tr("Import"), tr("Couldn't read %1: %2").arg(fileName, toQString(picture.error().message)));
        return;
    }
    const auto format = chooseTextureFormat(parent, *target, *picture, fileName, name);
    if (!format)
        return;
    struct Built {
        Result<ByteBuffer> data;
        QStringList notes;
    };
    const Built built = runBusy<Built>(parent, tr("Converting %1…").arg(fileName),
                                       [session, reading = session->reading, node, picture = std::move(*picture), format = *format] {
                                           Built b{ByteBuffer{}, {}};
                                           b.data = buildTextureImport(*session, *node, picture, format, b.notes);
                                           return b;
                                       });
    if (!built.data) {
        QMessageBox::warning(parent, tr("Import"), toQString(built.data.error().message));
        return;
    }
    auto plan = planReplaceData(*session, *node, *built.data, tr("%1 as %2").arg(fileName, toQString(image::pixelFormatName(*format))));
    if (!plan) {
        QMessageBox::warning(parent, tr("Import"), toQString(plan.error().message));
        return;
    }
    plan->notes = built.notes;
    confirmAndReplace(std::move(*plan), /*edited=*/false, parent);
}

void MainWindow::importTextures(const VfsNode* node, const QStringList& files, QWidget* parent)
{
    const QString source = files.size() == 1 ? QFileInfo(files.front()).fileName() : tr("%n picture(s)", nullptr, static_cast<int>(files.size()));
    auto session = m_session;
    auto result = runBusy<Result<DictionaryImport>>(parent, tr("Converting pictures for %1…").arg(toQString(node->name())),
                                                    [session, reading = session->reading, node, files] { return planDictionaryImport(*session, *node, files); });
    confirmDictionaryImport(node, std::move(result), source, parent);
}

void MainWindow::importIntoFolder(const VfsNode* folder, const QStringList& paths, QWidget* parent)
{
    if (!isReadyForChange() || !folder)
        return;
    const QString where = m_model->isRoot(folder) ? m_session->title() : toQString(folder->name());
    if (!canAddTo(*m_session, *folder)) {
        const QString lock = toQString(Vfs::lockReason(*folder));
        QMessageBox::information(parent, tr("Import"), lock.isEmpty() ? tr("Files can't be put into %1.").arg(where) : lock + QLatin1Char('.'));
        return;
    }
    if (!ensureEditMode())
        return;
    FolderImport result;
    if (!mediaFiles(paths, MediaKind::Picture).isEmpty()) {
        const auto progress = std::make_shared<Progress>();
        auto session = m_session;
        result = runBusy<FolderImport>(parent, tr("Converting pictures for %1…").arg(where),
                                       [session, reading = session->reading, folder, paths, progress] { return planFolderImport(*session, *folder, paths, *progress); },
                                       progress);
        if (progress->isCancelled)
            return;
    }
    if (result.changes.empty()) {
        if (result.failed.isEmpty())
            addToFolder(folder, paths); // nothing here can be made of them: as they are
        else
            QMessageBox::warning(parent, tr("Import"), tr("Couldn't use:") + QLatin1Char('\n') + result.failed.mid(0, 10).join(QLatin1Char('\n')));
        return;
    }
    if (!settleOriginal(folder, parent))
        return;
    const int count = static_cast<int>(result.changes.size());
    QString text = tr("Import <b>%n picture(s)</b> into <b>%1</b>?", nullptr, count).arg(where.toHtmlEscaped());
    const auto section = [&text](const QString& title, const QStringList& lines) {
        if (!lines.isEmpty())
            text += QStringLiteral("<br><br>") + title + bullets(lines);
    };
    section(tr("Textures that get other pixels:"), result.replaced);
    section(tr("New textures:"), result.added);
    QStringList plain;
    for (const QString& path : result.asTheyAre)
        plain << QFileInfo(path).fileName();
    section(tr("Put in as they are:"), plain);
    section(tr("Please note:"), result.notes);
    section(tr("⚠ Couldn't be used:"), result.failed);
    if (result.leftOut > 0)
        text += QStringLiteral("<br><br>") + tr("%n file(s) of the folder have no counterpart here and are left out. Add puts files in as they are.", nullptr, result.leftOut);
    const auto backup = confirmArchiveChange(folder, tr("Import"), text, tr("Import"), parent);
    if (!backup)
        return;
    ArchivePlan plan{.folder = folder, .sources = {}, .changes = std::move(result.changes), .done = tr("Imported %n picture(s) into %1", nullptr, count).arg(where), .backupFirst = *backup};
    for (const QString& path : result.asTheyAre)
        plan.sources.push_back(toPath(path));
    const QString location = locationOf(folder);
    const QString select = count == 1 ? location + QLatin1Char('/') + toQString(plan.changes.front().path) : location;
    startEdit(tr("Writing %n texture(s)…", nullptr, count), select, startArchiveChange(m_session, std::move(plan)));
}

// ---- Files with several textures ------------------------------------------------------------------

void MainWindow::replaceTexture(PreviewWindow* window, int index, QString file)
{
    const VfsNode* node = window ? window->node() : nullptr;
    if (!isReadyForChange() || !node || index < 0)
        return;
    QWidget* parent = window->textureBrowser() ? static_cast<QWidget*>(window->textureBrowser()) : window;
    if (!textureDictionary(*m_session, *node) || !ensureEditMode())
        return;
    if (file.isEmpty()) {
        file = QFileDialog::getOpenFileName(parent, tr("Replace the texture with…"), lastImportFolder(), mediaFilter(MediaKind::Picture));
        if (file.isEmpty())
            return;
        rememberImportFolder(QFileInfo(file).absolutePath());
    }
    auto picture = loadPicture(toPath(file));
    if (!picture) {
        QMessageBox::warning(parent, tr("Replace Texture"),
                             tr("Couldn't read %1: %2").arg(QFileInfo(file).fileName(), toQString(picture.error().message)));
        return;
    }
    auto session = m_session;
    auto result = runBusy<Result<DictionaryImport>>(
        parent, tr("Converting %1…").arg(QFileInfo(file).fileName()),
        [session, reading = session->reading, node, index, picture = std::move(*picture)] {
            return planDictionaryReplace(*session, *node, static_cast<std::size_t>(index), picture);
        });
    confirmDictionaryImport(node, std::move(result), QFileInfo(file).fileName(), parent);
}

void MainWindow::changeTextures(PreviewWindow* window, const QString& note,
                                std::function<Result<DictionaryImport>(const Session&, const VfsNode&)> change)
{
    const VfsNode* node = window ? window->node() : nullptr;
    if (!isReadyForChange() || !node || !ensureEditMode())
        return;
    QWidget* parent = window->textureBrowser() ? static_cast<QWidget*>(window->textureBrowser()) : window;
    auto session = m_session;
    auto result = runBusy<Result<DictionaryImport>>(
        parent, tr("Changing %1…").arg(toQString(node->name())),
        [session, reading = session->reading, node, change = std::move(change)] { return change(*session, *node); });
    if (result && !note.isEmpty())
        result->notes.prepend(note);
    confirmDictionaryImport(node, std::move(result), {}, parent);
}

void MainWindow::confirmDictionaryImport(const VfsNode* node, Result<DictionaryImport> result, const QString& source,
                                         QWidget* parent)
{
    if (!result) {
        QMessageBox::warning(parent, tr("Textures"), toQString(result.error().message));
        return;
    }
    auto plan = planReplaceData(*m_session, *node, std::move(result->data), source);
    if (!plan) {
        QMessageBox::warning(parent, tr("Textures"), toQString(plan.error().message));
        return;
    }
    if (result->replaced > 0)
        plan->notes << tr("%n texture(s) replaced", nullptr, result->replaced);
    if (result->added > 0)
        plan->notes << tr("%n texture(s) added", nullptr, result->added);
    if (result->removed > 0)
        plan->notes << tr("%n texture(s) removed", nullptr, result->removed);
    if (result->replaced + result->added + result->removed > 0)
        plan->notes << tr("%n texture(s) stay as they were", nullptr, result->kept);
    plan->notes << result->notes.mid(0, 8);
    QStringList problems;
    if (!result->unmatched.isEmpty())
        problems << tr("%n picture(s) match no texture and are skipped: %1", nullptr,
                       static_cast<int>(result->unmatched.size()))
                        .arg(result->unmatched.mid(0, 5).join(QStringLiteral(", ")));
    if (!result->failed.isEmpty())
        problems << tr("%n picture(s) couldn't be used: %1", nullptr, static_cast<int>(result->failed.size()))
                        .arg(result->failed.mid(0, 3).join(QStringLiteral("; ")));
    plan->warning = problems.join(QStringLiteral(" "));
    confirmAndReplace(std::move(*plan), /*edited=*/source.isEmpty() || result->added > 0, parent);
}

// ---- Files that are dropped somewhere -------------------------------------------------------------

MainWindow::Drop MainWindow::dropOn(const VfsNode* node, const VfsNode* folder, const QStringList& files) const
{
    using Action = Drop::Action;
    if (files.isEmpty())
        return {};
    const QFileInfo first(files.front());
    // Asked with every move of the mouse: what needs a look into files is only looked up when something else is meant.
    if (m_dragged.files != files) {
        m_dragged = {.files = files, .canOpen = files.size() == 1 && first.isDir(), .node = nullptr, .kind = ImportKind::None, .isWelcome = false};
        if (files.size() == 1 && first.isFile())
            for (const auto& game : m_games.games()) {
                ContentRegistry content;
                game->registerContent(content);
                m_dragged.canOpen = m_dragged.canOpen || content.findArchiveFormat(toPath(files.front()));
            }
    }
    const Drop open{Action::Open, nullptr, tr("Drop to open %1").arg(first.fileName())};
    if (!m_session || m_editWatcher->isRunning() || m_loadWatcher->isRunning())
        return files.size() == 1 ? open : Drop{};

    if (node && node->isFile()) {
        const QString name = toQString(node->name());
        const QString lock = toQString(Vfs::lockReason(*node));
        const QString extension = toQString(extensionOf(node->name()));
        if (files.size() == 1 && first.isFile() && first.suffix().compare(extension, Qt::CaseInsensitive) == 0) {
            if (!lock.isEmpty() || !Vfs::canReplace(*node))
                return {Action::Refuse, node, lock.isEmpty() ? tr("%1 can't be replaced").arg(name) : lock};
            return {Action::Replace, node, tr("Drop to replace %1").arg(name)};
        }
        if (m_dragged.node != node) {
            m_dragged.node = node;
            m_dragged.kind = importKind(*m_session, *node);
            m_dragged.isWelcome = m_dragged.kind != ImportKind::None
                                  && std::ranges::all_of(files, [media = mediaFor(m_dragged.kind)](const QString& file) { return hasMedia(file, media); });
        }
        // A bank and a texture only take what can become a part of them.
        if (m_dragged.kind != ImportKind::None && (m_editMode || !m_dragged.canOpen || m_dragged.isWelcome)) {
            if (!lock.isEmpty())
                return {Action::Refuse, node, lock};
            if (m_dragged.isWelcome)
                return {Action::Import, node, tr("Drop to import into %1").arg(name)};
            return {Action::Refuse, node,
                    m_dragged.kind == ImportKind::SoundBank ? tr("Only songs and other sounds go into %1").arg(name) : tr("Only pictures go into %1").arg(name)};
        }
        // Any other file: into the folder around it, unless it is something to look at.
        if (!m_dragged.canOpen && (!folder || !Vfs::canChange(*folder)))
            return {Action::Refuse, node,
                    !lock.isEmpty() ? lock : tr("Can't drop a .%1 file onto %2 (needs .%3)").arg(first.suffix(), name, extension)};
    }
    // An archive takes everything, as it is. (Files for a folder on the disk are Explorer's business.)
    if (folder && Vfs::canChange(*folder) && (m_editMode || !m_dragged.canOpen))
        return {Action::Add, folder, tr("Drop to add to %1").arg(toQString(folder->name()))};
    return files.size() == 1 ? open : Drop{};
}

void MainWindow::finishDrop(const Drop& drop, const QStringList& files, QWidget* parent)
{
    m_dragged = {};
    if (drop.action == Drop::Action::Nothing)
        return;
    // Act after the drop completes so Explorer isn't blocked by our dialogs.
    QTimer::singleShot(0, parent, [this, drop, files, parent] {
        switch (drop.action) {
        case Drop::Action::Open: openPath(files.front()); break;
        case Drop::Action::Replace:
            if (ensureEditMode())
                replaceNode(drop.node, files.front(), parent);
            break;
        case Drop::Action::Import: importInto(drop.node, files, parent); break;
        case Drop::Action::Add:
            if (ensureEditMode())
                addToFolder(drop.node, files);
            break;
        case Drop::Action::Refuse: QMessageBox::information(parent, tr("Import"), drop.text); break;
        case Drop::Action::Nothing: break;
        }
    });
}

} // namespace viewer::app
