#include "PreviewPane.hpp"

#include "../BackupBanner.hpp"
#include "../Background.hpp"
#include "../BusyOverlay.hpp"
#include "../Media.hpp"
#include "../QtConvert.hpp"
#include "../Reflections.hpp"
#include "../SettingsDialog.hpp"
#include "../TextureBrowser.hpp"
#include "AnimationSupport.hpp"
#include "AnimationView.hpp"
#include "DetailsPanel.hpp"
#include "HexView.hpp"
#include "ImageView.hpp"
#include "FontView.hpp"
#include "ModelView.hpp"
#include "SoundBankView.hpp"
#include "TextView.hpp"
#include "VideoView.hpp"

#include "viewer/core/Text.hpp"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QPainter>
#include <QPainterPath>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLocale>
#include <QScrollBar>
#include <QStackedWidget>
#include <QTabBar>
#include <QTabWidget>
#include <QTextDocument>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>
#include <cmath>
#include <optional>

namespace viewer::app {

/// Everything the background loader produces for one file.
struct PreviewResult {
    quint64 generation = 0;
    QByteArray bytes;
    bool truncated = false;
    QString error;

    QImage image;
    QString imageInfo;
    QString imageError;
    std::shared_ptr<const image::Surfaces> surfaces; ///< A texture's stored mip levels / layers.
    std::vector<DictionaryTexture> pack;             ///< The textures of a file that has nothing else. (TextureBrowser reads them.)

    std::string extension;
    PropertyList details; ///< What a bundle says about itself…
    QImage emblem;        ///< …and its picture.
    bool structured = false;  ///< The file's structure can be read (see PreviewPane::showStructure).
    QString decompileError;

    std::shared_ptr<QTextDocument> text;
    int lines = 0;
    bool hasText = false;
    TextSyntax syntax = TextSyntax::Plain;
    QString textInfo; ///< "UTF-16 LE · CRLF"
    bool decompiled = false;   ///< Text made from a binary file…
    bool recompilable = false; ///< …whose edited values can be written back (Edit).
    bool isLocked = false;     ///< It is in an archive that stays as it is.
    bool textTruncated = false;
    qint64 textLimit = 0; ///< Settings: text shown up to this many bytes.

    std::shared_ptr<const Mesh> mesh;
    std::shared_ptr<const ModelOutline> outline; ///< Of the mesh.
    QString meshError;
    SkeletonMatch skeleton; ///< The skeleton (and own animation) the model is posed with.

    std::shared_ptr<const Font> font;
    QString fontError;

    std::shared_ptr<const AnimationReport> animation;
    QString animationError;

    std::shared_ptr<const BankContents> sounds;
    bool canChangeSounds = false; ///< BankContents::canChange, once it is known who plays them.
    QString bankError;

    bool isVideo = false;
    bool isSong = false;  ///< Of isVideo: there is nothing to see.
    QString videoFile;     ///< On disk: streamed from there.
    QByteArray videoData;  ///< Packed in an archive: played from memory.

