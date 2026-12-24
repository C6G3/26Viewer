#pragma once

#include "viewer/core/ContentRegistry.hpp"

#include <QImage>
#include <QWidget>

#include <memory>
#include <vector>

class QLabel;
class QLineEdit;
class QListView;
class QModelIndex;
class QSlider;
class QSortFilterProxyModel;
class QStackedWidget;
class QToolButton;
class QTreeView;

namespace viewer::app {

class PackModel;
class TileDelegate;

/// The textures of a pack (.ytd, .bpr). As a grid, all tiles have the size that is set, however many there are; as a
/// list, each has a row with its size, format and memory. Sorted by name; a double-click shows one large.
class TexturePackView : public QWidget {
    Q_OBJECT
public:
    struct Texture {
        DictionaryTexture info;
        QImage picture; ///< Small, for the tiles; null when its pixels can't be read.
        QImage solid;   ///< The same, but see withoutHiding(): what is drawn without the checkerboard.
    };
    using Pack = std::vector<Texture>; ///< In the file's order.

    explicit TexturePackView(QWidget* parent = nullptr);

    /// Reads a pack for setPack(). Big ones take a moment: call it on a worker thread.
    [[nodiscard]] static Result<Pack> read(const TextureDictionaryFormat& format, ByteSpan data);
    void setPack(std::shared_ptr<const Pack> pack);
    void clear() { setPack(nullptr); }

signals:
    /// Texture `index` (in the file's order) should be shown large.
    void textureActivated(int index);

private:
    void setListShown(bool list);
    void setTileSize(int pixels);
    void updateCount();
    void activate(const QModelIndex& index);

    PackModel* m_model;
    QSortFilterProxyModel* m_sorted;
    TileDelegate* m_tiles;
    QLabel* m_count;
    QLineEdit* m_search;
    QSlider* m_size;
    QToolButton* m_gridButton;
    QToolButton* m_listButton;
    QStackedWidget* m_views;
    QListView* m_grid;
    QTreeView* m_list;
};

} // namespace viewer::app
