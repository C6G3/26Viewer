#include "TextEditorWindow.hpp"

#include "Background.hpp"
#include "BackupBanner.hpp"
#include "BusyOverlay.hpp"
#include "Icons.hpp"
#include "QtConvert.hpp"

#include "viewer/core/ContentRegistry.hpp"

#include <QApplication>
#include <QCloseEvent>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QLabel>
#include <QLocale>
#include <QMessageBox>
#include <QPushButton>
#include <QRegularExpression>
#include <QSettings>
#include <QStatusBar>
#include <QTextBlock>
#include <QToolBar>
#include <QVBoxLayout>

namespace viewer::app {

namespace {

constexpr std::uint64_t kEditLimit = 16ull << 20;

} // namespace

TextEditorWindow::TextEditorWindow(QWidget* parent)
    : QMainWindow(parent), m_view(new TextView(this)), m_encoding(new QComboBox(this)),
      m_lineEnding(new QComboBox(this)), m_position(new QLabel(this))
{
    using TI = QIcon::ThemeIcon;
    setAttribute(Qt::WA_DeleteOnClose);

    // A note above the text saying what can be changed (decompiled files only).
    auto* central = new QWidget(this);
    m_hint = new QLabel(central);
    m_hint->setWordWrap(true);
    m_hint->setAutoFillBackground(true);
    m_hint->setBackgroundRole(QPalette::AlternateBase); // follows the light/dark theme
    m_hint->setForegroundRole(QPalette::Text);
    m_hint->setContentsMargins(10, 6, 10, 6);
    m_hint->hide();
    m_banner = new BackupBanner(central);
    connect(m_banner, &BackupBanner::backupRequested, this, &TextEditorWindow::backupRequested);
    auto* column = new QVBoxLayout(central);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(0);
    column->addWidget(m_banner);
    column->addWidget(m_hint);
    column->addWidget(m_view, 1);
    setCentralWidget(central);
    m_view->setReadOnly(false);
    CodeEditor* editor = m_view->editor();

    m_saveAction = new QAction(icons::theme(TI::DocumentSave, QStyle::SP_DialogSaveButton), tr("&Save"), this);
    m_saveAction->setShortcut(QKeySequence::Save);
    m_saveAction->setStatusTip(tr("Write your changes back to where the file came from (needs Edit Mode)"));
    connect(m_saveAction, &QAction::triggered, this, &TextEditorWindow::save);

    m_saveCopyAction =
        new QAction(icons::theme(TI::DocumentSaveAs, QStyle::SP_DialogSaveButton), tr("Save &Copy As…"), this);
    m_saveCopyAction->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_S));
    m_saveCopyAction->setStatusTip(tr("Save the text to a file of your choice (the game is not changed)"));
    connect(m_saveCopyAction, &QAction::triggered, this, &TextEditorWindow::saveCopy);

    m_undoAction = new QAction(icons::theme(TI::EditUndo, QStyle::SP_ArrowBack), tr("&Undo"), this);
    m_undoAction->setShortcut(QKeySequence::Undo);
    m_undoAction->setEnabled(false);
    connect(m_undoAction, &QAction::triggered, editor, &QPlainTextEdit::undo);
    connect(editor, &QPlainTextEdit::undoAvailable, m_undoAction, &QAction::setEnabled);

    m_redoAction = new QAction(icons::theme(TI::EditRedo, QStyle::SP_ArrowForward), tr("&Redo"), this);
    m_redoAction->setShortcut(QKeySequence::Redo);
    m_redoAction->setEnabled(false);
    connect(m_redoAction, &QAction::triggered, editor, &QPlainTextEdit::redo);
    connect(editor, &QPlainTextEdit::redoAvailable, m_redoAction, &QAction::setEnabled);

    auto* replace = new QAction(tr("Find && &Replace…"), this);
    connect(replace, &QAction::triggered, this, [this] { m_view->openFind(true); });

    m_revealAction = new QAction(icons::theme(TI::GoUp, QStyle::SP_FileDialogToParent), tr("Show in &List"), this);
    m_revealAction->setStatusTip(tr("Select this file in the main window"));
    connect(m_revealAction, &QAction::triggered, this, &TextEditorWindow::revealRequested);

    m_exportAction = new QAction(icons::theme(TI::DocumentSend, QStyle::SP_DialogSaveButton), tr("E&xport…"), this);
    m_exportAction->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_E));
    m_exportAction->setStatusTip(tr("Save this file as it is in the game, or as text"));
    connect(m_exportAction, &QAction::triggered, this, &TextEditorWindow::exportRequested);
    m_detailsAction = new QAction(icons::theme(TI::DocumentProperties, QStyle::SP_FileDialogInfoView), tr("P&roperties"), this);
    m_detailsAction->setShortcut(QKeySequence(Qt::ALT | Qt::Key_Return));
    m_detailsAction->setStatusTip(tr("What else there is to know of this file: its size, how it is built, its bytes"));
    connect(m_detailsAction, &QAction::triggered, this, &TextEditorWindow::detailsRequested);

    auto* close = new QAction(tr("Close"), this);
    close->setShortcuts({QKeySequence(QKeySequence::Close), QKeySequence(Qt::CTRL | Qt::Key_W)});
    connect(close, &QAction::triggered, this, &QWidget::close);
    addAction(close);

    QToolBar* toolbar = addToolBar(tr("Editor"));
    toolbar->setObjectName("editorToolbar");
    toolbar->setMovable(false);
    toolbar->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    toolbar->addAction(m_revealAction);
    toolbar->addSeparator();
    toolbar->addAction(m_saveAction);
    toolbar->addAction(m_saveCopyAction);
    toolbar->addSeparator();
    toolbar->addAction(m_undoAction);
    toolbar->addAction(m_redoAction);
    toolbar->addSeparator();
    toolbar->addAction(replace); // plain Find is on the text bar
    toolbar->addSeparator();
    toolbar->addAction(m_exportAction);
    toolbar->addAction(m_detailsAction);

    // Status bar: cursor position, and the encoding / line endings used when saving
    // (the file's own, unless the user picks others).
    for (TextEncoding e : {TextEncoding::Utf8, TextEncoding::Utf8Bom, TextEncoding::Utf16LE, TextEncoding::Utf16BE,
                           TextEncoding::Latin1})
        m_encoding->addItem(toQString(encodingName(e)), static_cast<int>(e));
    m_encoding->setToolTip(tr("Encoding used when saving"));
    m_lineEnding->addItem(tr("CRLF (Windows)"), static_cast<int>(LineEnding::CRLF));
    m_lineEnding->addItem(tr("LF (Unix)"), static_cast<int>(LineEnding::LF));
    m_lineEnding->setToolTip(tr("Line endings used when saving"));
    for (QComboBox* combo : {m_encoding, m_lineEnding})
        connect(combo, &QComboBox::activated, this, [this] {
            m_view->editor()->document()->setModified(true); // saving now changes the file
        });
    statusBar()->addPermanentWidget(m_position);
    statusBar()->addPermanentWidget(m_encoding);
    statusBar()->addPermanentWidget(m_lineEnding);

    connect(editor, &QPlainTextEdit::cursorPositionChanged, this, &TextEditorWindow::updatePosition);
    connect(editor, &QPlainTextEdit::modificationChanged, this, [this] {
        updateTitle();
        updateActions();
    });

    if (!restoreGeometry(QSettings().value("editor/geometry").toByteArray()))
        resize(1000, 760);
}