    qint64 readTime = 0;    ///< Milliseconds until the file's bytes were there.
    qint64 prepareTime = 0; ///< …and what was made of them after that.
};

/// Who plays the sounds of a bank. That is looked up when the bank is shown already: it takes seconds when nothing of the
/// game's archives is in memory yet.
struct PlayersResult {
    quint64 generation = 0;
    std::optional<SoundPlayers::Answer> played;
};

/// The file's layout, read apart from the rest: only the Structure tab needs it.
struct StructureResult {
    quint64 generation = 0;
    Result<StructureNode> structure;
};

namespace {

constexpr std::uint64_t kHexOnlyLimit = 1ull << 20; // hex dump of audio banks / videos (the rest isn't needed)

/// What the loader has to know of the windows and the settings, which are only asked for in the thread of the windows.
struct Wishes {
    AppSettings limits;
    TextView::Look look;
    Reflections around; ///< What models mirror.
};

QString exactSize(std::uint64_t bytes)
{
    const QLocale locale;
    return QStringLiteral("%1 bytes (%2)")
        .arg(locale.toString(static_cast<qulonglong>(bytes)),
             locale.formattedDataSize(static_cast<qint64>(bytes), 1, QLocale::DataSizeTraditionalFormat));
}

/// "its body isn't there" → "Its body isn't there."
QString asSentence(QString text)
{
    if (!text.isEmpty())
        text[0] = text[0].toUpper();
    if (!text.isEmpty() && !text.endsWith(QLatin1Char('.')))
        text += QLatin1Char('.');
    return text;
}

/// A vector drawing as a picture (`pixels` across), on a transparent background.
QImage renderDrawing(const Drawing& drawing, int pixels)
{
    const double scale = pixels / std::max(drawing.width, drawing.height);
    QImage image(std::max(1, static_cast<int>(drawing.width * scale)), std::max(1, static_cast<int>(drawing.height * scale)),
                 QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.scale(scale, scale);
    for (const Drawing::Shape& shape : drawing.shapes) {
        // One path per shape so the triangles meet without seams. Fills are
        // fans over their outline: overlaps cancel out (even-odd), which leaves
        // the holes and hollows. Outlines are strips: their overlaps add up.
        QPainterPath path;
        path.setFillRule(shape.outline ? Qt::WindingFill : Qt::OddEvenFill);
        for (std::size_t i = 0; i + 2 < shape.triangles.size(); i += 3) {
            const auto& a = shape.triangles[i];
            const auto& b = shape.triangles[i + 1];
            const auto& c = shape.triangles[i + 2];
            // Strip triangles alternate their winding: make each one count the same.
            const bool turn = shape.outline && (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]) < 0;
            path.addPolygon(QPolygonF{QPointF(a[0], a[1]), turn ? QPointF(c[0], c[1]) : QPointF(b[0], b[1]),
                                      turn ? QPointF(b[0], b[1]) : QPointF(c[0], c[1])});
            path.closeSubpath();
        }
        painter.setBrush(QColor::fromRgbF(shape.color[0], shape.color[1], shape.color[2], shape.color[3]));
        painter.drawPath(path);
    }
    // Names under the items of a sheet.
    if (!drawing.labels.empty()) {
        painter.resetTransform();
        QFont font = painter.font();
        font.setPixelSize(std::max(12, static_cast<int>(96 * scale)));
        painter.setFont(font);
        painter.setPen(QColor(0x8a, 0x8a, 0x8a)); // readable on light and dark backgrounds
        for (const Drawing::Label& label : drawing.labels) {
            const QRectF box(label.x * scale, label.y * scale, label.width * scale, font.pixelSize() * 1.6);
            painter.drawText(box, Qt::AlignHCenter | Qt::AlignTop,
                             painter.fontMetrics().elidedText(toQString(label.text), Qt::ElideMiddle,
                                                              static_cast<int>(box.width())));
        }
    }
    return image;
}

/// Puts a decoded texture into `r`, with "512 × 256 · DXT5 · 10 mip(s)" above it.
void showPicture(PreviewResult& r, const Image& picture)
{
    const QImage view(picture.rgba.data(), static_cast<int>(picture.width), static_cast<int>(picture.height),
                      static_cast<qsizetype>(picture.width) * 4, QImage::Format_RGBA8888);
    r.image = view.copy(); // detach from the decoder's buffer
    r.imageInfo = QStringLiteral("%1 × %2  ·  %3  ·  %4")
                      .arg(picture.width)
                      .arg(picture.height)
                      .arg(toQString(picture.format))
                      .arg(QObject::tr("%n mip(s)", nullptr, static_cast<int>(picture.mipCount)));
    if (picture.layers > 1)
        r.imageInfo += QObject::tr("  ·  %n layer(s)", nullptr, static_cast<int>(picture.layers));
}

void setText(PreviewResult& r, const QString& text, TextSyntax syntax, const TextView::Look& look)
{
    r.text = TextView::prepare(text, syntax, look);
    r.lines = r.text->blockCount();
    r.syntax = syntax;
    r.hasText = true;
}

/// Decodes up to r.textLimit bytes of text and notes its encoding and line endings.
void decodeTextInto(PreviewResult& r, ByteSpan data, const std::string& name, const TextView::Look& look)
{
    // Cut long files at an even length so UTF-16 isn't split mid-character.
    const std::size_t limit = static_cast<std::size_t>(r.textLimit) & ~std::size_t{1};
    r.textTruncated = data.size() > limit;
    auto doc = decodeText(data.first(std::min(data.size(), limit)));
    QString text;
    if (!doc) { // e.g. a UTF-8 BOM followed by invalid bytes
        text = QString::fromLatin1(reinterpret_cast<const char*>(data.data()),
                                   static_cast<qsizetype>(std::min(data.size(), limit)));
        r.textInfo = QObject::tr("Unreadable text encoding (%1)").arg(toQString(doc.error().message));
    } else {
        text = toQString(doc->text);
        r.textInfo = QStringLiteral("%1  ·  %2").arg(toQString(encodingName(doc->encoding)),
                                                     doc->lineEnding == LineEnding::CRLF ? QStringLiteral("CRLF")
                                                                                          : QStringLiteral("LF"));
    }
    setText(r, text, syntaxFor(name, doc ? std::string_view(doc->text) : std::string_view{}), look);
}

/// Sounds that the system's own player can play.
constexpr std::array<std::string_view, 5> kSongs{"mp3", "flac", "ogg", "m4a", "wav"};

std::shared_ptr<PreviewResult> loadPreview(std::shared_ptr<Session> session, const VfsNode* node, quint64 generation, const Wishes& wishes)
{
    const AppSettings& limits = wishes.limits;
    auto r = std::make_shared<PreviewResult>();
    r->textLimit = static_cast<qint64>(limits.textLimit());
    r->generation = generation;
    QElapsedTimer clock;
    clock.start();
    const std::string ext = extensionOf(node->name());
    r->extension = ext;
    const FileTypeInfo type = session->content.fileTypes().lookup(node->name());

    // Audio banks and videos can be hundreds of MB: read only what's needed.
    if ((type.category == FileCategory::Audio || type.category == FileCategory::Video) && !node->isBundle()) {
        auto source = Vfs::source(*node);
        if (!source) {
            r->error = toQString(source.error().message);
            return r;
        }
        const auto head = (*source)->read(0, static_cast<std::size_t>(std::min((*source)->size(), kHexOnlyLimit)));
        if (!head) {
            r->error = toQString(head.error().message);
            return r;
        }
        r->bytes = QByteArray(reinterpret_cast<const char*>(head->data()), static_cast<qsizetype>(head->size()));
        r->truncated = (*source)->size() > head->size();
        const ByteSpan header = ByteSpan(*head).first(std::min<std::size_t>(head->size(), 4096));
        const auto play = [&] {
            r->isVideo = true;
            media::load();
            if (!node->diskPath().empty() && !node->archive()) {
                r->videoFile = toQString(node->diskPath());
            } else if ((*source)->size() <= limits.packedPreviewLimit()) {
                if (auto all = (*source)->read(0, static_cast<std::size_t>((*source)->size())))
                    r->videoData = QByteArray(reinterpret_cast<const char*>(all->data()),
                                              static_cast<qsizetype>(all->size()));
            }
        };
        if (type.category == FileCategory::Audio) {
            if (const SoundBankFormat* format = session->content.findSoundBankFormat(ext, header)) {
                if (auto bank = format->open(*source)) {
                    auto contents = std::make_shared<BankContents>();
                    contents->bank = std::move(*bank);
                    if (ext != "wav") {
                        contents->canReplace = format->canRebuild() && Vfs::canReplace(*node);
                        r->canChangeSounds = contents->canReplace && format->canAdd();
                    }
                    r->sounds = std::move(contents);
                } else {
                    r->bankError = toQString(bank.error().message);
                }
            } else if (std::ranges::contains(kSongs, ext)) {
                r->isSong = true;
                play();
            } else {
                r->bankError = QObject::tr("This audio format isn't supported yet.");
            }
        } else {
            play();
        }
        return r;
    }

    if (node->isBundle()) {
        r->details = node->archive()->describe();
        const ByteBuffer emblem = node->archive()->emblem();
        r->emblem = QImage::fromData(reinterpret_cast<const uchar*>(emblem.data()), static_cast<int>(emblem.size()));
    }
    const std::uint64_t size = node->isBundle() ? node->packedSize() : node->size();
    if (node->archive() && size > limits.packedPreviewLimit()) {
        r->error = QObject::tr("This file is too large to preview (%1). Extract it instead.")
                       .arg(QLocale().formattedDataSize(static_cast<qint64>(size)));
        return r;
    }
    auto data = session->vfs.read(*node, node->isBundle() ? size : limits.looseReadLimit());
    if (!data) {
        r->error = toQString(data.error().message);
        return r;
    }
    r->truncated = !node->archive() && node->size() > data->size();
    r->readTime = clock.restart();
    const ByteSpan span(*data);

    // Image
    if (const ImageDecoder* decoder = session->content.findImageDecoder(ext, span)) {
        if (auto img = decoder->decode(span)) {
            showPicture(*r, *img);
            // The other levels, for the mip and face pickers (decoded only when picked).
            if (img->mipCount > 1 || img->layers > 1)
                if (auto surfaces = decoder->surfaces(span))
                    r->surfaces = std::make_shared<const image::Surfaces>(std::move(*surfaces));
        } else {
            r->imageError = toQString(img.error().message);
        }
    } else if (const DrawingDecoder* layout = session->content.findDrawingDecoder(ext, span)) {
        // A vector drawing, drawn as a picture.
        if (auto drawing = layout->decode(span)) {
            r->image = renderDrawing(*drawing, drawing->labels.empty() ? 2048 : 4096);
            r->imageInfo = QObject::tr("Vector drawing · %n shape(s)", nullptr, static_cast<int>(drawing->shapes.size()));
            for (const std::string& note : drawing->notes)
                r->imageInfo += QStringLiteral("  ·  ") + toQString(note);
        } else {
            r->imageError = toQString(drawing.error().message);
        }
    } else if (const TextureDictionaryFormat* pack = session->content.findTextureDictionary(ext, span);
               pack && !session->content.findMeshDecoder(ext, span)) {
        // A pack of textures (a model's are shown with the model instead).
        if (auto textures = pack->list(span))
            r->pack = std::move(*textures);
        else
            r->imageError = toQString(textures.error().message);
    } else if (type.category == FileCategory::Texture) {
        QImage img; // formats Qt reads natively (PNG, JPEG, BMP, GIF...)
        if (img.loadFromData(reinterpret_cast<const uchar*>(data->data()), static_cast<int>(data->size()))) {
            r->image = img;
            r->imageInfo = QStringLiteral("%1 × %2").arg(img.width()).arg(img.height());
        }
    }

    r->structured = session->content.findStructureParser(ext, span) != nullptr;

    // 3D model
    if (const MeshDecoder* decoder = session->content.findMeshDecoder(ext, span)) {
        if (auto mesh = decoder->decodeWith(span, session->vfs.decompileContext(*node))) {
            r->mesh = shareLarge(std::move(*mesh));
            r->outline = ModelOutline::of(*r->mesh);
            static_cast<void>(loadReflections(wishes.around)); // (so that it is there when the view asks for it)
            if (!node->isBundle())
                r->skeleton = findSkeleton(*session, *node, *r->mesh);
        } else {
            r->meshError = toQString(mesh.error().message);
        }
    }

    // Font
    if (const FontDecoder* decoder = session->content.findFontDecoder(ext, span)) {
        if (auto font = decoder->decode(span))
            r->font = std::make_shared<const Font>(std::move(*font));
        else
            r->fontError = toQString(font.error().message);
    }

    // Animation
    if (const AnimationDecoder* decoder = session->content.findAnimationDecoder(ext, span)) {
        if (auto animation = decoder->decode(span))
            r->animation = reportOn(std::move(*animation), *decoder, *session, *node);
        else
            r->animationError = toQString(animation.error().message);
    }

    r->bytes = QByteArray(reinterpret_cast<const char*>(data->data()), static_cast<qsizetype>(data->size()));

    // Text: a decompiler's reading of a binary file, or the file itself
    r->isLocked = !Vfs::lockReason(*node).empty();
    if (const TextDecompiler* decompiler = session->content.findDecompiler(ext, span)) {
        if (auto text = decompiler->decompileWith(span, session->vfs.decompileContext(*node))) {
            setText(*r, toQString(*text), decompiler->syntax(), wishes.look);
            r->decompiled = true;
            r->recompilable = decompiler->canRecompile() && !r->isLocked;
            r->textInfo = r->recompilable ? QObject::tr("%1, decompiled (Edit to change values)").arg(toQString(decompiler->name()))
                                          : QObject::tr("%1, decompiled (read-only)").arg(toQString(decompiler->name()));
        } else {
            r->decompileError = toQString(text.error().message);
        }
    } else if (r->image.isNull() && (type.category == FileCategory::Text || looksLikeText(span))) {
        decodeTextInto(*r, span, node->name(), wishes.look);
    }
    r->prepareTime = clock.elapsed();
    return r;
}

void addStructureItems(QTreeWidgetItem* parent, QTreeWidget* tree, const StructureNode& node, int depth)
{
    auto* item = parent ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(tree);
    item->setText(0, toQString(node.label));
    if (node.offset != 0 || node.size != 0) { // what comes out of a compressed file has no place in it
        item->setText(1, QStringLiteral("0x%1").arg(node.offset, 8, 16, QLatin1Char('0')).toUpper().replace("0X", "0x"));
        item->setText(2, QLocale().toString(static_cast<qulonglong>(node.size)));
    }
    item->setText(3, toQString(node.detail));
    item->setData(0, Qt::UserRole, QVariant::fromValue<qulonglong>(node.offset));
    item->setData(0, Qt::UserRole + 1, QVariant::fromValue<qulonglong>(node.size));
    item->setTextAlignment(2, Qt::AlignRight | Qt::AlignVCenter);
    for (const auto& child : node.children)
        addStructureItems(item, tree, child, depth + 1);
    if (depth < 2)
        item->setExpanded(true);
}

} // namespace

PreviewPane::PreviewPane(QWidget* parent)
    : QWidget(parent), m_watcher(new QFutureWatcher<std::shared_ptr<PreviewResult>>(this)),
      m_structureWatcher(new QFutureWatcher<std::shared_ptr<StructureResult>>(this)),
      m_playersWatcher(new QFutureWatcher<std::shared_ptr<PlayersResult>>(this)),
      m_title(new QLabel(this)), m_subtitle(new QLabel(this)),
      m_banner(new BackupBanner(this)), m_tabs(new QTabWidget(this)),
      m_previewStack(new QStackedWidget(this)), m_details(new DetailsPanel(this)), m_message(new QLabel(this)),
      m_image(new ImageView(this)),
      m_fontView(new FontView(this)), m_animationView(new AnimationView(this)), m_bankView(new SoundBankView(this)),
      m_text(new TextView(this)), m_structure(new QTreeWidget(this)),
      m_hexPanel(new HexPanel(this)), m_hex(m_hexPanel->view()),
      m_properties(new QTreeWidget(this))
{
    // Header
    QFont titleFont = m_title->font();
    titleFont.setPointSizeF(titleFont.pointSizeF() * 1.35);
    titleFont.setWeight(QFont::DemiBold);
    m_title->setFont(titleFont);
    m_title->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_subtitle->setForegroundRole(QPalette::PlaceholderText);
    m_subtitle->setTextInteractionFlags(Qt::TextSelectableByMouse);

    // Preview tab
    m_message->setAlignment(Qt::AlignCenter);
    m_message->setWordWrap(true);
    m_message->setForegroundRole(QPalette::PlaceholderText);
    // Previews are read-only; "Edit" opens the file in a TextEditorWindow.
    m_text->setEditButtonVisible(true);
    connect(m_text, &TextView::editRequested, this, &PreviewPane::editRequested);
    connect(m_bankView, &SoundBankView::actionRequested, this, &PreviewPane::soundsRequested);
    m_previewStack->addWidget(m_message);
    m_previewStack->addWidget(m_image);
    m_previewStack->addWidget(m_text);
    m_previewStack->addWidget(m_fontView);
    m_previewStack->addWidget(m_animationView);
    m_previewStack->addWidget(m_bankView);
    auto* preview = new QWidget(this);
    auto* sideBySide = new QHBoxLayout(preview);
    sideBySide->setContentsMargins(0, 0, 0, 0);
    sideBySide->setSpacing(0);
    sideBySide->addWidget(m_previewStack, 1);
    sideBySide->addWidget(m_details);

    // Structure tab
    m_structure->setHeaderLabels({tr("Chunk"), tr("Offset"), tr("Size"), tr("Details")});
    m_structure->setUniformRowHeights(true);
    m_structure->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    connect(m_structure, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* item) {
        if (item)
            m_hex->highlight(static_cast<qint64>(item->data(0, Qt::UserRole).toULongLong()),
                             static_cast<qint64>(item->data(0, Qt::UserRole + 1).toULongLong()));
    });
    connect(m_structure, &QTreeWidget::itemDoubleClicked, this, [this] { m_tabs->setCurrentIndex(HexTab); });

