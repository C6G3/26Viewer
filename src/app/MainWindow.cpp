#include "MainWindow.hpp"

#include "AddOnWindow.hpp"
#include "BackupBanner.hpp"
#include "BusyOverlay.hpp"
#include "Exporter.hpp"
#include "FolderView.hpp"
#include "GamePickerDialog.hpp"
#include "Icons.hpp"
#include "ImportExportDialogs.hpp"
#include "QtConvert.hpp"
#include "SettingsDialog.hpp"
#include "Theme.hpp"
#include "VfsModel.hpp"
#include "HashWindow.hpp"
#include "McpWindow.hpp"
#include "MenuBar.hpp"
#include "PreviewWindow.hpp"
#include "TextureBrowser.hpp"
#include "TextEditorWindow.hpp"
#include "preview/PreviewPane.hpp"

#include "viewer/core/ContentRegistry.hpp"
#include "viewer/core/RandomAccessFile.hpp"

#include <QApplication>
#include <QClipboard>
#include <QCloseEvent>
#include <QCompleter>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDragEnterEvent>
#include <QEventLoop>
#include <QFileDialog>
#include <QFileIconProvider>
#include <QFileInfo>
#include <QHash>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QMimeData>
#include <QProcess>
#include <QProgressBar>
#include <QProgressDialog>
#include <QPushButton>
#include <QSettings>
#include <QSplitter>
#include <QStackedWidget>
#include <QStatusBar>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QTreeView>
#include <QUrl>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>

#include <utility>

namespace viewer::app {

namespace {

constexpr const char* kSupportPage = "https://patreon.com/C6g3?utm_medium=unknown&utm_source=join_link"
                                     "&utm_campaign=creatorshare_creator&utm_content=copyLink";

QString appName()
{
    return QApplication::applicationDisplayName();
}

/// The game that has archives like `file`, and whether such a file needs the game to be shown whole.
struct Owner {
    const Game* game = nullptr;
    bool usesGameFiles = false;
};

Owner ownerOf(const GameRegistry& games, const std::filesystem::path& file)
{
    for (const auto& game : games.games()) {
        ContentRegistry content;
        game->registerContent(content);
        if (const ArchiveFormat* format = content.findArchiveFormat(file))
            return {game.get(), format->usesGameFiles()};
    }
    return {};
}

/// Runs `job` on a worker thread while a small "please wait" dialog shows
/// (for re-encoding sounds and compressing textures, which take a moment).
template <typename T>
T runBusy(QWidget* parent, const QString& text, std::function<T()> job)
{
    QProgressDialog dialog(text, QString(), 0, 0, parent);
    dialog.setWindowTitle(QApplication::applicationDisplayName());
    dialog.setWindowModality(Qt::WindowModal);
    dialog.setCancelButton(nullptr);
    dialog.setMinimumDuration(400);
    QFutureWatcher<T> watcher;
    QEventLoop loop;
    QObject::connect(&watcher, &QFutureWatcher<T>::finished, &loop, &QEventLoop::quit);
    watcher.setFuture(QtConcurrent::run(std::move(job)));
    if (!watcher.isFinished())
        loop.exec();
    return watcher.result();
}

QString sizeText(std::uint64_t bytes)
{
    return QLocale().formattedDataSize(static_cast<qint64>(bytes), 1, QLocale::DataSizeTraditionalFormat);
}

/// Walks `path` ("a/b/c") down from `start`, ignoring case.
const VfsNode* walk(const VfsNode* start, const QString& path)
{
    const VfsNode* node = start;
    for (const QString& part : path.split(QLatin1Char('/'), Qt::SkipEmptyParts)) {
        const VfsNode* next = nullptr;
        for (const auto& child : node->children())
            if (toQString(child->name()).compare(part, Qt::CaseInsensitive) == 0)
                next = child.get();
        if (!next)
            return nullptr;
        node = next;
    }
    return node;
}

} // namespace

MainWindow::MainWindow(const GameRegistry& games, ThemeManager& theme, QWidget* parent)
    : QMainWindow(parent), m_games(games), m_theme(theme), m_loadWatcher(new QFutureWatcher<LoadResult>(this)),
      m_extractWatcher(new QFutureWatcher<ExtractSummary>(this)),
      m_editWatcher(new QFutureWatcher<EditResult>(this)), m_model(new VfsModel(this)),
      m_treeFilter(new VfsFilterModel(this)), m_leftStack(nullptr), m_tree(nullptr), m_placeholder(nullptr),
      m_folderView(nullptr), m_search(nullptr), m_statusLabel(new QLabel(this)), m_progress(new QProgressBar(this)),
      m_cancel(new QToolButton(this)), m_mountWatcher(new QFutureWatcher<MountResult>(this))
{
    setWindowTitle(appName());
    setWindowIcon(icons::appIcon());
    setAcceptDrops(true);
    m_treeFilter->setSourceModel(m_model);

    buildActions();
    buildUi();

    connect(m_loadWatcher, &QFutureWatcher<LoadResult>::finished, this, &MainWindow::onLoadFinished);
    connect(m_mountWatcher, &QFutureWatcher<MountResult>::finished, this, &MainWindow::onMountFinished);
    connect(m_extractWatcher, &QFutureWatcher<ExtractSummary>::finished, this, &MainWindow::onExtractFinished);
    connect(m_extractWatcher, &QFutureWatcher<ExtractSummary>::progressRangeChanged, m_progress,
            &QProgressBar::setRange);
    connect(m_extractWatcher, &QFutureWatcher<ExtractSummary>::progressValueChanged, m_progress,
            &QProgressBar::setValue);
    connect(m_extractWatcher, &QFutureWatcher<ExtractSummary>::progressTextChanged, this,
            [this](const QString& text) {
                m_statusLabel->setText((m_exporting ? tr("Exporting %1…") : tr("Extracting %1…")).arg(text));
            });
    connect(m_editWatcher, &QFutureWatcher<EditResult>::finished, this, &MainWindow::onEditFinished);
    // Which pane has focus decides what "selected" means (see selectedNodes).
    connect(qApp, &QApplication::focusChanged, this, &MainWindow::updateActions);

    QSettings settings;
    if (!restoreGeometry(settings.value("window/geometry").toByteArray()))
        resize(1280, 800);
    restoreState(settings.value("window/state").toByteArray());
    updateActions();
}

MainWindow::~MainWindow()
{
    // Windows such as the assistant's go after this, and closing one moves the focus.
    disconnect(qApp, nullptr, this, nullptr);
    for (PreviewWindow* w : previewWindows()) // top-level windows without a parent
        delete w;
    for (TextEditorWindow* w : editorWindows())
        delete w;
    m_loadWatcher->waitForFinished();
    m_mountWatcher->waitForFinished();
    m_extractWatcher->waitForFinished();
    m_editWatcher->waitForFinished();
    m_refreshWatcher->waitForFinished();
}

// ---- Construction ------------------------------------------------------------------------

void MainWindow::buildActions()
{
    using TI = QIcon::ThemeIcon;

    m_openGameAction = new QAction(icons::theme(TI::InputGaming, QStyle::SP_DirOpenIcon), tr("Open &Game…"), this);
    m_openGameAction->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_O));
    m_openGameAction->setStatusTip(tr("Choose a game and its install folder"));
    connect(m_openGameAction, &QAction::triggered, this, &MainWindow::chooseGame);

    m_openArchiveAction =
        new QAction(icons::theme(TI::DocumentOpen, QStyle::SP_DialogOpenButton), tr("Open &Archive…"), this);
    m_openArchiveAction->setShortcut(QKeySequence::Open);
    m_openArchiveAction->setStatusTip(tr("Open an archive (added alongside the open game)"));
    connect(m_openArchiveAction, &QAction::triggered, this, &MainWindow::openArchiveDialog);

    m_openFolderAction = new QAction(icons::theme(TI::FolderOpen, QStyle::SP_DirOpenIcon), tr("Open &Folder…"), this);
    m_openFolderAction->setShortcut(QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_O));
    m_openFolderAction->setStatusTip(tr("Open any folder — a mod workspace, say — alongside the open game"));
    connect(m_openFolderAction, &QAction::triggered, this, &MainWindow::openFolderDialog);

    m_extractAction =
        new QAction(icons::theme(TI::DocumentSaveAs, QStyle::SP_DialogSaveButton), tr("&Extract Selected…"), this);
    m_extractAction->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_E));
    connect(m_extractAction, &QAction::triggered, this, [this] { extract(false); });

    m_extractAllAction = new QAction(icons::theme(TI::DocumentSave, QStyle::SP_DialogSaveButton), tr("Extract A&ll…"), this);
    m_extractAllAction->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_E));
    connect(m_extractAllAction, &QAction::triggered, this, [this] { extract(true); });

    m_exportAction = new QAction(icons::theme(TI::DocumentSend, QStyle::SP_DialogSaveButton), tr("E&xport…"), this);
    m_exportAction->setShortcut(QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_E));
    m_exportAction->setStatusTip(tr("Save the selection converted for other programs: sound banks → folders of "
                                    ".wav, models → .obj, textures → .png / .dds / .jpg / .bmp"));
    connect(m_exportAction, &QAction::triggered, this, [this] { exportNodes(selectedNodes()); });

    m_importAction = new QAction(icons::theme(TI::DocumentOpen, QStyle::SP_DialogOpenButton), tr("&Import…"), this);
    m_importAction->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_I));
    m_importAction->setStatusTip(tr("Convert your files back into the selected one: a folder of .wav files into a "
                                    "sound bank, a picture into a texture. Needs Edit Mode."));
    connect(m_importAction, &QAction::triggered, this, [this] {
        if (const auto nodes = selectedNodes(); nodes.size() == 1)
            importNode(nodes.front());
    });

    m_copyPathAction = new QAction(icons::theme(TI::EditCopy, QStyle::SP_FileIcon), tr("&Copy Path"), this);
    m_copyPathAction->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_C));
    connect(m_copyPathAction, &QAction::triggered, this, [this] {
        QStringList paths;
        for (const VfsNode* n : selectedNodes())
            paths << toQString(n->virtualPath());
        QGuiApplication::clipboard()->setText(paths.join('\n'));
    });

    m_revealAction = new QAction(icons::theme(TI::FolderNew, QStyle::SP_DirIcon), tr("Show in E&xplorer"), this);
    connect(m_revealAction, &QAction::triggered, this, [this] {
        const auto nodes = selectedNodes();
        if (nodes.empty() || nodes.front()->diskPath().empty())
            return;
        const QString native = QDir::toNativeSeparators(toQString(nodes.front()->diskPath()));
#ifdef Q_OS_WIN
        QProcess::startDetached(QStringLiteral("explorer.exe"), {QStringLiteral("/select,"), native});
#else
        QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(native).absolutePath()));