void TextEditorWindow::setEditNotice(const EditNotice& notice)
{
    m_banner->setNotice(notice);
}

void TextEditorWindow::setBackupInProgress(bool running)
{
    m_banner->setInProgress(running);
}

TextEditorWindow::~TextEditorWindow() = default;

TextEditorWindow::Contents TextEditorWindow::read(const Session& session, const VfsNode& node, const TextView::Look& look)
{
    const auto failed = [](const QString& why) {
        Contents none;
        none.error = why;
        return none;
    };
    if (!node.isFile())
        return failed(tr("Nothing to edit."));
    const QString name = toQString(node.name()), path = toQString(node.virtualPath());
    if (node.size() > kEditLimit)
        return failed(tr("%1 is too large to edit here (%2).").arg(name, QLocale().formattedDataSize(static_cast<qint64>(node.size()))));
    const auto bytes = session.vfs.read(node);
    if (!bytes)
        return failed(toQString(bytes.error().message));

    Contents out;
    // A binary file a decompiler can compile back: edit its text.
    if (const TextDecompiler* decompiler = session.content.findDecompiler(extensionOf(node.name()), *bytes)) {
        if (!decompiler->canRecompile())
            return failed(tr("%1 can be viewed as text but not edited yet.").arg(name));
        const auto text = decompiler->decompileWith(*bytes, session.vfs.decompileContext(node));
        if (!text)
            return failed(tr("Can't read %1: %2").arg(name, toQString(text.error().message)));
        out.decompiler = decompiler;
        out.syntax = decompiler->syntax();
        out.text = TextView::prepare(toQString(*text), out.syntax, look);
        out.about = tr("%1  ·  %2: change the values, then Save").arg(path, toQString(decompiler->name()));
        return out;
    }

    if (!bytes->empty() && !looksLikeText(*bytes))
        return failed(tr("%1 doesn't look like a text file.").arg(name));
    const auto text = decodeText(*bytes);
    if (!text)
        return failed(tr("Can't read %1 as text: %2").arg(name, toQString(text.error().message)));
    out.syntax = syntaxFor(node.name(), text->text);
    out.text = TextView::prepare(toQString(text->text), out.syntax, look);
    out.about = QStringLiteral("%1  ·  %2").arg(path, toQString(encodingName(text->encoding)));
    out.encoding = text->encoding;
    out.lineEnding = text->lineEnding;
    return out;
}