    // Properties tab
    m_properties->setHeaderLabels({tr("Property"), tr("Value")});
    m_properties->setRootIsDecorated(false);
    m_properties->setUniformRowHeights(true);
    m_properties->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);

    m_tabs->setDocumentMode(true);
    m_tabs->addTab(preview, tr("Preview"));
    m_tabs->addTab(m_structure, tr("Structure"));
    m_tabs->addTab(m_hexPanel, tr("Hex"));
    m_tabs->addTab(m_properties, tr("Properties"));
    connect(m_tabs->tabBar(), &QTabBar::tabBarClicked, this, [this](int index) {
        if (index >= 0)
            m_preferredTab = index;
    });
    connect(m_tabs, &QTabWidget::currentChanged, this, [this](int index) {
        if (index == StructureTab)
            showStructure();
    });

    connect(m_banner, &BackupBanner::backupRequested, this, &PreviewPane::backupRequested);

    auto* header = new QVBoxLayout;
    header->setContentsMargins(12, 10, 12, 6);
    header->setSpacing(2);
    header->addWidget(m_title);
    header->addWidget(m_subtitle);
    header->addSpacing(6);
    header->addWidget(m_banner);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addLayout(header);
    layout->addWidget(m_tabs, 1);
    m_busy = new BusyOverlay(m_tabs);

    connect(m_watcher, &QFutureWatcher<std::shared_ptr<PreviewResult>>::finished, this, [this] {
        if (!m_watcher->future().isValid() || m_watcher->future().resultCount() == 0)
            return;
        const auto result = m_watcher->result();
        if (result && result->generation == m_generation) {
            applyResult(result);
            followModel();
        }
    });
    connect(m_structureWatcher, &QFutureWatcher<std::shared_ptr<StructureResult>>::finished, this, [this] {
        const auto result = m_structureWatcher->result();
        if (result->generation != m_generation)
            return;
        m_busy->stop();
        m_structure->clear();
        if (result->structure)
            addStructureItems(nullptr, m_structure, *result->structure, 0);
        else
            new QTreeWidgetItem(m_structure, {tr("Could not parse structure"), {}, {},
                                              toQString(result->structure.error().message)});
    });
    connect(m_playersWatcher, &QFutureWatcher<std::shared_ptr<PlayersResult>>::finished, this, [this] {
        const auto result = m_playersWatcher->result();
        if (result->generation != m_generation || !m_sounds || !m_result)
            return;
        auto contents = std::make_shared<BankContents>(*m_sounds);
        contents->played = result->played;
        contents->canChange = m_result->canChangeSounds;
        m_sounds = std::move(contents);
        m_bankView->setPlayers(m_sounds);
    });

    showNode(nullptr);
}