#endif
    });

    m_replaceAction =
        new QAction(icons::theme(TI::DocumentRevert, QStyle::SP_BrowserReload), tr("&Replace…"), this);
    m_replaceAction->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_R));
    m_replaceAction->setStatusTip(tr("Replace the selected file with one of your own (same file type). "
                                     "You can also drag a file from Explorer onto an item. Needs Edit Mode."));
    connect(m_replaceAction, &QAction::triggered, this, &MainWindow::replaceSelected);

    m_replaceFolderAction = new QAction(icons::theme(TI::FolderOpen, QStyle::SP_DirOpenIcon),
                                        tr("Replace from &Folder…"), this);
    m_replaceFolderAction->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_R));
    m_replaceFolderAction->setStatusTip(
        tr("Replace many files at once from a folder laid out like the selected folder or archive "
           "(e.g. an extracted copy you edited). Needs Edit Mode."));
    connect(m_replaceFolderAction, &QAction::triggered, this, &MainWindow::replaceFromFolder);

    m_restoreAction = new QAction(icons::theme(TI::EditUndo, QStyle::SP_ArrowBack), tr("Restore &Original…"), this);
    m_restoreAction->setStatusTip(
        tr("Put back the original from the backup: one file inside an archive, or a whole archive / loose file"));
    connect(m_restoreAction, &QAction::triggered, this, &MainWindow::restoreOriginal);
    buildArchiveActions();

    m_editTextAction = new QAction(icons::theme(TI::DocumentProperties, QStyle::SP_FileDialogDetailedView),
                                   tr("&Edit Text…"), this);
    m_editTextAction->setShortcut(QKeySequence(Qt::Key_F4));
    m_editTextAction->setStatusTip(tr("Open the selected text file in the text editor (saving needs Edit Mode)"));
    connect(m_editTextAction, &QAction::triggered, this, [this] {
        if (const auto nodes = selectedNodes(); nodes.size() == 1)
            openTextEditor(nodes.front());
    });

    m_finishedAction = new QAction(this); // (its text says what it shows, see updateActions)
    m_finishedAction->setVisible(false);
    connect(m_finishedAction, &QAction::triggered, this, [this] { showFinished(currentPackage()); });

    m_addOnAction = new QAction(this); // (the same)
    m_addOnAction->setVisible(false);
    connect(m_addOnAction, &QAction::triggered, this, &MainWindow::useAddOn, Qt::QueuedConnection); // (it takes its own button away)

    m_editModeAction = new QAction(icons::editMode(), tr("Edit &Mode"), this);
    m_editModeAction->setCheckable(true);
    m_editModeAction->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_M));
    m_editModeAction->setStatusTip(tr("Unlock changing game files: replace, add, rename, delete, restore"));
    connect(m_editModeAction, &QAction::triggered, this, [this](bool on) { setEditMode(on); });

    m_openAction = new QAction(icons::theme(TI::DocumentOpen, QStyle::SP_DialogOpenButton), tr("&Open"), this);
    connect(m_openAction, &QAction::triggered, this, [this] {
        if (const auto nodes = selectedNodes(); nodes.size() == 1)
            activateNode(nodes.front());
    });

    m_propertiesAction = new QAction(icons::theme(TI::DocumentProperties, QStyle::SP_FileDialogInfoView),
                                     tr("P&roperties"), this);
    m_propertiesAction->setShortcut(QKeySequence(Qt::ALT | Qt::Key_Return));
    connect(m_propertiesAction, &QAction::triggered, this, [this] {
        if (const auto nodes = selectedNodes(); nodes.size() == 1)
            openPreview(nodes.front(), /*properties=*/true);
    });

    // Backspace / Alt+Left: preview → folder list → parent folder. Scoped to
    // the right-hand pane so Backspace still edits the search box.
    m_backAction = new QAction(icons::theme(TI::GoPrevious, QStyle::SP_ArrowBack), tr("&Back"), this);
    m_backAction->setShortcuts({QKeySequence(Qt::Key_Backspace), QKeySequence(QKeySequence::Back)});
    m_backAction->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    connect(m_backAction, &QAction::triggered, this, &MainWindow::goBack);
    buildRefresh();

    m_reopenAction = new QAction(tr("Reopen Last Game at &Startup"), this);
    m_reopenAction->setCheckable(true);
    m_reopenAction->setChecked(QSettings().value("session/reopenOnStartup", true).toBool());
    connect(m_reopenAction, &QAction::toggled, this,
            [](bool on) { QSettings().setValue("session/reopenOnStartup", on); });

    // Menus
    auto* bar = new MenuBar(this);
    setMenuBar(bar);
    QMenu* file = menuBar()->addMenu(tr("&File"));
    file->addAction(m_openGameAction);
    file->addAction(m_openArchiveAction);
    file->addAction(m_openFolderAction);
    m_recentMenu = file->addMenu(icons::theme(TI::DocumentOpenRecent, QStyle::SP_DirOpenIcon), tr("Open &Recent"));
    connect(m_recentMenu, &QMenu::aboutToShow, this, &MainWindow::populateRecentMenu);
    file->addSeparator();
    file->addAction(m_extractAction);
    file->addAction(m_extractAllAction);
    file->addAction(m_exportAction);
    file->addSeparator();
    file->addAction(m_reopenAction);
    file->addSeparator();
    QAction* quit = file->addAction(icons::theme(TI::ApplicationExit, QStyle::SP_DialogCloseButton), tr("E&xit"));
    quit->setShortcut(QKeySequence::Quit);
    connect(quit, &QAction::triggered, this, &QWidget::close);

    QMenu* edit = menuBar()->addMenu(tr("&Edit"));
    edit->addAction(m_editModeAction);
    edit->addSeparator();
    edit->addAction(m_replaceAction);
    edit->addAction(m_replaceFolderAction);
    edit->addAction(m_importAction);
    edit->addAction(m_editTextAction);
    edit->addAction(m_restoreAction);
    addArchiveActions(edit, /*onlyEnabled=*/false);
    edit->addSeparator();
    edit->addAction(m_copyPathAction);
    edit->addAction(m_revealAction);
    edit->addSeparator();
    QAction* find = edit->addAction(icons::theme(TI::EditFind, QStyle::SP_FileDialogContentsView), tr("&Find…"));
    find->setShortcut(QKeySequence::Find);
    connect(find, &QAction::triggered, this, [this] {
        m_search->setFocus();
        m_search->selectAll();
    });
    edit->addSeparator();
    QAction* settingsAction =
        edit->addAction(icons::theme(TI::DocumentProperties, QStyle::SP_FileDialogDetailedView), tr("&Settings…"));
    settingsAction->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_Comma));
    settingsAction->setMenuRole(QAction::PreferencesRole);
    connect(settingsAction, &QAction::triggered, this, &MainWindow::showSettings);

    auto* showFiles = new QAction(tr("Show &Files in Tree"), this);
    showFiles->setCheckable(true);
    showFiles->setChecked(QSettings().value("view/treeShowsFiles", true).toBool());
    showFiles->setStatusTip(tr("Off: the tree lists only folders and archives"));
    m_treeFilter->setContainersOnly(!showFiles->isChecked());
    connect(showFiles, &QAction::toggled, this, [this](bool on) {
        QSettings().setValue("view/treeShowsFiles", on);
        m_treeFilter->setContainersOnly(!on);
    });

    auto* goTo = new QAction(icons::theme(TI::GoNext, QStyle::SP_DirLinkIcon), tr("&Go to Path…"), this);
    goTo->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_L));
    goTo->setStatusTip(tr("Type or paste a path inside the open game or archives and jump to it"));
    connect(goTo, &QAction::triggered, this, &MainWindow::goToPath);

    QMenu* view = menuBar()->addMenu(tr("&View"));
    view->addAction(showFiles);
    view->addSeparator();
    view->addAction(goTo);
    view->addAction(m_backAction);
    view->addAction(m_finishedAction);
    view->addAction(m_propertiesAction);
    view->addSeparator();
    view->addAction(m_refreshAction);
    view->addAction(m_autoRefreshAction);
    view->addSeparator();
    QAction* expand = view->addAction(tr("&Expand All"));
    connect(expand, &QAction::triggered, this, [this] { m_tree->expandAll(); });
    QAction* collapse = view->addAction(tr("&Collapse All"));
    connect(collapse, &QAction::triggered, this, [this] { m_tree->collapseAll(); });
    view->addSeparator();
    m_theme.populateMenu(view->addMenu(tr("&Theme")));

    QMenu* tools = menuBar()->addMenu(tr("&Tools"));
    m_hashesAction = tools->addAction(icons::theme(TI::EditFind, QStyle::SP_FileDialogContentsView), tr("&Hashes…"));
    m_hashesAction->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_H));
    m_hashesAction->setStatusTip(tr("The game's names and numbers: what a text name or archive path hashes to, "
                                    "and which name a number like 0x020ba8de stands for"));
    m_hashesAction->setEnabled(false);
    connect(m_hashesAction, &QAction::triggered, this, &MainWindow::showHashes);
    m_addOnToolsAction = tools->addAction(icons::archive(), tr("Addon &Tools…"));
    m_addOnToolsAction->setStatusTip(tr("Pack and unpack add-ons, and make new ones"));
    m_addOnToolsAction->setVisible(false); // until a game is open that has add-ons
    connect(m_addOnToolsAction, &QAction::triggered, this, [this] {
        const AddOnHere here = currentAddOn();
        showAddOnTools();
        if (m_addOnWindow && here.tools && here.kind == AddOnHere::Kind::Convertible)
            m_addOnWindow->convert({here.place});
    });
    tools->addSeparator();
    QAction* mcp = tools->addAction(icons::theme(TI::NetworkWired, QStyle::SP_DriveNetIcon), tr("&AI Assistant (MCP)…"));
    mcp->setStatusTip(tr("Connect Claude, VS Code's Copilot or another AI assistant to this game"));
    connect(mcp, &QAction::triggered, this, &MainWindow::showMcp);

    QMenu* help = menuBar()->addMenu(tr("&Help"));
    QAction* about = help->addAction(icons::theme(TI::HelpAbout, QStyle::SP_MessageBoxInformation),
                                     tr("&About %1").arg(appName()));
    connect(about, &QAction::triggered, this, &MainWindow::showAbout);
    help->addAction(tr("About &Qt"), qApp, &QApplication::aboutQt);
    buildUpdates(bar);

    // At the other end of the menu bar, which gives it the height it asks for: that of the bar, to be in the middle.
    auto* corner = new QWidget(this);
    corner->setMinimumHeight(menuBar()->sizeHint().height());
    auto* support = new QToolButton(corner);
    support->setIcon(icons::support());
    support->setText(tr("Support"));
    support->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    support->setAutoRaise(true);
    support->setToolTip(tr("Support 26Viewer on Patreon"));
    connect(support, &QToolButton::clicked, this,
            [] { QDesktopServices::openUrl(QUrl(QString::fromLatin1(kSupportPage))); });
    auto* layout = new QHBoxLayout(corner);
    layout->setContentsMargins(0, 0, 6, 0);
    layout->addWidget(support, 0, Qt::AlignVCenter);
    menuBar()->setCornerWidget(corner, Qt::TopRightCorner);
}

QWidget* MainWindow::buildPlaceholder()
{
    auto* page = new QWidget(this);
    auto* title = new QLabel(tr("No game open"), page);
    QFont f = title->font();
    f.setPointSizeF(f.pointSizeF() * 1.6);
    f.setWeight(QFont::DemiBold);
    title->setFont(f);
    auto* text = new QLabel(tr("Choose a game to browse its archives, or drop an archive file here."), page);
    text->setForegroundRole(QPalette::PlaceholderText);
    text->setWordWrap(true);
    text->setAlignment(Qt::AlignCenter);

    auto* gameButton = new QPushButton(m_openGameAction->icon(), tr("Open Game…"), page);
    gameButton->setDefault(true);
    connect(gameButton, &QPushButton::clicked, m_openGameAction, &QAction::trigger);
    auto* archiveButton = new QPushButton(m_openArchiveAction->icon(), tr("Open Archive…"), page);
    connect(archiveButton, &QPushButton::clicked, m_openArchiveAction, &QAction::trigger);

    auto* buttons = new QHBoxLayout;
    buttons->addStretch();
    buttons->addWidget(gameButton);
    buttons->addWidget(archiveButton);
    buttons->addStretch();

    auto* layout = new QVBoxLayout(page);
    layout->addStretch();
    layout->addWidget(title, 0, Qt::AlignHCenter);
    layout->addWidget(text);
    layout->addSpacing(12);
    layout->addLayout(buttons);
    layout->addStretch();
    return page;
}

void MainWindow::buildUi()
{
    // Toolbar
    QToolBar* toolbar = addToolBar(tr("Main"));
    toolbar->setObjectName("mainToolbar");
    toolbar->setMovable(false);
    toolbar->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    toolbar->addAction(m_openGameAction);
    toolbar->addAction(m_openArchiveAction);
    toolbar->addAction(m_openFolderAction);
    toolbar->addSeparator();
    toolbar->addAction(m_extractAction);
    toolbar->addAction(m_extractAllAction);
    toolbar->addAction(m_exportAction);
    toolbar->addSeparator();
    toolbar->addAction(m_replaceAction);
    toolbar->addAction(m_importAction);
    auto* spacer = new QWidget(toolbar);
    spacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    toolbar->addWidget(spacer);

    // Edit Mode stands apart on the right, next to search, so its state is always obvious.
    toolbar->addAction(m_editModeAction);
    auto* gap = new QWidget(toolbar);
    gap->setFixedWidth(12);
    toolbar->addWidget(gap);

    m_search = new QLineEdit(toolbar);
    m_search->setPlaceholderText(tr("Search this folder  (Ctrl+F)"));
    m_search->setClearButtonEnabled(true);
    m_search->setMinimumWidth(260);
    m_search->addAction(icons::theme(QIcon::ThemeIcon::SystemSearch, QStyle::SP_FileDialogContentsView),
                        QLineEdit::LeadingPosition);
    toolbar->addWidget(m_search);

    // Debounced filtering keeps typing smooth on large trees.
    auto* filterTimer = new QTimer(this);
    filterTimer->setSingleShot(true);
    filterTimer->setInterval(200);
    connect(m_search, &QLineEdit::textChanged, filterTimer, qOverload<>(&QTimer::start));
    connect(filterTimer, &QTimer::timeout, this, [this] {
        m_folderView->setFilterText(m_search->text().trimmed());
        updateActions();
    });

    // Navigation tree (optionally folders and archives only: View ▸ Show Files in Tree).
    m_tree = new QTreeView(this);
    m_tree->setModel(m_treeFilter);
    m_tree->setHeaderHidden(true);
    for (int column = VfsModel::Type; column < VfsModel::ColumnCount; ++column)
        m_tree->setColumnHidden(column, true);
    m_tree->setUniformRowHeights(true);
    m_tree->setSortingEnabled(true);
    m_tree->sortByColumn(VfsModel::Name, Qt::AscendingOrder);
    m_tree->setSelectionMode(QAbstractItemView::SingleSelection);
    m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_tree, &QTreeView::customContextMenuRequested, this, &MainWindow::showTreeContextMenu);
    connect(m_tree->selectionModel(), &QItemSelectionModel::currentChanged, this, [this](const QModelIndex& index) {
        if (m_changingTree) // it moves on when its row goes; see followTree
            return;
        // A folder opens in the list; a file shows its folder with the file selected.
        const VfsNode* node = VfsModel::nodeFromIndex(m_treeFilter->mapToSource(index));
        const VfsNode* folder = node && node->isFile() ? node->parent() : node;
        if (folder != m_folderView->folder())
            m_folderView->setFolder(folder);
        if (node && node->isFile())
            m_folderView->selectNode(node);
        updateBackupBanner();
        updateActions();
    });
    connect(m_tree, &QTreeView::activated, this, [this](const QModelIndex& index) {
        if (const VfsNode* node = VfsModel::nodeFromIndex(m_treeFilter->mapToSource(index)); node && node->isReadable() && !node->isBundle())
            openPreview(node); // folders just expand on double-click
    });
    // Files dragged from Explorer onto a file in the tree replace it too.
    m_tree->setAcceptDrops(true);
    m_tree->viewport()->setAcceptDrops(true);
    m_tree->viewport()->installEventFilter(this);

    m_placeholder = buildPlaceholder();
    m_leftStack = new QStackedWidget(this);
    m_leftStack->addWidget(m_placeholder);
    m_leftStack->addWidget(m_tree);

    // Right: the open folder's contents; double-click a file to open it in a preview window.
    m_folderView = new FolderView(m_model, this);
    m_folderView->setPlaceholder(QString(), tr("Open a game or an archive to see its contents here."));
    m_folderView->restoreHeaderState(QSettings().value("window/listHeader").toByteArray());
    QTreeView* list = m_folderView->view();
    // Files dragged from Explorer onto an item replace it (see eventFilter).
    list->setAcceptDrops(true);
    list->viewport()->setAcceptDrops(true);
    list->viewport()->installEventFilter(this);
    connect(m_folderView, &FolderView::activated, this, &MainWindow::activateNode);
    connect(m_folderView, &FolderView::navigateRequested, this,
            [this](const VfsNode* folder) { navigateTo(folder, m_folderView->folder()); });
    connect(m_folderView, &FolderView::selectionChanged, this, &MainWindow::updateActions);
    connect(m_folderView, &FolderView::contextMenuRequested, this, &MainWindow::showListContextMenu);
    connect(m_folderView->banner(), &BackupBanner::backupRequested, this,
            [this] { backupNode(m_folderView->folder()); });
    m_folderView->addAction(m_backAction);
    m_folderView->addHeaderButton(m_addOnAction, /*withText=*/true);
    m_folderView->addHeaderButton(m_finishedAction, /*withText=*/true);
    m_folderView->addHeaderButton(m_refreshAction);

    auto* splitter = new QSplitter(Qt::Horizontal, this);
    splitter->setObjectName("mainSplitter");
    splitter->addWidget(m_leftStack);
    splitter->addWidget(m_folderView);
    splitter->setStretchFactor(0, 0);
    splitter->setStretchFactor(1, 1);
    splitter->setChildrenCollapsible(false);
    if (!splitter->restoreState(QSettings().value("window/browserSplitter").toByteArray()))
        splitter->setSizes({340, 1060});
    setCentralWidget(splitter);
    m_busy = new BusyOverlay(splitter);

    // Status bar
    m_progress->setMaximumWidth(220);
    m_progress->setTextVisible(false);
    m_progress->hide();
    m_cancel->setIcon(icons::theme(QIcon::ThemeIcon::ProcessStop, QStyle::SP_BrowserStop));
    m_cancel->setToolTip(tr("Cancel"));
    m_cancel->setAutoRaise(true);
    m_cancel->hide();
    connect(m_cancel, &QToolButton::clicked, this, [this] { m_extractWatcher->cancel(); });
    m_statusLabel->setTextFormat(Qt::RichText);
    m_statusLabel->setOpenExternalLinks(false);
    connect(m_statusLabel, &QLabel::linkActivated, this,
            [](const QString& link) { QDesktopServices::openUrl(QUrl(link)); });
    statusBar()->addWidget(m_statusLabel, 1);
    statusBar()->addPermanentWidget(m_progress);
    statusBar()->addPermanentWidget(m_cancel);
    m_statusLabel->setText(tr("Ready"));

    // Archives that don't open: there to be looked up, no reason to interrupt anybody at every start.
    m_unreadable = new QToolButton(this);
    m_unreadable->setIcon(icons::theme(QIcon::ThemeIcon::DialogWarning, QStyle::SP_MessageBoxWarning));
    m_unreadable->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_unreadable->setToolTip(tr("Show which ones, and where they are"));
    m_unreadable->setAutoRaise(true);
    m_unreadable->hide();
    connect(m_unreadable, &QToolButton::clicked, this, &MainWindow::showUnreadable);
    statusBar()->addPermanentWidget(m_unreadable);

    // Always-visible reminder while files can be modified.
    m_editModeBadge = new QLabel(tr("EDIT MODE"), this);
    m_editModeBadge->setStyleSheet(QStringLiteral(
        "QLabel { background: #C42B1C; color: white; font-weight: 700; border-radius: 4px; padding: 2px 8px; }"));
    m_editModeBadge->setToolTip(tr("Game files can be modified. Turn off with Edit ▸ Edit Mode (Ctrl+M)."));
    m_editModeBadge->hide();
    statusBar()->addPermanentWidget(m_editModeBadge);

}