void TextEditorWindow::open(Contents contents, std::shared_ptr<Session> session, const VfsNode* node, const QString& location)
{
    const bool again = node == m_node; // see reload()
    m_session = std::move(session);
    m_node = node;
    m_decompiler = contents.decompiler;
    m_location = location;
    m_name = toQString(node->name());
    m_view->setText(std::move(contents.text), contents.syntax, contents.about, again);
    m_encoding->setVisible(!m_decompiler); // the file isn't stored as this text then
    m_lineEnding->setVisible(!m_decompiler);
    m_encoding->setCurrentIndex(m_encoding->findData(static_cast<int>(contents.encoding)));
    m_lineEnding->setCurrentIndex(m_lineEnding->findData(static_cast<int>(contents.lineEnding)));
    if (m_decompiler)
        m_hint->setText(QStringLiteral("ⓘ  ") + toQString(m_decompiler->editHint()));
    m_hint->setVisible(m_decompiler != nullptr);
    updateTitle();
    updateActions();
    updatePosition();
}

void TextEditorWindow::rebind(std::shared_ptr<Session> session, const VfsNode* node)
{
    m_session = node ? std::move(session) : nullptr;
    m_node = node;
    if (!node && !m_location.isEmpty())
        statusBar()->showMessage(tr("This file is no longer open in 26Viewer — use Save Copy As to keep your text."));
    updateTitle();
    updateActions();
}

void TextEditorWindow::reload()
{
    if (!m_session || !m_node)
        return;
    if (isModified()) {
        statusBar()->showMessage(tr("Another program has changed this file. Saving puts your text in its place."));
        return;
    }
    BusyOverlay::of(this).start(tr("Reading %1 again…").arg(m_name));
    inBackground(this, [session = m_session, keep = m_session->keep(m_node), node = m_node, look = TextView::look()] { return read(*session, *node, look); },
                 [this, session = m_session, node = m_node](Contents contents) {
                     BusyOverlay::of(this).stop();
                     if (session != m_session || node != m_node) // it has moved on
                         return;
                     if (isModified())
                         return reload(); // (which says so)
                     if (contents.error.isEmpty())
                         open(std::move(contents), m_session, m_node, m_location);
                     statusBar()->showMessage(contents.error.isEmpty() ? tr("The file has changed and was read again.") : contents.error, 5000);
                 });
}

