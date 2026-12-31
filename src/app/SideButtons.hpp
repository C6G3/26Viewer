#pragma once

#include <QObject>

class QWidget;

namespace viewer::app {

/// Listens for the buttons at the side of a mouse, the ones for back and forward, wherever in `window` the mouse is. They are for
/// the whole window: the list or the box under the mouse doesn't get them.
class SideButtons : public QObject {
    Q_OBJECT
public:
    explicit SideButtons(QWidget* window);

signals:
    /// Qt::BackButton or Qt::ForwardButton.
    void pressed(Qt::MouseButton button);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    QWidget* m_window;
};

} // namespace viewer::app
