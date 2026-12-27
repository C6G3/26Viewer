#include "AddOnWindow.hpp"

#include "GamePickerDialog.hpp"
#include "Icons.hpp"
#include "QtConvert.hpp"

#include "viewer/core/FileTypes.hpp"
#include "viewer/core/Trash.hpp"

#include <QApplication>
#include <QButtonGroup>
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
#include <QProcess>
#include <QProgressDialog>
#include <QPushButton>
#include <QRadioButton>
#include <QSettings>
#include <QTabWidget>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>
#include <QtConcurrentRun>

#include <algorithm>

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

/// Runs `job` on a worker thread. A small window shows what it is doing.
Result<AddOnResult> runWithProgress(QWidget* parent, const QString& title,
                                    const std::function<Result<AddOnResult>(const AddOnTools::Progress&)>& job)
{
    QProgressDialog dialog(title, QString(), 0, 0, parent);
    dialog.setWindowTitle(windowName());
    dialog.setWindowModality(Qt::WindowModal);
    dialog.setCancelButton(nullptr);
    dialog.setMinimumDuration(300);
    dialog.setMinimumWidth(420);
    const AddOnTools::Progress progress = [&dialog, title](const std::string& step) {
        QMetaObject::invokeMethod(&dialog, [&dialog, text = title + QLatin1Char('\n') + toQString(step)] { dialog.setLabelText(text); },
                                  Qt::QueuedConnection);
    };
    QFutureWatcher<Result<AddOnResult>> watcher;
    QEventLoop loop;
    QObject::connect(&watcher, &QFutureWatcher<Result<AddOnResult>>::finished, &loop, &QEventLoop::quit);
    watcher.setFuture(QtConcurrent::run([&job, &progress] { return job(progress); }));
    if (!watcher.isFinished())
        loop.exec();
    return watcher.result();
}

/// The same, and once more when there is an add-on of that name already and the user doesn't need it any more.
std::optional<AddOnResult> runAndReplace(QWidget* parent, const QString& title,
                                         const std::function<Result<AddOnResult>(bool replace, const AddOnTools::Progress&)>& job)
{
    auto result = runWithProgress(parent, title, [&](const AddOnTools::Progress& progress) { return job(false, progress); });
    if (!result && result.error().code == ErrorCode::Exists) {
        QMessageBox question(QMessageBox::Question, windowName(),
                             AddOnWindow::tr("%1.\n\nPut it into the Recycle Bin and take the new one?").arg(toQString(result.error().message)),
                             QMessageBox::NoButton, parent);
        const QPushButton* replace = question.addButton(AddOnWindow::tr("&Replace"), QMessageBox::AcceptRole);
        question.setDefaultButton(question.addButton(QMessageBox::Cancel));
        question.exec();
        if (question.clickedButton() != replace)
            return std::nullopt;
        result = runWithProgress(parent, title, [&](const AddOnTools::Progress& progress) { return job(true, progress); });
    }
    if (result)
        return std::move(*result);
    QMessageBox::warning(parent, windowName(), toQString(result.error().message));
    return std::nullopt;
}

} // namespace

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
    : QDialog(parent), m_games(games), m_pages(new QTabWidget(this)), m_pictures(new AddOnPicturePage(m_pages)), m_result(wrappingLabel(this)),
      m_show(new QPushButton(tr("&Show in 26Viewer"), this)), m_reveal(new QPushButton(tr("Show in &Explorer"), this))
{
    setWindowTitle(windowName());
    setAcceptDrops(true);
    m_installRow = buildInstall();
    m_pages->addTab(buildList(), tr("Pack and Unpack"));
    m_pages->addTab(buildConverter(), tr("Convert"));
    m_pages->addTab(buildNew(), tr("New Add-on"));
    m_pages->addTab(m_pictures, tr("Preview Picture"));
    connect(m_pictures, &AddOnPicturePage::saved, this, &AddOnWindow::showSaved);
    connect(m_pages, &QTabWidget::currentChanged, this, [this](int page) {
        if (page == 2)
            loadStarts();
    });

    connect(m_show, &QPushButton::clicked, this, [this] { emit showRequested(m_made); });
    connect(m_reveal, &QPushButton::clicked, this, [this] {
        QProcess::startDetached(QStringLiteral("explorer.exe"), {QStringLiteral("/select,"), nativePath(m_made)});
    });
    auto* results = new QHBoxLayout;
    results->addWidget(m_result, 1);
    results->addWidget(m_show);
    results->addWidget(m_reveal);
    m_show->hide();
    m_reveal->hide();

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::hide);
    auto* layout = new QVBoxLayout(this);
    layout->addWidget(m_installRow);
    layout->addWidget(m_pages, 1);
    layout->addLayout(results);
    layout->addWidget(buttons);
    resize(820, 560);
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
    m_pictures->setGame(m_tools, m_install, m_session ? m_session->source : std::filesystem::path());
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