bool TextEditorWindow::isModified() const
{
    return m_view->editor()->document()->isModified();
}

TextEditorWindow::Encoded TextEditorWindow::encoded()
{
    // toRawText keeps every character as typed (toPlainText would turn
    // non-breaking spaces into spaces); blocks are separated by U+2029.
    QString text = m_view->editor()->document()->toRawText();
    text.replace(QChar::ParagraphSeparator, QLatin1Char('\n'));
    const auto refusalOf = [node = m_node](const Result<ByteBuffer>& bytes) {
        const Archive* archive = node ? node->archive() : nullptr;
        return bytes && archive ? archive->refusal(node->entryIndex(), *bytes) : std::string();
    };
    if (m_decompiler) {
        // Compiled back into the file as it is now (it may have been saved before).
        if (!m_session || !m_node)
            return {fail(ErrorCode::NotFound, "the file is no longer open"), {}};
        return runBusy<Encoded>(this, tr("Turning the text into %1…").arg(m_name),
                                [session = m_session, reading = m_session->reading, node = m_node, decompiler = m_decompiler, text = text.toStdString(), refusalOf]() -> Encoded {
                                    const auto original = session->vfs.read(*node);
                                    if (!original)
                                        return {std::unexpected(original.error()), {}};
                                    auto bytes = decompiler->recompile(*original, text, session->vfs.decompileContext(*node));
                                    auto refusal = refusalOf(bytes);
                                    return {std::move(bytes), std::move(refusal)};
                                });
    }
    TextDocument doc;
    doc.text = text.toStdString();
    doc.encoding = static_cast<TextEncoding>(m_encoding->currentData().toInt());
    doc.lineEnding = static_cast<LineEnding>(m_lineEnding->currentData().toInt());
    auto bytes = encodeText(doc);
    auto refusal = refusalOf(bytes);
    return {std::move(bytes), std::move(refusal)};
}

void TextEditorWindow::save()
{
    if (!m_node || m_saving)
        return;
    const auto [bytes, refusal] = encoded();
    if (!bytes && !m_decompiler) {
        QMessageBox::warning(this, tr("Save"),
                             tr("Can't save in %1: %2.\n\nPick another encoding in the status bar (e.g. UTF-8).")
                                 .arg(m_encoding->currentText(), toQString(bytes.error().message)));
        m_closeAfterSave = false;
        return;
    }
    // A slip in the text: the values can't be read, or the archive can't do without what was there.
    if (const std::string slip = bytes ? refusal : bytes.error().message; !slip.empty()) {
        showErrorLine(toQString(slip));
        QMessageBox::warning(this, tr("Save"), tr("Can't save %1:\n\n%2").arg(m_name, toQString(slip)));
        m_closeAfterSave = false;
        return;
    }
    m_saving = true;
    m_savedRevision = m_view->editor()->document()->revision();
    updateActions();
    emit saveRequested(QByteArray(reinterpret_cast<const char*>(bytes->data()), static_cast<qsizetype>(bytes->size())));
}

void TextEditorWindow::saveFinished(bool ok)
{
    m_saving = false;
    if (ok) {
        // (Writing can take a while: what was typed meanwhile isn't in the file.)
        m_view->editor()->document()->setModified(m_view->editor()->document()->revision() != m_savedRevision);
        statusBar()->showMessage(tr("Saved %1").arg(m_name), 5000);
    }
    updateActions();
    if (std::exchange(m_closeAfterSave, false) && ok)
        close();
}

