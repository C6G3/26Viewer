#pragma once

#include <QMenuBar>

namespace viewer::app {

/// A menu bar in which one entry can stand out: green, with a dot.
class MenuBar : public QMenuBar {
    Q_OBJECT
public:
    using QMenuBar::QMenuBar;

    /// None: null.
    void highlight(QAction* action);

protected:
    void initStyleOption(QStyleOptionMenuItem* option, const QAction* action) const override;
    void paintEvent(QPaintEvent* event) override;

private:
    [[nodiscard]] QColor highlightColour() const;

    QAction* m_highlighted = nullptr;
};

} // namespace viewer::app
