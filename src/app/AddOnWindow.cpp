#include "AddOnWindow.hpp"

#include "Background.hpp"
#include "BusyOverlay.hpp"
#include "GamePickerDialog.hpp"
#include "Icons.hpp"
#include "QtConvert.hpp"
#include "Steady.hpp"

#include "viewer/core/FileTypes.hpp"
#include "viewer/core/Trash.hpp"

#include <QApplication>
#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QDir>
#include <QDragEnterEvent>
#include <QEventLoop>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QPainter>
#include <QProcess>
#include <QProgressBar>
#include <QPushButton>
#include <QRadioButton>
#include <QScrollArea>
#include <QSettings>
#include <QShortcut>
#include <QTabWidget>
#include <QTimer>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>
#include <QtConcurrentRun>

#include <algorithm>
#include <iterator>

namespace viewer::app {

namespace {

constexpr int kPlaceRole = Qt::UserRole, kStartRole = Qt::UserRole + 1;

QString windowName()
{
    return AddOnWindow::tr("Addon Tools");
}

QLabel* wrappingLabel(QWidget* parent, const QString& text = {})
{
    auto* label = new QLabel(text, parent);
    label->setWordWrap(true);
    label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    return label;
}

QString nativePath(const std::filesystem::path& path)
{
    return QDir::toNativeSeparators(toQString(path));
}

/// For AddOnTarget::replace and changeForm().
std::string throwAway(const std::filesystem::path& path)
{
    const auto done = moveToTrash(path);
    return done ? std::string() : done.error().message;
}

/// Runs jobs on a worker thread, one after the other, and shows how they go. It stays until they are done.
class JobWindow final : public QDialog {
public:
    explicit JobWindow(QWidget* parent, int jobs = 1) : QDialog(parent), m_jobs(jobs), m_text(new QLabel(this)), m_bar(new QProgressBar(this))
    {
        setObjectName(QStringLiteral("jobWindow")); // (for the tests: it asks nothing)
        setWindowTitle(windowName());
        setWindowModality(Qt::ApplicationModal); // (what it works on may be open in any of the windows)
        setMinimumWidth(420);
        m_bar->setTextVisible(false);
        m_bar->setRange(0, jobs > 1 ? jobs : 0); // (how far a single one is, nobody knows)
        auto* layout = new QVBoxLayout(this);
        layout->addWidget(m_text);
        layout->addWidget(m_bar);
        if (jobs > 1) {
            auto* buttons = new QDialogButtonBox(this);
            m_stop = buttons->addButton(AddOnWindow::tr("&Stop"), QDialogButtonBox::RejectRole);
            QObject::connect(m_stop, &QPushButton::clicked, this, &JobWindow::reject);
            layout->addWidget(buttons);
        }
    }

    /// The user doesn't want the next one any more.
    [[nodiscard]] bool isStopped() const noexcept { return m_isStopped; }

    /// `number`: which of the jobs it is, from 0.
    Result<AddOnResult> run(const QString& title, const std::function<Result<AddOnResult>(const AddOnTools::Progress&)>& job, int number = 0)
    {
        const QString heading = m_jobs > 1 ? AddOnWindow::tr("%1 (%2 of %3)").arg(title).arg(number + 1).arg(m_jobs) : title;
        m_text->setText(heading + QLatin1Char('\n'));
        m_bar->setValue(number);
        const AddOnTools::Progress progress = [this, heading](const std::string& step) {
            QMetaObject::invokeMethod(this, [this, text = heading + QLatin1Char('\n') + toQString(step)] { m_text->setText(text); }, Qt::QueuedConnection);
        };
        const InputGate gate(*this);
        QFutureWatcher<Result<AddOnResult>> watcher;
        QEventLoop loop;
        QObject::connect(&watcher, &QFutureWatcherBase::finished, &loop, &QEventLoop::quit);
        QTimer::singleShot(300, &loop, [this] { show(); }); // (what goes wrong at once needs no window)
        watcher.setFuture(QtConcurrent::run([&job, &progress] { return job(progress); }));
        if (!watcher.isFinished())
            loop.exec();
        return watcher.result();
    }

    /// (Also for Escape and the X of the window.) The one that runs can't be stopped.
    void reject() override
    {
        if (!m_stop)
            return;
        m_isStopped = true;
        m_stop->setEnabled(false);
        m_stop->setText(AddOnWindow::tr("Stopping after this one…"));
    }

private:
    int m_jobs;
    bool m_isStopped = false;
    QLabel* m_text;
    QProgressBar* m_bar;
    QPushButton* m_stop = nullptr;
};

/// What the user wants when there is an add-on of the same name already.
enum class Existing { Replace, Skip, Cancel };

/// `forAll`: with others to come, he can say it for these at once, and gets it back whether he did.
Existing askAboutExisting(QWidget* parent, const std::string& message, bool* forAll = nullptr)
{
    QMessageBox question(QMessageBox::Question, windowName(),
                         AddOnWindow::tr("%1.\n\nPut it into the Recycle Bin and take the new one?").arg(toQString(message)), QMessageBox::NoButton, parent);
    const QPushButton* const replace = question.addButton(AddOnWindow::tr("&Replace"), QMessageBox::AcceptRole);
    const QPushButton* const skip = forAll ? question.addButton(AddOnWindow::tr("&Skip"), QMessageBox::RejectRole) : nullptr;
    question.setDefaultButton(question.addButton(QMessageBox::Cancel));
    if (forAll)
        question.setCheckBox(new QCheckBox(AddOnWindow::tr("The same for the &others"), &question));
    question.exec();
    if (forAll)
        *forAll = question.checkBox()->isChecked();
    return question.clickedButton() == replace ? Existing::Replace : skip && question.clickedButton() == skip ? Existing::Skip : Existing::Cancel;
}

/// Runs `job`, and once more when there is an add-on of that name already and the user doesn't need it any more.
std::optional<AddOnResult> runAndReplace(QWidget* parent, const QString& title,
                                         const std::function<Result<AddOnResult>(bool replace, const AddOnTools::Progress&)>& job)
{
    const auto run = [&](bool replace) { return JobWindow(parent).run(title, [&](const AddOnTools::Progress& progress) { return job(replace, progress); }); };
    auto result = run(false);
    if (!result && result.error().code == ErrorCode::Exists) {
        if (askAboutExisting(parent, result.error().message) != Existing::Replace)
            return std::nullopt;
        result = run(true);
    }
    if (result)
        return std::move(*result);
    QMessageBox::warning(parent, windowName(), toQString(result.error().message));
    return std::nullopt;
}

/// The files on this PC in what is dragged here.
std::vector<std::filesystem::path> localFiles(const QMimeData* dragged)
{
    std::vector<std::filesystem::path> out;
    for (const QUrl& url : dragged->urls())
        if (url.isLocalFile())
            out.push_back(toPath(url.toLocalFile()));
    return out;
}

} // namespace

/// A list of files. While it is empty, it says how to fill it.
class FileList final : public QTreeWidget {
public:
    using QTreeWidget::QTreeWidget;

