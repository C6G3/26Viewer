#pragma once

#include "Session.hpp"
#include "SoundBanks.hpp"

#include <QList>
#include <QMainWindow>
#include <QPointer>

#include <functional>
#include <memory>

class QAction;

namespace viewer::app {

class PreviewPane;
struct EditNotice;
class TextureBrowser;

/// What a window says to files that are dragged over it.
struct DropAnswer {
    bool isWelcome = false;
    QString text; ///< What dropping them does, or why they can't be dropped.
};

/// A separate window showing one file (opened by double-clicking it in the
/// folder list). Several can be open at once. Its toolbar is the
/// place for per-file tools and adjustments.
///
/// The window remembers where its file lives (its location), so after the
/// session is reloaded (e.g. a replace) the main window can point it at the
/// new node.
class PreviewWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit PreviewWindow(QWidget* parent = nullptr);
    ~PreviewWindow() override;

    void setSession(std::shared_ptr<Session> session);
    /// Shows `node` (from the current session); `properties` opens the Properties tab.
    void showNode(const VfsNode* node, bool properties = false);
    /// The file was written anew: shows what is in it now, at the same place (see PreviewPane::reload).
    void reload();
    /// The file is gone. The window waits for it to come back.
    void showGone();
    [[nodiscard]] const VfsNode* node() const;
    /// Where the file lives (see MainWindow::selectPath); survives a reload.
    void setLocation(const QString& location) { m_location = location; }
    [[nodiscard]] const QString& location() const noexcept { return m_location; }
    [[nodiscard]] PreviewPane* pane() const noexcept { return m_pane; }
    /// The open Textures window for this file, if any.
    [[nodiscard]] TextureBrowser* textureBrowser() const;
    /// Opens (or brings forward) the Textures window for this file, at texture `index` if one is given.
    void showTextures(int index = -1);

    void setEditNotice(const EditNotice& notice);
    void setBackupInProgress(bool running);
    /// Decides about files that are dropped on the window (see filesDropped).
    void setDropCheck(std::function<DropAnswer(const QStringList& files)> check) { m_dropCheck = std::move(check); }
    /// Whether Import… applies to a node.
    void setImportCheck(std::function<bool(const VfsNode*)> check) { m_importCheck = std::move(check); }

signals:
    /// Another file of its kind is to take this one's place: the user picks it.
    void replaceRequested();
    /// Files that the drop check welcomed: they replace this window's file, or go into it.
    void filesDropped(const QStringList& files);
    /// "Show in List": reveal the file in the main window.
    void revealRequested();
    void backupRequested();
    /// "Edit" on a text preview: open this file in the text editor.
    void editRequested();
    /// Something is to be done with these sounds of the shown bank.
    void soundsRequested(SoundAction action, const QList<int>& sounds);
    /// From the textures, in here or in their own window: replace texture `index` / import a folder.
    void replaceTextureRequested(int index, const QString& file);
    void importTexturesRequested(const QStringList& files);
    void renameTextureRequested(int index, const QString& name);
    void removeTexturesRequested(const QList<int>& indices);
    /// The Export… / Import… buttons.
    void exportRequested();
    void importRequested(bool folder);
    /// F5: look whether the file has changed.
    void refreshRequested();
    /// Another file that this one uses was clicked: open it.
    void fileRequested(const VfsNode* node);

protected:
    void closeEvent(QCloseEvent* event) override;
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dragMoveEvent(QDragMoveEvent* event) override;
    void dropEvent(QDropEvent* event) override;

private:
    void updateTitle();
    void updateActions();
    /// What the user does with textures goes to the main window.
    void listenTo(TextureBrowser* textures);
    /// Which buttons make sense for the file, and the open Textures window.
    void followNode();

    PreviewPane* m_pane;
    QPointer<TextureBrowser> m_textures; ///< Its own window; closed with this one.
    QString m_location;
    std::function<DropAnswer(const QStringList&)> m_dropCheck;

    QAction* m_revealAction;
    QAction* m_exportAction;
    QAction* m_importAction;
    QAction* m_importFolderAction;
    QAction* m_texturesAction; ///< For models with textures in them. (A pack of textures shows them in here.)
    std::function<bool(const VfsNode*)> m_importCheck;
};

} // namespace viewer::app
