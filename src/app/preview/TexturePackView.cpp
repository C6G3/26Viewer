#include "TexturePackView.hpp"

#include "../QtConvert.hpp"
#include "../ToggleButton.hpp"
#include "Checkerboard.hpp"

#include <QAbstractTableModel>
#include <QAction>
#include <QButtonGroup>
#include <QClipboard>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QLocale>
#include <QPainter>
#include <QSettings>
#include <QSlider>
#include <QSortFilterProxyModel>
#include <QStackedWidget>
#include <QStyledItemDelegate>
#include <QTimer>
#include <QTreeView>
#include <QVBoxLayout>

#include <algorithm>

namespace viewer::app {

namespace {

constexpr int kSmallestTile = 64;
constexpr int kLargestTile = 256;
constexpr int kMargin = 8;    // around a tile's picture
constexpr int kNameLines = 2; // names are long: "vehicle_generic_smallspecmap"
constexpr int kListIcon = 40;

/// `picture` as large as fits into a square, on the checkerboard if that is on. The thin outline shows where a white
/// one ends on a white background.
void drawPicture(QPainter& painter, const QRect& square, const TexturePackView::Texture& texture, const QPalette& palette)
{
    const QImage& picture = Checkerboard::shared().isOn() ? texture.picture : texture.solid;
    if (picture.isNull())
        return;
    QRect area(QPoint(), picture.size().scaled(square.size(), Qt::KeepAspectRatio).expandedTo({1, 1}));
    area.moveCenter(square.center());
    Checkerboard::shared().paint(painter, area, palette);
    painter.save();
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    painter.drawImage(area, picture);
    QColor outline = palette.color(QPalette::Text);
    outline.setAlphaF(0.2f);
    painter.setPen(outline);
    painter.drawRect(area.adjusted(0, 0, -1, -1));
    painter.restore();
}

/// `name` broken into lines that fit; what doesn't fit into the last one is cut out of its middle.
QStringList linesOf(const QString& name, const QFontMetrics& font, int width)
{
    QStringList lines;
    QString rest = name;
    while (lines.size() + 1 < kNameLines && font.horizontalAdvance(rest) > width) {
        qsizetype count = rest.size();
        while (count > 1 && font.horizontalAdvance(rest.first(count)) > width)
            --count;
        if (const qsizetype gap = rest.lastIndexOf(QLatin1Char('_'), count - 1); gap > count / 2)
            count = gap + 1; // rather between two words
        lines << rest.first(count);
        rest = rest.sliced(count);
    }
    return lines << font.elidedText(rest, Qt::ElideMiddle, width);
}

} // namespace

/// One row per texture. The grid shows only the first column.
class PackModel : public QAbstractTableModel {
public:
    enum Column { Name, Size, Format, Levels, Memory, ColumnCount };
    static constexpr int kSortRole = Qt::UserRole;

    using QAbstractTableModel::QAbstractTableModel;

    void setPack(std::shared_ptr<const TexturePackView::Pack> pack)
    {
        beginResetModel();
        m_pack = std::move(pack);
        endResetModel();
    }
    void setPalette(const QPalette& palette) { m_palette = palette; }
    /// The pictures have to be drawn anew.
    void refresh()
    {
        if (rowCount() > 0)
            emit dataChanged(index(0, Name), index(rowCount() - 1, Name), {Qt::DecorationRole});
    }
    [[nodiscard]] const TexturePackView::Texture& at(int row) const { return (*m_pack)[static_cast<std::size_t>(row)]; }