    void setHint(const QString& hint)
    {
        m_hint = hint;
        viewport()->update();
    }

protected:
    void paintEvent(QPaintEvent* event) override
    {
        QTreeWidget::paintEvent(event);
        if (topLevelItemCount() != 0)
            return;
        QPainter painter(viewport());
        painter.setPen(palette().color(QPalette::PlaceholderText));
        painter.drawText(viewport()->rect().adjusted(12, 8, -12, -8), Qt::AlignCenter | Qt::TextWordWrap, m_hint);
    }

private:
    QString m_hint;
};

std::optional<AddOnResult> changeAddOn(QWidget* parent, const AddOnTools& tools, const std::filesystem::path& install,
                                       const std::filesystem::path& place)
{
    std::error_code ec;
    const bool isFolder = std::filesystem::is_directory(place, ec);
    const QString title = (isFolder ? AddOnWindow::tr("Packing %1…") : AddOnWindow::tr("Unpacking %1…")).arg(toQString(place.filename()));
    return runAndReplace(parent, title, [&](bool replace, const AddOnTools::Progress& progress) {
        return changeForm(tools, install, place, replace, throwAway, progress);
    });
}

AddOnWindow::AddOnWindow(const GameRegistry& games, QWidget* parent)
    : ToolWindow(parent), m_games(games), m_pages(new QTabWidget(this)), m_showroom(new ShowroomPage(m_pages)), m_result(wrappingLabel(this)),
      m_show(new QPushButton(tr("&Show in 26Viewer"), this)), m_reveal(new QPushButton(tr("Show in &Explorer"), this))
{
    setWindowTitle(windowName());
    setAcceptDrops(true);
    m_installRow = buildInstall();
    m_pages->addTab(buildList(), tr("Pack and Unpack"));
    m_pages->addTab(buildConverter(), tr("Convert"));
    m_pages->addTab(buildNew(), tr("New Add-on"));
    m_pages->addTab(m_showroom, tr("Showroom"));
    connect(m_showroom, &ShowroomPage::saved, this, &AddOnWindow::showSaved);
    connect(m_showroom, &ShowroomPage::backedUp, this, &AddOnWindow::backedUp);
    // What cars mirror is the same on all pages.
    const auto fields = {&m_style->reflections(), &m_newStyle->reflections(), &m_showroom->style().reflections()};
    for (const ReflectionsField* one : fields)
        for (ReflectionsField* other : fields)
            if (one != other)
                connect(one, &ReflectionsField::changed, this, [one, other] { other->setReflections(one->reflections()); });
    connect(m_pages, &QTabWidget::currentChanged, this, [this](int page) {
        if (page == 2)
            loadStarts();
    });

    connect(m_show, &QPushButton::clicked, this, [this] { emit showRequested(m_made); });
    connect(m_reveal, &QPushButton::clicked, this, [this] {
        QProcess::startDetached(QStringLiteral("explorer.exe"), {QStringLiteral("/select,"), nativePath(m_made)});
    });
    // It has its room from the start, so that the buttons above it don't move when there is a result.
    m_result->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    auto* said = new QScrollArea(this);
    said->setWidget(m_result);
    said->setWidgetResizable(true);
    said->setFrameShape(QFrame::NoFrame);
    said->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    said->setFixedHeight(3 * fontMetrics().lineSpacing() + 4);
    auto* results = new QHBoxLayout;
    results->addWidget(said, 1);
    results->addWidget(m_show, 0, Qt::AlignTop);
    results->addWidget(m_reveal, 0, Qt::AlignTop);
    setMade({});

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::hide);
    auto* layout = new QVBoxLayout(this);
    layout->addWidget(m_installRow);
    layout->addWidget(m_pages, 1);
    layout->addLayout(results);
    layout->addWidget(buttons);
    resize(900, 550);
}

const Game* AddOnWindow::gameOf(const GameRegistry& games, const Session* session)
{
    if (!session)
        return nullptr;
    if (session->game)
        return session->game->addOnTools() ? session->game : nullptr;
    std::error_code ec;
    const bool isFolder = std::filesystem::is_directory(session->source, ec);
    std::vector<std::string> names;
    for (const auto& child : session->top().children())
        names.push_back(child->name());
    for (const auto& game : games.games()) {
        const AddOnTools* tools = game->addOnTools();
        if (!tools)
            continue;
        if (tools->isAddOn(names))
            return game.get();
        ContentRegistry content;
        game->registerContent(content);
        if (!isFolder && content.findArchiveFormat(session->source))
            return game.get();
    }
    return nullptr;
}

