#include "Steady.hpp"

#include <QAbstractButton>
#include <QLabel>

#include <algorithm>

namespace viewer::app {

void makeRoomFor(QLabel* label, const QStringList& texts, int width)
{
    const QString now = label->text();
    int height = 0;
    for (const QString& text : texts) {
        label->setText(text);
        height = std::max(height, label->heightForWidth(width));
    }
    label->setText(now);
    label->setMinimumSize(width, height);
}

void makeRoomFor(QLabel* label, int lines)
{
    label->setAlignment((label->alignment() & Qt::AlignHorizontal_Mask) | Qt::AlignTop);
    label->setMinimumHeight(lines * label->fontMetrics().lineSpacing() + 2 * label->margin());
}

void makeRoomFor(QAbstractButton* button, const QStringList& texts)
{
    const QString now = button->text();
    QSize room;
    for (const QString& text : texts) {
        button->setText(text);
        room = room.expandedTo(button->sizeHint());
    }
    button->setText(now);
    button->setMinimumSize(room);
}

void setSteadyText(QLabel* label, const QString& text)
{
    label->setText(text);
    label->setMinimumWidth(std::max(label->minimumWidth(), label->sizeHint().width()));
}

} // namespace viewer::app
