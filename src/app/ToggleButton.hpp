#pragma once

#include <QToolButton>

namespace viewer::app {

/// A small button that stays pressed. The style fills a pressed one with the accent colour, so the text on it
/// takes the colour that is readable there.
inline QToolButton* makeToggle(const QString& text, QWidget* parent)
{
    auto* button = new QToolButton(parent);
    button->setText(text);
    button->setCheckable(true);
    button->setAutoRaise(true);
    QObject::connect(button, &QToolButton::toggled, button, [button](bool on) {
        QPalette colours = button->parentWidget()->palette();
        if (on)
            colours.setColor(QPalette::ButtonText, colours.color(QPalette::HighlightedText));
        button->setPalette(colours);
    });
    return button;
}

} // namespace viewer::app
