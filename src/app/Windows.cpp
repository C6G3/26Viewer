#include "Windows.hpp"

#include <QScreen>
#include <QWidget>

#include <algorithm>

namespace viewer::app {

void bringUp(QWidget* window)
{
    if (window->isMinimized())
        window->setWindowState(window->windowState() & ~Qt::WindowMinimized); // (one that was maximized is that again)
    window->show();
    window->raise();
    window->activateWindow();
}

void placeOver(QWidget* window, const QWidget* other)
{
    constexpr int kTitleBar = 40; // (its real height is only known once the window is there)
    QRect place(QPoint(), window->size());
    place.moveCenter(other->geometry().center());
    if (const QScreen* screen = other->screen()) {
        const QRect room = screen->availableGeometry().adjusted(0, kTitleBar, 0, 0);
        place.moveLeft(std::max(room.left(), std::min(place.left(), room.right() - place.width())));
        place.moveTop(std::max(room.top(), std::min(place.top(), room.bottom() - place.height())));
    }
    window->move(place.topLeft() - QPoint(0, kTitleBar));
}

} // namespace viewer::app
