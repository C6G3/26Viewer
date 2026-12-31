#pragma once

#include "Session.hpp"
#include "preview/TextView.hpp"

#include "viewer/core/Text.hpp"

#include <QMainWindow>

#include <memory>

namespace viewer {
class TextDecompiler;
}

class QAction;
class QComboBox;
class QLabel;

namespace viewer::app {

class BackupBanner;
struct EditNotice;

/// Shows and edits one text file, or a table of the game: they open here at once, without a preview
/// before it. Saving hands the encoded bytes to the main window, which writes them back into the game through the usual Edit Mode / backup / replace flow.
///
/// Binary files a decompiler can compile back (Blur's data tables, text
/// tables…) are edited as their decompiled text: saving turns the edited
/// values back into the file.
///
/// Like PreviewWindow it remembers its file's location, so after the session
/// reloads (e.g. after saving) it is pointed at the new node; the text being
/// edited is kept either way.
class TextEditorWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit TextEditorWindow(QWidget* parent = nullptr);
    ~TextEditorWindow() override;

    /// What is edited of a file. A table of the game takes a moment to become text, so any thread can read it.
    struct Contents {
        QString error; ///< Why it can't be edited as text; the rest says nothing then.
        std::shared_ptr<QTextDocument> text;
        TextSyntax syntax = TextSyntax::Plain;
        QString about;                              ///< Where it is, and how it is stored.
        const TextDecompiler* decompiler = nullptr; ///< Set when the text is made of a binary file.
        TextEncoding encoding = TextEncoding::Utf8;
        LineEnding lineEnding = LineEnding::CRLF;
    };
    [[nodiscard]] static Contents read(const Session& session, const VfsNode& node, const TextView::Look& look);
    /// Shows what was read of `node`.
    void open(Contents contents, std::shared_ptr<Session> session, const VfsNode* node, const QString& location);
    /// Points the window at `node` in a new session (nullptr: the file is gone),
    /// keeping the text being edited.
    void rebind(std::shared_ptr<Session> session, const VfsNode* node);
    /// Another program has written the file: shows what is in it now, unless the text here has changes of its own.
    void reload();

    [[nodiscard]] const VfsNode* node() const noexcept { return m_node; }
    [[nodiscard]] const QString& location() const noexcept { return m_location; }
    /// The text goes into another file from now on: the same one in a copy of the archive (see rebind).
    void setLocation(const QString& location) { m_location = location; }
    [[nodiscard]] bool isModified() const;

    /// The main window finished a save: `ok` means the game file now holds the text.
    void saveFinished(bool ok);
    /// The banner above the text: the file isn't backed up.
    void setEditNotice(const EditNotice& notice);
    void setBackupInProgress(bool running);

signals:
    /// Write `bytes` (the encoded text) to this window's file.
    void saveRequested(const QByteArray& bytes);
    void revealRequested();
    void exportRequested();
    /// Everything else about the file: its properties, its structure, its bytes.
    void detailsRequested();
    /// The user clicked "Back Up Now" on the banner.
    void backupRequested();

protected:
    void closeEvent(QCloseEvent* event) override;

private:
    void save();
    void saveCopy();
    /// The text as the bytes of its file, and what the archive that this lies in has against them ("": nothing).
    struct Encoded {
        Result<ByteBuffer> bytes;
        std::string refusal;
    };
    [[nodiscard]] Encoded encoded();
    void updateTitle();
    void updateActions();
    void updatePosition();

    /// Jumps to the line an error message names ("line 12: …").
    void showErrorLine(const QString& message);

    std::shared_ptr<Session> m_session;
    const VfsNode* m_node = nullptr;
    const TextDecompiler* m_decompiler = nullptr; ///< Set when editing a decompiled binary file.
    QString m_location;
    QString m_name;
    bool m_saving = false;
    bool m_closeAfterSave = false;
    int m_savedRevision = 0; ///< Of the text that is being saved.

    TextView* m_view;
    BackupBanner* m_banner;
    QLabel* m_hint; ///< What can be changed, when editing decompiled text.
    QAction* m_saveAction;
    QAction* m_saveCopyAction;
    QAction* m_undoAction;
    QAction* m_redoAction;
    QAction* m_revealAction;
    QAction* m_exportAction;
    QAction* m_detailsAction;
    QComboBox* m_encoding;
    QComboBox* m_lineEnding;
    QLabel* m_position;
};

} // namespace viewer::app
