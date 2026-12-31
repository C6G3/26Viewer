#pragma once

#include <QStringList>

class QAbstractButton;
class QLabel;

/// For windows whose parts stay where they are while texts in them change: nobody should click beside a button because something else
/// has got longer.
namespace viewer::app {

/// Makes `label` as high as the longest of `texts` is at this width.
void makeRoomFor(QLabel* label, const QStringList& texts, int width);
/// Makes it at least so many lines high, with its text at the top.
void makeRoomFor(QLabel* label, int lines);
/// Makes `button` as wide as the longest of `texts`, and as high as it is with the icon it has now.
void makeRoomFor(QAbstractButton* button, const QStringList& texts);
/// Shows `text` in a label that gets wider when it has to, but never narrower: a time that runs.
void setSteadyText(QLabel* label, const QString& text);

} // namespace viewer::app