// ---- Opening -------------------------------------------------------------------------------

bool MainWindow::chooseGame()
{
    GamePickerDialog dialog(m_games, this);
    if (dialog.exec() != QDialog::Accepted)
        return false;
    if (dialog.wantsArchive()) {
        openArchiveDialog();
        return true;
    }
    if (const Game* game = dialog.selectedGame())
        openGame(*game, dialog.installPath());
    return true;
}

void MainWindow::openPath(const QString& path)
{
    const QFileInfo info(path);
    if (info.isDir())
        openFolder(toPath(info.absoluteFilePath()));
    else if (info.isFile())
        openArchive(toPath(info.absoluteFilePath()));
    else
        QMessageBox::warning(this, appName(), tr("%1 does not exist.").arg(QDir::toNativeSeparators(path)));
}

void MainWindow::openGame(const Game& game, const std::filesystem::path& directory,
                          const std::vector<std::filesystem::path>& alongside)
{
    // Each game remembers the archives/folders opened alongside it.
    std::vector<std::filesystem::path> extras;
    for (const QString& extra : QSettings().value(extrasKey(&game)).toStringList())
        extras.push_back(toPath(extra));
    std::error_code ec;
    for (const std::filesystem::path& file : alongside)
        if (std::ranges::none_of(extras, [&](const auto& extra) { return std::filesystem::equivalent(extra, file, ec); }))
            extras.push_back(file);
    openSource(&game, directory, std::move(extras), {});
}

QString MainWindow::extrasKey(const Game* game)
{
    return game ? QStringLiteral("games/%1/extras").arg(toQString(game->info().id))
                : QStringLiteral("session/extras");
}

void MainWindow::openSource(const Game* game, const std::filesystem::path& source,
                            std::vector<std::filesystem::path> extras, const QString& select)
{
    const GameRegistry* games = &m_games;
    const QString name = game ? toQString(game->info().title) : toQString(source.filename());
    m_pendingSelect = select;
    startLoad(tr("Opening %1…").arg(name), [games, game, source, extras = std::move(extras)] {
        LoadResult result;
        std::error_code ec;
        if (game) {
            result.session = openGameSession(*game, source);
        } else if (std::filesystem::is_directory(source, ec)) {
            result.session = openFolderSession(*games, source);
        } else {
            auto session = openArchiveSession(*games, source);
            if (!session)
                return LoadResult{nullptr, toQString(session.error().message), {}};
            result.session = std::move(*session);
        }
        // Remount what was open alongside it (after a reload or at start-up).
        for (const auto& path : extras) {
            if (!std::filesystem::exists(path, ec))
                continue;
            if (auto extra = mountExtra(result.session->content, path))
                result.session->extras.push_back(std::move(*extra));
            else
                result.warnings << toQString(extra.error().message);
        }
        return result;
    });
}

void MainWindow::openArchiveDialog()
{
    QSettings settings;
    QStringList patterns;
    const auto addPatterns = [&](const ContentRegistry& content) {
        for (const auto& format : content.archiveFormats())
            for (const auto& ext : format->extensions())
                patterns << QStringLiteral("*.%1").arg(toQString(ext));
    };
    if (m_session) { // only archives the open game understands
        addPatterns(m_session->content);
    } else {
        for (const auto& g : m_games.games()) {
            ContentRegistry probe;
            g->registerContent(probe);
            addPatterns(probe);
        }
    }
    patterns.removeDuplicates();
    const QString filter = tr("Archives (%1);;All files (*)").arg(patterns.join(' '));
    const QString title = m_session ? tr("Open Archive alongside %1").arg(m_session->title()) : tr("Open Archive");
    const QString file =
        QFileDialog::getOpenFileName(this, title, settings.value("paths/lastArchiveDir").toString(), filter);
    if (file.isEmpty())
        return;
    settings.setValue("paths/lastArchiveDir", QFileInfo(file).absolutePath());
    openArchive(toPath(file));
}

void MainWindow::openFolderDialog()
{
    QSettings settings;
    const QString title = m_session ? tr("Open Folder alongside %1").arg(m_session->title()) : tr("Open Folder");
    const QString dir = QFileDialog::getExistingDirectory(this, title, settings.value("paths/lastFolderDir").toString());
    if (dir.isEmpty())
        return;
    settings.setValue("paths/lastFolderDir", dir);
    openFolder(toPath(dir));
}

void MainWindow::openArchive(const std::filesystem::path& file)
{
    if (m_loadWatcher->isRunning() || m_mountWatcher->isRunning())
        return;
    // The open game may not know this kind of file, or none is open: then look whose it is.
    const bool isKnown = m_session && m_session->content.findArchiveFormat(file);
    const Owner owner = isKnown ? Owner{} : ownerOf(m_games, file);
    if (m_session && !owner.game) {
        m_toShow = file;
        addMount(file);
        return;
    }
    const auto folder = owner.game ? toPath(knownFolder(*owner.game)) : std::filesystem::path{};
    const bool hasGame = !folder.empty() && owner.game->detectInstall(folder);
    if (m_session) {
        const QString title = toQString(owner.game->info().title);
        const QString text = tr("%1 belongs to %2, and %3 is open.\n\nClose %3 and open %4?")
                                 .arg(toQString(file.filename()), title, m_session->title(),
                                      hasGame ? title : tr("the file"));
        if (QMessageBox::question(this, appName(), text, QMessageBox::Open | QMessageBox::Cancel, QMessageBox::Open)
            != QMessageBox::Open)
            return;
    }
    m_toShow = file;
    if (hasGame && m_session)
        openGame(*owner.game, folder, {file});
    else
        openSource(nullptr, file, {}, {});
}

void MainWindow::showNewPackage()
{
    const std::filesystem::path file = std::exchange(m_toShow, {});
    const bool finished = std::exchange(m_toShowFinished, false);
    if (file.empty() || !m_session)
        return;
    std::error_code ec;
    const VfsNode* top = nullptr;
    for (const auto& extra : m_session->extras)
        if (std::filesystem::equivalent(extra->source, file, ec))
            top = extra->top;
    if (!top && std::filesystem::equivalent(m_session->source, file, ec))
        top = &m_session->top();
    if (!top || !top->isBundle())
        return;
    addRecent("archive", {}, file);
    navigateTo(top);
    m_tree->expandRecursively(m_treeFilter->mapFromSource(m_model->indexForNode(top)));
    if (finished)
        openPreview(top);
}

const VfsNode* MainWindow::currentPackage() const
{
    if (!m_session)
        return nullptr;
    const auto nodes = selectedNodes();
    if (nodes.size() == 1 && nodes.front()->isBundle())
        return nodes.front();
    const VfsNode* node = m_folderView->folder();
    while (node && !node->isBundle())
        node = node->parent();
    return node;
}

void MainWindow::showFinished(const VfsNode* package)
{
    if (!m_session || !package || m_loadWatcher->isRunning())
        return;
    const std::filesystem::path file = package->diskPath();
    const Owner owner = m_session->game || file.empty() ? Owner{} : ownerOf(m_games, file);
    if (owner.usesGameFiles) {
        const auto folder = toPath(knownFolder(*owner.game));
        if (!folder.empty() && owner.game->detectInstall(folder)) {
            std::vector<std::filesystem::path> open{m_session->source};
            open.append_range(m_session->extraSources());
            m_toShow = file;
            m_toShowFinished = true;
            openGame(*owner.game, folder, open);
            return;
        }
    }
    openPreview(package);
}

void MainWindow::openFolder(const std::filesystem::path& directory)
{
    if (const Game* game = m_games.detect(directory)) { // a game install opens as that game
        openGame(*game, directory);
        return;
    }
    if (m_session)
        addMount(directory);
    else
        openSource(nullptr, directory, {}, {});
}

// ---- Archives / folders opened alongside the game -------------------------------------------

void MainWindow::addMount(const std::filesystem::path& source)
{
    if (!m_session || m_mountWatcher->isRunning() || m_loadWatcher->isRunning())
        return;
    // Already open? Just go there.
    std::error_code ec;
    for (std::size_t i = 0; i < m_session->extras.size(); ++i) {
        if (std::filesystem::equivalent(m_session->extras[i]->source, source, ec)) {
            navigateTo(m_session->extras[i]->top);
            showNewPackage();
            return;
        }
    }
    if (std::filesystem::equivalent(m_session->source, source, ec)) {
        navigateTo(&m_session->top());
        showNewPackage();
        return;
    }

    m_statusLabel->setText(tr("Opening %1…").arg(toQString(source.filename())));
    m_progress->setRange(0, 0);
    m_progress->show();
    m_busy->start(tr("Opening %1…").arg(toQString(source.filename())));
    QApplication::setOverrideCursor(Qt::BusyCursor);
    // The job keeps the session (and so its content handlers) alive.
    m_mountWatcher->setFuture(QtConcurrent::run([session = m_session, source] {
        MountResult result;
        result.session = session.get();
        if (auto extra = mountExtra(session->content, source))
            result.extra = std::move(*extra);
        else
            result.error = toQString(extra.error().message);
        return result;
    }));
    updateActions();
}

void MainWindow::onMountFinished()
{
    m_busy->stop();
    QApplication::restoreOverrideCursor();
    m_progress->hide();
    MountResult result = m_mountWatcher->result();
    if (!result.extra) {
        m_statusLabel->setText(tr("Open failed"));
        QMessageBox::warning(this, appName(), tr("Could not open:\n%1").arg(result.error));
    } else if (m_session && m_session.get() == result.session) { // still the same session
        const Session::Extra& extra = *result.extra;
        m_session->extras.push_back(result.extra);
        m_model->appendRoot(extraRoot(extra));
        navigateTo(extra.top);
        m_tree->expand(m_treeFilter->mapFromSource(m_model->indexForNode(extra.top)));
        m_statusLabel->setText(tr("Opened %1  ·  %n file(s)", nullptr, static_cast<int>(extra.top->fileCount()))
                                   .arg(toQString(extra.source.filename())));
        rememberSession();
        std::error_code ec;
        addRecent(std::filesystem::is_directory(extra.source, ec) ? "folder" : "archive", {}, extra.source);
        updateUnreadable();
        watchFolders();
        showNewPackage();
    }
    updateActions();
}

void MainWindow::closeMount(const VfsNode* top)
{
    if (!m_session || m_editWatcher->isRunning() || m_extractWatcher->isRunning())
        return;
    const auto it = std::ranges::find_if(m_session->extras, [top](const auto& e) { return e->top == top; });
    if (it == m_session->extras.end())
        return;
    // Let go of everything that points into it before it is unmounted.
    for (PreviewWindow* w : previewWindows()) {
        if (w->node() && m_model->topOf(w->node()) == top) {
            w->setSession(nullptr); // waits for a running load
            w->close();
        }
    }
    for (TextEditorWindow* w : editorWindows())
        if (w->node() && m_model->topOf(w->node()) == top)
            w->rebind(nullptr, nullptr);
    if (m_folderView->folder() && m_model->topOf(m_folderView->folder()) == top)
        navigateTo(&m_session->top());
    m_model->removeRoot(m_model->rootRow(top));
    m_session->extras.erase(it);
    watchFolders();
    updateUnreadable();
    rememberSession();
    updateActions();
}

void MainWindow::startLoad(const QString& message, std::function<LoadResult()> job)
{
    if (m_loadWatcher->isRunning())
        return;
    m_statusLabel->setText(message);
    m_progress->setRange(0, 0); // indeterminate
    m_progress->show();
    m_busy->start(message, 100);
    QApplication::setOverrideCursor(Qt::BusyCursor);
    m_loadWatcher->setFuture(QtConcurrent::run(std::move(job)));
    updateActions();
}

void MainWindow::onLoadFinished()
{
    m_busy->stop();
    QApplication::restoreOverrideCursor();
    m_progress->hide();
    // Taken out of the future, which would keep the session (and its open files) alive after it is closed.
    const LoadResult result = m_loadWatcher->future().takeResult();
    if (!result.session) {
        m_statusLabel->setText(tr("Open failed"));
        QMessageBox::warning(this, appName(), tr("Could not open the file:\n%1").arg(result.error));
        updateActions();
        return;
    }
    setSession(result.session);
    QStringList lines = result.warnings;
    lines.removeIf([this](const QString& line) { return m_shownWarnings.contains(line); });
    m_shownWarnings << lines;
    if (!lines.isEmpty()) {
        QMessageBox::warning(this, appName(),
                             tr("Some archives could not be opened:\n\n%1").arg(lines.mid(0, 15).join('\n')));
    }
    showNewPackage();
}

QStringList MainWindow::unreadableArchives() const
{
    QStringList lines;
    const auto add = [&](const Vfs& vfs) {
        for (const std::string& why : vfs.unreadableArchives())
            lines << toQString(why);
    };
    if (m_session) {
        add(m_session->vfs);
        for (const auto& extra : m_session->extras)
            add(*extra->vfs);
    }
    return lines;
}

