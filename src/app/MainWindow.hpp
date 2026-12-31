#pragma once

#include "AssetEditor.hpp"
#include "Background.hpp"
#include "Extractor.hpp"
#include "History.hpp"
#include "Importer.hpp"
#include "Session.hpp"

#include <QMainWindow>
#include <QPointer>
#include <QTimer>

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>

class QAbstractItemView;
class QAction;
class QLabel;
class QMenu;
class QMessageBox;
class QMimeData;
class QLineEdit;
class QProgressBar;
class QStackedWidget;
class QToolButton;
class QTreeView;

namespace viewer::app {

struct AddOnNews;
struct AddOnUse;
struct BankEdit;
enum class SoundAction;

class BusyOverlay;
class FolderView;
class FolderWatcher;
class PreviewWindow;
class TextEditorWindow;
class ThemeManager;
class VfsFilterModel;
class VfsModel;

/// Outcome of a background open (game folder or archive).
struct LoadResult {
    std::shared_ptr<Session> session;
    QString error;
    QStringList warnings; ///< Extra mounts that couldn't be reopened.
};

/// Outcome of opening an archive/folder alongside the current session.
struct MountResult {
    const Session* session = nullptr; ///< The session it was mounted for.
    std::shared_ptr<Session::Extra> extra;
    QString error;
};

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    MainWindow(const GameRegistry& games, ThemeManager& theme, QWidget* parent = nullptr);
    ~MainWindow() override;

    /// Shows the game picker; returns false if the user cancelled.
    bool chooseGame();
    /// Opens a dropped / command-line path: a game install opens as that game;
    /// other folders and archives open alongside the current game (or on
    /// their own if nothing is open).
    void openPath(const QString& path);
    /// Reveals a node by location — a virtual path in the main mount
    /// ("cache/root.pak/models/a.model"), or "<source>|<path>" for an extra
    /// mount. A folder opens in the list; a file is selected in its folder and,
    /// with `openFile`, opened in a preview window.
    bool selectPath(const QString& location, bool openFile = true);
    /// Re-opens the game/archive from the previous run (saved in the settings
    /// file in %APPDATA%). Returns false if there is nothing to reopen or the
    /// user turned the option off.
    bool reopenLastSession();
    /// At the start: looks for a newer version, and gets it if the user wants that to go by itself.
    void lookForUpdates();

    /// Edit Mode unlocks replacing/restoring (off at every start).
    /// With `confirm`, the user must accept a warning before it turns on.
    void setEditMode(bool on, bool confirm = true);
    /// Something is being opened, written, or taken out.
    [[nodiscard]] bool isBusy() const;
    [[nodiscard]] bool editMode() const noexcept { return m_editMode; }