PreviewPane::~PreviewPane() = default; // (what is still being read has all it needs, and nobody waits for it)

void PreviewPane::setSession(std::shared_ptr<Session> session)
{
    m_session = std::move(session); // (a job that still reads the old one keeps it open until it is done)
    showNode(nullptr);
}

ModelView& PreviewPane::modelView()
{
    if (!m_model) {
        m_model = new ModelView(this);
        connect(m_model, &ModelView::animationRequested, this, &PreviewPane::chooseAnimation);
        connect(m_model, &ModelView::preparingChanged, this, &PreviewPane::followModel);
        connect(m_model, &ModelView::fileRequested, this, [this](const QString& path) {
            if (const VfsNode* node = nodeAt(path))
                emit fileRequested(node);
        });
        m_previewStack->addWidget(m_model);
    }
    return *m_model;
}

const VfsNode* PreviewPane::nodeAt(const QString& path) const
{
    // In the tree that holds this file (it can be one opened beside the game), else in the game.
    const VfsNode* top = m_node;
    while (top && top->parent())
        top = top->parent();
    for (const VfsNode* node : {top, m_session ? &m_session->vfs.root() : nullptr}) {
        for (const QString& name : path.split(QLatin1Char('/')))
            node = node ? node->child(name.toStdString()) : nullptr;
        if (node && node->isFile())
            return node;
    }
    return nullptr;
}

