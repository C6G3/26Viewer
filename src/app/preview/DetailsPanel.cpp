#include "DetailsPanel.hpp"

#include "../QtConvert.hpp"

#include <QGridLayout>
#include <QHBoxLayout>
#include <QImage>
#include <QLabel>
#include <QPainter>
#include <QPixmap>
#include <QScrollBar>
#include <QVBoxLayout>

#include <algorithm>
#include <utility>

namespace viewer::app {

namespace {

constexpr int kWidth = 264;
constexpr int kLeft = 16, kRight = 20;
constexpr QSize kPictureSize(kWidth - kLeft - kRight, 116);

/// How much of the most something has.
class LevelBar : public QWidget {
public:
    LevelBar(float level, QWidget* parent) : QWidget(parent), m_level(std::clamp(level, 0.0f, 1.0f))
    {
        setFixedHeight(6);
        setMinimumWidth(40);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        QColor empty = palette().color(QPalette::Text);
        empty.setAlpha(40);
        const QRectF all = rect();
        const double radius = all.height() / 2;
        painter.setBrush(empty);
        painter.drawRoundedRect(all, radius, radius);
        if (m_level <= 0)
            return;
        QRectF full = all;
        full.setWidth(std::max(all.height(), all.width() * static_cast<double>(m_level)));
        painter.setBrush(palette().color(QPalette::Highlight));
        painter.drawRoundedRect(full, radius, radius);
    }

private:
    float m_level;
};

/// A patch of a colour.
class Swatch : public QWidget {
public:
    Swatch(const QColor& color, QWidget* parent) : QWidget(parent), m_color(color) { setFixedSize(16, 16); }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        QColor line = palette().color(QPalette::Text);
        line.setAlpha(90);
        painter.setPen(line);
        painter.setBrush(m_color);
        painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 3, 3);
    }

private:
    QColor m_color;
};

/// `picture` in the size it is shown at. One with see-through parts gets a grey tile, on which both black and white
/// can be seen: a logo is made for another background than this.
QPixmap framed(const QImage& picture, double ratio)
{
    const auto fitted = [&](const QSize& space) {
        const QSize most = (QSizeF(space) * ratio).toSize();
        return picture.width() > most.width() || picture.height() > most.height()
                   ? picture.scaled(most, Qt::KeepAspectRatio, Qt::SmoothTransformation)
                   : picture;
    };
    QImage shown = fitted(kPictureSize).convertToFormat(QImage::Format_ARGB32);
    bool seeThrough = false;
    for (int y = 0; y < shown.height() && !seeThrough; ++y) {
        const auto* row = reinterpret_cast<const QRgb*>(shown.constScanLine(y));
        seeThrough = std::any_of(row, row + shown.width(), [](QRgb pixel) { return qAlpha(pixel) < 250; });
    }
    if (seeThrough) {
        constexpr int kSpace = 12;
        const QImage logo = fitted(kPictureSize - QSize(2 * kSpace, 2 * kSpace));
        const int space = qRound(kSpace * ratio);
        QImage tile(qRound(kPictureSize.width() * ratio), logo.height() + 2 * space, QImage::Format_ARGB32_Premultiplied);
        tile.fill(Qt::transparent);
        QPainter painter(&tile);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(0x8B, 0x8F, 0x96));
        painter.drawRoundedRect(tile.rect(), 6 * ratio, 6 * ratio);
        painter.drawImage((tile.width() - logo.width()) / 2, space, logo);
        painter.end();
        shown = tile;
    }
    QPixmap out = QPixmap::fromImage(shown);
    out.setDevicePixelRatio(ratio);
    return out;
}

} // namespace

DetailsPanel::DetailsPanel(QWidget* parent)
    : QScrollArea(parent), m_picture(new QLabel(this)), m_name(new QLabel(this)), m_kind(new QLabel(this)),
      m_notes(new QLabel(this)), m_content(new QWidget(this))
{
    setFixedWidth(kWidth);
    setFrameShape(QFrame::NoFrame);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setWidgetResizable(true);

    QFont font = m_name->font();
    font.setPointSizeF(font.pointSizeF() * 1.25);
    font.setWeight(QFont::DemiBold);
    m_name->setFont(font);
    m_kind->setForegroundRole(QPalette::PlaceholderText);
    m_notes->setForegroundRole(QPalette::PlaceholderText);
    for (QLabel* label : {m_name, m_kind, m_notes}) {
        label->setTextFormat(Qt::PlainText);
        label->setWordWrap(true);
        label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    }
    m_picture->setContentsMargins(0, 0, 0, 10);
    m_notes->setContentsMargins(0, 14, 0, 0);

    auto* layout = new QVBoxLayout(m_content);
    layout->setContentsMargins(kLeft, 14, kRight, 14);
    layout->setSpacing(3);
    layout->addWidget(m_picture);
    layout->addWidget(m_name);
    layout->addWidget(m_kind);
    layout->addWidget(m_notes);
    layout->addStretch(1);
    setWidget(m_content);
    clear();
}

void DetailsPanel::clear()
{
    delete std::exchange(m_table, nullptr);
    hide();
}

void DetailsPanel::setDetails(const PropertyList& details, const QImage& picture, const QStringList& notes)
{
    clear();
    m_picture->setVisible(!picture.isNull());
    if (!picture.isNull())
        m_picture->setPixmap(framed(picture, devicePixelRatioF()));

    m_name->clear();
    m_kind->clear();
    m_table = new QWidget(m_content);
    auto* rows = new QGridLayout(m_table);
    rows->setContentsMargins(0, 12, 0, 0);
    rows->setHorizontalSpacing(12);
    rows->setVerticalSpacing(8);
    rows->setColumnStretch(1, 1);
    for (const Property& p : details) {
        if (p.name == "Name" || p.name == "Kind") { // the heading
            (p.name == "Name" ? m_name : m_kind)->setText(toQString(p.value));
            continue;
        }
        const int row = rows->rowCount();
        auto* name = new QLabel(toQString(p.name), m_table);
        name->setForegroundRole(QPalette::PlaceholderText);
        name->setWordWrap(true);
        rows->addWidget(name, row, 0, Qt::AlignTop);
        auto* value = new QLabel(toQString(p.value), m_table);
        value->setTextFormat(Qt::PlainText);
        value->setTextInteractionFlags(Qt::TextSelectableByMouse);
        if (!p.level && !p.color) {
            value->setWordWrap(true);
            rows->addWidget(value, row, 1, Qt::AlignTop);
            continue;
        }
        auto* both = new QHBoxLayout;
        both->setSpacing(8);
        if (p.level)
            both->addWidget(new LevelBar(*p.level, m_table), 1, Qt::AlignVCenter);
        else
            both->addWidget(new Swatch(QColor::fromRgb(*p.color), m_table), 0, Qt::AlignVCenter);
        both->addWidget(value, p.level ? 0 : 1);
        rows->addLayout(both, row, 1);
    }
    m_name->setVisible(!m_name->text().isEmpty());
    m_notes->setText(notes.join(QStringLiteral("\n\n")));
    m_notes->setVisible(!notes.isEmpty());
    auto* layout = static_cast<QVBoxLayout*>(m_content->layout());
    layout->insertWidget(layout->indexOf(m_notes), m_table);
    verticalScrollBar()->setValue(0);
    show();
}

} // namespace viewer::app