    int rowCount(const QModelIndex& parent = {}) const override
    {
        return m_pack && !parent.isValid() ? static_cast<int>(m_pack->size()) : 0;
    }
    int columnCount(const QModelIndex& parent = {}) const override { return parent.isValid() ? 0 : ColumnCount; }
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override
    {
        if (role == Qt::TextAlignmentRole && section >= Levels)
            return QVariant(Qt::AlignRight | Qt::AlignVCenter);
        if (orientation != Qt::Horizontal || role != Qt::DisplayRole)
            return {};
        switch (section) {
        case Name: return TexturePackView::tr("Name");
        case Size: return TexturePackView::tr("Size");
        case Format: return TexturePackView::tr("Format");
        case Levels: return TexturePackView::tr("Mip levels");
        case Memory: return TexturePackView::tr("Memory");
        default: return {};
        }
    }
    QVariant data(const QModelIndex& index, int role) const override
    {
        if (!index.isValid())
            return {};
        const DictionaryTexture& t = at(index.row()).info;
        const auto memory = static_cast<qint64>(image::chainSize(t.format, t.width, t.height, t.mipCount));
        const QString name = toQString(t.name);
        const QString size = QStringLiteral("%1 × %2").arg(t.width).arg(t.height);
        const QString format = toQString(image::pixelFormatName(t.format));
        if (role == Qt::ToolTipRole)
            return TexturePackView::tr("%1\n%2 · %3 · %n mip level(s)", nullptr, static_cast<int>(t.mipCount))
                .arg(name, size, format);
        if (role == Qt::TextAlignmentRole && index.column() >= Levels)
            return QVariant(Qt::AlignRight | Qt::AlignVCenter);
        if (role == Qt::DecorationRole && index.column() == Name) {
            QPixmap icon(kListIcon, kListIcon);
            icon.fill(Qt::transparent);
            QPainter painter(&icon);
            drawPicture(painter, icon.rect(), at(index.row()), m_palette);
            return icon;
        }
        if (role != Qt::DisplayRole && role != kSortRole)
            return {};
        const bool sort = role == kSortRole;
        switch (index.column()) {
        case Name: return sort ? name.toLower() : name;
        case Size: return sort ? QVariant(static_cast<qulonglong>(t.width) * t.height) : QVariant(size);
        case Format: return format;
        case Levels: return t.mipCount;
        case Memory:
            return sort ? QVariant(memory)
                        : QVariant(QLocale().formattedDataSize(memory, 1, QLocale::DataSizeTraditionalFormat));
        default: return {};
        }
    }

private:
    std::shared_ptr<const TexturePackView::Pack> m_pack;
    QPalette m_palette;
};

/// A tile of the grid: the picture, and its name under it.
class TileDelegate : public QStyledItemDelegate {
public:
    TileDelegate(const PackModel& model, const QSortFilterProxyModel& sorted, QObject* parent)
        : QStyledItemDelegate(parent), m_model(model), m_sorted(sorted)
    {
    }
    void setTileSize(int pixels) { m_size = pixels; }
    [[nodiscard]] QSize cell(const QFontMetrics& font) const
    {
        return {m_size + 2 * kMargin, m_size + kNameLines * font.height() + 3 * kMargin};
    }
    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex&) const override { return cell(option.fontMetrics); }
    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        QStyleOptionViewItem frame = option;
        const QStyle* style = option.widget->style();
        style->drawPrimitive(QStyle::PE_PanelItemViewItem, &frame, painter, option.widget); // selected, under the mouse
        painter->save();
        const QRect square(option.rect.left() + kMargin, option.rect.top() + kMargin, m_size, m_size);
        drawPicture(*painter, square, m_model.at(m_sorted.mapToSource(index).row()), option.palette);
        const QStringList lines = linesOf(index.data().toString(), option.fontMetrics, m_size);
        const QRect under(square.left(), square.bottom() + kMargin, m_size, kNameLines * option.fontMetrics.height());
        painter->drawText(under, Qt::AlignHCenter | Qt::AlignTop, lines.join(QLatin1Char('\n')));
        painter->restore();
    }

private:
    const PackModel& m_model;
    const QSortFilterProxyModel& m_sorted;
    int m_size = 128;
};

