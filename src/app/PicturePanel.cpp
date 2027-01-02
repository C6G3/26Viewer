#include "PicturePanel.hpp"

#include "Background.hpp"
#include "QtConvert.hpp"
#include "Steady.hpp"

#include <QColorDialog>
#include <QComboBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QToolButton>
#include <QVBoxLayout>

#include <tuple>
#include <utility>

namespace viewer::app {

namespace {

constexpr int kSwatch = 16, kFrame = 232;
constexpr QColor kMenuTop(24, 58, 98), kMenuBottom(8, 18, 34); ///< Behind the pictures: dark blue, as the game's menus.

} // namespace

QLabel* sectionTitle(const QString& text, QWidget* parent)
{
    auto* title = new QLabel(text, parent);
    QFont bold = title->font();
    bold.setBold(true);
    title->setFont(bold);
    return title;
}

// ---- the colour ----------------------------------------------------------------------------------------------

PaintField::PaintField(QWidget* parent) : QWidget(parent), m_choose(new QPushButton(this)), m_reset(new QToolButton(this))
{
    m_choose->setAccessibleName(tr("Paint"));
    m_choose->setToolTip(tr("Choose the colour of the car in its preview picture"));
    connect(m_choose, &QPushButton::clicked, this, &PaintField::choose);
    m_reset->setText(tr("Reset"));
    m_reset->setToolTip(tr("Back to the car's own colour"));
    m_reset->setAutoRaise(true);
    connect(m_reset, &QToolButton::clicked, this, [this] { setPaint({}); });
    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(m_choose);
    layout->addWidget(m_reset);
    setFocusProxy(m_choose);
    show(0, {}); // (with a swatch)
    makeRoomFor(m_choose, {tr("Its own colour"), QStringLiteral("#DDDDDD")});
    refresh();
}

void PaintField::setPaint(AddOnPaint paint)
{
    if (paint == m_paint)
        return;
    m_paint = paint;
    refresh();
    emit changed();
}

void PaintField::setOwn(AddOnPaint own)
{
    m_own = own;
    refresh();
}

void PaintField::choose()
{
    const QColor before = QColor::fromRgb(m_paint.value_or(m_own.value_or(0x1DB6FF)));
    const QColor chosen = QColorDialog::getColor(before, this, tr("Paint"));
    if (chosen.isValid())
        setPaint(static_cast<std::uint32_t>(chosen.rgb()) & 0xFFFFFF);
}

void PaintField::show(AddOnPaint paint, const QString& text)
{
    m_choose->setText(text);
    if (!paint) {
        m_choose->setIcon({});
        return;
    }
    QPixmap swatch(kSwatch, kSwatch);
    swatch.fill(QColor::fromRgb(*paint));
    m_choose->setIcon(swatch);
}

void PaintField::refresh()
{
    if (m_paint)
        show(m_paint, QColor::fromRgb(*m_paint).name().toUpper());
    else
        show(m_own, tr("Its own colour"));
    m_reset->setEnabled(m_paint.has_value());
}

// ---- the kind of picture, and what is in it --------------------------------------------------------------------

StyleField::StyleField(const QString& aboutReflections, QWidget* parent)
    : QWidget(parent), m_kind(new QComboBox(parent)), m_paint(new PaintField(this)), m_reflections(new ReflectionsField(this))
{
    m_kind->setAccessibleName(tr("Type"));
    m_kind->addItem(tr("3D"), static_cast<int>(PortraitKind::Photo));
    m_kind->addItem(tr("Silhouette"), static_cast<int>(PortraitKind::Silhouette));
    m_kind->setItemData(1, tr("Its blue outline from the side, as the game shows its own cars"), Qt::ToolTipRole);
    m_kind->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
    connect(m_kind, &QComboBox::currentIndexChanged, this, [this] {
        updateEnabled();
        emit changed();
    });
    auto* label = new QLabel(aboutReflections, this);
    label->setBuddy(m_reflections);
    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(m_paint);
    layout->addSpacing(16);
    layout->addWidget(label);
    layout->addWidget(m_reflections);
    layout->addStretch(1);
    setFocusProxy(m_paint);
    connect(m_paint, &PaintField::changed, this, &StyleField::changed);
    connect(m_reflections, &ReflectionsField::changed, this, &StyleField::changed);
}

std::function<PortraitStyle()> StyleField::style() const
{
    return [paint = m_paint->paint(), which = m_reflections->reflections(), kind = static_cast<PortraitKind>(m_kind->currentData().toInt())] {
        const bool isMatt = which == kNoReflections;
        const auto around = loadReflections(which);
        return PortraitStyle{paint, around && !isMatt ? *around : nullptr, kind, isMatt}; // (a picture that is gone since the last time: outdoors then)
    };
}

void StyleField::setUsable(bool isUsable)
{
    m_isUsable = isUsable;
    updateEnabled();
}

void StyleField::updateEnabled()
{
    m_kind->setEnabled(m_isUsable);
    setEnabled(m_isUsable && m_kind->currentIndex() == 0); // (an outline has no paint, and mirrors nothing)
}

// ---- the panel -----------------------------------------------------------------------------------------------

PicturePanel::PicturePanel(QWidget* parent)
    : QWidget(parent), m_style(new StyleField(tr("Re&flections:"), this)), m_nowFrame(new QLabel(this)), m_newFrame(new QLabel(this)), m_state(new QLabel(this)),
      m_recapture(new QPushButton(tr("&Recapture"), this))
{
    auto* form = new QFormLayout;
    form->addRow(tr("&Type:"), &m_style->kind());
    form->addRow(tr("Paint:"), m_style);
    connect(m_style, &StyleField::changed, this, &PicturePanel::take);
    auto* pictures = new QGridLayout;
    for (const auto& [column, frame, title] : {std::tuple(0, m_nowFrame, tr("Now")), std::tuple(1, m_newFrame, tr("New"))}) {
        frame->setFixedSize(kFrame, kFrame);
        frame->setAccessibleName(title);
        pictures->addWidget(frame, 0, column);
        pictures->addWidget(new QLabel(title, this), 1, column, Qt::AlignHCenter);
    }
    connect(m_recapture, &QPushButton::clicked, this, &PicturePanel::save);
    m_recapture->setToolTip(tr("Puts the new picture into the add-on"));
    m_state->setWordWrap(true);
    auto* row = new QHBoxLayout;
    row->addWidget(m_state, 1);
    row->addWidget(m_recapture, 0, Qt::AlignBottom); // (there it stays when the text beside it has more lines)
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(sectionTitle(tr("Picture"), this));
    layout->addLayout(form);
    layout->addLayout(pictures);
    layout->addStretch(1);
    layout->addLayout(row);
    open(nullptr, {}, {});
}

void PicturePanel::open(const AddOnTools* tools, const std::filesystem::path& install, const std::filesystem::path& place)
{
    ++m_round;
    m_isBusy = false;
    m_portrait.reset();
    m_new = {};
    m_style->paint().setOwn({});
    show(m_nowFrame, {});
    show(m_newFrame, {});
    say({});
    if (!tools || place.empty())
        return;
    m_isBusy = true;
    say(tr("Opening it…"));
    inBackground(this, [tools, install, place] { return tools->portrait(install, place); },
                 [this, round = m_round](Result<std::unique_ptr<AddOnPortrait>> opened) {
                     if (round != m_round)
                         return;
                     m_isBusy = false;
                     if (!opened) {
                         say(tr("Its picture can't be taken: %1").arg(toQString(opened.error().message)));
                         return;
                     }
                     m_portrait = std::move(*opened);
                     m_style->paint().setOwn(m_portrait->ownPaint());
                     show(m_nowFrame, m_portrait->now());
                     take();
                 });
}

void PicturePanel::take()
{
    if (!m_portrait)
        return;
    m_isBusy = true;
    say(tr("Taking the picture…"));
    inBackground(this, [portrait = m_portrait, style = m_style->style()] { return portrait->take(style()); },
                 [this, round = ++m_round](Image picture) {
                     if (round != m_round)
                         return;
                     m_isBusy = false;
                     m_new = std::move(picture);
                     show(m_newFrame, m_new);
                     say({});
                 });
}

void PicturePanel::save()
{
    if (!m_portrait || m_isBusy || m_new.width == 0)
        return;
    m_isBusy = true;
    say(tr("Putting it into the add-on…"));
    inBackground(this, [portrait = m_portrait, picture = m_new] { return portrait->save(picture); },
                 [this, portrait = m_portrait, round = ++m_round](Result<void> done) {
                     if (portrait == m_portrait)
                         show(m_nowFrame, portrait->now());
                     if (round == m_round) {
                         m_isBusy = false;
                         say({});
                     }
                     if (done)
                         emit saved();
                     else
                         QMessageBox::warning(this, window()->windowTitle(), toQString(done.error().message));
                 });
}

void PicturePanel::show(QLabel* frame, const Image& picture) const
{
    const qreal ratio = devicePixelRatioF();
    QPixmap shown(QSize(kFrame, kFrame) * ratio);
    shown.setDevicePixelRatio(ratio);
    QPainter painter(&shown);
    QLinearGradient behind(0, 0, 0, kFrame);
    behind.setColorAt(0, kMenuTop);
    behind.setColorAt(1, kMenuBottom);
    painter.fillRect(0, 0, kFrame, kFrame, behind);
    if (picture.width) {
        const QImage image(picture.rgba.data(), static_cast<int>(picture.width), static_cast<int>(picture.height), static_cast<qsizetype>(picture.width) * 4, QImage::Format_RGBA8888);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        const QSizeF size = QSizeF(image.size()).scaled(kFrame, kFrame, Qt::KeepAspectRatio);
        const QImage fitting = image.scaled((size * ratio).toSize(), Qt::KeepAspectRatio, Qt::SmoothTransformation);
        painter.drawImage(QRectF(QPointF((kFrame - size.width()) / 2, (kFrame - size.height()) / 2), size), fitting);
    }
    painter.end();
    frame->setPixmap(shown);
}

void PicturePanel::say(const QString& text)
{
    m_state->setText(text);
    m_recapture->setEnabled(m_portrait && !m_isBusy && m_new.width != 0);
}

} // namespace viewer::app
