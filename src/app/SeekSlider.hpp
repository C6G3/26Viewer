#pragma once

#include <QSlider>

namespace viewer::app {

/// A time line. A click anywhere on it goes there (on other sliders it only goes a step in that direction), and so do the keys and the
/// wheel.
class SeekSlider final : public QSlider {
    Q_OBJECT

public:
    explicit SeekSlider(QWidget* parent = nullptr);

signals:
    /// The user wants to go to this place. (While the handle is held: when it is let go. Until then there is sliderMoved.)
    void sought(int value);

protected:
    void mousePressEvent(QMouseEvent* event) override;

private:
    int m_atPress = 0; ///< Where a press on it went to.
};

} // namespace viewer::app