void MainWindow::updateUnreadable()
{
    const auto count = static_cast<int>(unreadableArchives().size());
    m_unreadable->setText(tr("%n archive(s) can't be opened", nullptr, count));
    m_unreadable->setVisible(count > 0);
}

void MainWindow::showUnreadable()
{
    constexpr qsizetype kMost = 25;
    const QStringList lines = unreadableArchives();
    QString text = lines.mid(0, kMost).join(QStringLiteral("\n\n"));
    if (lines.size() > kMost)
        text += tr("\n\n… and %n more", nullptr, static_cast<int>(lines.size() - kMost));
    QMessageBox::information(this, appName(),
                             tr("These files are called like archives, but can't be opened as one. They are shown as "
                                "plain files; nothing else is affected.\n\n%1")
                                 .arg(text));
}

void MainWindow::setSession(std::shared_ptr<Session> session)
{
    // Preview windows let go of the old session's files first (they may be
    // about to be restored or rewritten), then follow their file into the new one.
    for (PreviewWindow* w : previewWindows())
        w->setSession(nullptr);
    for (TextEditorWindow* w : editorWindows())
        w->rebind(nullptr, nullptr);
    m_model->setRoots({}, nullptr);
    m_session = std::move(session);
    forgetRefresh();
    watchFolders();
    if (m_hashWindow)
        m_hashWindow->setSession(m_session);
    if (m_hashesAction)
        m_hashesAction->setEnabled(m_session && m_session->content.hashTool());
    if (m_mcpWindow)
        m_mcpWindow->setSession(m_session);
    if (m_addOnWindow)
        m_addOnWindow->setSession(m_session);
    if (m_addOnToolsAction)
        m_addOnToolsAction->setVisible(AddOnWindow::gameOf(m_games, m_session.get()) != nullptr);
    if (m_session) {
        std::vector<VfsModel::Root> roots{mainRoot(*m_session)};
        for (const auto& extra : m_session->extras)
            roots.push_back(extraRoot(*extra));
        m_model->setRoots(std::move(roots), &m_session->content);
        for (PreviewWindow* w : previewWindows()) {
            if (const VfsNode* node = findLocation(w->location())) {
                w->setSession(m_session);
                w->showNode(node);
                w->setLocation(locationOf(node));
            } else {
                w->close(); // the file is gone (or another game was opened)
            }
        }
        // Editors keep their text either way; Save needs the file to still be there.
        for (TextEditorWindow* w : editorWindows())
            w->rebind(m_session, findLocation(w->location()));
        m_leftStack->setCurrentWidget(m_tree);
        m_tree->expand(m_treeFilter->index(0, 0)); // the game's top level
        m_tree->setCurrentIndex(m_treeFilter->index(0, 0));
        setWindowTitle(QStringLiteral("%1 — %2").arg(m_session->title(), appName()));
        showSummary();
        rememberSession();
        if (!m_pendingSelect.isEmpty()) {
            selectPath(m_pendingSelect, /*openFile=*/false);
            m_pendingSelect.clear();
        }
    } else {
        m_leftStack->setCurrentWidget(m_placeholder);
        setWindowTitle(appName());
        m_statusLabel->setText(tr("Ready"));
    }
    updateUnreadable();
    updateBackupBanner();
    updateActions();
    emit sessionChanged();
}

void MainWindow::showSummary(bool onlyIfShown)
{
    if (!m_session || (onlyIfShown && m_statusLabel->text() != m_summary))
        return;
    const Vfs& vfs = m_session->vfs;
    m_summary = tr("%1  ·  %n archive(s)", nullptr, static_cast<int>(vfs.archiveCount())).arg(m_session->title())
                + tr("  ·  %n file(s)", nullptr, static_cast<int>(vfs.root().fileCount()))
                + QStringLiteral("  ·  %1").arg(sizeText(vfs.root().size()));
    m_statusLabel->setText(m_summary);
}

QString MainWindow::locationOf(const VfsNode* node) const
{
    if (!m_session || !node)
        return {};
    // Inside the main mount: just the virtual path. Inside an extra mount:
    // "<its source on disk>|<virtual path>" ('|' can't occur in Windows paths).
    const VfsNode* top = m_model->topOf(node);
    for (const auto& extra : m_session->extras)
        if (extra->top == top)
            return toQString(extra->source) + QLatin1Char('|') + toQString(node->virtualPath());
    return toQString(node->virtualPath());
}

const VfsNode* MainWindow::findLocation(const QString& location) const
{
    if (!m_session)
        return nullptr;
    const qsizetype bar = location.indexOf(QLatin1Char('|'));
    if (bar < 0)
        return walk(&m_session->vfs.root(), location);
    const auto source = toPath(location.left(bar));
    for (const auto& extra : m_session->extras)
        if (extra->source == source)
            return walk(&extra->vfs->root(), location.mid(bar + 1));
    return nullptr;
}

void MainWindow::showForScreenshot(const QString& name)
{
    if (name == "goto") {
        goToPath();
    } else if (name == "finished") {
        showFinished(currentPackage());
    } else if (name == "recent") {
        populateRecentMenu();
        m_recentMenu->popup(mapToGlobal(QPoint(40, 40)));
    } else if (name == "settings") {
        showSettings();
    } else if (name == "games") {
        chooseGame();
    } else if (name == "hashes") {
        showHashes();
        m_hashWindow->search(QStringLiteral("Viper ACR"));
    } else if (name == "mcp") {
        showMcp();
        m_mcpWindow->test();
    } else if (name == "updates") {
        showUpdates();
    } else if (name.startsWith(QLatin1String("addons"))) { // addons, addons1, addons2, addons3: its pages; addons1=<folder>; addons3=<path>,#1db6ff,:studio,silhouette
        showAddOnTools();
        if (!m_addOnWindow)
            return;
        const int page = name.mid(6).section(QLatin1Char('='), 0, 0).toInt();
        m_addOnWindow->showPage(page);
        if (const QString which = name.section(QLatin1Char('='), 1); page == 1 && !which.isEmpty())
            m_addOnWindow->convert({toPath(which)});
        else if (!which.isEmpty())
            m_addOnWindow->showInShowroom(toPath(which.section(QLatin1Char(','), 0, 0)), which.section(QLatin1Char(','), 1, 1), which.section(QLatin1Char(','), 2, 2),
                                          which.section(QLatin1Char(','), 3) == "silhouette" ? PortraitKind::Silhouette : PortraitKind::Photo);
    }
}

MainWindow::AddOnHere MainWindow::currentAddOn() const
{
    if (!m_session)
        return {};
    std::vector<const AddOnTools*> known;
    for (const auto& game : m_games.games())
        if (const AddOnTools* tools = game->addOnTools(); tools && (!m_session->game || m_session->game == game.get()))
            known.push_back(tools);
    if (known.empty())
        return {};
    const auto placeOf = [this](const VfsNode& node) {
        if (node.kind() == VfsNode::Kind::Archive)
            return node.isNestedArchive() ? std::filesystem::path() : node.diskPath();
        if (const auto place = m_session->vfs.folderOnDisk(node); !place.empty())
            return place;
        for (const auto& extra : m_session->extras)
            if (const auto place = extra->vfs->folderOnDisk(node); !place.empty())
                return place;
        return std::filesystem::path();
    };
    const auto nodes = selectedNodes();
    for (const VfsNode* node = nodes.size() == 1 ? nodes.front() : m_folderView->folder(); node; node = node->parent()) {
        if (!node->isContainer())
            continue;
        std::vector<std::string> names;
        for (const auto& child : node->children())
            names.push_back(child->name());
        for (const AddOnTools* tools : known) {
            const bool isConvertible = node->isBundle() && std::ranges::contains(tools->convertible(), extensionOf(node->diskPath()));
            if (!isConvertible && !tools->isAddOn(names))
                continue;
            if (const auto place = placeOf(*node); !place.empty())
                return {tools, place, isConvertible ? AddOnHere::Kind::Convertible
                                      : node->kind() == VfsNode::Kind::Archive ? AddOnHere::Kind::File : AddOnHere::Kind::Folder};
        }
    }
    return {};
}

void MainWindow::useAddOn()
{
    const AddOnHere here = currentAddOn();
    if (!here.tools || m_loadWatcher->isRunning())
        return;
    if (here.kind == AddOnHere::Kind::Convertible) {
        showAddOnTools();
        m_addOnWindow->convert({here.place});
        return;
    }
    const auto session = m_session;
    const auto result = changeAddOn(this, *here.tools, session->game ? session->source : std::filesystem::path(), here.place);
    if (!result || session != m_session)
        return;
    lookAtDisk(here.place, /*force=*/true);
    showAddOn(result->path);
    statusBar()->showMessage(tr("%1 is ready").arg(toQString(result->path.filename())), 8000);
    if (!result->notes.empty()) {
        QString text = tr("%1 is ready.").arg(toQString(result->path.filename()));
        for (const std::string& note : result->notes)
            text += QStringLiteral("\n\n") + toQString(note) + QLatin1Char('.');
        QMessageBox::information(this, appName(), text);
    }
}

void MainWindow::showAddOnTools()
{
    if (!AddOnWindow::gameOf(m_games, m_session.get()))
        return;
    if (!m_addOnWindow) {
        m_addOnWindow = new AddOnWindow(m_games, this);
        connect(m_addOnWindow, &AddOnWindow::changed, this, [this](const std::filesystem::path& path, const std::filesystem::path& from) {
            refreshAfterEdit(from.empty() ? std::vector{path} : std::vector{path, from}, {}, nullptr);
        });
        connect(m_addOnWindow, &AddOnWindow::showRequested, this, [this](const std::filesystem::path& path) {
            showAddOn(path);
            activateWindow();
        });
        m_addOnWindow->setSession(m_session);
    }
    m_addOnWindow->show();
    m_addOnWindow->raise();
    m_addOnWindow->activateWindow();
}

void MainWindow::showAddOn(const std::filesystem::path& path)
{
    if (!m_session)
        return;
    std::error_code ec;
    const auto inside = [&](const std::filesystem::path& folder) {
        const auto relative = folder.empty() ? std::filesystem::path() : std::filesystem::relative(path, folder, ec);
        return relative.empty() || *relative.begin() == ".." || *relative.begin() == "." ? QString() : toQString(std::filesystem::path(relative.generic_u8string()));
    };
    if (const QString place = inside(m_session->vfs.directory()); !place.isEmpty()) {
        refreshAfterEdit({path}, place, nullptr);
        return;
    }
    for (const auto& extra : m_session->extras)
        if (const QString place = inside(extra->vfs->directory()); !place.isEmpty()) {
            refreshAfterEdit({path}, toQString(extra->source) + QLatin1Char('|') + place, nullptr);
            return;
        }
    openPath(toQString(path)); // it lies next to what is open
}

void MainWindow::showHashes()
{
    if (!m_hashWindow) {
        m_hashWindow = new HashWindow(this);
        m_hashWindow->setSession(m_session);
    }
    m_hashWindow->show();
    m_hashWindow->raise();
    m_hashWindow->activateWindow();
}

void MainWindow::showMcp()
{
    if (!m_mcpWindow) {
        m_mcpWindow = new McpWindow(this);
        m_mcpWindow->setSession(m_session);
    }
    m_mcpWindow->show();
    m_mcpWindow->raise();
    m_mcpWindow->activateWindow();
}

void MainWindow::showSettings()
{
    SettingsDialog dialog(m_theme, this);
    if (dialog.exec() == QDialog::Accepted)
        m_reopenAction->setChecked(QSettings().value("session/reopenOnStartup", true).toBool());
}

void MainWindow::goToPath()
{
    if (!m_session)
        return;
    // Every path, as typed: the main mount's virtual paths, then the extra
    // mounts' under their own names ("mymod.pak/models/…").
    QStringList paths;
    QHash<QString, QString> locations; // lower-case path as shown → location for selectPath
    const auto collect = [&](const VfsNode& root, const QString& prefix, const QString& source) {
        std::vector<const VfsNode*> stack{&root};
        while (!stack.empty()) {
            const VfsNode* node = stack.back();
            stack.pop_back();
            for (const auto& child : node->children())
                stack.push_back(child.get());
            if (node == &root)
                continue;
            const QString path = toQString(node->virtualPath());
            const QString shown = prefix.isEmpty() ? path : prefix + QLatin1Char('/') + path;
            paths << shown;
            locations.insert(shown.toLower(), source.isEmpty() ? path : source + QLatin1Char('|') + path);
        }
    };
    collect(m_session->vfs.root(), {}, {});
    for (const auto& extra : m_session->extras)
        collect(extra->vfs->root(), toQString(extra->source.filename()), toQString(extra->source));
    paths.sort(Qt::CaseInsensitive);

    QDialog dialog(this);
    dialog.setWindowTitle(tr("Go to Path"));
    auto* layout = new QVBoxLayout(&dialog);
    auto* hint = new QLabel(tr("A folder or file inside %1 — a path from Copy Path, typed or pasted:")
                                .arg(m_session->title()),
                            &dialog);
    hint->setWordWrap(true);
    auto* line = new QLineEdit(&dialog);
    line->setClearButtonEnabled(true);
    line->setMinimumWidth(520);
    if (const VfsNode* here = m_folderView->folder())
        line->setText(toQString(here->virtualPath()));
    line->selectAll();
    auto* completer = new QCompleter(paths, line);
    completer->setCaseSensitivity(Qt::CaseInsensitive);
    completer->setFilterMode(Qt::MatchContains);
    completer->setMaxVisibleItems(14);
    line->setCompleter(completer);
    auto* problem = new QLabel(&dialog);
    problem->setStyleSheet(QStringLiteral("color: palette(link)"));
    problem->hide();
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    buttons->button(QDialogButtonBox::Ok)->setText(tr("Go"));
    layout->addWidget(hint);
    layout->addWidget(line);
    layout->addWidget(problem);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        // Backslashes, quotes and a full disk path into the game folder are fine.
        QString path = line->text().trimmed();
        if (path.size() >= 2 && path.startsWith(QLatin1Char('"')) && path.endsWith(QLatin1Char('"')))
            path = path.mid(1, path.size() - 2);
        path = QDir::fromNativeSeparators(path);
        const QString base = QDir::fromNativeSeparators(toQString(m_session->source));
        if (path.startsWith(base + QLatin1Char('/'), Qt::CaseInsensitive))
            path = path.mid(base.size() + 1);
        while (path.endsWith(QLatin1Char('/')))
            path.chop(1);
        while (path.startsWith(QLatin1Char('/')))
            path.remove(0, 1);
        const QString location = locations.value(path.toLower(), path);
        if (selectPath(location)) {
            dialog.accept();
            return;
        }
        problem->setText(tr("Nothing is at “%1”.").arg(path));
        problem->show();
    });
    dialog.exec();
}