void PreviewPane::showMessage(const QString& message)
{
    m_message->setText(message);
    m_previewStack->setCurrentWidget(m_message);
}

void PreviewPane::offerTabs(bool preview, bool structure, bool hex)
{
    m_tabs->setTabVisible(PreviewTab, preview);
    m_tabs->setTabVisible(StructureTab, structure);
    m_tabs->setTabVisible(HexTab, hex);
}

void PreviewPane::showNode(const VfsNode* node)
{
    display(node, -1);
}

void PreviewPane::display(const VfsNode* node, int forcedTab)
{
    m_node = node;
    m_forcedTab = forcedTab;
    ++m_generation;
    m_waiting = m_reloading = false;
    m_busy->stop();
    m_result.reset();
    clearViews();

    if (!node || !m_session) {
        m_title->setText(m_session ? m_session->title() : tr("Nothing selected"));
        m_subtitle->setText(m_session ? tr("Select a file to preview it") : tr("Open a game to get started"));
        showMessage(tr("Double-click a file in the list to preview it."));
        offerTabs(true, false, false);
        fillProperties(nullptr, nullptr);
        return;
    }

    const FileTypeInfo type = m_session->content.fileTypes().lookup(node->name());
    m_title->setText(toQString(node->name()));
    // The 3D view must be in the window before that is shown, or Qt makes the window anew. One that has it takes
    // longer to open, so only those get it that will need it.
    if (type.category == FileCategory::Model || type.category == FileCategory::Level)
        modelView();

    if (!node->isReadable()) { // a folder or an archive
        const QString kind = node->kind() == VfsNode::Kind::Archive
                                 ? toQString(node->archive() ? node->archive()->formatName() : "Archive")
                                 : tr("Folder");
        m_subtitle->setText(QStringLiteral("%1  ·  %2").arg(kind, toQString(node->virtualPath())));
        showMessage(tr("%n file(s), %1 unpacked", nullptr, static_cast<int>(node->fileCount()))
                        .arg(QLocale().formattedDataSize(static_cast<qint64>(node->size()))));
        offerTabs(true, false, false);
        fillProperties(node, nullptr);
        if (m_forcedTab >= 0)
            m_tabs->setCurrentIndex(m_forcedTab);
        emit previewReady();
        return;
    }

    m_subtitle->setText(QStringLiteral("%1  ·  %2").arg(toQString(type.description), toQString(node->virtualPath())));
    showMessage(tr("Loading…"));
    m_busy->start(tr("Loading %1…").arg(toQString(node->name())));
    fillProperties(node, nullptr);
    startReading();
}

