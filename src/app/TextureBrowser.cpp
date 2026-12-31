#include "TextureBrowser.hpp"

#include "Background.hpp"
#include "BusyOverlay.hpp"
#include "Icons.hpp"
#include "ImportExportDialogs.hpp"
#include "Importer.hpp"
#include "MediaFiles.hpp"
#include "QtConvert.hpp"
#include "SettingsDialog.hpp"
#include "preview/Checkerboard.hpp"
#include "preview/ImageView.hpp"

#include "viewer/core/Export.hpp"

#include <QAction>
#include <QCloseEvent>
#include <QDesktopServices>
#include <QDir>
#include <QDragEnterEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QSettings>
#include <QSplitter>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>
#include <iterator>
#include <utility>

namespace viewer::app {

namespace {

constexpr int kThumb = 64;

/// A thumbnail: the picture scaled into a square, on the checkerboard if that
/// is switched on.
QIcon thumbnail(const QImage& picture, const QPalette& palette)
{
    const QImage image = Checkerboard::shared().isOn() ? picture : withoutHiding(picture);
    QPixmap pixmap(kThumb, kThumb);
    pixmap.fill(Qt::transparent);
    QPainter p(&pixmap);
    const QImage scaled = image.scaled(kThumb, kThumb, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    const QRect area((kThumb - scaled.width()) / 2, (kThumb - scaled.height()) / 2, scaled.width(), scaled.height());
    Checkerboard::shared().paint(p, area, palette);
    p.drawImage(area, scaled);
    return QIcon(pixmap);
}

/// Mip level `level` of a texture as a picture (null if it can't be decoded).
QImage levelPicture(const image::Surfaces& surfaces, std::uint32_t level)
{
    const auto img = image::decodeLevel(surfaces, 0, level);
    if (!img)
        return {};
    return QImage(img->rgba.data(), static_cast<int>(img->width), static_cast<int>(img->height),
                  static_cast<qsizetype>(img->width) * 4, QImage::Format_RGBA8888)
        .copy();
}

} // namespace

TextureBrowser::TextureBrowser(QWidget* parent)
    : QWidget(parent, parent ? Qt::Widget : Qt::Window), m_watcher(new QFutureWatcher<Loaded>(this)), m_search(new QLineEdit(this)),
      m_count(new QLabel(this)), m_list(new QListWidget(this)), m_name(new QLabel(this)), m_details(new QLabel(this)),
      m_view(new ImageView(this)), m_exportAll(new QPushButton(tr("Export All…"), this)),
      m_exportSelected(new QPushButton(tr("Export Selected…"), this)),
      m_replace(new QPushButton(tr("Replace…"), this)), m_import(new QPushButton(tr("Import Folder…"), this)),
      m_add(new QAction(icons::theme(QIcon::ThemeIcon::ListAdd, QStyle::SP_FileIcon), tr("Add…"), this)),
      m_rename(new QAction(tr("Rename…"), this)),
      m_remove(new QAction(icons::theme(QIcon::ThemeIcon::ListRemove, QStyle::SP_TrashIcon), tr("Remove"), this)),
      m_listTools(new QWidget(this)), m_told(new QLabel(this))
{
    setAttribute(Qt::WA_DeleteOnClose, isWindow());
    setAcceptDrops(true); // pictures from Explorer (see dropEvent)
    connect(m_watcher, &QFutureWatcher<Loaded>::finished, this, &TextureBrowser::applyLoaded);

    m_search->setPlaceholderText(tr("Search textures"));
    m_search->setClearButtonEnabled(true);
    m_search->setAcceptDrops(false); // a dropped picture is for the window, not the search text
    connect(m_search, &QLineEdit::textChanged, this, &TextureBrowser::filter);
    m_count->setForegroundRole(QPalette::PlaceholderText);

    m_list->setIconSize(QSize(kThumb, kThumb));
    m_list->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_list->setUniformItemSizes(true);
    m_list->setSpacing(0);
    m_list->setToolTip(tr("Drag a picture from Explorer onto a texture to replace it"));
    connect(m_list, &QListWidget::currentRowChanged, this, &TextureBrowser::showCurrent);
    connect(m_list, &QListWidget::itemSelectionChanged, this, &TextureBrowser::updateButtons);
    connect(&Checkerboard::shared(), &Checkerboard::changed, this, [this] {
        for (int row = 0; row < m_list->count(); ++row)
            if (QListWidgetItem* item = m_list->item(row))
                item->setIcon(thumbnail(entry(item->data(Qt::UserRole).toInt()).thumbnail, palette()));
    });

    QFont big = m_name->font();
    big.setPointSizeF(big.pointSizeF() * 1.6);
    m_name->setFont(big);
    m_name->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_details->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_details->setForegroundRole(QPalette::PlaceholderText);

    auto* left = new QWidget(this);
    auto* leftLayout = new QVBoxLayout(left);
    leftLayout->setContentsMargins(0, 0, 0, 0);
    leftLayout->addWidget(m_search);
    leftLayout->addWidget(m_list, 1);
    leftLayout->addWidget(m_count);
    auto* listTools = new QHBoxLayout(m_listTools);
    listTools->setContentsMargins(0, 0, 0, 0);
    for (QAction* action : {m_add, m_rename, m_remove}) {
        auto* button = new QToolButton(this);
        button->setDefaultAction(action);
        button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        button->setAutoRaise(true);
        listTools->addWidget(button);
    }
    listTools->addStretch(1);
    leftLayout->addWidget(m_listTools);
    m_listTools->hide(); // until a file that can be written anew is loaded

    auto* right = new QWidget(this);
    auto* rightLayout = new QVBoxLayout(right);
    rightLayout->setContentsMargins(8, 0, 0, 0);
    rightLayout->addWidget(m_name);
    rightLayout->addWidget(m_details);
    rightLayout->addWidget(m_view, 1);

    auto* splitter = new QSplitter(this);
    splitter->addWidget(left);
    splitter->addWidget(right);
    splitter->setStretchFactor(1, 1);
    splitter->setChildrenCollapsible(false);
    QSettings settings;
    if (!splitter->restoreState(settings.value("textures/splitter").toByteArray()))
        splitter->setSizes({300, 700});
    connect(splitter, &QSplitter::splitterMoved, this,
            [splitter] { QSettings().setValue("textures/splitter", splitter->saveState()); });

    m_exportAll->setToolTip(tr("Save every texture: as a picture (PNG, JPG, BMP), or as the game stores it (DDS, with every mip level)"));
    m_exportSelected->setToolTip(tr("Save the selected textures in the same way"));
    m_replace->setToolTip(tr("Replace the selected texture with a picture of your own"));
    m_import->setToolTip(tr("Replace the textures that have a picture named after them in a folder (as Export All writes them)"));
    connect(m_exportAll, &QPushButton::clicked, this, [this] {
        std::vector<int> all(m_loaded.entries.size());
        for (std::size_t i = 0; i < all.size(); ++i)
            all[i] = static_cast<int>(i);
        exportTextures(all);
    });
    connect(m_exportSelected, &QPushButton::clicked, this, [this] { exportTextures(selected()); });
    connect(m_replace, &QPushButton::clicked, this, [this] {
        if (const auto s = selected(); s.size() == 1)
            emit replaceRequested(s.front(), {});
    });
    connect(m_import, &QPushButton::clicked, this, [this] { emit importRequested({}); });
    m_add->setToolTip(tr("Put pictures of your own into this file as new textures, named after their files"));
    m_rename->setToolTip(tr("Give the selected texture another name"));
    m_rename->setShortcut(QKeySequence(Qt::Key_F2));
    m_remove->setToolTip(tr("Take the selected textures out of this file"));
    m_remove->setShortcut(QKeySequence(QKeySequence::Delete));
    connect(m_add, &QAction::triggered, this, &TextureBrowser::addTextures);
    connect(m_rename, &QAction::triggered, this, &TextureBrowser::renameTexture);
    connect(m_remove, &QAction::triggered, this, &TextureBrowser::removeTextures);
    m_list->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_list, &QWidget::customContextMenuRequested, this, &TextureBrowser::showListMenu);
    QPushButton* close = isWindow() ? new QPushButton(tr("Close"), this) : nullptr;
    if (close)
        connect(close, &QPushButton::clicked, this, &QWidget::close);