bool MainWindow::selectPath(const QString& location, bool openFile)
{
    const VfsNode* node = findLocation(location);
    if (!node)
        return false;
    if (!node->isReadable() || node->isBundle()) {
        navigateTo(node);
        return true;
    }
    navigateTo(node->parent());
    m_folderView->selectNode(node);
    if (openFile)
        openPreview(node);
    return true;
}

// ---- Browsing ----------------------------------------------------------------------------------

const VfsNode* MainWindow::treeNode() const
{
    return VfsModel::nodeFromIndex(m_treeFilter->mapToSource(m_tree->currentIndex()));
}

void MainWindow::navigateTo(const VfsNode* folder, const VfsNode* reveal)
{
    const QModelIndex index = m_treeFilter->mapFromSource(m_model->indexForNode(folder));
    if (!index.isValid())
        return;
    m_tree->setCurrentIndex(index); // updates the list (see buildUi)
    m_tree->scrollTo(index);        // also expands the tree down to it

    // Coming back up: highlight the child we came from, like Explorer does.
    while (reveal && reveal->parent() != folder)
        reveal = reveal->parent();
    if (reveal)
        m_folderView->selectNode(reveal);
}

void MainWindow::activateNode(const VfsNode* node)
{
    if (!node)
        return;
    if (node->isReadable() && !node->isBundle())
        openPreview(node);
    else
        navigateTo(node);
}

std::vector<PreviewWindow*> MainWindow::previewWindows() const
{
    std::vector<PreviewWindow*> windows;
    for (const auto& w : m_previews)
        if (w)
            windows.push_back(w);
    return windows;
}

PreviewWindow* MainWindow::openPreview(const VfsNode* node, bool properties)
{
    if (!node || !m_session)
        return nullptr;

    // One window per file: bring an open one to the front.
    for (PreviewWindow* w : previewWindows()) {
        if (w->node() == node) {
            if (properties)
                w->showNode(node, true);
            if (w->isMinimized())
                w->showNormal();
            w->raise();
            w->activateWindow();
            return w;
        }
    }

    // A top-level window of its own (own taskbar button, can go on another monitor).
    auto* w = new PreviewWindow();
    std::erase_if(m_previews, [](const QPointer<PreviewWindow>& p) { return p.isNull(); });
    if (!m_previews.empty()) // cascade from the newest window
        w->move(m_previews.back()->pos() + QPoint(32, 32));
    m_previews.emplace_back(w);
    if (m_offscreen)
        w->setAttribute(Qt::WA_DontShowOnScreen);

    w->setSession(m_session);
    w->setImportCheck(
        [this](const VfsNode* n) { return m_session && n && importKind(*m_session, *n) != ImportKind::None; });
    w->setEditMode(m_editMode);
    w->showNode(node, properties);
    w->setLocation(locationOf(node));
    w->setDropCheck([this, w](const QString& file) { return replaceRefusal(w->node(), file); });
    connect(w, &PreviewWindow::replaceRequested, this, [this, w](const QString& file) {
        if (file.isEmpty())
            replaceWithDialog(w->node(), w);
        else
            replaceNode(w->node(), file, w);
    });
    connect(w, &PreviewWindow::extractRequested, this, [this, w] {
        if (const VfsNode* n = w->node())
            extractNodes({n});
    });
    connect(w, &PreviewWindow::revealRequested, this, [this, w] {
        if (selectPath(w->location(), /*openFile=*/false)) {
            raise();
            activateWindow();
        }
    });
    connect(w, &PreviewWindow::backupRequested, this, [this, w] { backupNode(w->node()); });
    connect(w, &PreviewWindow::editRequested, this, [this, w] { openTextEditor(w->node()); });
    connect(w, &PreviewWindow::exportRequested, this, [this, w] {
        if (const VfsNode* n = w->node())
            exportNodes({n}, w);
    });
    connect(w, &PreviewWindow::importRequested, this, [this, w] { importNode(w->node(), w); });
    connect(w, &PreviewWindow::hashesRequested, this, &MainWindow::showHashes);
    connect(w, &PreviewWindow::fileRequested, this, [this](const VfsNode* n) { openPreview(n); });
    connect(w, &PreviewWindow::refreshRequested, this, [this, w] { refresh(w->node() ? w->node() : m_folderView->folder()); });
    connect(w, &PreviewWindow::replaceSoundRequested, this, [this, w](int index) { replaceSound(w, index); });
    connect(w, &PreviewWindow::replaceTextureRequested, this,
            [this, w](int index, const QString& file) { replaceTexture(w, index, file); });
    connect(w, &PreviewWindow::importTexturesRequested, this, [this, w](const QStringList& files) {
        importTextures(w->node(), w->textureBrowser() ? static_cast<QWidget*>(w->textureBrowser()) : w, files);
    });
    connect(w, &PreviewWindow::renameTextureRequested, this, [this, w](int index, const QString& name) {
        changeTextures(w, tr("A texture gets the name %1").arg(name),
                       [index, name = name.toStdString()](const Session& session, const VfsNode& file) {
                           return planDictionaryRename(session, file, static_cast<std::size_t>(index), name);
                       });
    });
    connect(w, &PreviewWindow::removeTexturesRequested, this, [this, w](const QList<int>& indices) {
        changeTextures(w, {}, [indices = std::vector<int>(indices.begin(), indices.end())](const Session& session,
                                                                                           const VfsNode& file) {
            return planDictionaryRemove(session, file, indices);
        });
    });

    updateBackupBanner();
    w->show();
    emit previewOpened(w);
    return w;
}

// ---- Text editor ------------------------------------------------------------------------------

std::vector<TextEditorWindow*> MainWindow::editorWindows() const
{
    std::vector<TextEditorWindow*> windows;
    for (const auto& w : m_editors)
        if (w)
            windows.push_back(w);
    return windows;
}

bool MainWindow::isEditableText(const VfsNode* node, bool sniff) const
{
    if (!m_session || !node || !node->isFile() || !Vfs::lockReason(*node).empty())
        return false;
    const FileCategory category = m_session->content.fileTypes().lookup(node->name()).category;
    if (category == FileCategory::Text)
        return true;
    if ((category != FileCategory::Unknown && category != FileCategory::Data) || node->size() > (16u << 20))
        return false;
    // Binary data a decompiler can compile back (game tables) is edited as its text.
    const auto head = m_session->vfs.read(*node, 4096);
    if (!head || head->empty())
        return false;
    if (const TextDecompiler* d = m_session->content.findDecompiler(extensionOf(node->name()), *head))
        return d->canRecompile();
    // Unknown types may still be text (configs with odd extensions): peek at the start.
    return sniff && looksLikeText(*head);
}

void MainWindow::openTextEditor(const VfsNode* node)
{
    if (!node || !m_session)
        return;
    const QString location = locationOf(node);
    for (TextEditorWindow* w : editorWindows()) {
        if (w->location() == location) {
            if (w->isMinimized())
                w->showNormal();
            w->raise();
            w->activateWindow();
            return;
        }
    }

    auto* w = new TextEditorWindow();
    if (const QString error = w->open(m_session, node, location); !error.isEmpty()) {
        delete w;
        QMessageBox::information(QApplication::activeWindow(), tr("Edit Text"), error);
        return;
    }
    std::erase_if(m_editors, [](const QPointer<TextEditorWindow>& p) { return p.isNull(); });
    m_editors.emplace_back(w);
    if (m_offscreen)
        w->setAttribute(Qt::WA_DontShowOnScreen);
    connect(w, &TextEditorWindow::saveRequested, this,
            [this, w](const QByteArray& bytes) { saveEditedText(w, bytes); });
    connect(w, &TextEditorWindow::revealRequested, this, [this, w] {
        if (selectPath(w->location(), /*openFile=*/false)) {
            raise();
            activateWindow();
        }
    });
    w->show();
    emit editorOpened(w);
}

void MainWindow::saveEditedText(TextEditorWindow* editor, const QByteArray& bytes)
{
    const VfsNode* node = editor->node();
    if (!m_session || !node || m_editWatcher->isRunning() || m_loadWatcher->isRunning()) {
        QMessageBox::information(editor, tr("Save"), tr("26Viewer is busy — try saving again in a moment."));
        editor->saveFinished(false);
        return;
    }
    if (!m_editMode) {
        // Saving writes into the game's files, which only Edit Mode allows.
        setEditMode(true);
        if (!m_editMode) {
            editor->saveFinished(false);
            return;
        }
    }
    ByteBuffer contents(static_cast<std::size_t>(bytes.size()));
    std::memcpy(contents.data(), bytes.constData(), contents.size());
    auto plan = planReplaceData(*m_session, *node, std::move(contents), tr("your edited text"));
    if (!plan) {
        QMessageBox::warning(editor, tr("Save"), toQString(plan.error().message));
        editor->saveFinished(false);
        return;
    }
    if (!confirmAndReplace(std::move(*plan), /*edited=*/true, editor)) {
        editor->saveFinished(false);
        return;
    }
    m_savingEditor = editor;
}

void MainWindow::goBack()
{
    if (const VfsNode* folder = m_folderView->folder(); folder && !m_model->isRoot(folder))
        navigateTo(folder->parent(), folder);
}

// ---- Remembering the last session -------------------------------------------------------------
// Stored in the settings INI (%APPDATA%/26Viewer/26Viewer.ini) under [session].

void MainWindow::rememberSession() const
{
    if (!m_session || !m_rememberSession)
        return;
    QSettings settings;
    std::error_code ec;
    const bool folder = std::filesystem::is_directory(m_session->source, ec);
    settings.setValue("session/kind", m_session->game ? "game" : folder ? "folder" : "archive");
    settings.setValue("session/game", m_session->game ? toQString(m_session->game->info().id) : QString());
    settings.setValue("session/path", toQString(m_session->source));
    QStringList extras;
    for (const auto& path : m_session->extraSources())
        extras << toQString(path);
    settings.setValue(extrasKey(m_session->game), extras);
    addRecent(m_session->game ? "game" : folder ? "folder" : "archive",
              m_session->game ? toQString(m_session->game->info().id) : QString(), m_session->source);
}

namespace {

constexpr int kRecentCount = 10;

/// One remembered entry: "kind|game id|path" (kind: game, archive or folder).
struct RecentEntry {
    QString kind, gameId, path;

    static std::optional<RecentEntry> parse(const QString& text)
    {
        const QStringList parts = text.split(QLatin1Char('|'));
        if (parts.size() != 3 || parts[2].isEmpty())
            return std::nullopt;
        return RecentEntry{parts[0], parts[1], parts[2]};
    }
    [[nodiscard]] QString text() const { return kind + QLatin1Char('|') + gameId + QLatin1Char('|') + path; }
};

} // namespace

void MainWindow::addRecent(const QString& kind, const QString& gameId, const std::filesystem::path& path) const
{
    if (!m_rememberSession)
        return;
    QSettings settings;
    const RecentEntry entry{kind, gameId, QDir::cleanPath(toQString(path))};
    QStringList list = settings.value("recent/items").toStringList();
    list.removeIf([&](const QString& item) {
        const auto e = RecentEntry::parse(item);
        return !e || QDir::cleanPath(e->path).compare(entry.path, Qt::CaseInsensitive) == 0;
    });
    list.prepend(entry.text());
    while (list.size() > kRecentCount)
        list.removeLast();
    settings.setValue("recent/items", list);
}

void MainWindow::populateRecentMenu()
{
    m_recentMenu->clear();
    const QStringList list = QSettings().value("recent/items").toStringList();
    int number = 0;
    for (const QString& item : list) {
        const auto entry = RecentEntry::parse(item);
        if (!entry)
            continue;
        const Game* game = entry->kind == "game" ? m_games.find(entry->gameId.toStdString()) : nullptr;
        if (entry->kind == "game" && !game)
            continue;
        const QString name = game ? toQString(game->info().title) : QFileInfo(entry->path).fileName();
        const QString where = QDir::toNativeSeparators(entry->path);
        // "&1  Blur — F:/Games/BLUR": numbered for the keyboard (&& shows a literal &).
        QString label = name == where ? name : tr("%1 — %2").arg(name, where);
        label.replace(QLatin1Char('&'), QStringLiteral("&&"));
        QAction* action = m_recentMenu->addAction(++number < 10 ? QStringLiteral("&%1  %2").arg(number).arg(label)
                                                                : label);
        action->setEnabled(QFileInfo::exists(entry->path));
        if (!action->isEnabled())
            action->setToolTip(tr("Not found"));
        connect(action, &QAction::triggered, this, [this, game, path = entry->path] {
            if (game)
                openGame(*game, toPath(path));
            else
                openPath(path);
        });
    }
    if (m_recentMenu->isEmpty()) {
        m_recentMenu->addAction(tr("(nothing yet)"))->setEnabled(false);
        return;
    }
    m_recentMenu->addSeparator();
    connect(m_recentMenu->addAction(tr("&Clear Recent")), &QAction::triggered, this,
            [] { QSettings().remove("recent/items"); });
}

bool MainWindow::reopenLastSession()
{
    QSettings settings;
    if (!settings.value("session/reopenOnStartup", true).toBool())
        return false;
    const QString kind = settings.value("session/kind").toString();
    const QString path = settings.value("session/path").toString();
    if (path.isEmpty() || !QFileInfo::exists(path))
        return false;

    const Game* game = nullptr;
    if (kind == "game") {
        game = m_games.find(settings.value("session/game").toString().toStdString());
        if (!game)
            return false;
    } else if (kind != "archive" && kind != "folder") {
        return false;
    }
    std::vector<std::filesystem::path> extras;
    for (const QString& extra : settings.value(extrasKey(game)).toStringList())
        extras.push_back(toPath(extra));
    openSource(game, toPath(path), std::move(extras), settings.value("session/selection").toString());
    return true;
}

// ---- Edit Mode & backups ----------------------------------------------------------------------

void MainWindow::setEditMode(bool on, bool confirm)
{
    if (on && !m_editMode && confirm) {
        QMessageBox box(QMessageBox::Warning, tr("Enable Edit Mode?"),
                        tr("<b>Edit Mode lets 26Viewer change your game files on disk.</b><br><br>"
                           "Replacing a file rewrites the archive it lives in. A broken or incompatible "
                           "file can stop the game from loading, and without a backup the change can't "
                           "be undone.<br><br>"
                           "Archives without a backup are marked with a red banner — use "
                           "<b>Back Up Now</b> before editing them."),
                        QMessageBox::Cancel, this);
        QPushButton* enable = box.addButton(tr("Enable Edit Mode"), QMessageBox::AcceptRole);
        box.setDefaultButton(QMessageBox::Cancel);
        box.exec();
        on = box.clickedButton() == enable;
    }
    m_editMode = on;
    m_editModeAction->setChecked(on); // keeps the toggle in sync if the user cancelled
    m_editModeBadge->setVisible(on);
    if (isVisible()) // the status bar can't overlay messages before the window is shown
        statusBar()->showMessage(on ? tr("Edit Mode on — game files can be modified")
                                    : tr("Edit Mode off — game files are read-only"),
                                 5000);
    for (PreviewWindow* w : previewWindows())
        w->setEditMode(on);
    updateBackupBanner();
    updateActions();
}