TexturePackView::TexturePackView(QWidget* parent)
    : QWidget(parent), m_model(new PackModel(this)), m_sorted(new QSortFilterProxyModel(this)),
      m_tiles(new TileDelegate(*m_model, *m_sorted, this)), m_count(new QLabel(this)), m_search(new QLineEdit(this)),
      m_size(new QSlider(Qt::Horizontal, this)), m_gridButton(makeToggle(tr("Grid"), this)),
      m_listButton(makeToggle(tr("List"), this)), m_views(new QStackedWidget(this)), m_grid(new QListView(this)),
      m_list(new QTreeView(this))
{
    m_model->setPalette(palette());
    m_sorted->setSourceModel(m_model);
    m_sorted->setSortRole(PackModel::kSortRole);
    m_sorted->setFilterCaseSensitivity(Qt::CaseInsensitive);
    m_sorted->sort(PackModel::Name);

    m_grid->setModel(m_sorted);
    m_grid->setItemDelegate(m_tiles);
    m_grid->setViewMode(QListView::IconMode);
    m_grid->setResizeMode(QListView::Adjust);
    m_grid->setMovement(QListView::Static);
    m_grid->setUniformItemSizes(true);
    m_grid->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_grid->setFrameShape(QFrame::NoFrame);
    m_list->setModel(m_sorted);
    m_list->setIconSize({kListIcon, kListIcon});
    m_list->setRootIsDecorated(false);
    m_list->setUniformRowHeights(true);
    m_list->setSortingEnabled(true);
    m_list->sortByColumn(PackModel::Name, Qt::AscendingOrder);
    m_list->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_list->setFrameShape(QFrame::NoFrame);
    m_list->header()->setStretchLastSection(false);
    m_list->header()->setSectionResizeMode(PackModel::Name, QHeaderView::Stretch);
    for (const int column : {PackModel::Size, PackModel::Format, PackModel::Levels, PackModel::Memory})
        m_list->header()->setSectionResizeMode(column, QHeaderView::ResizeToContents);
    m_views->addWidget(m_grid);
    m_views->addWidget(m_list);
    for (QAbstractItemView* view : {static_cast<QAbstractItemView*>(m_grid), static_cast<QAbstractItemView*>(m_list)}) {
        connect(view, &QAbstractItemView::activated, this, &TexturePackView::activate);
        auto* open = new QAction(tr("Show Large"), view);
        connect(open, &QAction::triggered, this, [this, view] { activate(view->currentIndex()); });
        auto* copy = new QAction(tr("Copy Name"), view);
        copy->setShortcut(QKeySequence::Copy);
        copy->setShortcutContext(Qt::WidgetShortcut);
        connect(copy, &QAction::triggered, this, [view] {
            QGuiApplication::clipboard()->setText(view->currentIndex().siblingAtColumn(PackModel::Name).data().toString());
        });
        view->addActions({open, copy});
        view->setContextMenuPolicy(Qt::ActionsContextMenu);
    }

    m_search->setPlaceholderText(tr("Search textures"));
    m_search->setClearButtonEnabled(true);
    m_search->setMaximumWidth(220);
    connect(m_search, &QLineEdit::textChanged, this, [this](const QString& text) {
        m_sorted->setFilterFixedString(text.trimmed());
        updateCount();
    });

    QSettings settings;
    m_size->setRange(kSmallestTile, kLargestTile);
    m_size->setFixedWidth(100);
    m_size->setToolTip(tr("Size of the tiles"));
    m_size->setValue(std::clamp(settings.value("preview/textures/tile", 128).toInt(), kSmallestTile, kLargestTile));
    setTileSize(m_size->value());
    connect(m_size, &QSlider::valueChanged, this, &TexturePackView::setTileSize);
    auto* remember = new QTimer(this); // not at every step of the slider
    remember->setSingleShot(true);
    remember->setInterval(500);
    connect(m_size, &QSlider::valueChanged, remember, qOverload<>(&QTimer::start));
    connect(remember, &QTimer::timeout, this, [this] { QSettings().setValue("preview/textures/tile", m_size->value()); });

    m_gridButton->setToolTip(tr("Pictures side by side, all in the same size"));
    m_listButton->setToolTip(tr("One row per texture, with its size, format and memory"));
    auto* choice = new QButtonGroup(this);
    choice->addButton(m_gridButton);
    choice->addButton(m_listButton);
    const bool list = settings.value("preview/textures/list", false).toBool();
    (list ? m_listButton : m_gridButton)->setChecked(true);
    setListShown(list);
    connect(m_listButton, &QToolButton::toggled, this, [this](bool on) {
        setListShown(on);
        QSettings().setValue("preview/textures/list", on);
    });

    QToolButton* checkerboard = Checkerboard::shared().makeButton(this);
    checkerboard->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    connect(&Checkerboard::shared(), &Checkerboard::changed, this, [this] { m_model->refresh(); });

    auto* bar = new QHBoxLayout;
    bar->setContentsMargins(8, 4, 8, 4);
    bar->addWidget(m_count, 1);
    bar->addWidget(m_search);
    bar->addWidget(checkerboard);
    bar->addWidget(m_size);
    bar->addWidget(m_gridButton);
    bar->addWidget(m_listButton);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addLayout(bar);
    layout->addWidget(m_views, 1);
}

Result<TexturePackView::Pack> TexturePackView::read(const TextureDictionaryFormat& format, ByteSpan data)
{
    const auto list = format.list(data);
    if (!list)
        return std::unexpected(list.error());
    const auto pixels = format.allSurfaces(data);
    // Sharp at the largest tile size, but a pack of thousands shouldn't fill the memory.
    const int most = list->size() > 500 ? kLargestTile / 2 : kLargestTile;
    Pack out;
    for (std::size_t i = 0; i < list->size(); ++i) {
        Texture texture{(*list)[i], {}, {}};
        if (i < pixels.size() && pixels[i])
            if (const auto level = image::decodeLevel(*pixels[i], 0, image::levelOfSize(*pixels[i], static_cast<std::uint32_t>(most)))) {
                const QImage view(level->rgba.data(), static_cast<int>(level->width), static_cast<int>(level->height),
                                  static_cast<qsizetype>(level->width) * 4, QImage::Format_RGBA8888);
                texture.picture = std::max(view.width(), view.height()) > most
                                      ? view.scaled(most, most, Qt::KeepAspectRatio, Qt::SmoothTransformation)
                                      : view.copy(); // off the decoder's memory
            }
        texture.solid = withoutHiding(texture.picture);
        out.push_back(std::move(texture));
    }
    return out;
}

void TexturePackView::setPack(std::shared_ptr<const Pack> pack)
{
    m_model->setPalette(palette());
    m_model->setPack(std::move(pack));
    m_grid->scrollToTop();
    m_list->scrollToTop();
    updateCount();
}

void TexturePackView::setListShown(bool list)
{
    m_views->setCurrentWidget(list ? static_cast<QWidget*>(m_list) : m_grid);
    m_size->setVisible(!list);
}

void TexturePackView::setTileSize(int pixels)
{
    m_tiles->setTileSize(pixels);
    m_grid->setGridSize(m_tiles->cell(m_grid->fontMetrics()));
}

void TexturePackView::updateCount()
{
    const int all = m_model->rowCount(), shown = m_sorted->rowCount();
    m_count->setText(shown == all ? tr("%n texture(s)", nullptr, all) : tr("%1 of %n texture(s)", nullptr, all).arg(shown));
}

void TexturePackView::activate(const QModelIndex& index)
{
    if (index.isValid())
        emit textureActivated(m_sorted->mapToSource(index).row());
}

} // namespace viewer::app
