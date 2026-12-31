#pragma once

#include <QDialog>

namespace viewer::app {

/// A window with tools, as opposed to one that asks something: Enter presses a button only if that button has the keys. (In a plain
/// QDialog one button always is the one for Enter, "Close" or "Copy" for instance, whatever field is being typed in.)
class ToolWindow : public QDialog {
    Q_OBJECT

public:
    using QDialog::QDialog;

    void setVisible(bool visible) override;

protected:
    void keyPressEvent(QKeyEvent* event) override;
};

} // namespace viewer::app
