#include "SideButtons.hpp"

#include <QApplication>
#include <QMouseEvent>
#include <QWidget>

namespace viewer::app {

SideButtons::SideButtons(QWidget* window) : QObject(window), m_window(window)
{
    qApp->installEventFilter(this);
}

bool SideButtons::eventFilter(QObject* watched, QEvent* event)
{
    const QEvent::Type type = event->type();
    if (type != QEvent::MouseButtonPress && type != QEvent::MouseButtonDblClick && type != QEvent::MouseButtonRelease)
        return false;
    const Qt::MouseButton button = static_cast<QMouseEvent*>(event)->button();
    const auto* widget = qobject_cast<QWidget*>(watched);
    if ((button != Qt::BackButton && button != Qt::ForwardButton) || !widget || widget->window() != m_window)
        return false;
    if (type != QEvent::MouseButtonRelease) // (the second of two quick clicks comes as a double click)
        emit pressed(button);
    return true;
}

} // namespace viewer::app
