#pragma once

#include <QDialog>

class QCheckBox;
class QLabel;
class QListWidget;
class QProgressBar;
class QPushButton;
class QTextBrowser;
class QTimer;

namespace viewer::app {

class Updater;

/// "Updates" in the menu bar: which version this is, which one is the newest, what is new in each, and the way from one to the
/// other. One window, kept by the main window.
class UpdateWindow : public QDialog {
    Q_OBJECT
public:
    UpdateWindow(Updater& updater, QWidget* parent);

signals:
    /// The new version is downloaded, and the user wants it now.
    void installRequested();

private:
    void refresh();
    void refreshList();
    void showNotes();
    void act();

    Updater& m_updater;
    QLabel* m_status;
    QLabel* m_details;
    QPushButton* m_action; ///< What comes next: check, download, cancel or install.
    QProgressBar* m_progress;
    QListWidget* m_list;
    QTextBrowser* m_notes;
    QString m_listed; ///< The versions in the list, to know when they are others.
};

/// Tells the user that 26Viewer is about to close for the new version. With `seconds`, it goes on by itself after them.
class RestartDialog : public QDialog {
    Q_OBJECT
public:
    RestartDialog(const QString& version, int unsaved, int seconds, QWidget* parent);

private:
    void count();

    QLabel* m_countdown;
    QTimer* m_timer;
    int m_seconds;
};

} // namespace viewer::app
