#include "SeekSlider.hpp"

#include <QMouseEvent>
#include <QStyleOptionSlider>

namespace viewer::app {

SeekSlider::SeekSlider(QWidget* parent) : QSlider(Qt::Horizontal, parent)
{
    connect(this, &QSlider::sliderReleased, this, [this] {
        if (value() != m_atPress)
            emit sought(value());
    });
    connect(this, &QSlider::actionTriggered, this, [this] {
        if (!isSliderDown())
            emit sought(sliderPosition());
    });
}

void SeekSlider::mousePressEvent(QMouseEvent* event)
{
    if (event->buttons() != Qt::LeftButton) { // (not while another one is held either)
        event->ignore();
        return;
    }
    // The handle comes under the mouse, and is held from then on.
    QStyleOptionSlider option;
    initStyleOption(&option);
    const QRect groove = style()->subControlRect(QStyle::CC_Slider, &option, QStyle::SC_SliderGroove, this);
    const QRect handle = style()->subControlRect(QStyle::CC_Slider, &option, QStyle::SC_SliderHandle, this);
    const QPoint at = event->position().toPoint();
    const bool isElsewhere = !handle.contains(at);
    if (isElsewhere)
        setValue(QStyle::sliderValueFromPosition(minimum(), maximum(), at.x() - groove.x() - handle.width() / 2, groove.width() - handle.width(), option.upsideDown));
    m_atPress = value();
    QSlider::mousePressEvent(event);
    if (isElsewhere)
        emit sought(m_atPress);
}

} // namespace viewer::app