// ---- the pages ---------------------------------------------------------------------------------------------

QWidget* AddOnWindow::buildInstall()
{
    auto* row = new QWidget(this);
    m_installLine = new QLineEdit(row);
    connect(m_installLine, &QLineEdit::textChanged, this, &AddOnWindow::readInstall);
    auto* browse = new QPushButton(tr("Browse…"), row);
    connect(browse, &QPushButton::clicked, this, [this] {
        const QString folder = QFileDialog::getExistingDirectory(this, tr("Where Is %1?").arg(toQString(m_game->info().title)), QDir::fromNativeSeparators(m_installLine->text()));
        if (!folder.isEmpty())
            m_installLine->setText(QDir::toNativeSeparators(folder));
    });
    auto* label = new QLabel(row);
    label->setObjectName(QStringLiteral("installLabel"));
    auto* layout = new QHBoxLayout(row);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(label);
    layout->addWidget(m_installLine, 1);
    layout->addWidget(browse);
    return row;
}

void AddOnWindow::readInstall()
{
    const std::filesystem::path folder = toPath(QDir::cleanPath(QDir::fromNativeSeparators(m_installLine->text().trimmed())));
    const std::filesystem::path found = m_game && !folder.empty() && m_game->detectInstall(folder) ? folder : std::filesystem::path();
    if (found == m_install)
        return;
    m_install = found;
    if (!found.empty())
        rememberFolder(*m_game, QDir::toNativeSeparators(toQString(found)));
    m_hasStarts = false;
    m_starts->clear();
    if (m_pages->currentIndex() == 2)
        loadStarts();
    updateButtons();
    m_showroom->setGame(m_tools, m_install, m_session ? m_session->source : std::filesystem::path());
}

QWidget* AddOnWindow::buildList()
{
    auto* page = new QWidget(m_pages);
    m_where = wrappingLabel(page);
    m_list = new QTreeWidget(page);
    m_list->setColumnCount(4);
    m_list->setHeaderLabels({tr("Add-on"), tr("What it brings"), tr("Size"), QString()});
    m_list->setRootIsDecorated(false);
    m_list->setAlternatingRowColors(true);
    m_list->setSelectionMode(QAbstractItemView::NoSelection);
    m_list->setFocusPolicy(Qt::NoFocus);
    m_list->header()->setStretchLastSection(false);
    m_list->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_list->header()->setSectionResizeMode(1, QHeaderView::Stretch);
    m_list->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    m_list->header()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
    m_listBusy = new BusyOverlay(m_list, BusyOverlay::Kind::Popup);

    auto* elsewhere = new QPushButton(tr("From Somewhere &Else"), page);
    elsewhere->setToolTip(tr("Pack or unpack an add-on that lies anywhere on this PC. The result goes to the add-ons of the game; the "
                             "original stays where it is"));
    auto* menu = new QMenu(elsewhere);
    connect(menu->addAction(icons::folder(), tr("Pack a &Folder…")), &QAction::triggered, this, &AddOnWindow::chooseFolder);
    connect(menu->addAction(icons::archive(), tr("&Unpack an Archive…")), &QAction::triggered, this, &AddOnWindow::chooseFile);
    elsewhere->setMenu(menu);
    m_openFolder = new QPushButton(icons::folder(), tr("&Open the Folder"), page);
    connect(m_openFolder, &QPushButton::clicked, this, [this] {
        if (!m_isOpen)
            return;
        std::error_code ec;
        const std::filesystem::path folder = m_tools->folder(m_install);
        std::filesystem::create_directories(folder, ec);
        QDesktopServices::openUrl(QUrl::fromLocalFile(toQString(folder)));
    });

    auto* row = new QHBoxLayout;
    row->addWidget(elsewhere);
    row->addStretch(1);
    row->addWidget(m_openFolder);
    auto* layout = new QVBoxLayout(page);
    layout->addWidget(m_where);
    layout->addWidget(m_list, 1);
    layout->addLayout(row);
    return page;
}

AddOnWindow::Form AddOnWindow::addForm(QWidget* page, QFormLayout* layout, bool asFile)
{
    Form form{new QLineEdit(page), new QRadioButton(tr("A &folder"), page), new QRadioButton(page)}; // (what they say: setSession)
    form.destination->setAccessibleName(tr("Destination"));
    connect(form.destination, &QLineEdit::textChanged, this, &AddOnWindow::updateButtons);
    auto* browse = new QPushButton(tr("Bro&wse…"), page);
    connect(browse, &QPushButton::clicked, this, [this, line = form.destination] {
        const QString folder = QFileDialog::getExistingDirectory(this, tr("Destination"), QDir::fromNativeSeparators(line->text()));
        if (!folder.isEmpty())
            line->setText(QDir::toNativeSeparators(folder));
    });
    auto* place = new QHBoxLayout;
    place->addWidget(form.destination, 1);
    place->addWidget(browse);
    layout->addRow(tr("Destination:"), place);
    auto* group = new QButtonGroup(page);
    group->addButton(form.folder);
    group->addButton(form.file);
    QRadioButton* const usual = asFile ? form.file : form.folder;
    usual->setChecked(true);
    layout->addRow(tr("Make:"), usual);
    layout->addRow(QString(), asFile ? form.folder : form.file);
    return form;
}

