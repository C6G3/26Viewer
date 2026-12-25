#pragma once

#include "viewer/core/Archive.hpp"

#include <QScrollArea>
#include <QStringList>

class QImage;
class QLabel;

namespace viewer::app {

/// What a bundle (a car or a track in one file) says about itself, beside its preview: its picture and its name, then
/// a row for each property, with a bar for what has a level and a patch of colour for what names one.
class DetailsPanel : public QScrollArea {
    Q_OBJECT
public:
    explicit DetailsPanel(QWidget* parent = nullptr);

    /// `details` is what Archive::describe() gives. `picture` may be null. `notes` go below: what is missing, say.
    void setDetails(const PropertyList& details, const QImage& picture, const QStringList& notes);
    /// Hides the panel.
    void clear();

private:
    QLabel* m_picture;
    QLabel* m_name;
    QLabel* m_kind;
    QWidget* m_table = nullptr; ///< Holds the rows; made anew for each file.
    QLabel* m_notes;
    QWidget* m_content;
};

} // namespace viewer::app
