#include "MainWindow.hpp"

#include "BusyOverlay.hpp"
#include "FolderView.hpp"
#include "FolderWatcher.hpp"
#include "Icons.hpp"
#include "PreviewWindow.hpp"
#include "QtConvert.hpp"
#include "TextEditorWindow.hpp"
#include "VfsModel.hpp"
#include "preview/PreviewPane.hpp"

#include "viewer/core/ContentRegistry.hpp"

#include <QApplication>
#include <QLabel>
#include <QLocale>
#include <QMenu>
#include <QSettings>
#include <QStatusBar>
#include <QThread>
#include <QTimer>
#include <QTreeView>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>
#include <iterator>
#include <map>
#include <set>
#include <utility>

/// The part of the main window that keeps up with the disk: View ▸ Refresh, and by itself when any program
/// changes something in the open folders. Only the places where something happened are read again.
///
/// 1. lookAt() notes a place: the FolderWatcher reported it, the user asked, or an edit wrote there.
/// 2. startRefresh() compares those places with the tree, on a worker thread (Vfs::look).
/// 3. applyRefresh() puts the differences into the tree (Vfs::update), as soon as nobody reads it.
/// 4. followTree() brings the open windows along.

namespace viewer::app {

namespace {

Vfs& treeOf(Session& session, const std::shared_ptr<Session::Extra>& extra)
{
    return extra ? *extra->vfs : session.vfs;
}

/// "2 new files, 1 changed", or empty.
QString inWords(const VfsUpdate& done)
{
    QStringList parts;
    if (done.added > 0)
        parts << QObject::tr("%n new file(s)", nullptr, static_cast<int>(done.added));
    if (done.removed > 0)
        parts << QObject::tr("%n file(s) gone", nullptr, static_cast<int>(done.removed));
    if (!done.changed.empty())
        parts << QObject::tr("%n file(s) changed", nullptr, static_cast<int>(done.changed.size()));
    return parts.join(QStringLiteral(", "));
}

} // namespace

/// A look at some places on the disk, and what it brought.
struct MainWindow::RefreshJob {
    struct Place {
        std::shared_ptr<Session::Extra> extra; ///< What it belongs to; null for the main mount.
        const VfsNode* node = nullptr;
        bool deep = false;  ///< Also the folders in it.
        bool force = false; ///< An archive is read again even if its size and date are the same.
        VfsChanges found;
    };
    std::shared_ptr<Session> session;
    std::vector<Place> places;
    QString asked;                      ///< The user wants to know how it went; what was refreshed.
    bool afterEdit = false;             ///< The change is the user's own, made here.
    QString select;                     ///< Shown afterwards.
    QPointer<TextEditorWindow> savedIn; ///< This window's text is what was written.
};

void MainWindow::buildRefresh()
{
    m_refreshAction = new QAction(icons::theme(QIcon::ThemeIcon::ViewRefresh, QStyle::SP_BrowserReload), tr("&Refresh"), this);
    m_refreshAction->setShortcuts(QKeySequence::Refresh);
    m_refreshAction->setToolTip(tr("Refresh this folder  (%1)").arg(m_refreshAction->shortcut().toString(QKeySequence::NativeText)));
    m_refreshAction->setStatusTip(tr("Look on the disk what is different in the open folder or archive"));
    connect(m_refreshAction, &QAction::triggered, this, [this] { refresh(m_folderView->folder()); });

    m_autoRefreshAction = new QAction(tr("Refresh &Automatically"), this);
    m_autoRefreshAction->setCheckable(true);
    m_autoRefreshAction->setChecked(QSettings().value("view/autoRefresh", true).toBool());
    m_autoRefreshAction->setStatusTip(tr("Show changes that other programs make in the open folders and archives right away"));
    connect(m_autoRefreshAction, &QAction::toggled, this, [this](bool on) {
        QSettings().setValue("view/autoRefresh", on);
        watchFolders();
        if (on && m_session) { // what happened until now
            lookAt(&m_session->vfs.root(), /*deep=*/true, /*force=*/false);
            for (const auto& extra : m_session->extras)
                lookAt(&extra->vfs->root(), /*deep=*/true, /*force=*/false);
            startRefresh();
        }
    });

    m_nextRefresh = std::make_shared<RefreshJob>();
    m_refreshWatcher = new JobWatcher<std::shared_ptr<RefreshJob>>(this);
    connect(m_refreshWatcher, &QFutureWatcher<std::shared_ptr<RefreshJob>>::finished, this, [this] {
        // Taken out of the future, which would keep the session alive after it is closed.
        m_found = m_refreshWatcher->future().takeResult();
        applyRefresh();
    });
    m_folderWatcher = new FolderWatcher(this);
    connect(m_folderWatcher, &FolderWatcher::changed, this, &MainWindow::onFilesChanged);
}

void MainWindow::watchFolders()
{
    std::vector<FolderWatcher::Folder> folders;
    const auto add = [&](const Vfs& vfs) {
        if (!vfs.directory().empty())
            folders.push_back({vfs.directory(), true});
        else if (!vfs.root().children().empty()) // an archive on its own
            folders.push_back({vfs.root().children().front()->diskPath().parent_path(), false});
    };
    if (m_session && m_autoRefreshAction->isChecked()) {
        add(m_session->vfs);
        for (const auto& extra : m_session->extras)
            add(*extra->vfs);
    }
    m_folderWatcher->watch(folders);
}

void MainWindow::forgetRefresh()
{
    m_nextRefresh = std::make_shared<RefreshJob>();
    m_found.reset();
    m_goneNodes.clear();
    if (QWidget* asked = m_editAsked; std::exchange(m_isSettling, false) && asked)
        BusyOverlay::of(asked).stop();
}

// ---- 1. What to look at --------------------------------------------------------------------------

void MainWindow::lookAt(const VfsNode* node, bool deep, bool force)
{
    const VfsNode* top = node;
    while (top->parent())
        top = top->parent();
    std::shared_ptr<Session::Extra> owner;
    for (const auto& extra : m_session->extras)
        if (&extra->vfs->root() == top)
            owner = extra;
    for (RefreshJob::Place& place : m_nextRefresh->places) {
        if (place.node == node) {
            place.deep |= deep;
            place.force |= force;
            return;
        }
    }
    m_nextRefresh->places.push_back({owner, node, deep, force, {}});
}

void MainWindow::lookAtDisk(const std::filesystem::path& place, bool force)
{
    const auto look = [&](const Vfs& vfs) {
        if (const VfsNode* node = vfs.closestOnDisk(place))
            lookAt(node, /*deep=*/force && vfs.folderOnDisk(*node) == place, force);
    };
    look(m_session->vfs);
    for (const auto& extra : m_session->extras)
        look(*extra->vfs);
}

void MainWindow::onFilesChanged()
{
    const FolderWatcher::Changes changes = m_folderWatcher->take();
    if (!m_session)
        return;
    for (const std::filesystem::path& folder : changes.folders)
        lookAtDisk(folder, /*force=*/false);
    for (const std::filesystem::path& folder : changes.lost) { // no telling where in it
        if (const VfsNode* node = m_session->vfs.closestOnDisk(folder))
            lookAt(node, /*deep=*/true, /*force=*/false);
        for (const auto& extra : m_session->extras)
            if (const VfsNode* node = extra->vfs->closestOnDisk(folder))
                lookAt(node, /*deep=*/true, /*force=*/false);
    }
    startRefresh();
}

void MainWindow::refresh(const VfsNode* node)
{
    if (!m_session || !node)
        return;
    const QModelIndex index = m_model->indexForNode(node);
    m_nextRefresh->asked = index.isValid() ? m_model->data(index).toString() : toQString(node->name());
    statusBar()->showMessage(tr("Refreshing %1…").arg(m_nextRefresh->asked));
    lookAt(node, /*deep=*/true, /*force=*/true);
    startRefresh();
}

void MainWindow::refreshAfterEdit(const std::vector<std::filesystem::path>& written, const QString& select, TextEditorWindow* savedIn)
{
    if (!m_session)
        return;
    for (const std::filesystem::path& place : written)
        lookAtDisk(place, /*force=*/true);
    m_nextRefresh->afterEdit = true;
    m_nextRefresh->select = select;
    m_nextRefresh->savedIn = savedIn;
    if (m_nextRefresh->places.empty()) // nothing of it is in the tree, but a bank may show who plays its sounds
        for (PreviewWindow* window : previewWindows())
            if (window->pane()->sounds())
                window->reload();
    m_isSettling = !m_nextRefresh->places.empty(); // (places that are gone when their turn comes: startRefresh)
    startRefresh();
}

bool MainWindow::isRefreshing() const
{
    return m_refreshWatcher->isRunning() || m_found || !m_nextRefresh->places.empty();
}

// ---- 2. Looking ----------------------------------------------------------------------------------

void MainWindow::startRefresh()
{
    // All of these come back here when they are done.
    if (!m_session || m_refreshWatcher->isRunning() || m_found || m_editWatcher->isRunning())
        return;
    std::shared_ptr<RefreshJob> job = std::exchange(m_nextRefresh, std::make_shared<RefreshJob>());
    std::erase_if(job->places, [this](const RefreshJob::Place& place) { // went with the last refresh
        return !treeOf(*m_session, place.extra).contains(*place.node);
    });
    if (job->places.empty()) {
        if (job->afterEdit)
            settled();
        return;
    }
    job->session = m_session;
    m_refreshWatcher->setFuture(QtConcurrent::run([job] {
        for (RefreshJob::Place& place : job->places)
            place.found = treeOf(*job->session, place.extra).look(*place.node, job->session->content, place.deep, place.force);
        return job;
    }));
}

// ---- 3. Changing the tree ------------------------------------------------------------------------

void MainWindow::applyRefresh()
{
    if (!m_found)
        return;
    if (m_found->session != m_session) { // another game was opened meanwhile
        m_found.reset();
        startRefresh();
        return;
    }
    // Jobs in the background read the tree, and a dialog may be open for a file in it: wait until they are done.
    if (m_session->isBeingRead() || m_extractWatcher->isRunning() || m_editWatcher->isRunning()
        || QThread::currentThread()->loopLevel() > 1 || QApplication::activeModalWidget()) {
        QTimer::singleShot(200, this, &MainWindow::applyRefresh);
        return;
    }
    const std::shared_ptr<RefreshJob> job = std::exchange(m_found, nullptr);

    // Where the windows are. These pointers stay good: what leaves the tree lives on in `done`.
    std::vector<const VfsNode*> openFolders; // the open one and those around it
    for (const VfsNode* node = m_folderView->folder(); node; node = m_model->isRoot(node) ? nullptr : node->parent())
        openFolders.push_back(node);
    std::map<const PreviewWindow*, const Archive*> archives;
    for (const PreviewWindow* window : previewWindows())
        if (window->node())
            archives[window] = window->node()->archive();

    VfsUpdate done;
    QString problem;
    std::set<std::filesystem::path> unfinished;
    m_changingTree = true;
    for (RefreshJob::Place& place : job->places) {
        if (place.extra && !std::ranges::contains(m_session->extras, place.extra))
            continue; // closed meanwhile
        if (!place.found.warnings().empty() && problem.isEmpty())
            problem = toQString(place.found.warnings().front().message);
        for (const std::filesystem::path& file : place.found.unfinished())
            unfinished.insert(file);
        VfsUpdate some = treeOf(*m_session, place.extra).update(std::move(place.found), *m_model);
        done.added += some.added;
        done.removed += some.removed;
        done.changed.insert(done.changed.end(), some.changed.begin(), some.changed.end());
        std::ranges::move(some.oldNodes, std::back_inserter(done.oldNodes));
        std::ranges::move(some.oldArchives, std::back_inserter(done.oldArchives));
    }
    m_changingTree = false;

    if (!done.nothing() || !done.oldArchives.empty()) {
        m_session->content.forgetGameFiles();
        followTree(*job, done, openFolders, archives);
    }
    if (job->afterEdit)
        settled();

    if (!job->asked.isEmpty()) {
        QString text = done.nothing() ? tr("%1 is up to date").arg(job->asked) : tr("%1: %2").arg(job->asked, inWords(done));
        if (!unfinished.empty())
            text += tr("  ·  %1 is still being written by another program").arg(toQString(unfinished.begin()->filename()));
        else if (!problem.isEmpty())
            text += QStringLiteral("  ·  ") + problem;
        statusBar()->showMessage(text, 8000);
    } else if (!job->afterEdit && (done.added > 0 || done.removed > 0)) {
        statusBar()->showMessage(tr("Changed on the disk: %1").arg(inWords(done)), 5000);
    }
    if (!job->select.isEmpty())
        selectPath(job->select, /*openFile=*/false);

    // Clicks that wait to be handled may still mean what is gone. The archives nobody needs any more close now.
    m_goneNodes = std::move(done.oldNodes);
    if (!unfinished.empty()) {
        QTimer::singleShot(1500, this, [this, session = std::weak_ptr(m_session), unfinished] {
            if (!m_session || session.lock() != m_session)
                return;
            for (const std::filesystem::path& file : unfinished)
                lookAtDisk(file.parent_path(), /*force=*/false);
            startRefresh();
        });
    }
    startRefresh(); // what was noted meanwhile
}

// ---- 4. Following it -----------------------------------------------------------------------------

void MainWindow::followTree(const RefreshJob& job, const VfsUpdate& done, const std::vector<const VfsNode*>& openFolders,
                            const std::map<const PreviewWindow*, const Archive*>& archives)
{
    const auto isThere = [this](const VfsNode* node) {
        return m_session->vfs.contains(*node)
               || std::ranges::any_of(m_session->extras, [&](const auto& extra) { return extra->vfs->contains(*node); });
    };
    const auto isChanged = [&](const VfsNode* node) { return std::ranges::contains(done.changed, node); };

    // The open folder, or the closest one around it that is still there.
    if (const auto folder = std::ranges::find_if(openFolders, isThere); folder != openFolders.end()) {
        const VfsNode* inTree = treeNode();
        if (*folder != m_folderView->folder())
            showFolder(*folder);
        if (inTree != *folder && (!inTree || inTree->parent() != *folder))
            navigateTo(*folder);
        m_folderView->refresh();
    }

    for (PreviewWindow* window : previewWindows()) {
        const VfsNode* node = window->node();
        if (!node || !isThere(node)) {
            if (const VfsNode* now = findLocation(window->location()))
                window->showNode(now);
            else if (node && job.afterEdit) // taken out here, or given another name
                window->close();
            else if (node)
                window->showGone();
        } else if (!node->isReadable() || isChanged(node) || window->pane()->sounds() // (what plays them may be another now)
                   || (archives.at(window) != node->archive() && (node->isBundle() || window->pane()->needsFile()))) {
            window->reload();
        }
    }
    for (TextEditorWindow* editor : editorWindows()) {
        const VfsNode* now = findLocation(editor->location());
        if (!now || !now->isFile()) {
            if (editor->node())
                editor->rebind(nullptr, nullptr);
            continue;
        }
        const bool isBack = editor->node() != now;
        if (isBack)
            editor->rebind(m_session, now);
        if (!job.afterEdit ? isBack || isChanged(now) : isChanged(now) && editor != job.savedIn)
            editor->reload();
    }
    showSummary(/*onlyIfShown=*/true);
    updateUnreadable();
    updateBackupBanner();
    updateActions();
}

} // namespace viewer::app