void PreviewPane::startReading()
{
    m_waiting = true;
    m_clock.start();
    const Wishes wishes{AppSettings::load(), TextView::look(), ModelView::chosenReflections()};
    m_watcher->setFuture(QtConcurrent::run([session = m_session, keep = m_session->keep(m_node), node = m_node, generation = m_generation, wishes] {
        return loadPreview(session, node, generation, wishes);
    }));
}

void PreviewPane::reload()
{
    if (!m_node || !m_session)
        return;
    if (!m_node->isReadable() || !m_result || m_result->sounds || m_result->isVideo) { // nothing to keep, or it plays
        display(m_node, m_forcedTab);
        return;
    }
    ++m_generation;
    m_reloading = true;
    startReading();
}

void PreviewPane::showGone()
{
    const QString name = m_title->text(), where = m_subtitle->text();
    display(nullptr, -1);
    m_title->setText(name);
    m_subtitle->setText(where);
    showMessage(tr("This file isn't there any more."));
    m_tabs->setCurrentIndex(PreviewTab);
}

bool PreviewPane::needsFile() const
{
    return m_waiting || (m_result && m_result->sounds);
}

void PreviewPane::lookUpPlayers()
{
    m_playersWatcher->setFuture(QtConcurrent::run([session = m_session, keep = m_session->keep(m_node), node = m_node, generation = m_generation] {
        return std::make_shared<PlayersResult>(generation, soundPlayers(*session, *node));
    }));
}

void PreviewPane::clearViews(const PreviewResult* next)
{
    if (!next || next->image.isNull())
        m_image->clear();
    if (!next || !next->hasText)
        m_text->clear();
    if (m_model && (!next || !next->mesh))
        m_model->clear();
    if (!next)
        m_hex->clear();
    if (!next || next->details.empty())
        m_details->clear();
    if (m_textures && (!next || next->pack.empty()))
        m_textures->setSource(nullptr, nullptr);
    m_fontView->clear();
    m_animationView->clear();
    m_sounds.reset();
    m_bankView->clear();
    if (m_video)
        m_video->clear();
    m_structure->clear();
}

void PreviewPane::showStructure()
{
    if (!m_result || !m_result->structured || m_structure->topLevelItemCount() > 0)
        return; // nothing to show, or it is there already
    new QTreeWidgetItem(m_structure, {tr("Reading…")});
    m_busy->start(tr("Reading the structure of %1…").arg(m_title->text()));
    m_structureWatcher->setFuture(
        QtConcurrent::run([session = m_session, reading = m_session->reading, file = m_result]() -> std::shared_ptr<StructureResult> {
            const ByteSpan bytes(reinterpret_cast<const std::byte*>(file->bytes.constData()),
                                 static_cast<std::size_t>(file->bytes.size()));
            const StructureParser* parser = session->content.findStructureParser(file->extension, bytes);
            return std::make_shared<StructureResult>(file->generation, parser->parse(bytes));
        }));
}

bool PreviewPane::isReading() const
{
    return m_watcher->isRunning() || m_structureWatcher->isRunning() || m_playersWatcher->isRunning() || (m_model && m_model->isPreparing())
           || (m_textures && m_textures->isReading());
}

TextureBrowser& PreviewPane::textures()
{
    if (!m_textures) {
        m_textures = new TextureBrowser(this);
        m_previewStack->addWidget(m_textures);
        emit texturesMade(m_textures);
    }
    return *m_textures;
}

TextureBrowser* PreviewPane::shownTextures() const
{
    return m_result && !m_result->pack.empty() ? m_textures : nullptr;
}

void PreviewPane::followModel()
{
    if (m_waiting || m_structureWatcher->isRunning())
        return; // the popup is about something else
    if (m_model && m_model->isPreparing())
        m_busy->start(tr("Loading %1…").arg(m_title->text())); // (it is up already, unless the model is looked at only now)
    else
        m_busy->stop();
}

