#pragma once

#include <QFrame>
#include <QString>

class QLabel;
class QPushButton;

namespace viewer::app {

/// What there is to say about a file in Edit Mode. One of the two, or nothing.
struct EditNotice {
    QString notBackedUp; ///< The name of the file or archive.
    QString locked;      ///< Why it stays as it is (Vfs::lockReason).
};

/// The strip above the folder list and the preview in Edit Mode: a red "⚠ X is not backed up" with a "Back Up Now" button,
/// or a grey one that says why an archive can't be changed.
class BackupBanner : public QFrame {
    Q_OBJECT
public:
    explicit BackupBanner(QWidget* parent = nullptr);

    /// Shows what there is to say. With nothing, the banner is hidden.
    void setNotice(const EditNotice& notice);
    /// Disables the button while a backup is running.
    void setInProgress(bool running);

signals:
    void backupRequested();

private:
    QLabel* m_text;
    QPushButton* m_button;
};

} // namespace viewer::app