void MainWindow::updateBackupBanner()
{
    // Only in Edit Mode, and only for things that can actually be backed up.
    const auto noticeFor = [this](const VfsNode* node) -> EditNotice {
        const auto target = node && m_session && m_editMode ? backupTarget(*node) : std::filesystem::path{};
        if (target.empty())
            return {};
        if (const QString lock = toQString(Vfs::lockReason(*node)); !lock.isEmpty())
            return {.notBackedUp = {}, .locked = lock};
        return {.notBackedUp = hasBackup(*m_session, *node) ? QString() : toQString(target.filename()), .locked = {}};
    };
    m_folderView->banner()->setNotice(noticeFor(m_folderView->folder()));
    for (PreviewWindow* w : previewWindows())
        w->setEditNotice(noticeFor(w->node()));
}

void MainWindow::backupNode(const VfsNode* node)
{
    if (!node || !m_session || m_editWatcher->isRunning())
        return;
    const auto target = backupTarget(*node);
    if (target.empty() || hasBackup(*m_session, *node))
        return;
    m_folderView->banner()->setInProgress(true);
    for (PreviewWindow* w : previewWindows())
        w->setBackupInProgress(true);
    startEdit(tr("Backing up %1…").arg(toQString(target.filename())), {},
              startBackup(target, m_session->vfs.backupRoot()));
}

// ---- Replacing assets -------------------------------------------------------------------------

void MainWindow::replaceSelected()
{
    if (const auto nodes = selectedNodes(); nodes.size() == 1)
        replaceWithDialog(nodes.front(), this);
}

const VfsNode* MainWindow::batchTarget() const
{
    if (!m_session)
        return nullptr;
    const auto nodes = selectedNodes();
    if (nodes.size() == 1 && !nodes.front()->isFile())
        return nodes.front();
    return m_folderView->folder();
}

void MainWindow::replaceFromFolder()
{
    const VfsNode* target = batchTarget();
    if (!target || !m_editMode || m_editWatcher->isRunning() || m_loadWatcher->isRunning())
        return;
    const QString targetName = target == &m_session->vfs.root() ? m_session->title() : toQString(target->name());
    QSettings settings;
    const QString folder = QFileDialog::getExistingDirectory(
        this, tr("Replace files in %1 from the folder").arg(targetName), settings.value("paths/lastReplaceDir").toString());
    if (folder.isEmpty())
        return;
    settings.setValue("paths/lastReplaceDir", folder);

    BatchReplace batch = planBatchReplace(*target, toPath(folder));
    const QString shownFolder = QDir::toNativeSeparators(folder).toHtmlEscaped();
    for (const auto& item : batch.items)
        if (!settleOriginal(item.node, this)) // asked once per archive
            return;
    if (batch.items.empty()) {
        QMessageBox::information(
            this, tr("Replace from Folder"),
            tr("No file in <b>%1</b> matches a file in <b>%2</b>.<br><br>Lay the folder out like %2: "
               "the same sub-folders and file names (e.g. extract the files, edit them, then pick the "
               "folder they were extracted to).")
                .arg(shownFolder, targetName.toHtmlEscaped()));
        return;
    }

    // Which archives / loose files change, and whether they are backed up.
    QStringList changed;
    QStringList notBackedUp;
    for (const auto& file : batch.targets) {
        const QString name = toQString(file.filename()).toHtmlEscaped();
        changed << name;
        if (findBackup(file, m_session->vfs.backupRoot()).empty())
            notBackedUp << name;
    }
    QString text = tr("Replace <b>%n file(s)</b> in <b>%1</b> with the files from <b>%2</b>?", nullptr,
                      static_cast<int>(batch.items.size()))
                       .arg(targetName.toHtmlEscaped(), shownFolder);
    text += tr("<br><br>Changes: %1").arg(changed.join(QStringLiteral(", ")));
    if (!batch.unmatched.isEmpty())
        text += tr("<br>%n file(s) in the folder match nothing and are ignored.", nullptr,
                   static_cast<int>(batch.unmatched.size()));
    text += tr("<br>Files that are already the same are left alone.");

    QString details = tr("Replaced:") + QLatin1Char('\n');
    for (const auto& item : batch.items)
        details += QStringLiteral("  ") + toQString(item.node->virtualPath()) + QLatin1Char('\n');
    if (!batch.unmatched.isEmpty()) {
        details += QLatin1Char('\n') + tr("Ignored (no file at that path):") + QLatin1Char('\n');
        for (const QString& path : batch.unmatched)
            details += QStringLiteral("  ") + path + QLatin1Char('\n');
    }

    QMessageBox box(QMessageBox::Question, tr("Replace from Folder"), QString(), QMessageBox::Cancel, this);
    QPushButton* replace = nullptr;
    QPushButton* backupAndReplace = nullptr;
    if (notBackedUp.isEmpty()) {
        text += tr("<br><br>The originals are backed up.");
        replace = box.addButton(tr("Replace"), QMessageBox::AcceptRole);
    } else {
        box.setIcon(QMessageBox::Warning);
        text += tr("<br><br><b style='color:#C42B1C'>%1 not backed up — this change can't be undone.</b>")
                    .arg(notBackedUp.join(QStringLiteral(", ")) + (notBackedUp.size() == 1 ? tr(" is") : tr(" are")));
        backupAndReplace = box.addButton(tr("Back Up && Replace"), QMessageBox::AcceptRole);
        replace = box.addButton(tr("Replace Without Backup"), QMessageBox::DestructiveRole);
    }
    box.setText(text);
    box.setDetailedText(details);
    box.setDefaultButton(backupAndReplace ? backupAndReplace : replace);
    box.exec();
    if (box.clickedButton() == backupAndReplace && backupAndReplace)
        batch.backupFirst = true;
    else if (box.clickedButton() != replace)
        return;

    const QString message = tr("Replacing %n file(s)…", nullptr, static_cast<int>(batch.items.size()));
    startEdit(message, locationOf(target), startBatchReplace(m_session, std::move(batch)));
}

void MainWindow::replaceWithDialog(const VfsNode* node, QWidget* dialogParent)
{
    if (!node || !m_editMode || !Vfs::canReplace(*node))
        return;
    const QString ext = toQString(extensionOf(node->name()));
    QSettings settings;
    const QString file = QFileDialog::getOpenFileName(
        dialogParent, tr("Replace %1 with…").arg(toQString(node->name())), settings.value("paths/lastReplaceDir").toString(),
        tr("%1 files (*.%2)").arg(ext.toUpper(), ext));
    if (file.isEmpty())
        return;
    settings.setValue("paths/lastReplaceDir", QFileInfo(file).absolutePath());
    replaceNode(node, file, dialogParent);
}

void MainWindow::replaceNode(const VfsNode* node, const QString& file, QWidget* dialogParent)
{
    if (!m_session || !node || !m_editMode || m_editWatcher->isRunning() || m_loadWatcher->isRunning())
        return;
    QWidget* parent = dialogParent ? dialogParent : this; // dialogs appear over the window that asked

    auto plan = planReplace(*m_session, *node, file);
    if (!plan) {
        QMessageBox::warning(parent, tr("Replace"), toQString(plan.error().message));
        return;
    }
    confirmAndReplace(std::move(*plan), /*edited=*/false, parent);
}

bool MainWindow::confirmAndReplace(ReplacePlan plan, bool edited, QWidget* dialogParent)
{
    const VfsNode* node = plan.node;
    QWidget* parent = dialogParent ? dialogParent : this;
    if (!settleOriginal(node, parent))
        return false;
    const QString title = edited ? tr("Save") : tr("Replace");
    const QLocale locale;
    const QString where = node->archive() ? tr("inside <b>%1</b>").arg(toQString(node->archive()->path().filename()))
                                          : tr("on disk");
    const QString name = toQString(node->name()).toHtmlEscaped();
    QString text = edited ? tr("Save your changes to <b>%1</b> %2?").arg(name, where)
                          : tr("Replace <b>%1</b> %2 with <b>%3</b>?")
                                .arg(name, where, QFileInfo(plan.sourceFile).fileName().toHtmlEscaped());
    text += tr("<br><br>Size: %1 → %2")
                .arg(locale.formattedDataSize(static_cast<qint64>(node->size())),
                     locale.formattedDataSize(static_cast<qint64>(plan.data.size())));
    if (!plan.notes.isEmpty()) {
        text += QStringLiteral("<br>");
        for (const QString& note : plan.notes)
            text += QStringLiteral("<br>• ") + note.toHtmlEscaped();
    }
    if (!plan.warning.isEmpty())
        text += QStringLiteral("<br><br>⚠ ") + plan.warning.toHtmlEscaped();

    // No automatic backups: if there isn't one, say so and offer to make it.
    const auto target = Vfs::editTarget(*node);
    const auto backup = backupOf(*m_session, *node);
    const bool backedUp = !backup.empty();
    QMessageBox box(QMessageBox::Question, title, QString(), QMessageBox::Cancel, parent);
    QPushButton* replace = nullptr;
    QPushButton* backupAndReplace = nullptr;
    if (backedUp) {
        text += tr("<br><br>The original is backed up in %1.").arg(backupDisplayName(*m_session, backup).toHtmlEscaped());
        replace = box.addButton(title, QMessageBox::AcceptRole);
    } else {
        box.setIcon(QMessageBox::Warning);
        text += tr("<br><br><b style='color:#C42B1C'>%1 is not backed up — this change can't be undone.</b>")
                    .arg(toQString(target.filename()).toHtmlEscaped());
        backupAndReplace = box.addButton(edited ? tr("Back Up && Save") : tr("Back Up && Replace"),
                                         QMessageBox::AcceptRole);
        replace = box.addButton(edited ? tr("Save Without Backup") : tr("Replace Without Backup"),
                                QMessageBox::DestructiveRole);
    }
    box.setText(text);
    if (!plan.warning.isEmpty())
        box.setDefaultButton(QMessageBox::Cancel);
    else
        box.setDefaultButton(backupAndReplace ? backupAndReplace : replace);
    box.exec();
    if (box.clickedButton() == backupAndReplace && backupAndReplace)
        plan.backupFirst = true;
    else if (box.clickedButton() != replace)
        return false;

    // After the reload: select it again (open preview windows follow on their own).
    startEdit((edited ? tr("Saving %1…") : tr("Replacing %1…")).arg(toQString(node->name())), locationOf(node),
              startReplace(m_session, std::move(plan)));
    return true;
}

void MainWindow::restoreOriginal()
{
    const auto nodes = selectedNodes();
    if (!m_session || !m_editMode || nodes.size() != 1 || !hasBackup(*m_session, *nodes.front())
        || m_editWatcher->isRunning() || m_loadWatcher->isRunning())
        return;
    const VfsNode* node = nodes.front();
    const auto target = backupTarget(*node);
    const QString backup = backupDisplayName(*m_session, backupOf(*m_session, *node));

    // One file inside an archive: put back just that file, as it is in the
    // archive's backup; the archive's other changes stay.
    if (restoresSingleFile(*node)) {
        if (QMessageBox::question(this, tr("Restore Original"),
                                  tr("Put back the original %1, as it is in the backup %2?\n\nOnly this file "
                                     "changes; other files replaced in %3 keep their changes.")
                                      .arg(toQString(node->name()), backup, toQString(target.filename())))
            != QMessageBox::Yes)
            return;
        startEdit(tr("Restoring %1…").arg(toQString(node->name())), locationOf(node), startRestoreFile(m_session, node));
        return;
    }

    const QString name = toQString(target.filename());
    if (QMessageBox::question(this, tr("Restore Original"),
                              tr("Restore the original %1 from %2?\n\nEvery replacement made in it since the backup "
                                 "will be undone.")
                                  .arg(name, backup))
        != QMessageBox::Yes)
        return;

    // Close the session first so no open handle blocks overwriting the file;
    // remember what to reopen once the restore finishes.
    m_reopen = {m_session->game, m_session->source, m_session->extraSources()};
    const std::filesystem::path backupRoot = m_session->vfs.backupRoot();
    const QString reselect = locationOf(node);
    setSession(nullptr);
    startEdit(tr("Restoring %1…").arg(name), reselect, startRestore(target, backupRoot));
}

void MainWindow::onEditFinished()
{
    QApplication::restoreOverrideCursor();
    m_progress->hide();
    const EditResult result = m_editWatcher->result();
    QTimer::singleShot(0, this, &MainWindow::startRefresh); // changes on the disk had to wait for the edit

    // Nothing changed in the archive: no reload.
    if (result.kind == EditResult::Kind::Backup || result.kind == EditResult::Kind::SaveCopy) {
        m_folderView->banner()->setInProgress(false);
        for (PreviewWindow* w : previewWindows())
            w->setBackupInProgress(false);
        m_statusLabel->setText(result.error.isEmpty() ? result.summary : tr("Failed"));
        if (!result.error.isEmpty())
            QMessageBox::warning(this, result.kind == EditResult::Kind::Backup ? tr("Back Up") : tr("Save Archive As"),
                                 result.error);
        updateBackupBanner();
        updateActions();
        return;
    }
    // A copy of the game's own archive, for a session that doesn't show the game's folder.
    if (const auto copy = std::exchange(m_openAfterEdit, {}); !copy.empty() && result.error.isEmpty()) {
        m_pendingSelect.clear();
        m_statusLabel->setText(result.summary);
        openArchive(copy);
        updateActions();
        return;
    }

    if (!result.error.isEmpty()) {
        QMessageBox::warning(m_savingEditor ? static_cast<QWidget*>(m_savingEditor) : this, appName(), result.error);
        m_statusLabel->setText(tr("Edit failed"));
    }
    TextEditorWindow* editor = std::exchange(m_savingEditor, nullptr);
    if (editor)
        editor->saveFinished(result.error.isEmpty());
    if (result.unchanged) { // nothing was written
        m_statusLabel->setText(result.summary);
        m_pendingSelect.clear();
        updateActions();
        return;
    }
    if (m_reopen) { // a restore closed the session: open it again
        const auto [game, source, extras] = *std::exchange(m_reopen, std::nullopt);
        openSource(game, source, extras, std::exchange(m_pendingSelect, QString()));
    } else { // show what is there now, also when only half of it worked
        refreshAfterEdit(result.files, std::exchange(m_pendingSelect, QString()), editor);
    }
    if (result.error.isEmpty()) {
        statusBar()->showMessage(result.summary, 15000);
        if (!result.warnings.isEmpty())
            QMessageBox::information(this, tr("Done — please note"), result.warnings.join(QStringLiteral("\n\n")));
    }
    updateActions();
}