QWidget* AddOnWindow::buildConverter()
{
    auto* page = new QWidget(m_pages);
    m_aboutConverting = wrappingLabel(page);
    m_files = new FileList(page);
    m_files->setAccessibleName(tr("Files"));
    m_files->setColumnCount(2); // the file, and why it couldn't be converted
    m_files->setHeaderHidden(true);
    m_files->setRootIsDecorated(false);
    m_files->setAlternatingRowColors(true);
    m_files->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_files->header()->setStretchLastSection(true);
    m_files->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    connect(m_files, &QTreeWidget::itemSelectionChanged, this, &AddOnWindow::updateButtons);
    auto* add = new QPushButton(tr("&Add…"), page);
    connect(add, &QPushButton::clicked, this, &AddOnWindow::chooseConvertible);
    m_remove = new QPushButton(tr("Re&move"), page);
    m_remove->setToolTip(tr("Takes the chosen files off this list"));
    connect(m_remove, &QPushButton::clicked, this, &AddOnWindow::removeConvertible);
    connect(new QShortcut(QKeySequence::Delete, m_files, nullptr, nullptr, Qt::WidgetShortcut), &QShortcut::activated, this, &AddOnWindow::removeConvertible);
    auto* besides = new QVBoxLayout;
    besides->addWidget(add);
    besides->addWidget(m_remove);
    besides->addStretch(1);
    auto* files = new QHBoxLayout;
    files->addWidget(m_files, 1);
    files->addLayout(besides);
    auto* form = new QFormLayout;
    form->addRow(tr("Files:"), files);
    m_style = new StyleField(tr("Preview re&flections:"), page);
    form->addRow(tr("Preview &type:"), &m_style->kind());
    form->addRow(tr("Preview paint:"), m_style);
    m_convertedForm = addForm(page, form, /*asFile=*/true);
    m_convert = new QPushButton(tr("&Convert"), page);
    makeRoomFor(m_convert, {tr("&Convert %1 Files").arg(888)});
    connect(m_convert, &QPushButton::clicked, this, &AddOnWindow::convertFiles);

    auto* row = new QHBoxLayout;
    row->addStretch(1);
    row->addWidget(m_convert);
    auto* layout = new QVBoxLayout(page);
    layout->addWidget(m_aboutConverting);
    layout->addSpacing(8);
    layout->addLayout(form, 1);
    layout->addLayout(row);
    return page;
}

QWidget* AddOnWindow::buildNew()
{
    auto* page = new QWidget(m_pages);
    auto* about = wrappingLabel(page, tr("Start a new add-on from one of the game's cars, or from another add-on"));
    m_name = new QLineEdit(page);
    m_name->setAccessibleName(tr("Name"));
    m_name->setPlaceholderText(tr("The name of your new addon"));
    m_name->setMaxLength(60);
    connect(m_name, &QLineEdit::textChanged, this, &AddOnWindow::updateButtons);
    m_search = new QLineEdit(page);
    m_search->setAccessibleName(tr("Search"));
    m_search->setPlaceholderText(tr("Search"));
    m_search->setClearButtonEnabled(true);
    connect(m_search, &QLineEdit::textChanged, this, &AddOnWindow::filterStarts);
    m_starts = new QTreeWidget(page);
    m_starts->setHeaderHidden(true);
    m_starts->setColumnCount(1);
    connect(m_starts, &QTreeWidget::currentItemChanged, this, &AddOnWindow::updateButtons);
    auto* browse = new QPushButton(tr("Br&owse…"), page);
    browse->setToolTip(tr("An add-on that lies anywhere on this PC"));
    auto* menu = new QMenu(browse);
    connect(menu->addAction(icons::folder(), tr("A &Folder…")), &QAction::triggered, this, &AddOnWindow::chooseStartFolder);
    connect(menu->addAction(icons::archive(), tr("An &Archive…")), &QAction::triggered, this, &AddOnWindow::chooseStartFile);
    browse->setMenu(menu);
    auto* searching = new QHBoxLayout;
    searching->addWidget(m_search, 1);
    searching->addWidget(browse);
    auto* choice = new QVBoxLayout;
    choice->addLayout(searching);
    choice->addWidget(m_starts, 1);
    auto* form = new QFormLayout;
    form->addRow(tr("Name:"), m_name);
    form->addRow(tr("Base model:"), choice);
    m_startShown = new QLineEdit(page);
    m_startShown->setReadOnly(true);
    m_startShown->setAccessibleName(tr("Selected"));
    m_startShown->setPlaceholderText(tr("Click a car in the list, or Browse"));
    form->addRow(tr("Selected:"), m_startShown);
    m_newStyle = new StyleField(tr("Preview re&flections:"), page);
    form->addRow(tr("Preview &type:"), &m_newStyle->kind());
    form->addRow(tr("Preview paint:"), m_newStyle);
    m_newForm = addForm(page, form, /*asFile=*/false);
    m_create = new QPushButton(tr("C&reate"), page);
    connect(m_create, &QPushButton::clicked, this, &AddOnWindow::create);

    auto* row = new QHBoxLayout;
    row->addStretch(1);
    row->addWidget(m_create);
    auto* layout = new QVBoxLayout(page);
    layout->addWidget(about);
    layout->addLayout(form, 1);
    layout->addLayout(row);
    return page;
}

