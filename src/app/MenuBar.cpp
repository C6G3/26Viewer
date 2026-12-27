#include "MenuBar.hpp"

#include <QAction>
#include <QGuiApplication>
#include <QPainter>
#include <QStyleHints>
#include <QStyleOptionMenuItem>

namespace viewer::app {

void MenuBar::highlight(QAction* action)
{
    if (action == m_highlighted)
        return;
    m_highlighted = action;
    update();
}

QColor MenuBar::highlightColour() const
{
    return QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark ? QColor(0x3F, 0xC3, 0x6B) : QColor(0x0B, 0x8A, 0x3B);
}

void MenuBar::initStyleOption(QStyleOptionMenuItem* option, const QAction* action) const
{
    QMenuBar::initStyleOption(option, action);
    if (action != m_highlighted)
        return;
    for (const QPalette::ColorRole role : {QPalette::ButtonText, QPalette::WindowText, QPalette::Text})
        option->palette.setColor(role, highlightColour());
}

void MenuBar::paintEvent(QPaintEvent* event)
{
    QMenuBar::paintEvent(event);
    const QRect place = m_highlighted ? actionGeometry(m_highlighted) : QRect();
    if (place.isEmpty())
        return;
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(highlightColour());
    // At the upper right of the words, which are in the middle of their place. (The spaces after them are there for this.)
    const QString words = m_highlighted->text().remove(QLatin1Char('&'));
    const double size = fontMetrics().height() * 0.36, all = fontMetrics().horizontalAdvance(words),
                 end = place.center().x() - all / 2 + fontMetrics().horizontalAdvance(words.trimmed());
    painter.drawEllipse(QPointF(end + size, place.center().y() - fontMetrics().height() * 0.18), size / 2, size / 2);
}

} // namespace viewer::app
