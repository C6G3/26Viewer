#include "Checkerboard.hpp"

#include "../ToggleButton.hpp"

#include <QPainter>
#include <QSettings>

namespace viewer::app {

namespace {

constexpr int kCell = 8;

QPixmap pattern(const QColor& a, const QColor& b)
{
    QPixmap cells(2 * kCell, 2 * kCell);
    cells.fill(a);
    QPainter painter(&cells);
    painter.fillRect(0, 0, kCell, kCell, b);
    painter.fillRect(kCell, kCell, kCell, kCell, b);
    return cells;
}

} // namespace

Checkerboard::Checkerboard() : m_on(QSettings().value("preview/checkerboard", false).toBool()) {}

Checkerboard& Checkerboard::shared()
{
    static Checkerboard one;
    return one;
}

void Checkerboard::setOn(bool on)
{
    if (on == m_on)
        return;
    m_on = on;
    QSettings().setValue("preview/checkerboard", on);
    emit changed(on);
}

void Checkerboard::paint(QPainter& painter, const QRect& area, const QPalette& palette) const
{
    if (!m_on)
        return;
    const QColor base = palette.color(QPalette::Base);
    const bool dark = base.lightnessF() < 0.5;
    painter.save();
    painter.setBrushOrigin(area.topLeft());
    painter.fillRect(area, QBrush(pattern(dark ? base.lighter(130) : base.darker(108),
                                          dark ? base.lighter(160) : base.darker(118))));
    painter.restore();
}

QImage withoutHiding(const QImage& picture)
{
    if (picture.isNull() || !picture.hasAlphaChannel())
        return picture;
    QImage solid = picture.convertToFormat(QImage::Format_RGBA8888);
    qsizetype visible = 0;
    for (int y = 0; y < solid.height(); ++y) {
        uchar* line = solid.scanLine(y);
        for (int x = 3; x < 4 * solid.width(); x += 4) {
            visible += line[x] >= 64;
            line[x] = 255;
        }
    }
    return 100 * visible >= static_cast<qsizetype>(solid.width()) * solid.height() ? picture : solid;
}

QToolButton* Checkerboard::makeButton(QWidget* parent)
{
    QToolButton* button = makeToggle(QObject::tr("Checkerboard"), parent);
    button->setToolTip(QObject::tr("Checkerboard behind the see-through parts of pictures"));
    button->setIcon(QIcon(pattern(QColor(0xC8, 0xC8, 0xC8), QColor(0x78, 0x78, 0x78))));
    button->setChecked(m_on);
    connect(button, &QToolButton::toggled, this, &Checkerboard::setOn);
    connect(this, &Checkerboard::changed, button, &QToolButton::setChecked);
    return button;
}

} // namespace viewer::app