const VfsNode* MainWindow::nodeAt(const QAbstractItemView* view, const QPoint& pos) const
{
    if (view == m_tree)
        return VfsModel::nodeFromIndex(m_treeFilter->mapToSource(m_tree->indexAt(pos)));
    return m_folderView->nodeAt(pos);
}

const VfsNode* MainWindow::dropTarget(const QAbstractItemView* view, const QPoint& pos, const QMimeData* mime,
                                      QString* reason) const
{
    if (!m_session || !mime || !mime->hasUrls() || mime->urls().size() != 1)
        return nullptr;
    const QString file = mime->urls().front().toLocalFile();
    if (!QFileInfo(file).isFile())
        return nullptr;
    const VfsNode* node = nodeAt(view, pos);
    if (!node || !node->isFile())
        return nullptr;
    *reason = replaceRefusal(node, file);
    return reason->isEmpty() ? node : nullptr;
}

QString MainWindow::replaceRefusal(const VfsNode* node, const QString& file) const
{
    if (!m_session || !node || !node->isFile())
        return tr("Nothing to replace");
    if (!m_editMode)
        return tr("Turn on Edit Mode (Ctrl+M) to replace files");
    if (const QString lock = toQString(Vfs::lockReason(*node)); !lock.isEmpty())
        return lock;
    if (!Vfs::canReplace(*node))
        return tr("%1 can't be replaced").arg(toQString(node->name()));
    const QString targetExt = toQString(extensionOf(node->name()));
    if (QFileInfo(file).suffix().compare(targetExt, Qt::CaseInsensitive) != 0)
        return tr("Can't drop a .%1 file onto %2 (needs .%3)")
            .arg(QFileInfo(file).suffix(), toQString(node->name()), targetExt);
    return {};
}