void PreviewPane::applyResult(std::shared_ptr<const PreviewResult> shown)
{
    m_result = std::move(shown);
    const PreviewResult& result = *m_result;
    const bool again = std::exchange(m_reloading, false);
    m_waiting = false;
    if (again)
        clearViews(&result);
    const int hexLine = again ? m_hex->verticalScrollBar()->value() : 0;
    m_hex->setData(result.bytes);
    m_hex->verticalScrollBar()->setValue(hexLine);
    if (!result.decompileError.isEmpty() && !result.structured)
        new QTreeWidgetItem(m_structure, {tr("Could not read the contents"), {}, {}, result.decompileError});

    if (!result.details.empty()) {
        QStringList notes;
        if (result.mesh)
            for (const std::string& note : result.mesh->notes)
                notes << asSentence(toQString(note));
        m_details->setDetails(result.details, result.emblem, notes);
    }

    bool hasPreview = true, hasMessage = true;
    if (!result.error.isEmpty()) {
        showMessage(result.error);
        hasPreview = false;
    } else if (result.sounds) {
        m_sounds = result.sounds;
        m_bankView->setBank(m_sounds, m_session);
        m_previewStack->setCurrentWidget(m_bankView);
        if (m_sounds->canReplace)
            lookUpPlayers();
    } else if (result.isVideo && (!result.videoFile.isEmpty() || !result.videoData.isEmpty())) {
        if (!m_video) { // made late: it loads the video codecs, which takes up to seconds
            m_video = new VideoView(this);
            m_previewStack->addWidget(m_video);
        }
        m_video->setSong(result.isSong && m_node ? toQString(m_node->name()) : QString());
        if (!result.videoFile.isEmpty())
            m_video->setFile(result.videoFile);
        else
            m_video->setData(result.videoData, m_node ? toQString(m_node->name()) : QString());
        m_previewStack->setCurrentWidget(m_video);
    } else if (result.mesh) {
        ModelView& view = modelView();
        view.setMesh(result.mesh, result.outline, again);
        m_pickerState = {}; // a new model: the picker starts afresh (at the model's own animation, if any)
        m_pickerState.startFile = result.skeleton.animationSource;
        view.setSkeleton(result.skeleton.skeleton, result.skeleton.source);
        if (result.skeleton.animation)
            view.setAnimation(result.skeleton.animation, result.skeleton.animationSource);
        m_previewStack->setCurrentWidget(&view);
    } else if (result.font) {
        m_fontView->setTypeface(result.font);
        m_previewStack->setCurrentWidget(m_fontView);
    } else if (result.animation) {
        m_animationView->setAnimation(result.animation);
        m_previewStack->setCurrentWidget(m_animationView);
    } else if (!result.pack.empty()) {
        TextureBrowser& view = textures();
        view.setSource(m_session, m_node);
        m_previewStack->setCurrentWidget(&view);
    } else if (!result.image.isNull()) {
        m_image->setImage(result.image, result.imageInfo, QFileInfo(m_title->text()).completeBaseName(), again);
        m_image->setSurfaces(result.surfaces);
        m_previewStack->setCurrentWidget(m_image);
    } else if (result.hasText) {
        QString info = result.textInfo + tr("  ·  %n line(s)", nullptr, result.lines);
        if (result.textTruncated)
            info += tr("  ·  showing the first %1").arg(QLocale().formattedDataSize(result.textLimit));
        m_text->setText(result.text, result.syntax, info, again);
        m_text->setEditButtonVisible(!result.isLocked && (!result.decompiled || result.recompilable));
        m_previewStack->setCurrentWidget(m_text);
    } else {
        hasPreview = false;
        if (!result.bankError.isEmpty())
            showMessage(tr("Could not read the audio: %1").arg(result.bankError));
        else if (!result.meshError.isEmpty())
            showMessage(result.details.empty() ? tr("Could not read the model: %1").arg(result.meshError)
                                               : asSentence(result.meshError)); // the file itself is fine
        else if (!result.fontError.isEmpty())
            showMessage(tr("Could not read the font: %1").arg(result.fontError));
        else if (!result.animationError.isEmpty())
            showMessage(tr("Could not read the animation: %1").arg(result.animationError));
        else if (result.isVideo)
            showMessage(tr("This file is too large to play from inside an archive. Extract it instead."));
        else if (!result.details.empty() && result.imageError.isEmpty())
            showMessage(tr("Open one of the files in it to see or hear it."));
        else if (!result.imageError.isEmpty())
            showMessage(tr("Could not decode image: %1").arg(result.imageError));
        else if (result.bytes.isEmpty())
            showMessage(tr("This file is empty."));
        else // its bytes and its properties are all there is to see
            hasMessage = false;
    }
    offerTabs(hasPreview || hasMessage, result.structured || m_structure->topLevelItemCount() > 0, !result.bytes.isEmpty());

    // Respect the tab the user last chose, unless it has nothing to show.
    int tab = m_forcedTab >= 0 ? m_forcedTab : m_preferredTab;
    if (!m_tabs->isTabVisible(tab))
        tab = PreviewTab;
    if (tab == PreviewTab && !hasPreview && result.details.empty())
        tab = result.structured ? StructureTab : m_tabs->isTabVisible(HexTab) ? HexTab : hasMessage ? PreviewTab : PropertiesTab;
    m_tabs->setCurrentIndex(tab);
    if (tab == StructureTab)
        showStructure(); // (the tab may have been in front already)

    fillProperties(m_node, &result);
    emit previewReady();
}

void PreviewPane::setEditNotice(const EditNotice& notice)
{
    m_banner->setNotice(notice);
}

void PreviewPane::setBackupInProgress(bool running)
{
    m_banner->setInProgress(running);
}

void PreviewPane::showProperties(const VfsNode* node)
{
    display(node, PropertiesTab);
}

void PreviewPane::chooseAnimation()
{
    if (!m_session || !m_model || !m_model->skeleton())
        return;
    AnimationPicker picker(m_session, m_model->skeleton(), &m_pickerState, this);
    if (picker.exec() == QDialog::Accepted && picker.selectedNode())
        m_model->setAnimation(picker.selectedAnimation(), toQString(picker.selectedNode()->virtualPath()));
}

