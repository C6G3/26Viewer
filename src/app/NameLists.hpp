#pragma once

// Names in a question or a message: the first few of them, and how many more there are.

#include <QObject>
#include <QString>
#include <QStringList>

namespace viewer::app {

/// "A, B and 3 more"
inline QString shortList(const QStringList& names, qsizetype most = 5)
{
    QString text = names.mid(0, most).join(QStringLiteral(", "));
    if (names.size() > most)
        text += QObject::tr(" and %n more", nullptr, static_cast<int>(names.size() - most));
    return text;
}

/// One below the other, for a text with HTML in it.
inline QString bulletList(const QStringList& lines, qsizetype most = 8)
{
    QString text;
    for (const QString& line : lines.mid(0, most))
        text += QStringLiteral("<br>• ") + line.toHtmlEscaped();
    if (lines.size() > most)
        text += QObject::tr("<br>… and %n more", nullptr, static_cast<int>(lines.size() - most));
    return text;
}

} // namespace viewer::app