    auto* buttons = new QHBoxLayout;
    buttons->addWidget(m_exportAll);
    buttons->addWidget(m_exportSelected);
    buttons->addSpacing(16);
    buttons->addWidget(m_replace);
    buttons->addWidget(m_import);
    buttons->addStretch(1);
    if (close)
        buttons->addWidget(close);

    m_told->setTextFormat(Qt::RichText);
    m_told->setMinimumHeight(m_told->fontMetrics().height()); // (its place is there before it says anything)
    connect(m_told, &QLabel::linkActivated, this, [](const QString& link) { QDesktopServices::openUrl(QUrl(link)); });

    auto* contents = new QWidget(this); // (a splitter would take the popup for another part of it)
    auto* around = new QVBoxLayout(contents);
    around->setContentsMargins(0, 0, 0, 0);
    around->addWidget(splitter);
    auto* layout = new QVBoxLayout(this);
    layout->addWidget(contents, 1);
    layout->addWidget(m_told);
    layout->addLayout(buttons);

    m_busy = new BusyOverlay(contents);

    if (isWindow() && !restoreGeometry(settings.value("textures/geometry").toByteArray()))
        resize(1100, 720);
    updateButtons();
}

TextureBrowser::~TextureBrowser() = default;

void TextureBrowser::closeEvent(QCloseEvent* event)
{
    if (!testAttribute(Qt::WA_DontShowOnScreen))
        QSettings().setValue("textures/geometry", saveGeometry());
    QWidget::closeEvent(event);
}

// ---- Drag & drop: pictures from Explorer replace textures --------------------------------

QStringList TextureBrowser::droppedPictures(const QMimeData* mime) const
{
    const QStringList files = droppedFiles(mime);
    const bool isAll = std::ranges::all_of(files, [](const QString& file) { return mediaKindOf(file) == MediaKind::Picture; });
    return isAll && !m_loaded.entries.empty() ? files : QStringList(); // something else is in the drag: not ours
}

QListWidgetItem* TextureBrowser::rowAt(const QPoint& pos) const
{
    const QPoint p = m_list->viewport()->mapFrom(this, pos);
    if (!m_list->viewport()->rect().contains(p))
        return nullptr;
    QListWidgetItem* item = m_list->itemAt(p);
    return item && !item->isHidden() ? item : nullptr;
}

void TextureBrowser::dragEnterEvent(QDragEnterEvent* event)
{
    dragMoveEvent(event);
}

void TextureBrowser::dragMoveEvent(QDragMoveEvent* event)
{
    const QStringList files = droppedPictures(event->mimeData());
    if (files.isEmpty())
        return;
    event->acceptProposedAction();
    // One picture over a texture: that texture (shown, so you see what you'll replace).
    if (QListWidgetItem* item = files.size() == 1 ? rowAt(event->position().toPoint()) : nullptr) {
        if (m_list->currentItem() != item)
            m_list->setCurrentItem(item);
        m_count->setText(tr("Drop to replace %1").arg(item->toolTip()));
    } else if (canRebuild()) {
        m_count->setText(tr("Drop to add the %n picture(s) (or replace textures of that name)", nullptr,
                            static_cast<int>(files.size())));
    } else {
        m_count->setText(tr("Drop to replace the textures named after the %n picture(s)", nullptr,
                            static_cast<int>(files.size())));
    }
}

void TextureBrowser::dragLeaveEvent(QDragLeaveEvent* event)
{
    filter(m_search->text()); // the count again
    QWidget::dragLeaveEvent(event);
}

void TextureBrowser::dropEvent(QDropEvent* event)
{
    const QStringList files = droppedPictures(event->mimeData());
    filter(m_search->text());
    if (files.isEmpty())
        return;
    event->acceptProposedAction();
    const QListWidgetItem* item = files.size() == 1 ? rowAt(event->position().toPoint()) : nullptr;
    const int index = item ? item->data(Qt::UserRole).toInt() : -1;
    // Act after the drop completes so Explorer isn't blocked by our dialogs.
    QTimer::singleShot(0, this, [this, index, files] {
        if (index >= 0)
            emit replaceRequested(index, files.front());
        else
            emit importRequested(files);
    });
}

void TextureBrowser::setSource(std::shared_ptr<Session> session, const VfsNode* node)
{
    if (const QListWidgetItem* item = m_list->currentItem(); item && node && node == m_node)
        m_wanted = item->data(Qt::UserRole).toInt(); // the same file, read again: stay at the texture
    m_session = std::move(session);
    m_node = node;
    setWindowTitle(tr("Textures — %1").arg(node ? toQString(node->name()) : QString()));
    m_list->clear();
    m_view->clear();
    m_name->clear();
    m_details->clear();
    m_loaded = {};
    updateButtons();
    if (!m_session || !node) {
        m_watcher->setFuture({}); // (nobody wants what is still being read)
        m_busy->stop();
        return;
    }
    m_busy->start(tr("Loading the textures of %1…").arg(toQString(node->name())));
    m_watcher->setFuture(QtConcurrent::run([session = m_session, keep = m_session->keep(node), node]() -> Loaded {
        Loaded l;
        const TextureDictionaryFormat* format = textureDictionary(*session, *node);
        auto bytes = session->vfs.read(*node);
        if (!format || !bytes) {
            l.error = bytes ? tr("This file holds no textures.") : toQString(bytes.error().message);
            return l;
        }
        auto list = format->list(*bytes);
        if (!list) {
            l.error = toQString(list.error().message);
            return l;
        }
        l.canRebuild = format->canRebuild(*bytes);
        auto pixels = format->allSurfaces(*bytes);
        const auto files = exporting::fileNames(*list);
        for (std::size_t i = 0; i < std::min(list->size(), pixels.size()); ++i) {
            Entry e{(*list)[i], toQString(files[i]), std::move(pixels[i]), {}};
            if (e.pixels)
                e.thumbnail = levelPicture(*e.pixels, image::levelOfSize(*e.pixels, 2 * kThumb));
            l.entries.push_back(std::move(e));
        }
        return l;
    }));
}

QImage TextureBrowser::picture(int index) const
{
    const Entry& e = entry(index);
    return e.pixels ? levelPicture(*e.pixels, 0) : QImage();
}

void TextureBrowser::applyLoaded()
{
    if (m_watcher->future().resultCount() == 0)
        return;
    m_busy->stop();
    m_loaded = m_watcher->result();
    m_list->clear();
    if (!m_loaded.error.isEmpty()) {
        m_name->setText(m_loaded.error);
        updateButtons();
        return;
    }
    for (std::size_t i = 0; i < m_loaded.entries.size(); ++i) {
        const Entry& e = m_loaded.entries[i];
        auto* item = new QListWidgetItem(thumbnail(e.thumbnail, palette()),
                                         QStringLiteral("%1\n%2").arg(toQString(e.info.name), details(e.info)), m_list);
        item->setData(Qt::UserRole, static_cast<int>(i));
        item->setToolTip(toQString(e.info.name));
        item->setSizeHint(QSize(0, kThumb + 8));
    }
    m_list->sortItems(); // by name: the game's own order (by hash) helps nobody find anything
    filter(m_search->text());
    showTexture(std::exchange(m_wanted, -1));
    updateButtons();
    emit loaded();
}

void TextureBrowser::showTexture(int index)
{
    m_wanted = index; // for when they are read, if they aren't yet
    if (m_list->count() == 0)
        return;
    m_wanted = -1;
    int row = 0;
    for (int i = 0; i < m_list->count(); ++i)
        if (m_list->item(i)->data(Qt::UserRole).toInt() == index)
            row = i;
    m_list->setCurrentRow(row);
    m_list->scrollToItem(m_list->item(row), QAbstractItemView::PositionAtCenter);
}

QString TextureBrowser::details(const DictionaryTexture& t) const
{
    return tr("%1×%2 · %3 · %n mip level(s)", nullptr, static_cast<int>(t.mipCount))
        .arg(t.width)
        .arg(t.height)
        .arg(toQString(image::pixelFormatName(t.format)));
}

void TextureBrowser::filter(const QString& text)
{
    int shown = 0;
    for (int row = 0; row < m_list->count(); ++row) {
        QListWidgetItem* item = m_list->item(row);
        const bool match = text.isEmpty() || item->toolTip().contains(text, Qt::CaseInsensitive);
        item->setHidden(!match);
        shown += match;
    }
    m_count->setText(shown == m_list->count() ? tr("%n texture(s)", nullptr, shown)
                                              : tr("%1 of %n texture(s)", nullptr, m_list->count()).arg(shown));
}

void TextureBrowser::showCurrent()
{
    const QListWidgetItem* item = m_list->currentItem();
    if (!item) {
        m_view->clear();
        m_name->clear();
        m_details->clear();
        return;
    }
    const int index = item->data(Qt::UserRole).toInt();
    const Entry& e = entry(index);
    m_name->setText(toQString(e.info.name));
    const std::size_t bytes = image::chainSize(e.info.format, e.info.width, e.info.height, e.info.mipCount);
    m_details->setText(tr("Width %1 · Height %2 · %3 · %n mip level(s) · %4 stored", nullptr,
                          static_cast<int>(e.info.mipCount))
                           .arg(e.info.width)
                           .arg(e.info.height)
                           .arg(toQString(image::pixelFormatName(e.info.format)))
                           .arg(QLocale().formattedDataSize(static_cast<qint64>(bytes))));
    m_details->setToolTip(pixelFormatDescription(e.info.format));
    m_view->setImage(picture(index), QStringLiteral("%1 × %2  ·  %3")
                                         .arg(e.info.width)
                                         .arg(e.info.height)
                                         .arg(toQString(image::pixelFormatName(e.info.format))),
                     e.file);
}

std::vector<int> TextureBrowser::selected() const
{
    std::vector<int> out;
    for (const QListWidgetItem* item : m_list->selectedItems())
        if (!item->isHidden())
            out.push_back(item->data(Qt::UserRole).toInt());
    std::ranges::sort(out);
    return out;
}

void TextureBrowser::updateButtons()
{
    const bool any = !m_loaded.entries.empty();
    const auto sel = selected();
    m_exportAll->setEnabled(any);
    m_exportSelected->setEnabled(!sel.empty());
    const bool canWrite = m_node && Vfs::canReplace(*m_node); // (each of them asks for Edit Mode itself)
    m_replace->setEnabled(canWrite && sel.size() == 1);
    m_import->setEnabled(canWrite && any);
    const bool free = canRebuild();
    m_listTools->setVisible(free);
    m_add->setEnabled(canWrite && free);
    m_rename->setEnabled(canWrite && free && sel.size() == 1);
    m_remove->setEnabled(canWrite && free && !sel.empty());
}

bool TextureBrowser::canRebuild() const
{
    return m_loaded.canRebuild;
}

void TextureBrowser::addTextures()
{
    QSettings settings;
    const QStringList files = QFileDialog::getOpenFileNames(
        this, tr("Add pictures as textures"),
        settings.value("paths/lastImportDir", settings.value("paths/lastExtractDir")).toString(),
        mediaFilter({MediaKind::Picture}));
    if (files.isEmpty())
        return;
    settings.setValue("paths/lastImportDir", QFileInfo(files.front()).absolutePath());
    emit importRequested(files);
}

void TextureBrowser::renameTexture()
{
    const auto sel = selected();
    if (sel.size() != 1)
        return;
    const QString oldName = toQString(entry(sel.front()).info.name);
    bool ok = false;
    const QString name = QInputDialog::getText(this, tr("Rename Texture"),
                                               tr("New name for %1 (the models that use it look for its name):").arg(oldName),
                                               QLineEdit::Normal, oldName, &ok)
                             .trimmed();
    if (ok && !name.isEmpty() && name != oldName)
        emit renameRequested(sel.front(), name);
}

void TextureBrowser::removeTextures()
{
    const auto sel = selected();
    if (!sel.empty())
        emit removeRequested(QList<int>(sel.begin(), sel.end()));
}

void TextureBrowser::showListMenu(const QPoint& pos)
{
    QMenu menu(this);
    const auto addButton = [&menu](QPushButton* button) {
        QAction* action = menu.addAction(button->text(), button, &QPushButton::click);
        action->setEnabled(button->isEnabled());
    };
    addButton(m_exportSelected);
    addButton(m_replace);
    if (canRebuild()) {
        menu.addSeparator();
        menu.addActions({m_add, m_rename, m_remove});
    }
    menu.exec(m_list->viewport()->mapToGlobal(pos));
}

void TextureBrowser::exportTextures(const std::vector<int>& indices)
{
    if (indices.empty())
        return;
    if (indices.size() > 1) {
        const auto choice = askTextureExport(this, static_cast<int>(indices.size()));
        if (choice)
            write(indices, choice->folder, choice->formats.pictures, tr("Export"));
        return;
    }
    // One texture: a file name, and the format from its extension.
    struct Type {
        const char* extension;
        QString filter;
    };
    const Type types[] = {{"png", tr("PNG picture (*.png)")}, {"dds", tr("DDS texture (*.dds)")}, {"jpg", tr("JPEG picture (*.jpg *.jpeg)")}, {"bmp", tr("BMP picture (*.bmp)")}};
    QStringList filters;
    for (const Type& type : types)
        filters << type.filter;
    QSettings settings;
    const QString last = settings.value("export/imageFormat", "png").toString();
    const auto usual = std::ranges::find(types, last, &Type::extension);
    QString filter = usual != std::end(types) ? usual->filter : types[0].filter;
    const QString extension = usual != std::end(types) ? last : QStringLiteral("png");
    QString file = QFileDialog::getSaveFileName(this, tr("Export %1").arg(toQString(entry(indices.front()).info.name)),
                                                QDir(AppSettings::startFolder()).filePath(entry(indices.front()).file + QLatin1Char('.') + extension), filters.join(QStringLiteral(";;")), &filter);
    if (file.isEmpty())
        return;
    // What the name says counts. Without an extension (a texture can have a dot in its name), or with that of the type that was
    // offered first when another one was picked, it is the picked type.
    QString format = QFileInfo(file).suffix().toLower();
    if (format == "jpeg")
        format = QStringLiteral("jpg");
    const auto picked = std::ranges::find(types, filter, &Type::filter);
    const bool isKnown = std::ranges::contains(types, format, [](const Type& type) { return QLatin1String(type.extension); });
    if (picked != std::end(types) && (!isKnown || (format == extension && format != QLatin1String(picked->extension)))) {
        file = (isKnown ? file.chopped(QFileInfo(file).suffix().size() + 1) : file) + QLatin1Char('.') + QLatin1String(picked->extension);
        format = QLatin1String(picked->extension);
        if (QFileInfo::exists(file)
            && QMessageBox::question(this, tr("Export"), tr("%1 is there already. Replace it?").arg(QFileInfo(file).fileName())) != QMessageBox::Yes)
            return;
    }
    settings.setValue("paths/lastExtractDir", QFileInfo(file).absolutePath());
    settings.setValue("export/imageFormat", format);
    writeTo({{indices.front(), toPath(file)}}, format, tr("Export"));
}

void TextureBrowser::write(const std::vector<int>& indices, const std::filesystem::path& folder, const std::string& format, const QString& title)
{
    std::vector<Target> targets, there;
    QStringList names;
    for (const int index : indices) {
        const Target target{index, folder / toPath(entry(index).file + QLatin1Char('.') + toQString(format))};
        std::error_code ec;
        const bool isThere = std::filesystem::exists(target.file, ec);
        (isThere ? there : targets).push_back(target);
        if (isThere)
            names << toQString(target.file.filename());
    }
    if (!there.empty()) {
        const Existing wanted = askAboutExisting(this, title, folder, names, static_cast<int>(targets.size()));
        if (wanted == Existing::Cancel)
            return;
        if (wanted == Existing::Replace)
            targets.append_range(there);
    }
    writeTo(targets, toQString(format), title);
}

void TextureBrowser::writeTo(const std::vector<Target>& targets, const QString& format, const QString& title)
{
    const auto progress = std::make_shared<Progress>();
    progress->total = static_cast<int>(targets.size());
    struct Done {
        int written = 0;
        QStringList failed;
    };
    const Done done = runBusy<Done>(this, tr("Writing %n texture(s)…", nullptr, static_cast<int>(targets.size())),
                                    [this, targets, key = format.toStdString(), progress] { // (the textures stay: this window waits)
                                        Done out;
                                        for (const Target& target : targets) {
                                            if (progress->isCancelled)
                                                break;
                                            const Entry& e = entry(target.index);
                                            const auto ok = e.pixels ? exporting::writeTexture(*e.pixels, target.file, key)
                                                                     : Result<std::vector<std::filesystem::path>>(std::unexpected(e.pixels.error()));
                                            if (ok)
                                                ++out.written;
                                            else
                                                out.failed << QStringLiteral("%1: %2").arg(toQString(e.info.name), toQString(ok.error().message));
                                            ++progress->done;
                                        }
                                        return out;
                                    }, progress);
    if (done.written > 0) {
        const QString folder = toQString(targets.front().file.parent_path());
        const QString what = done.written == 1 && targets.size() == 1 ? toQString(targets.front().file.filename()) : tr("%n texture(s)", nullptr, done.written);
        m_told->setText(tr("Written: %1").arg(what.toHtmlEscaped())
                        + QStringLiteral(" — <a href=\"%1\">%2</a>").arg(QUrl::fromLocalFile(folder).toString(), tr("Open folder")));
    }
    if (!done.failed.isEmpty())
        QMessageBox::warning(this, title, tr("Couldn't write:") + QLatin1Char('\n') + done.failed.mid(0, 15).join(QLatin1Char('\n')));
}

} // namespace viewer::app