    /// Automation runs (--screenshot) pass false so they don't overwrite the
    /// user's remembered session.
    void setRememberSession(bool remember) noexcept { m_rememberSession = remember; }
    /// Automation (--screenshot --dialog): opens "goto", "recent", "settings", "games", "export"...
    void showForScreenshot(const QString& name);
    /// Automation (--screenshot): preview windows are rendered off-screen too.
    void setOffscreen(bool offscreen) noexcept { m_offscreen = offscreen; }

signals:
    /// A game or archive finished loading (or the session was closed).
    void sessionChanged();
    /// A new preview window was opened (before its file finishes loading).
    void previewOpened(PreviewWindow* window);
    /// A text editor window was opened.
    void editorOpened(TextEditorWindow* window);

protected:
    void closeEvent(QCloseEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dropEvent(QDropEvent* event) override;

private:
    void buildActions();
    void buildUi();
    /// `alongside`: files and folders to be open with it, besides those that were the last time.
    void openGame(const Game& game, const std::filesystem::path& directory,
                  const std::vector<std::filesystem::path>& alongside = {});
    /// Loads a new session (game, or else folder / archive) with `extras`
    /// mounted alongside, then selects `select`.
    void openSource(const Game* game, const std::filesystem::path& source,
                    std::vector<std::filesystem::path> extras, const QString& select);
    void openArchiveDialog();
    void openFolderDialog();
    /// Settings key listing the archives/folders opened alongside `game`
    /// (per game; standalone sessions share one list).
    [[nodiscard]] static QString extrasKey(const Game* game);
    /// Opens it alongside the current session, or on its own.
    void openArchive(const std::filesystem::path& file);
    /// Goes to the package (a car or a track in one file) that openArchive() opened, with everything in it unfolded, or shows
    /// the single file.
    void showNewPackage();
    /// The file or archive at this place on the disk, if it lies in one of the folders that are open. Null: it doesn't.
    [[nodiscard]] const VfsNode* openFile(const std::filesystem::path& file) const;
    /// The package that is selected, or the one the open folder lies in; null when there is none.
    [[nodiscard]] const VfsNode* currentPackage() const;
    /// Previews what the files of a package make together: the car on its wheels, the whole track. What it needs of
    /// the game is there when that is open, so that is opened first if its folder is known.
    void showFinished(const VfsNode* package);
    void openFolder(const std::filesystem::path& directory);
    /// Opens an archive or folder alongside the current session (in the background).
    void addMount(const std::filesystem::path& source);
    void onMountFinished();
    /// Closes an archive/folder that was opened alongside the game.
    void closeMount(const VfsNode* top);
    void startLoad(const QString& message, std::function<LoadResult()> job);
    void onLoadFinished();
    void setSession(std::shared_ptr<Session> session);
    /// What is open, how many files and how large, in the status bar. With `onlyIfShown`, not in place of
    /// something else.
    void showSummary(bool onlyIfShown = false);
    /// What is known about files that are called like archives but don't open as one, and the button for it.
    [[nodiscard]] QStringList unreadableArchives() const;
    void updateUnreadable();
    void showUnreadable();
    QWidget* buildPlaceholder();

    // Browsing: tree (folders/archives) → folder list → preview windows
    /// Shows `folder` in the list (selecting it in the tree). With `reveal`,
    /// selects the item in `folder` that leads to it (used when going up).
    void navigateTo(const VfsNode* folder, const VfsNode* reveal = nullptr);
    /// Double-click / Enter in the list: enter folders, preview files.
    void activateNode(const VfsNode* node);
    /// Opens `node` in a preview window (or brings its open window forward).
    PreviewWindow* openPreview(const VfsNode* node, bool properties = false);
    /// Shows `folder` in the list; for the tree, see navigateTo.
    void showFolder(const VfsNode* folder);
    /// To the folder around the open one.
    void goUp();
    /// To the folder that was open before this one, or that he came back from.
    void goInHistory(History::Way way);
    /// Which of the three arrows lead somewhere, and where.
    void updateNavigation();
    [[nodiscard]] const VfsNode* treeNode() const;
    /// See selectPath for the format.
    [[nodiscard]] QString locationOf(const VfsNode* node) const;
    /// For people: "cache/root.pak/models/a.model", and with the name of the folder in front for one opened alongside. Go to Path
    /// takes it.
    [[nodiscard]] QString pathOf(const VfsNode* node) const;
    [[nodiscard]] const VfsNode* findLocation(const QString& location) const;
    [[nodiscard]] std::vector<PreviewWindow*> previewWindows() const;
    /// View ▸ Go to Path… (Ctrl+L): type or paste a path (suggestions as you
    /// type) and jump there.
    void goToPath();
    /// Edit > Settings.
    void showSettings();
    /// The add-on for a game's plugin (Game::addOnTools) that is selected, or the one the open folder lies in, wherever it is on
    /// the disk; also a file that can become one.
    struct AddOnHere {
        enum class Kind { Folder, File, Convertible };
        const AddOnTools* tools = nullptr; ///< Null: there is none.
        std::filesystem::path place;
        Kind kind = Kind::Folder;
    };
    [[nodiscard]] AddOnHere currentAddOn() const;
    /// Packs or unpacks it, or offers to convert it.
    void useAddOn();
    /// Tools ▸ Addon Tools…: packing, unpacking and making add-ons (one, kept). Only games that have add-ons have it.
    void showAddOnTools();
    /// Goes to an add-on that was made just now.
    void showAddOn(const std::filesystem::path& path);
    /// Tools ▸ Hashes…: the game's names <-> numbers window (one, kept).
    void showHashes();
    /// Tools ▸ AI Assistant (MCP)…: how to connect an assistant to the MCP server (one, kept).
    void showMcp();
    /// "Updates" in the menu bar, green with a dot when there is a newer version.
    void buildUpdates(class MenuBar* bar);
    void showUpdates();
    /// Tells the user that 26Viewer closes for the new version, and does that. With `seconds` it goes on by itself.
    void offerRestart(int seconds);
    void restartForUpdate();

    // Text editing (TextEditorWindow)
    /// Whether `node` can be opened in the text editor; with `sniff`, files of
    /// unknown type are read to check that they look like text.
    [[nodiscard]] bool isEditableText(const VfsNode* node, bool sniff) const;
    /// Opens `node` in a text editor window (or brings its open one forward). False when it can't be edited as text; the user is told why,
    /// unless it `isQuiet`.
    bool openTextEditor(const VfsNode* node, bool isQuiet = false);
    [[nodiscard]] std::vector<TextEditorWindow*> editorWindows() const;
    /// Writes an editor's text into the game (asks for Edit Mode and confirmation).
    void saveEditedText(TextEditorWindow* editor, const QByteArray& bytes);

    // Taking files out (see Extractor)
    /// As they are, or converted for other programs where that is possible: he is asked.
    void exportNodes(const std::vector<const VfsNode*>& nodes, QWidget* dialogParent = nullptr);
    /// Writes them, after a question if something is there already.
    void writeItems(std::vector<exporting::Item> items, const std::filesystem::path& folder, const exporting::Formats& formats, bool isExport,
                    QWidget* parent);
    void onExtractFinished();

    // Import: the user's own files, converted into what the game needs (MainWindowImport.cpp)
    void buildImportActions();
    void updateImportActions(bool busy, const std::vector<const VfsNode*>& nodes);
    /// Asks for files (or a `folder`) for `node`: songs for a sound bank, pictures for a texture or a file with several. For any
    /// other file they go into the folder around it.
    void chooseImport(const VfsNode* node, bool folder, QWidget* dialogParent = nullptr);
    /// The same for files that are known, because they were dropped.
    void importInto(const VfsNode* node, const QStringList& paths, QWidget* dialogParent = nullptr);
    void importSounds(const VfsNode* node, const QStringList& files, QWidget* parent);
    void importPicture(const VfsNode* node, const QStringList& files, QWidget* parent);
    void importFont(const VfsNode* node, const QStringList& files, QWidget* parent);
    void importTextures(const VfsNode* node, const QStringList& files, QWidget* parent);
    /// Pictures and fonts become those of the game where the folder has some; what nothing can be made of goes in as it is.
    void importIntoFolder(const VfsNode* folder, const QStringList& paths, QWidget* parent);
    /// isRest: files with the same names have taken their places already.
    void convertIntoFolder(const VfsNode* folder, const QStringList& paths, QWidget* parent, bool isRest = false);
    /// Whether the user has said already what is to be done: typed the new name, or pressed Save. Then he is only asked when there is something
    /// that he should know.
    enum class Decided { No, Yes };
    /// Replaces, renames or deletes sounds of the bank shown in `window`, or has the game play them.
    void changeSounds(PreviewWindow* window, SoundAction action, const QList<int>& chosen);
    struct SoundQuestion {
        QString verb;      ///< On the button, and in the title.
        QString text;
        QString done;      ///< For the status bar afterwards.
        QString source;    ///< The file or files that something comes from; empty when none does.
        QStringList facts{}; ///< More about it.
        Decided decided = Decided::No;
    };
    /// Shows what happens to the bank `node` and to other files, and does it if the user agrees.
    void confirmSounds(const VfsNode* node, Result<BankEdit> edit, const SoundQuestion& question, QWidget* parent);
    /// Texture `index` of the file shown in `window` from picture `file` (its
    /// Textures window); an empty `file` asks for one.
    void replaceTexture(PreviewWindow* window, int index, QString file);
    /// Renames or removes textures of the file shown in `window`; `note` is shown when asking.
    void changeTextures(PreviewWindow* window, const QString& note,
                        std::function<Result<DictionaryImport>(const Session&, const VfsNode&)> change, Decided decided);
    /// Shows the outcome of a texture dictionary change and asks to write it.
    /// Without a `source` it is the user's own change to the file.
    void confirmDictionaryImport(const VfsNode* node, Result<DictionaryImport> result, const QString& source,
                                 QWidget* parent, Decided decided = Decided::No);
    /// Turns Edit Mode on if it's off (the user confirms); false if it stays off.
    bool ensureEditMode();
    /// Whether the open files can be changed right now.
    [[nodiscard]] bool isReadyForChange() const;
    /// A change is being written, or it is on the disk and the tree doesn't know of it yet. The tree says where the files lie in an archive, and that is
    /// what a change changes. So until then nothing is read for another change, written or exported.
    [[nodiscard]] bool isChanging() const;
    /// The tree knows of the last change: the next one can come.
    void settled();
    /// Says at the pointer why nothing happens for now.
    void sayWait(QWidget* asked) const;

    /// What dropping files somewhere does.
    struct Drop {
        enum class Action {
            Nothing,
            Refuse,
            Open,    ///< An archive or a folder, to look at.
            Replace, ///< The file `node`, with one of the same type.
            Import,  ///< Into `node`, converted.
            Add,     ///< Into the folder `node`.
        };
        Action action = Action::Nothing;
        const VfsNode* node = nullptr;
        QString text; ///< The same in words, or the reason for a refusal.
    };
    /// For files over `node` (null: over nothing) where `folder` is open.
    [[nodiscard]] Drop dropOn(const VfsNode* node, const VfsNode* folder, const QStringList& files) const;
    void finishDrop(const Drop& drop, const QStringList& files, QWidget* parent);

    // Replacing assets (see AssetEditor)
    void replaceSelected();
    /// Import Folder, for one that is laid out like `target`, say a copy that was taken out of it: each file in there replaces the one at
    /// the same path.
    void replaceMatching(const VfsNode* target, const QString& folder, BatchReplace batch, QWidget* parent);
    /// Asks for a replacement file for `node`, then replaces it.
    void replaceWithDialog(const VfsNode* node, QWidget* dialogParent);
    void replaceNode(const VfsNode* node, const QString& file, QWidget* dialogParent = nullptr);
    /// Confirms a checked replacement with the user and starts it.
    /// `edited`: the new contents are the user's own edits rather than a file.
    bool confirmAndReplace(ReplacePlan plan, bool edited, QWidget* dialogParent, Decided decided = Decided::No);
    /// Runs an edit in the background, with `message` on a popup over `asked`, the window that it was started from (nothing: this one).
    /// `select` is shown afterwards.
    void showEditPace();
    void startEdit(const QString& message, const QString& select, const QFuture<EditResult>& job, QWidget* asked = nullptr);
    void restoreOriginal();
    void onEditFinished();
    [[nodiscard]] const VfsNode* nodeAt(const QAbstractItemView* view, const QPoint& pos) const;
    void rememberSession() const;
    /// File ▸ Open Recent: games, archives and folders opened lately (newest
    /// first, at most kRecentCount), kept in the settings file.
    void addRecent(const QString& kind, const QString& gameId, const std::filesystem::path& path) const;
    void populateRecentMenu();
    /// Shows/hides the red "not backed up" banners (folder list and preview windows).
    void updateBackupBanner();
    /// Backs up the archive, the file or the add-on that `node` belongs to, in the background.
    void backupNode(const VfsNode* node);

    // Changing what archives hold (MainWindowArchives.cpp)
    struct ArchiveActions {
        QAction* addFiles = nullptr;
        QAction* addFolder = nullptr;
        QAction* newFolder = nullptr;
        QAction* newArchive = nullptr;
        QAction* rename = nullptr;
        QAction* remove = nullptr;
        QAction* copyToMods = nullptr;
        QAction* tidyUp = nullptr;
        QAction* saveArchive = nullptr;
    };
    void buildArchiveActions();
    void addArchiveActions(QMenu* menu, bool onlyEnabled) const;
    void updateArchiveActions(bool busy, const std::vector<const VfsNode*>& nodes);
    /// The selected folder or archive, else the open one, if files can be put into it.
    [[nodiscard]] const VfsNode* addTarget() const;
    /// Asks for files (or a folder) to add.
    void addFiles(bool folder);
    void addToFolder(const VfsNode* folder, const QStringList& paths);
    void makeNew(bool archive);
    void renameSelected();
    void deleteSelected();
    void tidyUpArchive();
    void saveArchive();
    /// Where the copy of the game's own archive around `node` goes; empty when there is no such place.
    [[nodiscard]] std::filesystem::path modCopyOf(const VfsNode& node) const;
    /// Shows `node` in the copy of its archive, which is made first when there is none. The text of the
    /// editor window that `asked` for it goes into the copy from then on.
    void goToModCopy(const VfsNode* node, QWidget* asked = nullptr);
    /// True if the archive around `node` may be changed where it is. For a game's own archive the user
    /// decides, and may go to a copy instead (false).
    bool settleOriginal(const VfsNode* node, QWidget* parent);
    /// Asks `question` in `box` before a change in these files on the disk. When one has no backup it says so, until the user doesn't want to
    /// hear that any more. It never makes one. False: the user cancelled.
    [[nodiscard]] bool askToChange(QMessageBox& box, const QString& question, const QString& verb, const std::vector<std::filesystem::path>& files,
                                   Decided decided = Decided::No);
    [[nodiscard]] bool confirmChanges(const std::vector<std::filesystem::path>& files, const QString& title, const QString& question,
                                      const QString& verb, QWidget* parent = nullptr, Decided decided = Decided::No);
    /// The same for what `plan` writes to.
    [[nodiscard]] bool confirmArchiveChange(const ArchivePlan& plan, const QString& title, const QString& question, const QString& verb,
                                            QWidget* parent = nullptr, Decided decided = Decided::No);
    struct LinkedQuestion {
        QString title; ///< Also what the button says.
        QString text;
        QString select;                              ///< What is shown afterwards.
        std::shared_ptr<const AddOnNews> news = {}; ///< What add-ons don't know then, see offerAddOns.
        Decided decided = Decided::No;
    };
    /// Makes changes in several files that belong together, if the user agrees: `change` is about `node`.
    void makeLinkedChange(const VfsNode* node, LinkedChange change, const LinkedQuestion& question, QWidget* parent);
    /// "cache\\root.pak", for a file or folder on the disk.
    [[nodiscard]] QString placeName(const std::filesystem::path& place) const;
    /// Another name for a bank of sounds: what plays its sounds follows.
    void renameBank(const VfsNode* node, const QString& name);

    // Add-ons that play a sound of the game which has another name now, or is gone (MainWindowAddOns.cpp)
    /// What the user can be asked about afterwards. `location`: where the bank is then.
    [[nodiscard]] static std::shared_ptr<const AddOnNews> newsFor(std::optional<AddOnNews> news, const QString& location);
    /// Asks whether the add-ons are to be looked at. None of them has been opened yet.
    void offerAddOns(const std::shared_ptr<const AddOnNews>& news);
    /// Looks at them in the background. The windows can be used meanwhile, and the user can stop it.
    void searchAddOns(const std::shared_ptr<const AddOnNews>& news);
    /// Shows which of them play it, and changes them if the user agrees.
    void changeAddOns(const AddOnNews& news, const std::vector<AddOnUse>& uses);
    /// Does it as soon as the files are free and no other window asks something. Never when another game was opened meanwhile.
    void whenFree(std::function<void()> then);
    int m_waiting = 0; ///< So much is still to come this way.

    // Keeping up with the disk (MainWindowRefresh.cpp)
    struct RefreshJob;
    void buildRefresh();
    /// Tells the FolderWatcher what is open now.
    void watchFolders();
    /// The session is another one: nothing that was noted for a refresh means anything any more.
    void forgetRefresh();
    /// Looks on the disk what is different at `node` and in it, and tells the user how it went.
    void refresh(const VfsNode* node);
    /// The same for what an edit has `written`, without a word; then shows `select`. The text in `savedIn` is what
    /// is in the file now.
    void refreshAfterEdit(const std::vector<std::filesystem::path>& written, const QString& select,
                          TextEditorWindow* savedIn);
    /// Some program changed files in the open folders.
    void onFilesChanged();
    /// Notes a node, or a place on the disk, for the next refresh.
    void lookAt(const VfsNode* node, bool deep, bool force);
    void lookAtDisk(const std::filesystem::path& place, bool force);
    void startRefresh();
    void applyRefresh();
    /// Whether the tree doesn't show yet what is on the disk.
    [[nodiscard]] bool isRefreshing() const;
    /// The tree has changed: brings the folder list, the preview windows and the text editors along.
    void followTree(const RefreshJob& job, const VfsUpdate& done, const std::vector<const VfsNode*>& openFolders,
                    const std::map<const PreviewWindow*, const Archive*>& archives);

    void showTreeContextMenu(const QPoint& pos);
    void showListContextMenu(const QPoint& globalPos);
    [[nodiscard]] std::vector<const VfsNode*> selectedNodes() const;
    void updateActions();
    /// Shows one of the windows with tools, in front.
    void showTools(QWidget* window);
    /// All windows that are open beside this one.
    [[nodiscard]] std::vector<QWidget*> otherWindows() const;
    /// The menu with them: one that is behind the others comes to the front.
    void fillWindowMenu(QMenu* menu);
    /// Closes them all. An editor with changes asks first, and can stay.
    void closeOthers();
    /// What Explorer can show of a node: the file or folder itself, or the archive that it lies in.
    [[nodiscard]] std::filesystem::path placeOnDisk(const VfsNode& node) const;
    void showAbout();

    const GameRegistry& m_games;
    ThemeManager& m_theme;
    std::shared_ptr<Session> m_session;
    std::unique_ptr<class AddOnWindow> m_addOnWindow; ///< The windows with tools are made when they are asked for first, and then kept.
    QAction* m_addOnToolsAction = nullptr;
    QAction* m_addOnAction = nullptr; ///< See useAddOn.
    std::unique_ptr<class HashWindow> m_hashWindow;
    QAction* m_hashesAction = nullptr;
    std::unique_ptr<class McpWindow> m_mcpWindow;
    class Updater* m_updater = nullptr;
    std::unique_ptr<class UpdateWindow> m_updateWindow;
    QAction* m_updatesAction = nullptr;
    JobWatcher<LoadResult>* m_loadWatcher;
    JobWatcher<ExtractSummary>* m_extractWatcher;
    JobWatcher<EditResult>* m_editWatcher;
    QString m_extractTarget;
    bool m_exporting = false;             ///< The running extraction job is an Export.
    QPointer<QWidget> m_extractParent;    ///< The window it was started from.
    QPointer<QWidget> m_editAsked;        ///< And the one of the running edit.
    QTimer m_editPace;                    ///< Looks how far that is.
    QString m_pendingSelect; ///< Selected once the next session finishes loading.
    std::filesystem::path m_toShow; ///< The file being opened, see showNewPackage.
    bool m_toShowFinished = false;  ///< And whether to show what it makes, see showFinished.
    struct Reopen {
        const Game* game = nullptr; ///< Null for a standalone archive or folder.
        std::filesystem::path source;
        std::vector<std::filesystem::path> extras;
    };
    std::optional<Reopen> m_reopen; ///< What to reopen after a restore closed the session.
    std::filesystem::path m_openAfterEdit; ///< Opened alongside once the running edit is done.
    std::shared_ptr<const AddOnNews> m_newsForAddOns; ///< Of the running edit, see offerAddOns.
    std::function<void()> m_afterEdit;                ///< What comes next, once the running edit has worked.
    std::set<std::filesystem::path> m_changeableOriginals; ///< The game's own archives the user decided to change.
    QStringList m_shownWarnings; ///< About archives opened alongside: each is shown once, not after every edit.

    VfsModel* m_model;
    VfsFilterModel* m_treeFilter; ///< Folders and archives only.
    QStackedWidget* m_leftStack;
    QTreeView* m_tree;
    QWidget* m_placeholder;
    FolderView* m_folderView;
    std::vector<QPointer<PreviewWindow>> m_previews; ///< Open preview windows (null once closed).
    std::vector<QPointer<TextEditorWindow>> m_editors; ///< Open text editors (null once closed).
    QPointer<TextEditorWindow> m_savingEditor; ///< The editor whose save is running.
    QLineEdit* m_search;
    QLabel* m_statusLabel;
    QProgressBar* m_progress;
    BusyOverlay* m_busy = nullptr; ///< "Opening Blur…" popup over the window while a game or archive opens.
    QToolButton* m_cancel;
    QToolButton* m_unreadable = nullptr; ///< In the status bar: how many archives don't open.
    JobWatcher<MountResult>* m_mountWatcher;

    FolderWatcher* m_folderWatcher = nullptr;
    JobWatcher<std::shared_ptr<RefreshJob>>* m_refreshWatcher = nullptr;
    bool m_isSettling = false;                          ///< See isChanging(): the change is written, and the tree is about to follow.
    std::shared_ptr<RefreshJob> m_nextRefresh;          ///< Noted so far.
    std::shared_ptr<RefreshJob> m_found;                ///< Waits until the tree may change.
    std::vector<std::unique_ptr<VfsNode>> m_goneNodes;  ///< Left the tree with the last refresh.
    bool m_changingTree = false;                        ///< What the views say meanwhile means nothing.
    QString m_summary;                                  ///< See showSummary().

    QAction* m_openGameAction = nullptr;
    QAction* m_openArchiveAction = nullptr;
    QAction* m_openFolderAction = nullptr;
    QAction* m_exportAction = nullptr;
    QAction* m_exportAllAction = nullptr;
    struct ImportActions {
        QMenu* menu = nullptr;           ///< With the two below.
        QAction* files = nullptr;
        QAction* folder = nullptr;
        QToolButton* button = nullptr;   ///< Files at once, both behind its arrow.
    };
    ImportActions m_import;
    /// What is being dragged over the window and what is under it, looked up once (it needs a look into the files).
    struct Dragged {
        QStringList files;
        bool canOpen = false;
        const VfsNode* node = nullptr;
        ImportKind kind = ImportKind::None;
        bool isWelcome = false; ///< The node can take all of them in.
    };
    mutable Dragged m_dragged;
    QAction* m_copyPathAction = nullptr;
    QAction* m_revealAction = nullptr;
    QAction* m_replaceAction = nullptr;
    QAction* m_restoreAction = nullptr;
    ArchiveActions m_archiveActions;
    QAction* m_editTextAction = nullptr;
    QAction* m_finishedAction = nullptr; ///< See showFinished.
    QMenu* m_recentMenu = nullptr;
    QAction* m_editModeAction = nullptr;
    QAction* m_backAction = nullptr;
    QAction* m_forwardAction = nullptr;
    QAction* m_upAction = nullptr;
    History m_history;
    std::filesystem::path m_historySource; ///< What was open when it was made.
    bool m_isInHistory = false;            ///< A step through it isn't one more to remember.
    QAction* m_refreshAction = nullptr;
    QAction* m_autoRefreshAction = nullptr;
    QAction* m_openAction = nullptr;
    QAction* m_propertiesAction = nullptr;
    bool m_editMode = false;
    bool m_rememberSession = true;
    bool m_offscreen = false;
};

} // namespace viewer::app
