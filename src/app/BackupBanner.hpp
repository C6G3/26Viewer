#pragma once

#include <QFrame>
#include <QString>

class QLabel;
class QPushButton;

namespace viewer::app {

/// What there is to say about a file in Edit Mode. One of these, or nothing.
struct EditNotice {
    QString notBackedUp; ///< The name of the file or archive.
    QString locked;      ///< Why it stays as it is (Vfs::lockReason).
    QString fine;        ///< Neither of them. It is there where the list under the banner would jump if that came and went.
};

/// The strip above the folder list and the preview in Edit Mode: a red "⚠ X is not backed up" with a "Back Up Now" button,
/// a grey one that says why an archive can't be changed, or a quiet line.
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