void AddOnWindow::setSession(std::shared_ptr<Session> session)
{
    m_session = std::move(session);
    const Game* const before = m_game;
    m_game = gameOf(m_games, m_session.get());
    if (m_game != before)
        m_ownStarts.clear();
    m_tools = m_game ? m_game->addOnTools() : nullptr;
    m_isOpen = m_tools && m_session->game == m_game;
    m_install = m_isOpen ? m_session->source : std::filesystem::path();
    m_hasStarts = false;
    m_starts->clear();
    m_result->clear();
    setMade({});
    if (!m_tools) {
        hide();
        return;
    }
    const QString title = toQString(m_game->info().title);
    setWindowTitle(tr("Addon Tools — %1").arg(title));
    m_installRow->setVisible(!m_isOpen);
    m_installRow->findChild<QLabel*>(QStringLiteral("installLabel"))->setText(tr("%1 is in:").arg(title));
    m_installLine->setAccessibleName(tr("%1 is in").arg(title));
    m_installLine->setPlaceholderText(tr("The folder with %1").arg(toQString(m_game->info().executable)));
    if (!m_isOpen) {
        m_installLine->setText(knownFolder(*m_game));
        readInstall();
    }
    m_where->setText(m_isOpen ? nativePath(m_tools->folder(m_install)) : tr("Open the folder of %1 to see its add-ons here").arg(title));
    m_openFolder->setVisible(m_isOpen);
    for (const Form& form : {m_convertedForm, m_newForm}) {
        form.file->setText(tr("A .%1 &archive").arg(toQString(m_tools->packedExtension())));
        form.destination->setText(m_isOpen ? nativePath(m_tools->folder(m_install)) : QString());
        form.destination->setPlaceholderText(m_isOpen ? form.destination->text() : tr("Where the add-on goes")); // (the first one counts when it is left empty)
    }
    QStringList endings;
    for (const std::string& ending : m_tools->convertible())
        endings << QLatin1Char('.') + toQString(ending);
    m_pages->setTabText(1, endings.isEmpty() ? tr("Convert") : tr("Convert %1").arg(endings.join(QStringLiteral(", "))));
    m_pages->setTabVisible(1, !endings.isEmpty());
    m_pages->setTabVisible(3, m_tools->hasPortraits() || m_tools->hasRevs());
    m_showroom->setGame(m_tools, m_install, m_session->source);
    m_aboutConverting->setText(toQString(m_tools->aboutConverting()));
    m_files->setHint(tr("Drop %1 files here, or a folder with them").arg(endings.join(QStringLiteral(", "))));
    refreshList();
    updateButtons();
    if (m_pages->currentIndex() == 2)
        loadStarts();
}

void AddOnWindow::changeEvent(QEvent* event)
{
    QDialog::changeEvent(event);
    if (event->type() == QEvent::ActivationChange && isActiveWindow()) { // something else may have changed the folder
        refreshList();
        m_showroom->refreshList();
    }
}

void AddOnWindow::showPage(int page)
{
    m_pages->setCurrentIndex(page);
}

void AddOnWindow::showInShowroom(const std::filesystem::path& place, const QString& paint, const Reflections& reflections, PortraitKind kind)
{
    showPage(3);
    if (const QColor colour(paint); colour.isValid())
        m_showroom->style().paint().setPaint(static_cast<std::uint32_t>(colour.rgb()) & 0xFFFFFF);
    m_showroom->style().reflections().setReflections(reflections);
    m_showroom->style().kind().setCurrentIndex(kind == PortraitKind::Silhouette ? 1 : 0);
    m_showroom->choose(place);
}

// ---- packing and unpacking -----------------------------------------------------------------------------------

void AddOnWindow::refreshList()
{
    const int round = ++m_listRound;
    if (!m_tools || !m_isOpen) {
        m_list->clear();
        m_listBusy->stop();
        return;
    }
    // Every one of them is opened for it, and that whenever the user comes to this window.
    m_listBusy->start(tr("Looking at the add-ons…"));
    inBackground(this, [tools = m_tools, install = m_install] { return tools->list(install); }, [this, round](const std::vector<AddOn>& addOns) {
        if (round != m_listRound)
            return;
        m_listBusy->stop();
        showList(addOns);
    });
}

void AddOnWindow::showList(const std::vector<AddOn>& addOns)
{
    m_list->clear();
    for (const AddOn& addOn : addOns) {
        auto* item = new QTreeWidgetItem(m_list, {toQString(addOn.name), toQString(addOn.about),
                                                  QLocale().formattedDataSize(static_cast<qint64>(addOn.size), 1, QLocale::DataSizeTraditionalFormat)});
        item->setIcon(0, addOn.isPacked ? icons::archive() : icons::folder());
        item->setTextAlignment(2, Qt::AlignRight | Qt::AlignVCenter);
        item->setToolTip(0, nativePath(addOn.path));
        if (addOn.isOff) {
            item->setText(1, tr("switched off (_ in front of its name)"));
            for (int column = 0; column < 3; ++column)
                item->setForeground(column, palette().placeholderText());
        }
        auto* button = new QPushButton(addOn.isPacked ? tr("Unpack") : tr("Pack"), m_list);
        button->setToolTip(addOn.isPacked ? tr("Makes a folder of it, which takes the file's place")
                                          : tr("Makes a .%1 archive of it, which takes the folder's place").arg(toQString(m_tools->packedExtension())));
        connect(button, &QPushButton::clicked, this, [this, place = addOn.path] { change(place); }, Qt::QueuedConnection); // (the list is made anew)
        m_list->setItemWidget(item, 3, button);
    }
    if (m_list->topLevelItemCount() == 0) {
        auto* none = new QTreeWidgetItem(m_list, {tr("There are no add-ons yet")});
        none->setForeground(0, palette().placeholderText());
    }
}

void AddOnWindow::change(const std::filesystem::path& place)
{
    if (!m_tools)
        return;
    if (const auto result = changeAddOn(this, *m_tools, m_isOpen ? m_install : std::filesystem::path(), place))
        showResult(*result, place);
    refreshList();
}

void AddOnWindow::chooseFolder()
{
    QSettings settings;
    const QString folder = QFileDialog::getExistingDirectory(this, tr("Pack an Add-on"), settings.value("paths/lastFolderDir").toString());
    if (folder.isEmpty())
        return;
    settings.setValue("paths/lastFolderDir", folder);
    change(toPath(folder));
}

