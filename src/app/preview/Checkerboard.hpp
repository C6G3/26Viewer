#pragma once

#include <QImage>
#include <QObject>
#include <QPalette>
#include <QRect>

class QPainter;
class QToolButton;
class QWidget;

namespace viewer::app {

/// The checkerboard behind see-through pixels. One switch for every view that shows pictures, remembered between
/// runs; off, they lie on the window's plain background.
class Checkerboard : public QObject {
    Q_OBJECT
public:
    static Checkerboard& shared();

    [[nodiscard]] bool isOn() const noexcept { return m_on; }
    void setOn(bool on);
    /// Fills `area` with the pattern, if it is on: two shades made from the palette, so dark mode gets a dark one.
    void paint(QPainter& painter, const QRect& area, const QPalette& palette) const;
    /// A button that switches it (and follows when another one does).
    [[nodiscard]] QToolButton* makeButton(QWidget* parent);

signals:
    void changed(bool on);

private:
    Checkerboard();

    bool m_on = false;
};

/// The picture for when no checkerboard shows that something is see-through: one that its own alpha hides (shading
/// maps often have none at all) with its colours solid, any other as it is.
[[nodiscard]] QImage withoutHiding(const QImage& picture);

} // namespace viewer::app
