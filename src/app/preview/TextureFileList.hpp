#pragma once

#include <QWidget>

#include <memory>

class QGridLayout;
class QToolButton;

namespace viewer {
struct Mesh;
}

namespace viewer::app {

/// Over the bottom right corner of the 3D view: the texture packs the model asks for, how many of its textures
/// come from each, and what is missing. A click on a pack opens it; the title folds the list away.
class TextureFileList : public QWidget {
    Q_OBJECT
public:
    explicit TextureFileList(QWidget* parent = nullptr);

    /// Hides itself for models that need no other files.
    void setMesh(const Mesh* mesh);

signals:
    /// The pack at `path` (in the open game) was clicked.
    void fileRequested(const QString& path);

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    void setOpen(bool open);
    void addRow(const QString& name, const QString& value, const QString& tip, bool wrong);

    QToolButton* m_title;
    QWidget* m_body;
    QGridLayout* m_rows;
    int m_count = 0; ///< Rows filled.
};

} // namespace viewer::app