void AddOnWindow::chooseFile()
{
    if (!m_tools)
        return;
    QSettings settings;
    const QString ending = toQString(m_tools->packedExtension());
    const QString file = QFileDialog::getOpenFileName(this, tr("Unpack an Add-on"), settings.value("paths/lastArchiveDir").toString(),
                                                      tr("Add-ons (*.%1)").arg(ending));
    if (file.isEmpty())
        return;
    settings.setValue("paths/lastArchiveDir", QFileInfo(file).absolutePath());
    change(toPath(file));
}

// ---- making new ones ------------------------------------------------------------------------------------------

void AddOnWindow::convert(const std::vector<std::filesystem::path>& places)
{
    showPage(1);
    const auto isListed = [this](const QString& place) {
        for (int i = 0; i < m_files->topLevelItemCount(); ++i)
            if (m_files->topLevelItem(i)->data(0, kPlaceRole).toString().compare(place, Qt::CaseInsensitive) == 0)
                return true;
        return false;
    };
    std::vector<std::filesystem::path> files;
    for (const std::filesystem::path& place : places) {
        std::error_code ec;
        if (!std::filesystem::is_directory(place, ec)) {
            files.push_back(place);
            continue;
        }
        for (std::filesystem::recursive_directory_iterator it(place, std::filesystem::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec))
            if (std::error_code other; it->is_regular_file(other) && isConvertible(it->path()))
                files.push_back(it->path());
    }
    for (const std::filesystem::path& file : files) {
        const QString place = toQString(file.lexically_normal());
        if (isListed(place))
            continue;
        auto* item = new QTreeWidgetItem(m_files, {toQString(file.filename())});
        item->setIcon(0, icons::archive());
        item->setData(0, kPlaceRole, place);
        item->setToolTip(0, QDir::toNativeSeparators(place));
    }
    updateButtons();
}

bool AddOnWindow::isConvertible(const std::filesystem::path& file) const
{
    return m_tools && std::ranges::contains(m_tools->convertible(), extensionOf(file));
}

void AddOnWindow::removeConvertible()
{
    qDeleteAll(m_files->selectedItems());
    updateButtons();
}

void AddOnWindow::chooseConvertible()
{
    if (!m_tools)
        return;
    QStringList patterns;
    for (const std::string& ending : m_tools->convertible())
        patterns << QStringLiteral("*.") + toQString(ending);
    QSettings settings;
    const QStringList files = QFileDialog::getOpenFileNames(this, tr("Convert Files"), settings.value("paths/lastArchiveDir").toString(),
                                                            tr("Files that can be converted (%1)").arg(patterns.join(QLatin1Char(' '))));
    if (files.isEmpty())
        return;
    settings.setValue("paths/lastArchiveDir", QFileInfo(files.front()).absolutePath());
    std::vector<std::filesystem::path> places;
    for (const QString& file : files)
        places.push_back(toPath(file));
    convert(places);
}

void AddOnWindow::loadStarts()
{
    if (!m_tools || m_hasStarts || m_install.empty())
        return;
    m_hasStarts = true;
    m_chosenStart = m_starts->currentItem() ? m_starts->currentItem()->data(0, kStartRole) : QVariant();
    m_starts->clear();
    new QTreeWidgetItem(m_starts, {tr("Reading the game…")});
    auto* watcher = new QFutureWatcher<Result<std::vector<AddOnStart>>>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, install = m_install] {
        watcher->deleteLater();
        if (install != m_install)
            return;
        const auto starts = watcher->result();
        const QVariant chosen = m_starts->currentItem() ? m_starts->currentItem()->data(0, kStartRole) : m_chosenStart;
        m_starts->clear();
        if (!starts)
            new QTreeWidgetItem(m_starts, {toQString(starts.error().message)});
        for (const AddOnStart& start : m_ownStarts)
            addStartItem(start);
        for (const AddOnStart& start : starts ? *starts : std::vector<AddOnStart>())
            addStartItem(start);
        filterStarts(m_search->text());
        for (int g = 0; chosen.isValid() && g < m_starts->topLevelItemCount(); ++g)
            for (int i = 0; i < m_starts->topLevelItem(g)->childCount(); ++i)
                if (QTreeWidgetItem* item = m_starts->topLevelItem(g)->child(i); item->data(0, kStartRole) == chosen)
                    chooseStart(item);
    });
    watcher->setFuture(QtConcurrent::run([tools = m_tools, install = m_install] { return tools->starts(install); }));
}

QTreeWidgetItem* AddOnWindow::addStartItem(const AddOnStart& start)
{
    const QString name = toQString(start.group), id = toQString(start.id);
    QTreeWidgetItem* group = nullptr;
    for (int i = 0; i < m_starts->topLevelItemCount() && !group; ++i)
        if (m_starts->topLevelItem(i)->text(0) == name)
            group = m_starts->topLevelItem(i);
    if (!group) {
        group = new QTreeWidgetItem(m_starts, {name});
        group->setFlags(Qt::ItemIsEnabled);
        group->setExpanded(true);
    }
    for (int i = 0; i < group->childCount(); ++i)
        if (group->child(i)->data(0, kStartRole).toString() == id)
            return group->child(i);
    auto* item = new QTreeWidgetItem(group, {toQString(start.name)});
    item->setData(0, kStartRole, id);
    if (toPath(id).is_absolute())
        item->setToolTip(0, QDir::toNativeSeparators(id));
    return item;
}

/// "Roadster  ·  F:\\Blur\\addons\\roadster", or for a car of the game "Dodge Viper ACR  ·  a car of the game".
QString AddOnWindow::aboutStart(const QTreeWidgetItem* item) const
{
    const QVariant id = item ? item->data(0, kStartRole) : QVariant();
    if (!id.isValid())
        return {};
    std::filesystem::path place = toPath(id.toString());
    std::error_code ec;
    if (!place.is_absolute() && m_tools && std::filesystem::exists(m_tools->folder(m_install) / place, ec))
        place = m_tools->folder(m_install) / place;
    return item->text(0) + QStringLiteral("  ·  ") + (place.is_absolute() ? nativePath(place) : tr("a car of the game"));
}