AddOnWindow::Form AddOnWindow::addForm(QWidget* page, QFormLayout* layout)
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
    form.folder->setChecked(true);
    layout->addRow(tr("Make:"), form.folder);
    layout->addRow(QString(), form.file);
    return form;
}

QWidget* AddOnWindow::buildConverter()
{
    auto* page = new QWidget(m_pages);
    m_aboutConverting = wrappingLabel(page);
    m_file = new QLineEdit(page);
    m_file->setAccessibleName(tr("File"));
    m_file->setClearButtonEnabled(true);
    connect(m_file, &QLineEdit::textChanged, this, &AddOnWindow::updateButtons);
    auto* browse = new QPushButton(tr("&Browse…"), page);
    connect(browse, &QPushButton::clicked, this, &AddOnWindow::chooseConvertible);
    auto* files = new QHBoxLayout;
    files->addWidget(m_file, 1);
    files->addWidget(browse);
    auto* form = new QFormLayout;
    form->addRow(tr("File:"), files);
    m_paint = new PaintField(page);
    form->addRow(tr("Preview paint:"), m_paint);
    m_convertedForm = addForm(page, form);
    m_convert = new QPushButton(tr("&Convert"), page);
    connect(m_convert, &QPushButton::clicked, this, &AddOnWindow::convertFile);

    auto* row = new QHBoxLayout;
    row->addStretch(1);
    row->addWidget(m_convert);
    auto* layout = new QVBoxLayout(page);
    layout->addWidget(m_aboutConverting);
    layout->addSpacing(8);
    layout->addLayout(form);
    layout->addStretch(1);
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
    m_newForm = addForm(page, form);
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
    m_show->hide();
    m_reveal->hide();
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
    m_pages->setTabVisible(3, m_tools->hasPortraits());
    m_pictures->setGame(m_tools, m_install, m_session->source);
    m_aboutConverting->setText(toQString(m_tools->aboutConverting()));
    m_file->setPlaceholderText(tr("Choose a file (%1), or drop it here").arg(endings.join(QStringLiteral(", "))));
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
        m_pictures->refreshList();
    }
}

void AddOnWindow::showPage(int page)
{
    m_pages->setCurrentIndex(page);
}

void AddOnWindow::takePicture(const std::filesystem::path& place, const QString& paint)
{
    showPage(3);
    if (const QColor colour(paint); colour.isValid())
        m_pictures->setPaint(static_cast<std::uint32_t>(colour.rgb()) & 0xFFFFFF);
    m_pictures->choose(place);
}

// ---- packing and unpacking -----------------------------------------------------------------------------------