void PreviewPane::setCamera(const QString& spec)
{
    const QStringList v = spec.split(QLatin1Char(','));
    if (!m_model || v.size() < 3)
        return;
    std::optional<QVector3D> target;
    if (v.size() >= 6)
        target = QVector3D(v[3].toFloat(), v[4].toFloat(), v[5].toFloat());
    m_model->setCamera(v[0].toFloat(), v[1].toFloat(), v[2].toFloat(), target);
}

bool PreviewPane::showAnimation(const QString& virtualPath, float frame)
{
    if (!m_session || !m_model || !m_model->skeleton())
        return false;
    auto animation = loadAnimationAt(*m_session, virtualPath);
    if (!animation || !anim::fits(*m_model->skeleton(), *animation))
        return false;
    m_model->setAnimation(std::move(animation), virtualPath);
    m_model->showAnimationFrame(frame);
    return true;
}

void PreviewPane::setCurrentTab(int tab)
{
    m_preferredTab = tab;
    m_tabs->setCurrentIndex(tab);
}

void PreviewPane::fillProperties(const VfsNode* node, const PreviewResult* result)
{
    m_properties->clear();
    if (!node || !m_session)
        return;

    QFont bold = m_properties->font();
    bold.setWeight(QFont::DemiBold);
    QTreeWidgetItem* group = nullptr;
    auto section = [&](const QString& title) {
        group = new QTreeWidgetItem(m_properties, {title});
        group->setFont(0, bold);
        group->setFirstColumnSpanned(true);
        group->setFlags(Qt::ItemIsEnabled);
    };
    auto add = [&](const QString& name, const QString& value) {
        auto* item = new QTreeWidgetItem(m_properties, {QStringLiteral("    ") + name, value});
        item->setToolTip(1, value);
    };

    const FileTypeInfo type = m_session->content.fileTypes().lookup(node->name());
    section(node->isFile() ? tr("File") : tr("Container"));
    add(tr("Name"), toQString(node->name()));
    add(tr("Location"), toQString(node->virtualPath()));
    if (!node->diskPath().empty())
        add(tr("On disk"), QDir::toNativeSeparators(toQString(node->diskPath())));
    if (node->isFile())
        add(tr("Type"), QStringLiteral("%1 (%2)").arg(toQString(type.description), toQString(categoryName(type.category))));
    else
        add(tr("Files"), QLocale().toString(static_cast<qulonglong>(node->fileCount())));
    add(node->isFile() ? tr("Size") : tr("Unpacked size"), exactSize(node->size()));
    if (node->archive() || node->kind() == VfsNode::Kind::Archive) {
        add(tr("Packed size"), exactSize(node->packedSize()));
        if (node->size() > 0)
            add(tr("Ratio"), QStringLiteral("%1%").arg(100.0 * static_cast<double>(node->packedSize())
                                                           / static_cast<double>(node->size()),
                                                       0, 'f', 1));
    }
    if (const auto& t = node->modified()) {
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(t->time_since_epoch()).count();
        add(tr("Modified"), QLocale().toString(QDateTime::fromMSecsSinceEpoch(ms), QLocale::LongFormat));
    }
    if (result) {
        const qint64 all = m_clock.elapsed();
        add(tr("Opened in"), tr("%1 ms: %2 to read the file, %3 to prepare it, %4 to show it")
                                 .arg(all)
                                 .arg(result->readTime)
                                 .arg(result->prepareTime)
                                 .arg(all - result->readTime - result->prepareTime));
    }

    if (node->kind() == VfsNode::Kind::Archive && node->archive()) {
        section(tr("Archive"));
        for (const auto& p : node->archive()->describe())
            add(toQString(p.name), toQString(p.value));
    } else if (node->isFile() && node->archive()) {
        section(tr("Archive entry"));
        for (const auto& p : node->archive()->describeEntry(node->entryIndex()))
            add(toQString(p.name), toQString(p.value));
    }

    if (result && !result->image.isNull()) {
        section(tr("Image"));
        add(tr("Details"), result->imageInfo);
    }
    if (result && !result->pack.empty()) {
        qint64 memory = 0;
        for (const DictionaryTexture& t : result->pack)
            memory += static_cast<qint64>(image::chainSize(t.format, t.width, t.height, t.mipCount));
        section(tr("Textures"));
        add(tr("Count"), QLocale().toString(static_cast<qulonglong>(result->pack.size())));
        add(tr("Memory"), QLocale().formattedDataSize(memory, 1, QLocale::DataSizeTraditionalFormat));
    }
    if (result && result->mesh) {
        const QLocale locale;
        section(tr("Model"));
        add(tr("Vertices"), locale.toString(static_cast<qulonglong>(result->mesh->vertexCount())));
        add(tr("Triangles"), locale.toString(static_cast<qulonglong>(result->mesh->triangleCount())));
        add(tr("Parts"), locale.toString(static_cast<qulonglong>(result->mesh->parts.size())));
        add(tr("Detail levels"), locale.toString(static_cast<qulonglong>(result->mesh->lodCount())));
        for (const auto& note : result->mesh->notes)
            add(tr("Note"), toQString(note));
    }
    if (result && result->sounds) {
        section(tr("Audio"));
        add(tr("Format"), toQString(result->sounds->bank->formatName()));
        for (const auto& p : result->sounds->bank->describe())
            add(toQString(p.name), toQString(p.value));
    }
    if (result && result->truncated) {
        section(tr("Note"));
        add(tr("Preview"), tr("Only the first %1 are shown").arg(QLocale().formattedDataSize(result->bytes.size())));
    }
}

} // namespace viewer::app