void AddOnWindow::chooseStart(QTreeWidgetItem* item)
{
    m_starts->setCurrentItem(item);
    m_starts->scrollToItem(item, QAbstractItemView::PositionAtCenter);
}

void AddOnWindow::addStart(const std::filesystem::path& place)
{
    if (!m_tools)
        return;
    const auto start = m_tools->asStart(place);
    if (!start) {
        QMessageBox::warning(this, windowName(), toQString(start.error().message));
        return;
    }
    if (!std::ranges::contains(m_ownStarts, start->id, &AddOnStart::id))
        m_ownStarts.push_back(*start);
    m_search->clear();
    chooseStart(addStartItem(*start));
}

void AddOnWindow::chooseStartFolder()
{
    QSettings settings;
    const QString folder = QFileDialog::getExistingDirectory(this, tr("Base Model"), settings.value("paths/lastFolderDir").toString());
    if (folder.isEmpty())
        return;
    settings.setValue("paths/lastFolderDir", folder);
    addStart(toPath(folder));
}

void AddOnWindow::chooseStartFile()
{
    if (!m_tools)
        return;
    QSettings settings;
    const QString file = QFileDialog::getOpenFileName(this, tr("Base Model"), settings.value("paths/lastArchiveDir").toString(),
                                                      tr("Add-ons (*.%1)").arg(toQString(m_tools->packedExtension())));
    if (file.isEmpty())
        return;
    settings.setValue("paths/lastArchiveDir", QFileInfo(file).absolutePath());
    addStart(toPath(file));
}

void AddOnWindow::filterStarts(const QString& words)
{
    const QStringList wanted = words.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    for (int g = 0; g < m_starts->topLevelItemCount(); ++g) {
        QTreeWidgetItem* group = m_starts->topLevelItem(g);
        bool hasAny = group->childCount() == 0;
        for (int i = 0; i < group->childCount(); ++i) {
            const QString text = group->child(i)->text(0) + QLatin1Char(' ') + group->child(i)->data(0, kStartRole).toString();
            const bool isShown = std::ranges::all_of(wanted, [&](const QString& word) { return text.contains(word, Qt::CaseInsensitive); });
            group->child(i)->setHidden(!isShown);
            hasAny = hasAny || isShown;
        }
        group->setHidden(!hasAny);
    }
}

void AddOnWindow::updateButtons()
{
    const auto isReady = [this](const Form& form) { return !m_install.empty() && (m_isOpen || (form.destination && !form.destination->text().trimmed().isEmpty())); };
    if (!m_create)
        return; // (the pages are being built)
    const int files = m_files->topLevelItemCount();
    m_convert->setEnabled(isReady(m_convertedForm) && files > 0);
    m_convert->setText(files > 1 ? tr("&Convert %1 Files").arg(files) : tr("&Convert"));
    m_remove->setEnabled(!m_files->selectedItems().isEmpty());
    const QTreeWidgetItem* start = m_starts->currentItem();
    const QString startText = aboutStart(start);
    if (m_startShown->text() != startText) {
        m_startShown->setText(startText);
        m_startShown->setCursorPosition(0);
        m_startShown->setToolTip(startText);
    }
    const QVariant id = start ? start->data(0, kStartRole) : QVariant();
    m_create->setEnabled(isReady(m_newForm) && !m_name->text().trimmed().isEmpty() && id.isValid());
    // One that starts as another add-on has the picture of that one. The page Showroom takes another.
    const bool hasPicture = id.isValid() && toPath(id.toString()).is_absolute();
    m_newStyle->setUsable(!hasPicture);
    for (QWidget* field : {static_cast<QWidget*>(m_newStyle), static_cast<QWidget*>(&m_newStyle->kind())})
        field->setToolTip(hasPicture ? tr("The new add-on has the picture of its base model. The page Showroom takes another one") : QString());
}

std::optional<AddOnTarget> AddOnWindow::targetOf(const Form& form)
{
    const QString chosen = form.destination->text().trimmed();
    const std::filesystem::path folder = chosen.isEmpty() ? m_tools->folder(m_install) : toPath(QDir::fromNativeSeparators(chosen));
    if (folder.is_absolute())
        return AddOnTarget{folder, form.file->isChecked(), {}};
    QMessageBox::warning(this, windowName(), tr("The destination has to be a whole path, such as %1").arg(nativePath(m_tools->folder(m_install))));
    return std::nullopt;
}

void AddOnWindow::convertFiles()
{
    const int count = m_files->topLevelItemCount();
    const auto to = m_tools && count > 0 ? targetOf(m_convertedForm) : std::nullopt;
    if (!to)
        return;
    std::vector<QTreeWidgetItem*> items;
    for (int i = 0; i < count; ++i) {
        items.push_back(m_files->topLevelItem(i));
        items.back()->setText(1, {});
        items.back()->setIcon(1, {});
    }
    std::vector<AddOnResult> made;
    int failed = 0;
    bool isCancelled = false;
    std::optional<Existing> forAll; ///< What he said for all that are there already.
    {
        JobWindow jobs(this, count);
        for (int i = 0; i < count && !isCancelled && !jobs.isStopped(); ++i) {
            const std::filesystem::path file = toPath(items[static_cast<std::size_t>(i)]->data(0, kPlaceRole).toString());
            const auto convert = [&](bool replace) {
                return jobs.run(tr("Converting %1…").arg(toQString(file.filename())),
                                [tools = m_tools, install = m_install, file, style = m_style->style(),
                                 target = AddOnTarget{to->folder, to->packed, replace ? AddOnRemover(throwAway) : AddOnRemover()}](const AddOnTools::Progress& progress) {
                                    return tools->convert(install, file, target, style(), progress);
                                }, i);
            };
            auto result = convert(forAll == Existing::Replace);
            if (!result && result.error().code == ErrorCode::Exists && !forAll) {
                bool isForAll = false;
                const Existing wanted = askAboutExisting(jobs.isVisible() ? static_cast<QWidget*>(&jobs) : this, result.error().message, count > 1 ? &isForAll : nullptr);
                if (isForAll)
                    forAll = wanted;
                isCancelled = wanted == Existing::Cancel;
                if (wanted == Existing::Replace)
                    result = convert(true);
            }
            QTreeWidgetItem* const item = items[static_cast<std::size_t>(i)];
            if (result) { // the list is what is still to be done
                made.push_back(std::move(*result));
                delete item;
            } else if (!isCancelled) {
                ++failed;
                item->setText(1, toQString(result.error().message));
                item->setToolTip(1, item->text(1));
                item->setIcon(1, style()->standardIcon(QStyle::SP_MessageBoxWarning));
            }
        }
    }
    updateButtons();
    showResults(made, failed);
    refreshList();
}