void AddOnWindow::refreshList()
{
    if (!m_tools)
        return;
    m_list->clear();
    if (!m_isOpen)
        return;
    for (const AddOn& addOn : m_tools->list(m_install)) {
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

void AddOnWindow::convert(const std::filesystem::path& file)
{
    m_file->setText(nativePath(file));
    showPage(1);
}

void AddOnWindow::chooseConvertible()
{
    if (!m_tools)
        return;
    QStringList patterns;
    for (const std::string& ending : m_tools->convertible())
        patterns << QStringLiteral("*.") + toQString(ending);
    QSettings settings;
    const QString file = QFileDialog::getOpenFileName(this, tr("Convert a File"), settings.value("paths/lastArchiveDir").toString(),
                                                      tr("Files that can be converted (%1)").arg(patterns.join(QLatin1Char(' '))));
    if (file.isEmpty())
        return;
    settings.setValue("paths/lastArchiveDir", QFileInfo(file).absolutePath());
    m_file->setText(QDir::toNativeSeparators(file));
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
    m_convert->setEnabled(isReady(m_convertedForm) && QFileInfo(m_file->text().trimmed()).isFile());
    const QTreeWidgetItem* start = m_starts->currentItem();
    m_create->setEnabled(isReady(m_newForm) && !m_name->text().trimmed().isEmpty() && start && start->data(0, kStartRole).isValid());
}

void AddOnWindow::make(const QString& title, const Form& form,
                       std::function<Result<AddOnResult>(const AddOnTarget& to, const AddOnTools::Progress& progress)> job)
{
    const QString chosen = form.destination->text().trimmed();
    const std::filesystem::path folder = chosen.isEmpty() ? m_tools->folder(m_install) : toPath(QDir::fromNativeSeparators(chosen));
    if (!folder.is_absolute()) {
        QMessageBox::warning(this, windowName(), tr("The destination has to be a whole path, such as %1").arg(nativePath(m_tools->folder(m_install))));
        return;
    }
    const bool asFile = form.file->isChecked();
    const auto result = runAndReplace(this, title, [&](bool replace, const AddOnTools::Progress& progress) {
        return job(AddOnTarget{folder, asFile, replace ? AddOnRemover(throwAway) : AddOnRemover()}, progress);
    });
    if (result)
        showResult(*result, {});
    refreshList();
}

void AddOnWindow::convertFile()
{
    if (!m_tools)
        return;
    const std::filesystem::path file = toPath(QDir::fromNativeSeparators(m_file->text().trimmed()));
    make(tr("Converting %1…").arg(toQString(file.filename())), m_convertedForm,
         [tools = m_tools, install = m_install, file, paint = m_paint->paint()](const AddOnTarget& to, const AddOnTools::Progress& progress) {
             return tools->convert(install, file, to, paint, progress);
         });
}

void AddOnWindow::create()
{
    const QTreeWidgetItem* start = m_starts->currentItem();
    if (!m_tools || !start)
        return;
    const QString name = m_name->text().trimmed();
    make(tr("Making %1…").arg(name), m_newForm,
         [tools = m_tools, install = m_install, id = start->data(0, kStartRole).toString().toStdString(),
          called = name.toStdString()](const AddOnTarget& to, const AddOnTools::Progress& progress) {
             return tools->create(install, id, called, to, progress);
         });
}

void AddOnWindow::showResult(const AddOnResult& result, const std::filesystem::path& from)
{
    m_made = result.path;
    QString text = tr("<b>%1</b> is ready.").arg(toQString(result.path.filename()).toHtmlEscaped());
    for (const std::string& note : result.notes)
        text += QStringLiteral("<br>") + toQString(note).toHtmlEscaped() + QLatin1Char('.');
    m_result->setText(text);
    m_show->show();
    m_reveal->show();
    m_hasStarts = false; // it is something to start from, too
    if (m_pages->currentIndex() == 2)
        loadStarts();
    emit changed(result.path, from);
}

void AddOnWindow::showSaved(const std::filesystem::path& path, const std::filesystem::path& kept)
{
    m_made = path;
    QString text = tr("<b>%1</b> has its new picture.").arg(toQString(path.filename()).toHtmlEscaped());
    if (!kept.empty())
        text += QStringLiteral("<br>") + tr("The first one is kept: %1").arg(nativePath(kept).toHtmlEscaped());
    m_result->setText(text);
    m_show->show();
    m_reveal->show();
    emit changed(path, {});
}

// ---- files from outside -----------------------------------------------------------------------------------------

void AddOnWindow::dragEnterEvent(QDragEnterEvent* event)
{
    const QList<QUrl> files = event->mimeData()->urls();
    if (m_tools && files.size() == 1 && files.front().isLocalFile())
        event->acceptProposedAction();
}

void AddOnWindow::dropEvent(QDropEvent* event)
{
    const QList<QUrl> files = event->mimeData()->urls();
    if (!m_tools || files.isEmpty())
        return;
    const std::filesystem::path file = toPath(files.front().toLocalFile());
    event->acceptProposedAction();
    // (not at once: the other program is waiting)
    if (std::ranges::contains(m_tools->convertible(), extensionOf(file))) {
        convert(file);
    } else if (m_pages->currentIndex() == 2) {
        QMetaObject::invokeMethod(this, [this, file] { addStart(file); }, Qt::QueuedConnection);
    } else if (m_pages->currentIndex() == 3) {
        m_pictures->choose(file);
    } else {
        showPage(0);
        QMetaObject::invokeMethod(this, [this, file] { change(file); }, Qt::QueuedConnection);
    }
}

} // namespace viewer::app
