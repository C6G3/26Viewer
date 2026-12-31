#pragma once

#include "Session.hpp"

#include <QFutureWatcher>
#include <QImage>
#include <QWidget>

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

class QAction;
class QLabel;
class QListWidgetItem;
class QMimeData;
class QLineEdit;
class QListWidget;
class QPushButton;

namespace viewer::app {

class BusyOverlay;
class ImageView;

/// The textures inside one file (a "texture dictionary", e.g. a Blur model):
/// thumbnails on the left, the selected texture large on the right with its
/// size, pixel format and mip levels. Export (as pictures, or as .dds with the
/// stored pixels) works here; Replace and Import ask the main window, which
/// writes through Edit Mode like every other change. Pictures
/// dragged from Explorer replace the texture they are dropped on (one
/// picture), or the textures named after them (dropped anywhere else).
/// In files that can be written anew textures can be added, renamed and removed too.
/// Of a pack it is what the preview shows; the textures of a 3D model have it as a window of its own.
class TextureBrowser : public QWidget {
    Q_OBJECT
public:
    /// Without a parent it is a window.
    explicit TextureBrowser(QWidget* parent = nullptr);
    ~TextureBrowser() override;

    /// Shows the textures of `node` (reloaded after the file changes).
    void setSource(std::shared_ptr<Session> session, const VfsNode* node);
    /// Selects texture `index` (in the file's order), as soon as they are read.
    void showTexture(int index);
    [[nodiscard]] const VfsNode* node() const noexcept { return m_node; }
    [[nodiscard]] bool isReading() const { return m_watcher->isRunning(); }

signals:
    /// The textures are shown.
    void loaded();
    /// Texture `index` should be replaced by `file` (empty: the user picks one).
    void replaceRequested(int index, const QString& file);
    /// Pictures matched to the textures by name (empty: from a folder the user picks).
    void importRequested(const QStringList& files);
    void renameRequested(int index, const QString& name);
    void removeRequested(const QList<int>& indices);

protected:
    void closeEvent(QCloseEvent* event) override;
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dragMoveEvent(QDragMoveEvent* event) override;
    void dragLeaveEvent(QDragLeaveEvent* event) override;
    void dropEvent(QDropEvent* event) override;

private:
    struct Entry {
        DictionaryTexture info;
        QString file; ///< What a file with it is called, without an extension.
        Result<image::Surfaces> pixels; ///< As stored; a picture is made when it is shown.
        QImage thumbnail;
    };
    struct Loaded {
        bool canRebuild = false;
        std::vector<Entry> entries;
        QString error;
    };

    void applyLoaded();
    void filter(const QString& text);
    void showCurrent();
    void updateButtons();
    [[nodiscard]] std::vector<int> selected() const;
    /// True if textures can be added, renamed and removed.
    [[nodiscard]] bool canRebuild() const;
    void addTextures();
    void renameTexture();
    void removeTextures();
    void showListMenu(const QPoint& pos);
    void exportTextures(const std::vector<int>& indices);
    /// A texture, and the file that it goes into.
    struct Target {
        int index = 0;
        std::filesystem::path file;
    };
    /// Writes textures into a folder, after a question if some are there already.
    void write(const std::vector<int>& indices, const std::filesystem::path& folder, const std::string& format, const QString& title);
    void writeTo(const std::vector<Target>& targets, const QString& format, const QString& title);
    [[nodiscard]] QString details(const DictionaryTexture& t) const;
    /// The most detailed level of texture `index` (null if it can't be read).
    [[nodiscard]] QImage picture(int index) const;
    [[nodiscard]] const Entry& entry(int index) const { return m_loaded.entries[static_cast<std::size_t>(index)]; }
    /// The pictures (png/dds/jpg/bmp files) being dragged in, if any.
    [[nodiscard]] QStringList droppedPictures(const QMimeData* mime) const;
    /// The texture row under `pos` (window coordinates), if any.
    [[nodiscard]] QListWidgetItem* rowAt(const QPoint& pos) const;

    std::shared_ptr<Session> m_session;
    const VfsNode* m_node = nullptr;
    int m_wanted = -1; ///< The texture to select when they are read.
    Loaded m_loaded;
    QFutureWatcher<Loaded>* m_watcher;

    QLineEdit* m_search;
    QLabel* m_count;
    QListWidget* m_list;
    QLabel* m_name;
    QLabel* m_details;
    ImageView* m_view;
    QPushButton* m_exportAll;
    QPushButton* m_exportSelected;
    QPushButton* m_replace;
    QPushButton* m_import;
    QAction* m_add;
    QAction* m_rename;
    QAction* m_remove;
    QWidget* m_listTools; ///< The three above; hidden for files that can't be written anew.
    QLabel* m_told;       ///< What was written last.
    BusyOverlay* m_busy;  ///< While they are read.
};

} // namespace viewer::app
