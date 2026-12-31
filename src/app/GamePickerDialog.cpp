#include "GamePickerDialog.hpp"

#include "Icons.hpp"
#include "QtConvert.hpp"
#include "Steady.hpp"

#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QSettings>
#include <QVBoxLayout>

namespace viewer::app {

namespace {

// What each row of the list knows about its game.
constexpr int kIdRole = Qt::UserRole;
constexpr int kFolderRole = Qt::UserRole + 1;

QString settingsKey(const Game& game)
{
    return QStringLiteral("games/%1/path").arg(toQString(game.info().id));
}

std::filesystem::path cleanPath(const QString& typed)
{
    return toPath(QDir::cleanPath(typed.trimmed()));
}

} // namespace

QString knownFolder(const Game& game)
{
    if (const QString saved = QSettings().value(settingsKey(game)).toString(); !saved.isEmpty())
        return saved;
    for (const auto& candidate : game.suggestInstallPaths())
        if (game.detectInstall(candidate))
            return QDir::toNativeSeparators(toQString(candidate));
    return {};
}

void rememberFolder(const Game& game, const QString& folder)
{
    QSettings().setValue(settingsKey(game), folder);
}

GamePickerDialog::GamePickerDialog(const GameRegistry& games, QWidget* parent)
    : QDialog(parent), m_games(games), m_list(new QListWidget(this)), m_path(new QLineEdit(this)),
      m_status(new QLabel(this)), m_open(nullptr)
{
    setWindowTitle(tr("Open Game"));
    setMinimumWidth(560);

    auto* heading = new QLabel(tr("Which game do you want to browse?"), this);
    QFont headingFont = heading->font();
    headingFont.setPointSizeF(headingFont.pointSizeF() * 1.3);
    headingFont.setWeight(QFont::DemiBold);
    heading->setFont(headingFont);

    auto* hint = new QLabel(tr("Choose the game, then the folder it is installed in."), this);
    hint->setWordWrap(true);
    hint->setForegroundRole(QPalette::PlaceholderText);

    m_list->setIconSize(QSize(32, 32));
    m_list->setSpacing(2);
    m_list->setMinimumHeight(140);
    for (const auto& game : games.games()) {
        const auto& info = game->info();
        auto* item = new QListWidgetItem(QStringLiteral("%1\n%2 · %3").arg(toQString(info.title),
                                                                           toQString(info.developer))
                                             .arg(info.year),
                                         m_list);
        item->setToolTip(toQString(info.description));
        item->setData(kIdRole, toQString(info.id));
        setFolder(*item, *game, knownFolder(*game));
    }

    auto* browseButton = new QPushButton(tr("Browse…"), this);
    auto* pathRow = new QHBoxLayout;
    pathRow->addWidget(m_path, 1);
    pathRow->addWidget(browseButton);
    m_path->setPlaceholderText(tr("Game install folder"));
    m_path->setClearButtonEnabled(true);

    auto* form = new QFormLayout;
    form->addRow(tr("Install folder:"), pathRow);
    form->addRow(QString(), m_status);
    m_status->setWordWrap(true);
    m_status->setAlignment(Qt::AlignLeft | Qt::AlignTop);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
    m_open = buttons->addButton(tr("Open"), QDialogButtonBox::AcceptRole);
    m_open->setDefault(true);
    auto* archiveButton = buttons->addButton(tr("Open Archive File…"), QDialogButtonBox::ActionRole);
    archiveButton->setToolTip(tr("Browse a single archive without choosing a game"));

    auto* layout = new QVBoxLayout(this);
    layout->setSpacing(10);
    layout->addWidget(heading);
    layout->addWidget(hint);
    layout->addWidget(m_list, 1);
    layout->addLayout(form);
    layout->addWidget(buttons);

    connect(m_list, &QListWidget::currentRowChanged, this, &GamePickerDialog::onGameChanged);
    connect(m_list, &QListWidget::itemDoubleClicked, this, [this] {
        if (m_open->isEnabled())
            accept();
    });
    connect(m_path, &QLineEdit::textChanged, this, &GamePickerDialog::validate);
    connect(browseButton, &QPushButton::clicked, this, &GamePickerDialog::browse);
    connect(buttons, &QDialogButtonBox::accepted, this, &GamePickerDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &GamePickerDialog::reject);
    connect(archiveButton, &QPushButton::clicked, this, [this] {
        m_wantsArchive = true;
        QDialog::accept();
    });

    // Preselect the last game used.
    const QString last = QSettings().value("games/last").toString();
    int row = 0;
    for (int i = 0; i < m_list->count(); ++i)
        if (m_list->item(i)->data(kIdRole).toString() == last)
            row = i;
    m_list->setCurrentRow(row);
    if (m_list->count() == 0)
        validate();
}

const Game* GamePickerDialog::selectedGame() const
{
    const auto* item = m_list->currentItem();
    return item ? m_games.find(item->data(kIdRole).toString().toStdString()) : nullptr;
}

std::filesystem::path GamePickerDialog::installPath() const
{
    return cleanPath(m_path->text());
}

void GamePickerDialog::onGameChanged()
{
    if (const auto* item = m_list->currentItem())
        m_path->setText(item->data(kFolderRole).toString());
    validate(); // (setText() says nothing when both games have the same folder)
}

bool GamePickerDialog::setFolder(QListWidgetItem& row, const Game& game, const QString& folder)
{
    const auto directory = cleanPath(folder);
    const bool found = !directory.empty() && game.detectInstall(directory);
    const QIcon exeIcon = found ? icons::ofFile(directory / game.info().executable) : QIcon();
    row.setData(kFolderRole, folder);
    row.setIcon(exeIcon.isNull() ? icons::appIcon() : exeIcon);
    return found;
}

void GamePickerDialog::validate()
{
    const Game* game = selectedGame();
    const QString text = m_path->text().trimmed();
    const bool exists = !text.isEmpty() && QDir(text).exists();
    m_open->setEnabled(game && exists);

    if (!game) {
        m_status->setText(tr("No game modules were compiled into this build."));
        return;
    }
    const bool found = setFolder(*m_list->currentItem(), *game, text);
    const QString title = toQString(game->info().title);
    const QString isGame = tr("✔ This is a %1 folder.").arg(title), isOther = tr("⚠ This doesn't look like a %1 install — loose files will still be shown.").arg(title);
    makeRoomFor(m_status, {isGame, isOther}, 380); // (the fields above stay where they are)
    m_status->setText(text.isEmpty() ? tr("Choose the folder where %1 is installed.").arg(title)
                      : !exists      ? tr("⚠ That folder does not exist.")
                      : found        ? isGame
                                     : isOther);
}

void GamePickerDialog::browse()
{
    const QString dir = QFileDialog::getExistingDirectory(this, tr("Select Install Folder"), m_path->text());
    if (!dir.isEmpty())
        m_path->setText(QDir::toNativeSeparators(dir));
}

void GamePickerDialog::accept()
{
    if (const Game* game = selectedGame()) {
        QSettings().setValue("games/last", toQString(game->info().id));
        rememberFolder(*game, m_path->text().trimmed());
    }
    QDialog::accept();
}

} // namespace viewer::app
