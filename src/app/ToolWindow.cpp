#include "ToolWindow.hpp"

#include <QKeyEvent>
#include <QPushButton>

namespace viewer::app {

void ToolWindow::setVisible(bool visible)
{
    if (visible) // (it would be looked for now, and shown in another colour)
        for (QPushButton* button : findChildren<QPushButton*>())
            button->setAutoDefault(false);
    QDialog::setVisible(visible);
}

void ToolWindow::keyPressEvent(QKeyEvent* event)
{
    if (event->key() != Qt::Key_Return && event->key() != Qt::Key_Enter) {
        QDialog::keyPressEvent(event);
        return;
    }
    if (auto* button = qobject_cast<QPushButton*>(focusWidget()); button && button->isEnabled())
        button->click();
}

} // namespace viewer::app