bool MainWindow::eventFilter(QObject* watched, QEvent* event)
{
    QTreeView* view = watched == m_folderView->view()->viewport() ? m_folderView->view()
                      : watched == m_tree->viewport()             ? m_tree
                                                                  : nullptr;
    if (!view)
        return QMainWindow::eventFilter(watched, event);

    // Over the list or tree, a dropped file replaces the item under the cursor (matching type). In Edit
    // Mode other files go into the archive around it (see dropFolder). Else a single file is refused with
    // a reason (another type), or — over empty space / folders — opens like a drop anywhere else.
    const auto filesIn = [](const QMimeData* mime) {
        QStringList files;
        if (mime && mime->hasUrls())
            for (const QUrl& url : mime->urls())
                if (url.isLocalFile())
                    files << url.toLocalFile();
        return files;
    };

    switch (event->type()) {
    case QEvent::DragEnter:
    case QEvent::DragMove: {
        auto* drag = static_cast<QDragMoveEvent*>(event);
        const QStringList files = filesIn(drag->mimeData());
        QString reason;
        const QPoint pos = drag->position().toPoint();
        const VfsNode* node = dropTarget(view, pos, drag->mimeData(), &reason);
        const VfsNode* folder = node || files.isEmpty() ? nullptr : dropFolder(view, pos);
        if (!folder && files.size() != 1)
            return false;
        if (node || (folder && folder == nodeAt(view, pos))) // highlight the row (selection only, no navigation)
            view->selectionModel()->select(view->indexAt(pos),
                                           QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
        if (node) {
            drag->acceptProposedAction();
            statusBar()->showMessage(tr("Drop to replace %1").arg(toQString(node->name())));
        } else if (folder) {
            drag->acceptProposedAction();
            statusBar()->showMessage(tr("Drop to add to %1").arg(toQString(folder->name())));
        } else if (!reason.isEmpty()) {
            drag->setDropAction(Qt::IgnoreAction); // "not allowed" cursor
            drag->accept();
            statusBar()->showMessage(reason);
        } else {
            drag->acceptProposedAction();
            statusBar()->showMessage(tr("Drop to open %1").arg(QFileInfo(files.front()).fileName()));
        }
        return true;
    }
    case QEvent::DragLeave:
        statusBar()->clearMessage();
        return false;
    case QEvent::Drop: {
        auto* drop = static_cast<QDropEvent*>(event);
        const QStringList files = filesIn(drop->mimeData());
        QString reason;
        const QPoint pos = drop->position().toPoint();
        const VfsNode* node = dropTarget(view, pos, drop->mimeData(), &reason);
        const VfsNode* folder = node || files.isEmpty() ? nullptr : dropFolder(view, pos);
        if (!folder && files.size() != 1)
            return false;
        statusBar()->clearMessage();
        const QString file = files.front();
        drop->acceptProposedAction();
        // Act after the drop completes so Explorer isn't blocked by our dialogs.
        if (node)
            QTimer::singleShot(0, this, [this, node, file] { replaceNode(node, file); });
        else if (folder)
            QTimer::singleShot(0, this, [this, folder, files] { addToFolder(folder, files); });
        else if (reason.isEmpty())
            QTimer::singleShot(0, this, [this, file] { openPath(file); });
        else
            QTimer::singleShot(0, this, [this, reason] { QMessageBox::information(this, tr("Replace"), reason); });
        return true;
    }
    default:
        return QMainWindow::eventFilter(watched, event);
    }
}

// ---- Selection & actions ---------------------------------------------------------------------

std::vector<const VfsNode*> MainWindow::selectedNodes() const
{
    if (!m_session)
        return {};
    // What's selected in the list (unless the tree has focus); else the
    // folder selected in the tree.
    if (!m_tree->hasFocus())
        if (auto nodes = m_folderView->selectedNodes(); !nodes.empty())
            return nodes;
    if (const VfsNode* folder = treeNode())
        return {folder};
    return {};
}

void MainWindow::updateActions()
{
    if (m_changingTree)
        return;
    const bool loading = m_loadWatcher->isRunning();
    const bool extracting = m_extractWatcher->isRunning();
    const bool editing = m_editWatcher->isRunning();
    const bool busy = loading || extracting || editing;
    const bool hasSession = static_cast<bool>(m_session);
    const auto nodes = hasSession ? selectedNodes() : std::vector<const VfsNode*>{};
    const VfsNode* single = nodes.size() == 1 ? nodes.front() : nullptr;

    const bool opening = busy || m_mountWatcher->isRunning();
    m_openGameAction->setEnabled(!opening);
    m_openArchiveAction->setEnabled(!opening);
    m_openFolderAction->setEnabled(!opening);
    m_extractAction->setEnabled(hasSession && !nodes.empty() && !extracting);
    m_extractAllAction->setEnabled(hasSession && !extracting);
    m_exportAction->setEnabled(hasSession && !nodes.empty() && !extracting);
    // Only looked up in Edit Mode: it reads the start of the file.
    m_importAction->setEnabled(m_editMode && !busy && single && importKind(*m_session, *single) != ImportKind::None);
    m_editModeAction->setEnabled(!editing);
    m_replaceAction->setEnabled(m_editMode && !busy && single && Vfs::canReplace(*single));
    m_replaceFolderAction->setEnabled(m_editMode && !busy && batchTarget());
    m_restoreAction->setEnabled(m_editMode && !busy && single && hasBackup(*m_session, *single));
    m_editTextAction->setEnabled(isEditableText(single, /*sniff=*/false));
    m_copyPathAction->setEnabled(!nodes.empty());
    m_revealAction->setEnabled(single && !single->diskPath().empty());
    m_openAction->setEnabled(single != nullptr);
    m_propertiesAction->setEnabled(single != nullptr);
    const VfsNode* package = loading ? nullptr : currentPackage();
    m_finishedAction->setVisible(package != nullptr);
    if (package) {
        const FileTypeInfo type = m_session->content.fileTypes().lookup(package->name());
        m_finishedAction->setText(type.category == FileCategory::Level     ? tr("Show Track in &3D")
                                  : type.category == FileCategory::Texture ? tr("Show &All Pictures")
                                  : type.category == FileCategory::Audio   ? tr("Show &Details")
                                                                           : tr("Show Car in &3D"));
        m_finishedAction->setIcon(icons::forCategory(type.category));
        m_finishedAction->setToolTip(tr("What the files of this package make together, with its details beside it"));
    }
    const AddOnHere addOn = loading ? AddOnHere{} : currentAddOn();
    m_addOnAction->setVisible(addOn.tools != nullptr);
    if (addOn.tools) {
        const bool isFolder = addOn.kind == AddOnHere::Kind::Folder;
        m_addOnAction->setText(addOn.kind == AddOnHere::Kind::Convertible ? tr("Make an &Add-on…") : isFolder ? tr("Pack &Add-on") : tr("Unpack &Add-on"));
        m_addOnAction->setIcon(isFolder ? icons::archive() : icons::folder());
        m_addOnAction->setToolTip(addOn.kind == AddOnHere::Kind::Convertible ? tr("Convert it into an add-on for the game's plugin")
                                  : isFolder ? tr("Make a single file of the add-on %1").arg(toQString(addOn.place.filename()))
                                             : tr("Make a folder of the add-on %1").arg(toQString(addOn.place.filename())));
    }
    updateArchiveActions(busy, nodes);
    const VfsNode* folder = m_folderView->folder();
    m_backAction->setEnabled(folder && !m_model->isRoot(folder));
    m_refreshAction->setEnabled(folder != nullptr);
}

void MainWindow::showTreeContextMenu(const QPoint& pos)
{
    if (!m_tree->indexAt(pos).isValid())
        return;
    m_tree->setFocus(); // the menu acts on the tree's folder, not the list selection
    updateActions();
    QMenu menu(this);
    const VfsNode* node = treeNode();
    if (node && node->isBundle()) {
        menu.addAction(m_finishedAction);
        menu.addAction(m_addOnAction);
        menu.addSeparator();
    } else if (node && node->isReadable()) {
        m_openAction->setText(tr("&Preview"));
        menu.addAction(m_openAction);
        menu.setDefaultAction(m_openAction);
        menu.addSeparator();
    }
    if (!node || !node->isBundle())
        menu.addAction(m_addOnAction); // (only there for an add-on)
    menu.addAction(m_extractAction);
    menu.addAction(m_exportAction);
    if (m_replaceFolderAction->isEnabled())
        menu.addAction(m_replaceFolderAction);
    if (m_restoreAction->isEnabled())
        menu.addAction(m_restoreAction);
    addArchiveActions(&menu, /*onlyEnabled=*/true);
    menu.addSeparator();
    menu.addAction(m_copyPathAction);
    menu.addAction(m_revealAction);
    menu.addAction(m_refreshAction);
    menu.addSeparator();
    menu.addAction(m_propertiesAction);
    // Archives and folders opened alongside the game can be closed again.
    if (m_session && node && m_model->isRoot(node) && node != &m_session->top()) {
        menu.addSeparator();
        QAction* close = menu.addAction(icons::theme(QIcon::ThemeIcon::WindowClose, QStyle::SP_DialogCloseButton),
                                        tr("&Close %1").arg(m_model->data(m_model->indexForNode(node)).toString()));
        connect(close, &QAction::triggered, this, [this, node] { closeMount(node); });
    }
    menu.exec(m_tree->viewport()->mapToGlobal(pos));
}

void MainWindow::showListContextMenu(const QPoint& globalPos)
{
    QTreeView* list = m_folderView->view();
    if (!list->indexAt(list->viewport()->mapFromGlobal(globalPos)).isValid())
        m_folderView->clearSelection(); // empty space: act on the open folder
    updateActions();
    QMenu menu(this);
    const auto nodes = m_folderView->selectedNodes();
    if (nodes.size() == 1) {
        const VfsNode* node = nodes.front();
        m_openAction->setText(node->isReadable() && !node->isBundle() ? tr("&Preview") : tr("&Open"));
        menu.addAction(m_openAction);
        menu.setDefaultAction(m_openAction);
        if (node->isBundle())
            menu.addAction(m_finishedAction);
        menu.addAction(m_addOnAction); // (only there for an add-on)
        menu.addSeparator();
    }
    if (nodes.size() == 1 && isEditableText(nodes.front(), /*sniff=*/true)) {
        m_editTextAction->setEnabled(true);
        menu.addAction(m_editTextAction);
    }
    menu.addAction(m_extractAction);
    menu.addAction(m_exportAction);
    menu.addSeparator();
    menu.addAction(m_replaceAction);
    if (m_replaceFolderAction->isEnabled() && (nodes.empty() || !nodes.front()->isFile()))
        menu.addAction(m_replaceFolderAction);
    if (m_importAction->isEnabled())
        menu.addAction(m_importAction);
    if (m_restoreAction->isEnabled())
        menu.addAction(m_restoreAction);
    addArchiveActions(&menu, /*onlyEnabled=*/true);
    menu.addSeparator();
    menu.addAction(m_copyPathAction);
    menu.addAction(m_revealAction);
    if (nodes.empty())
        menu.addAction(m_refreshAction);
    menu.addSeparator();
    menu.addAction(m_propertiesAction);
    menu.exec(globalPos);
}

// ---- Extraction ------------------------------------------------------------------------------

void MainWindow::extract(bool everything)
{
    if (!m_session)
        return;
    if (everything)
        extractNodes({&m_session->vfs.root()});
    else
        extractNodes(selectedNodes());
}

void MainWindow::extractNodes(const std::vector<const VfsNode*>& nodes)
{
    if (!m_session || m_extractWatcher->isRunning())
        return;
    std::vector<ExtractItem> items;
    if (nodes.size() == 1 && nodes.front() == &m_session->vfs.root()) { // everything, laid out as in the game
        for (const VfsNode* file : Vfs::collectFiles(m_session->vfs.root()))
            items.push_back({file, file->virtualPath()});
    } else {
        items = planExtraction(nodes);
    }
    if (items.empty())
        return;

    QSettings settings;
    const QString dir = QFileDialog::getExistingDirectory(
        this, tr("Extract %n file(s) to", nullptr, static_cast<int>(items.size())), AppSettings::startFolder());
    if (dir.isEmpty())
        return;
    settings.setValue("paths/lastExtractDir", dir);

    m_extractTarget = dir;
    m_exporting = false;
    m_progress->setRange(0, static_cast<int>(items.size()));
    m_progress->setValue(0);
    m_progress->show();
    m_cancel->show();
    m_extractWatcher->setFuture(startExtraction(m_session, std::move(items), toPath(dir)));
    updateActions();
}

void MainWindow::onExtractFinished()
{
    m_progress->hide();
    m_cancel->hide();
    updateActions();
    if (m_extractWatcher->future().resultCount() == 0) {
        m_statusLabel->setText(m_exporting ? tr("Export cancelled") : tr("Extraction cancelled"));
        return;
    }
    const ExtractSummary summary = m_extractWatcher->result();
    const QString link = QUrl::fromLocalFile(m_extractTarget).toString();
    QString message;
    if (m_exporting) {
        message = summary.canceled ? tr("Export cancelled after %n file(s)", nullptr, summary.written)
                                   : tr("Exported %n file(s)", nullptr, summary.written);
        message += QStringLiteral(" (%1)").arg(tr("%n converted", nullptr, summary.converted));
    } else {
        message = summary.canceled ? tr("Extraction cancelled after %n file(s)", nullptr, summary.written)
                                   : tr("Extracted %n file(s)", nullptr, summary.written);
        message += QStringLiteral(" (%1)").arg(sizeText(summary.bytes));
    }
    message += QStringLiteral(" — <a href=\"%1\">%2</a>").arg(link, tr("Open folder"));
    m_statusLabel->setText(message);

    if (summary.failed > 0) {
        QMessageBox box(QMessageBox::Warning, appName(),
                        m_exporting ? tr("%n file(s) could not be exported.", nullptr, summary.failed)
                                    : tr("%n file(s) could not be extracted.", nullptr, summary.failed),
                        QMessageBox::Ok, this);
        box.setDetailedText(summary.errors.join('\n'));
        box.exec();
    }
}

// ---- Export / Import --------------------------------------------------------------------------

void MainWindow::exportNodes(const std::vector<const VfsNode*>& nodes, QWidget* dialogParent)
{
    if (!m_session || m_extractWatcher->isRunning())
        return;
    QWidget* parent = dialogParent ? dialogParent : this;
    std::vector<ExtractItem> items = planExport(*m_session, nodes);
    if (items.empty())
        return;

    ExportOptions options;
    if (hasTextures(*m_session, items)) {
        const auto images = chooseImageExport(parent);
        if (!images)
            return;
        options.images = *images;
    }
    QSettings settings;
    const QString dir = QFileDialog::getExistingDirectory(
        parent, tr("Export %n file(s) to", nullptr, static_cast<int>(items.size())), AppSettings::startFolder());
    if (dir.isEmpty())
        return;
    settings.setValue("paths/lastExtractDir", dir);

    m_extractTarget = dir;
    m_exporting = true;
    m_progress->setRange(0, static_cast<int>(items.size()));
    m_progress->setValue(0);
    m_progress->show();
    m_cancel->show();
    m_extractWatcher->setFuture(startExport(m_session, std::move(items), toPath(dir), options));
    updateActions();
}

bool MainWindow::ensureEditMode()
{
    if (!m_editMode)
        setEditMode(true); // asks first
    return m_editMode;
}

void MainWindow::importNode(const VfsNode* node, QWidget* dialogParent)
{
    if (!m_session || !node || m_editWatcher->isRunning() || m_loadWatcher->isRunning())
        return;
    QWidget* parent = dialogParent ? dialogParent : this;
    const ImportKind kind = importKind(*m_session, *node);
    const QString name = toQString(node->name());
    if (kind == ImportKind::None) {
        QMessageBox::information(parent, tr("Import"),
                                 tr("Nothing can be imported into %1 yet — only sound banks and textures.").arg(name));
        return;
    }
    if (kind == ImportKind::TextureDictionary) {
        importTextures(node, parent, {});
        return;
    }
    if (!ensureEditMode())
        return;

    QSettings settings;
    const QString lastDir = settings.value("paths/lastImportDir", settings.value("paths/lastExtractDir")).toString();
    auto session = m_session; // kept alive while the worker runs

    if (kind == ImportKind::SoundBank) {
        const QString dir = QFileDialog::getExistingDirectory(
            parent, tr("Import into %1 the .wav files from").arg(name), lastDir);
        if (dir.isEmpty())
            return;
        settings.setValue("paths/lastImportDir", dir);
        auto result = runBusy<Result<BankImport>>(parent, tr("Encoding sounds for %1…").arg(name),
                                                  [session, node, folder = toPath(dir)] {
                                                      return planBankImport(*session, *node, folder);
                                                  });
        if (!result) {
            QMessageBox::warning(parent, tr("Import"), toQString(result.error().message));
            return;
        }
        auto plan = planReplaceData(*session, *node, std::move(result->data),
                                    tr("the .wav files in %1").arg(QFileInfo(dir).fileName()));
        if (!plan) {
            QMessageBox::warning(parent, tr("Import"), toQString(plan.error().message));
            return;
        }
        plan->notes << tr("%n sound(s) replaced", nullptr, result->replaced)
                    << tr("%n sound(s) with no matching file stay as they were", nullptr, result->kept);
        QStringList problems;
        if (!result->unmatched.isEmpty())
            problems << tr("%n file(s) match no sound and are skipped: %1", nullptr,
                           static_cast<int>(result->unmatched.size()))
                            .arg(result->unmatched.mid(0, 5).join(QStringLiteral(", ")));
        if (!result->failed.isEmpty())
            problems << tr("%n file(s) couldn't be used: %1", nullptr, static_cast<int>(result->failed.size()))
                            .arg(result->failed.mid(0, 3).join(QStringLiteral("; ")));
        plan->warning = problems.join(QStringLiteral(" "));
        confirmAndReplace(std::move(*plan), /*edited=*/false, parent);
        return;
    }

    // Texture: a picture, converted to the pixel format the user picks.
    const QString file = QFileDialog::getOpenFileName(
        parent, tr("Import a picture into %1").arg(name), lastDir,
        tr("Pictures (*.png *.dds *.jpg *.jpeg *.bmp);;All files (*)"));
    if (file.isEmpty())
        return;
    settings.setValue("paths/lastImportDir", QFileInfo(file).absolutePath());
    auto target = textureTarget(*session, *node);
    if (!target) {
        QMessageBox::warning(parent, tr("Import"), toQString(target.error().message));
        return;
    }
    auto picture = loadPicture(toPath(file));
    if (!picture) {
        QMessageBox::warning(parent, tr("Import"),
                             tr("Couldn't read %1: %2").arg(QFileInfo(file).fileName(), toQString(picture.error().message)));
        return;
    }
    const auto format = chooseTextureFormat(parent, *target, *picture, QFileInfo(file).fileName(), name);
    if (!format)
        return;
    struct Built {
        Result<ByteBuffer> data;
        QStringList notes;
    };
    const Built built = runBusy<Built>(parent, tr("Converting %1…").arg(QFileInfo(file).fileName()),
                                       [session, node, picture = std::move(*picture), format = *format] {
                                           Built b{ByteBuffer{}, {}};
                                           b.data = buildTextureImport(*session, *node, picture, format, b.notes);
                                           return b;
                                       });
    if (!built.data) {
        QMessageBox::warning(parent, tr("Import"), toQString(built.data.error().message));
        return;
    }
    auto plan = planReplaceData(*session, *node, *built.data,
                                tr("%1 as %2").arg(QFileInfo(file).fileName(), toQString(image::pixelFormatName(*format))));
    if (!plan) {
        QMessageBox::warning(parent, tr("Import"), toQString(plan.error().message));
        return;
    }
    plan->notes = built.notes;
    confirmAndReplace(std::move(*plan), /*edited=*/false, parent);
}

void MainWindow::replaceTexture(PreviewWindow* window, int index, QString file)
{
    const VfsNode* node = window ? window->node() : nullptr;
    if (!m_session || !node || index < 0 || m_editWatcher->isRunning() || m_loadWatcher->isRunning())
        return;
    QWidget* parent = window->textureBrowser() ? static_cast<QWidget*>(window->textureBrowser()) : window;
    if (!textureDictionary(*m_session, *node) || !ensureEditMode())
        return;
    if (file.isEmpty()) {
        QSettings settings;
        file = QFileDialog::getOpenFileName(
            parent, tr("Replace the texture with…"),
            settings.value("paths/lastImportDir", settings.value("paths/lastExtractDir")).toString(),
            tr("Pictures (*.png *.dds *.jpg *.jpeg *.bmp);;All files (*)"));
        if (file.isEmpty())
            return;
        settings.setValue("paths/lastImportDir", QFileInfo(file).absolutePath());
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
        [session, node, index, picture = std::move(*picture)] {
            return planDictionaryReplace(*session, *node, static_cast<std::size_t>(index), picture);
        });
    confirmDictionaryImport(node, std::move(result), QFileInfo(file).fileName(), parent);
}

void MainWindow::importTextures(const VfsNode* node, QWidget* dialogParent, const QStringList& files)
{
    if (!m_session || !node || m_editWatcher->isRunning() || m_loadWatcher->isRunning())
        return;
    QWidget* parent = dialogParent ? dialogParent : this;
    if (!textureDictionary(*m_session, *node) || !ensureEditMode())
        return;
    std::vector<std::filesystem::path> pictures;
    QString source;
    if (files.isEmpty()) {
        QSettings settings;
        const QString dir = QFileDialog::getExistingDirectory(
            parent, tr("Import into %1 the pictures from").arg(toQString(node->name())),
            settings.value("paths/lastImportDir", settings.value("paths/lastExtractDir")).toString());
        if (dir.isEmpty())
            return;
        settings.setValue("paths/lastImportDir", dir);
        pictures = picturesIn(toPath(dir));
        source = tr("the pictures in %1").arg(QFileInfo(dir).fileName());
    } else {
        for (const QString& file : files)
            pictures.push_back(toPath(file));
        source = files.size() == 1 ? QFileInfo(files.front()).fileName()
                                   : tr("%n picture(s)", nullptr, static_cast<int>(files.size()));
    }
    auto session = m_session;
    auto result = runBusy<Result<DictionaryImport>>(parent, tr("Converting pictures for %1…").arg(toQString(node->name())),
                                                    [session, node, pictures = std::move(pictures)] {
                                                        return planDictionaryImport(*session, *node, pictures);
                                                    });
    confirmDictionaryImport(node, std::move(result), source, parent);
}

void MainWindow::changeTextures(PreviewWindow* window, const QString& note,
                                std::function<Result<DictionaryImport>(const Session&, const VfsNode&)> change)
{
    const VfsNode* node = window ? window->node() : nullptr;
    if (!m_session || !node || m_editWatcher->isRunning() || m_loadWatcher->isRunning() || !ensureEditMode())
        return;
    QWidget* parent = window->textureBrowser() ? static_cast<QWidget*>(window->textureBrowser()) : window;
    auto result = runBusy<Result<DictionaryImport>>(
        parent, tr("Changing %1…").arg(toQString(node->name())),
        [session = m_session, node, change = std::move(change)] { return change(*session, *node); });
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

void MainWindow::replaceSound(PreviewWindow* window, int index)
{
    const VfsNode* node = window ? window->node() : nullptr;
    if (!m_session || !node || index < 0 || m_editWatcher->isRunning() || m_loadWatcher->isRunning())
        return;
    if (importKind(*m_session, *node) != ImportKind::SoundBank || !ensureEditMode())
        return;
    QSettings settings;
    const QString file = QFileDialog::getOpenFileName(
        window, tr("Replace the sound with…"),
        settings.value("paths/lastImportDir", settings.value("paths/lastExtractDir")).toString(),
        tr("Wave audio (*.wav)"));
    if (file.isEmpty())
        return;
    settings.setValue("paths/lastImportDir", QFileInfo(file).absolutePath());
    auto session = m_session;
    auto result = runBusy<Result<BankImport>>(window, tr("Encoding %1…").arg(QFileInfo(file).fileName()),
                                              [session, node, index, path = toPath(file)] {
                                                  return planSoundReplace(*session, *node,
                                                                          static_cast<std::size_t>(index), path);
                                              });
    if (!result) {
        QMessageBox::warning(window, tr("Replace Sound"), toQString(result.error().message));
        return;
    }
    auto plan = planReplaceData(*session, *node, std::move(result->data), QFileInfo(file).fileName());
    if (!plan) {
        QMessageBox::warning(window, tr("Replace Sound"), toQString(plan.error().message));
        return;
    }
    plan->notes << tr("Only sound #%1 changes; the other %n stay as they were.", nullptr, result->kept).arg(index + 1);
    confirmAndReplace(std::move(*plan), /*edited=*/false, window);
}

// ---- Window events ----------------------------------------------------------------------------

void MainWindow::closeEvent(QCloseEvent* event)
{
    for (TextEditorWindow* w : editorWindows()) {
        if (!w->close()) { // unsaved changes and the user cancelled (or a save is running)
            event->ignore();
            return;
        }
    }
    if (m_extractWatcher->isRunning()) {
        m_extractWatcher->cancel();
        m_extractWatcher->waitForFinished();
    }
    QSettings settings;
    // Reopened at next start-up (see reopenLastSession): the previewed file,
    // or the open folder.
    if (m_rememberSession) {
        const auto selected = m_folderView->selectedNodes();
        const VfsNode* current = selected.size() == 1 ? selected.front() : m_folderView->folder();
        settings.setValue("session/selection", locationOf(current));
        settings.remove("session/previewOpen");
    }
    for (PreviewWindow* w : previewWindows())
        w->close();
    settings.setValue("window/geometry", saveGeometry());
    settings.setValue("window/state", saveState());
    settings.setValue("window/listHeader", m_folderView->saveHeaderState());
    if (auto* splitter = findChild<QSplitter*>("mainSplitter"))
        settings.setValue("window/browserSplitter", splitter->saveState());
    QMainWindow::closeEvent(event);
}

void MainWindow::dragEnterEvent(QDragEnterEvent* event)
{
    if (event->mimeData()->hasUrls() && event->mimeData()->urls().value(0).isLocalFile())
        event->acceptProposedAction();
}

void MainWindow::dropEvent(QDropEvent* event)
{
    const auto urls = event->mimeData()->urls();
    if (!urls.isEmpty())
        openPath(urls.front().toLocalFile());
}

void MainWindow::showAbout()
{
    QStringList games;
    for (const auto& g : m_games.games())
        games << QStringLiteral("%1 (%2)").arg(toQString(g->info().title)).arg(g->info().year);
    QMessageBox::about(this, tr("About %1").arg(appName()),
                       tr("<h3>%1 %2</h3>"
                          "<p>A modular viewer for game archives.</p>"
                          "<p><b>Games in this build:</b> %3</p>"
                          "<p>Built with Qt %4 · style: %5</p>")
                           .arg(appName(), QApplication::applicationVersion(),
                                games.isEmpty() ? tr("none") : games.join(QStringLiteral(", ")), qVersion(),
                                QApplication::style()->name()));
}

} // namespace viewer::app