void TextEditorWindow::saveCopy()
{
    // A decompiled file's copy is its text (as .txt); a text file's, the encoded text.
    Result<ByteBuffer> bytes = ByteBuffer{};
    QString name = m_name;
    if (m_decompiler) {
        QString text = m_view->editor()->document()->toRawText();
        text.replace(QChar::ParagraphSeparator, QLatin1Char('\n'));
        const QByteArray utf8 = text.toUtf8();
        bytes = ByteBuffer(reinterpret_cast<const std::byte*>(utf8.constData()),
                           reinterpret_cast<const std::byte*>(utf8.constData()) + utf8.size());
        name = QFileInfo(m_name).completeBaseName() + QStringLiteral(".txt");
    } else {
        bytes = encoded().bytes;
    }
    if (!bytes) {
        QMessageBox::warning(this, tr("Save Copy As"), toQString(bytes.error().message));
        return;
    }
    QSettings settings;
    const QString dir = settings.value("paths/lastTextCopyDir").toString();
    const QString file =
        QFileDialog::getSaveFileName(this, tr("Save a copy of %1").arg(m_name), dir.isEmpty() ? name : dir + '/' + name);
    if (file.isEmpty())
        return;
    settings.setValue("paths/lastTextCopyDir", QFileInfo(file).absolutePath());
    QFile out(file);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)
        || out.write(reinterpret_cast<const char*>(bytes->data()), static_cast<qint64>(bytes->size()))
               != static_cast<qint64>(bytes->size())) {
        QMessageBox::warning(this, tr("Save Copy As"), tr("Could not write %1:\n%2").arg(file, out.errorString()));
        return;
    }
    statusBar()->showMessage(tr("Saved a copy to %1").arg(QDir::toNativeSeparators(file)), 8000);
}

void TextEditorWindow::showErrorLine(const QString& message)
{
    static const QRegularExpression pattern(QStringLiteral("\\bline (\\d+)\\b"));
    const auto match = pattern.match(message);
    if (!match.hasMatch())
        return;
    const QTextBlock block = m_view->editor()->document()->findBlockByNumber(match.captured(1).toInt() - 1);
    if (!block.isValid())
        return;
    QTextCursor cursor(block);
    cursor.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
    m_view->editor()->setTextCursor(cursor);
    m_view->editor()->centerCursor();
}

void TextEditorWindow::updateTitle()
{
    setWindowTitle(QStringLiteral("%1[*] — %2 — %3")
                       .arg(m_name.isEmpty() ? tr("Text") : m_name, tr("Edit"), QApplication::applicationDisplayName()));
    setWindowModified(isModified());
}

void TextEditorWindow::updateActions()
{
    m_saveAction->setEnabled(m_node && !m_saving && isModified() && Vfs::canReplace(*m_node));
    m_revealAction->setEnabled(m_node != nullptr);
    m_exportAction->setEnabled(m_node != nullptr);
    m_detailsAction->setEnabled(m_node != nullptr);
}

void TextEditorWindow::updatePosition()
{
    const QTextCursor c = m_view->editor()->textCursor();
    m_position->setText(tr("Ln %1, Col %2").arg(c.blockNumber() + 1).arg(c.positionInBlock() + 1));
}

void TextEditorWindow::closeEvent(QCloseEvent* event)
{
    if (m_saving) { // wait for the save that is running
        m_closeAfterSave = true;
        event->ignore();
        return;
    }
    if (isModified()) {
        QMessageBox box(QMessageBox::Question, tr("Unsaved changes"),
                        tr("Save your changes to %1?").arg(m_name.toHtmlEscaped()), QMessageBox::NoButton, this);
        QPushButton* saveButton = m_saveAction->isEnabled() ? box.addButton(tr("Save"), QMessageBox::AcceptRole) : nullptr;
        QPushButton* discard = box.addButton(tr("Discard"), QMessageBox::DestructiveRole);
        box.addButton(QMessageBox::Cancel);
        box.setDefaultButton(QMessageBox::Cancel);
        box.exec();
        if (saveButton && box.clickedButton() == saveButton) {
            m_closeAfterSave = true; // closes once the save went through
            save();
            event->ignore();
            return;
        }
        if (box.clickedButton() != discard) {
            event->ignore();
            return;
        }
    }
    if (!testAttribute(Qt::WA_DontShowOnScreen))
        QSettings().setValue("editor/geometry", saveGeometry());
    QMainWindow::closeEvent(event);
}

} // namespace viewer::app
