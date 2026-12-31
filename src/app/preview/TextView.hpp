#pragma once

#include "viewer/core/Text.hpp"

#include <QFont>
#include <QPlainTextEdit>
#include <QPointer>
#include <QWidget>

#include <memory>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QToolButton;

namespace viewer::app {

class SyntaxHighlighter;

/// A plain-text editor with a line-number gutter and a highlighted current line.
class CodeEditor : public QPlainTextEdit {
    Q_OBJECT
public:
    explicit CodeEditor(QWidget* parent = nullptr);

    [[nodiscard]] int gutterWidth() const;
    void paintGutter(QPaintEvent* event);
    /// Shows another document, which stays the caller's.
    void show(QTextDocument* document);

protected:
    void resizeEvent(QResizeEvent* event) override;
    void changeEvent(QEvent* event) override;

private:
    void updateGutter(const QRect& rect, int dy);
    void highlightCurrentLine();

    QWidget* m_gutter;
};

/// Find (and, when the text is editable, replace) bar shown under the text.
class FindBar : public QWidget {
    Q_OBJECT
public:
    explicit FindBar(CodeEditor* editor, QWidget* parent = nullptr);

    /// Shows the bar with the selection (if any) as the search text.
    void open(bool replace);
    bool findNext(bool backwards = false);
    /// Whether there are no words to look for yet.
    [[nodiscard]] bool isEmpty() const;

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    /// Searches from where the current match starts: the words, or how to look for them, have changed.
    void searchAgain();
    void replaceOne();
    void replaceAll();
    [[nodiscard]] QTextDocument::FindFlags flags(bool backwards) const;

    CodeEditor* m_editor;
    QLineEdit* m_find;
    QLineEdit* m_replace;
    QCheckBox* m_matchCase;
    QCheckBox* m_wholeWords;
    QWidget* m_replaceRow;
    QLabel* m_status;
};

/// Text with colour coding, line numbers and find: the Preview tab for text
/// files (read-only, with an Edit button) and the body of TextEditorWindow.
class TextView : public QWidget {
    Q_OBJECT
public:
    explicit TextView(QWidget* parent = nullptr);

    /// What texts look like now: for prepare(), to be asked for in the window's thread.
    struct Look {
        QFont font;
        bool isDark = false;
    };
    [[nodiscard]] static Look look();
    /// A text the way an editor keeps it, coloured. A long one takes a second, in which no window should have to wait: a thread of Qt's
    /// pool can do it. (In others it takes several times as long.)
    [[nodiscard]] static std::shared_ptr<QTextDocument> prepare(const QString& text, TextSyntax syntax, const Look& look);

    /// Shows a prepared text. `info` describes it (encoding, line endings) in the bar. With `keepView`, the cursor and the
    /// lines in sight stay where they are: the same file, read again.
    void setText(std::shared_ptr<QTextDocument> text, TextSyntax syntax, const QString& info, bool keepView = false);
    void setText(const QString& text, TextSyntax syntax, const QString& info, bool keepView = false);
    void clear();
    [[nodiscard]] QString text() const;
    [[nodiscard]] CodeEditor* editor() const noexcept { return m_editor; }

    void setReadOnly(bool readOnly);
    /// The bar's "Edit" button (previews only).
    void setEditButtonVisible(bool visible);
    void setInfo(const QString& info);
    void setSyntax(TextSyntax syntax);
    [[nodiscard]] TextSyntax syntax() const;
    void openFind(bool replace = false);

signals:
    void editRequested();

protected:
    void changeEvent(QEvent* event) override;

private:
    void applyWrap(bool wrap);
    /// F3: opens the bar when there is nothing to look for yet.
    void findNext(bool backwards);

    CodeEditor* m_editor;
    std::shared_ptr<QTextDocument> m_document;
    QPointer<SyntaxHighlighter> m_highlighter; ///< The document's; null when it has no colours.
    FindBar* m_findBar;
    QComboBox* m_syntax;
    QToolButton* m_wrap;
    QLabel* m_info;
    QToolButton* m_edit;
};

} // namespace viewer::app