void AddOnWindow::create()
{
    const QTreeWidgetItem* start = m_starts->currentItem();
    const auto to = m_tools && start ? targetOf(m_newForm) : std::nullopt;
    if (!to)
        return;
    const QString name = m_name->text().trimmed();
    const auto result = runAndReplace(this, tr("Making %1…").arg(name),
                                      [tools = m_tools, install = m_install, id = start->data(0, kStartRole).toString().toStdString(), called = name.toStdString(),
                                       to = *to, style = m_newStyle->style()](bool replace, const AddOnTools::Progress& progress) {
                                          return tools->create(install, id, called, {to.folder, to.packed, replace ? AddOnRemover(throwAway) : AddOnRemover()}, style(),
                                                               progress);
                                      });
    if (result)
        showResult(*result, {});
    refreshList();
}

void AddOnWindow::setMade(const std::filesystem::path& place)
{
    m_made = place;
    m_show->setEnabled(!place.empty());
    m_reveal->setEnabled(!place.empty());
}

void AddOnWindow::showResults(const std::vector<AddOnResult>& made, int failed)
{
    if (made.size() == 1 && failed == 0) {
        showResult(made.front(), {});
        return;
    }
    QString text, notes;
    if (!made.empty())
        text = made.size() == 1 ? tr("<b>One add-on</b> is ready.") : tr("<b>%1 add-ons</b> are ready.").arg(made.size());
    if (failed > 0)
        text += QLatin1Char(' ') + (failed == 1 ? tr("One file couldn't be converted: the list says why.") : tr("%1 files couldn't be converted: the list says why.").arg(failed));
    for (const AddOnResult& result : made)
        for (const std::string& note : result.notes)
            notes += QStringLiteral("<p><b>%1</b><br>%2.</p>").arg(toQString(result.path.filename()).toHtmlEscaped(), toQString(note).toHtmlEscaped());
    m_result->setText(text.trimmed());
    m_result->setToolTip(notes);
    setMade(made.empty() ? std::filesystem::path() : made.back().path);
    if (made.empty())
        return;
    m_hasStarts = false; // they are something to start from, too
    for (const AddOnResult& result : made)
        emit changed(result.path, {});
}

void AddOnWindow::showResult(const AddOnResult& result, const std::filesystem::path& from)
{
    setMade(result.path);
    QString text = tr("<b>%1</b> is ready.").arg(toQString(result.path.filename()).toHtmlEscaped());
    for (const std::string& note : result.notes)
        text += QStringLiteral("<br>") + toQString(note).toHtmlEscaped() + QLatin1Char('.');
    m_result->setText(text);
    m_result->setToolTip({});
    m_hasStarts = false; // it is something to start from, too
    if (m_pages->currentIndex() == 2)
        loadStarts();
    emit changed(result.path, from);
}

void AddOnWindow::showSaved(const std::filesystem::path& path, const QString& what)
{
    setMade(path);
    m_result->setText(tr("<b>%1</b> has its new %2.").arg(toQString(path.filename()).toHtmlEscaped(), what));
    m_result->setToolTip({});
    emit changed(path, {});
}

// ---- files from outside -----------------------------------------------------------------------------------------

void AddOnWindow::dragEnterEvent(QDragEnterEvent* event)
{
    const auto files = localFiles(event->mimeData());
    const auto isWanted = [this](const std::filesystem::path& file) { return isConvertible(file) || m_pages->currentIndex() == 1; };
    if (m_tools && (files.size() == 1 || std::ranges::any_of(files, isWanted)))
        event->acceptProposedAction();
}

void AddOnWindow::dropEvent(QDropEvent* event)
{
    const auto files = localFiles(event->mimeData());
    if (!m_tools || files.empty())
        return;
    event->acceptProposedAction();
    std::vector<std::filesystem::path> toConvert; // (a folder means what is in it, on the page for that)
    std::ranges::copy_if(files, std::back_inserter(toConvert), [this](const std::filesystem::path& file) {
        std::error_code ec;
        return isConvertible(file) || (m_pages->currentIndex() == 1 && std::filesystem::is_directory(file, ec));
    });
    const std::filesystem::path& file = files.front();
    // (not at once: the other program is waiting)
    if (!toConvert.empty()) {
        convert(toConvert);
    } else if (m_pages->currentIndex() == 2) {
        QMetaObject::invokeMethod(this, [this, file] { addStart(file); }, Qt::QueuedConnection);
    } else if (m_pages->currentIndex() == 3) {
        m_showroom->choose(file);
    } else {
        showPage(0);
        QMetaObject::invokeMethod(this, [this, file] { change(file); }, Qt::QueuedConnection);
    }
}

} // namespace viewer::app
