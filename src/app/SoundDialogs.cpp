#include "SoundDialogs.hpp"

#include "QtConvert.hpp"

#include <QComboBox>
#include <QCoreApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QInputDialog>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QRadioButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QVBoxLayout>

#include <algorithm>

namespace viewer::app {

namespace {

QString tr(const char* text, const char* disambiguation = nullptr, int n = -1)
{
    return QCoreApplication::translate("Sounds", text, disambiguation, n);
}

QString nameOf(const BankContents& contents, std::size_t index) { return toQString(contents.bank->sounds()[index].name); }

/// "Bump  —  InGameMusic01"
QString withPlayer(const BankContents& contents, std::size_t index)
{
    const auto players = contents.playersOf(index);
    return players.empty() ? nameOf(contents, index) : tr("%1  —  played by %2").arg(nameOf(contents, index), toQString(players.front()->name));
}

/// How much two names have in common: from the beginning, and then how near they stand in the bank.
int likeness(const BankContents& contents, std::size_t one, std::size_t other)
{
    const std::string a = toLower(contents.bank->sounds()[one].name), b = toLower(contents.bank->sounds()[other].name);
    const auto common = static_cast<int>(std::ranges::mismatch(a, b).in1 - a.begin());
    const int distance = std::abs(static_cast<int>(one) - static_cast<int>(other));
    return 1000 * common - distance;
}

/// A list of sounds, the one that is most like `sound` selected.
QComboBox* soundList(QWidget* parent, const BankContents& contents, std::size_t sound, const std::vector<std::size_t>& choices, bool showPlayers)
{
    auto* list = new QComboBox(parent);
    list->setMaxVisibleItems(20);
    std::optional<std::size_t> best;
    for (const std::size_t choice : choices) {
        list->addItem(showPlayers ? withPlayer(contents, choice) : nameOf(contents, choice), static_cast<qulonglong>(choice));
        if (!best || likeness(contents, sound, choice) > likeness(contents, sound, *best)) {
            best = choice;
            list->setCurrentIndex(list->count() - 1);
        }
    }
    return list;
}

std::size_t chosen(const QComboBox& list) { return static_cast<std::size_t>(list.currentData().toULongLong()); }

QDialogButtonBox* buttonsFor(QDialog& dialog, const QString& ok)
{
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    buttons->button(QDialogButtonBox::Ok)->setText(ok);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    return buttons;
}

} // namespace

QString askSoundName(QWidget* parent, const BankContents& contents, std::size_t index)
{
    const QString before = nameOf(contents, index);
    const auto sounds = contents.bank->sounds();
    QString name = before;
    for (;;) {
        bool isDone = false;
        name = QInputDialog::getText(parent, tr("Rename Sound"), tr("New name for %1:").arg(before), QLineEdit::Normal, name, &isDone).trimmed();
        if (!isDone || name == before)
            return {};
        static const QRegularExpression kUsable(QStringLiteral("^[A-Za-z0-9_ .\\-]{1,31}$"));
        QString problem;
        if (!kUsable.match(name).hasMatch())
            problem = tr("A sound's name has 1 to 31 letters, digits, spaces or any of  _ - .");
        for (std::size_t i = 0; i < sounds.size(); ++i)
            if (i != index && toQString(sounds[i].name).compare(name, Qt::CaseInsensitive) == 0)
                problem = tr("There is a sound called %1 already.").arg(toQString(sounds[i].name));
        if (problem.isEmpty())
            return name;
        QMessageBox::information(parent, tr("Rename Sound"), problem);
    }
}

std::optional<SoundUse> askSoundUse(QWidget* parent, const BankContents& contents, const std::vector<std::size_t>& sounds)
{
    std::vector<std::size_t> played;
    for (std::size_t i = 0; i < contents.bank->sounds().size(); ++i)
        if (!contents.playersOf(i).empty())
            played.push_back(i);
    const bool isPlaylist = contents.played && contents.played->isPlaylist;
    const bool canReplace = sounds.size() == 1 && !played.empty() && !contents.played->isFixed;
    if (!isPlaylist && !canReplace) {
        QMessageBox::information(parent, tr("Use in Game"),
                                 sounds.size() > 1 ? tr("Pick one sound at a time: each takes the place of another one.")
                                                   : tr("Nothing in the game plays from this bank. A sound graph (audio/dat) has to name it first."));
        return std::nullopt;
    }

    QDialog dialog(parent);
    dialog.setWindowTitle(tr("Use in Game"));
    auto* layout = new QVBoxLayout(&dialog);
    layout->addWidget(new QLabel(sounds.size() == 1 ? tr("What is <b>%1</b> for?").arg(nameOf(contents, sounds.front()).toHtmlEscaped())
                                                    : tr("What are these <b>%n sound(s)</b> for?", nullptr, static_cast<int>(sounds.size())),
                                 &dialog));
    auto* more = new QRadioButton(sounds.size() == 1 ? tr("Another song of the game's music") : tr("More songs of the game's music"), &dialog);
    more->setVisible(isPlaylist);
    auto* instead = new QRadioButton(tr("Played instead of:"), &dialog);
    instead->setVisible(canReplace);
    QComboBox* list = soundList(&dialog, contents, sounds.front(), played, /*showPlayers=*/true);
    list->setVisible(canReplace);
    auto* note = new QLabel(&dialog);
    note->setWordWrap(true);
    note->setForegroundRole(QPalette::PlaceholderText);
    note->setVisible(canReplace);
    const auto update = [&] {
        list->setEnabled(instead->isChecked());
        note->setText(instead->isChecked() ? tr("%1 stays in the bank, but isn't heard any more.").arg(nameOf(contents, chosen(*list))) : QString());
    };
    QObject::connect(instead, &QRadioButton::toggled, &dialog, update);
    QObject::connect(list, &QComboBox::currentIndexChanged, &dialog, update);
    (isPlaylist ? more : instead)->setChecked(true);
    layout->addWidget(more);
    layout->addWidget(instead);
    auto* below = new QVBoxLayout;
    below->setContentsMargins(24, 0, 0, 6); // under the option's text
    below->addWidget(list);
    below->addWidget(note);
    layout->addLayout(below);
    layout->addWidget(buttonsFor(dialog, tr("Continue…")));
    dialog.setMinimumWidth(420);
    update();
    if (dialog.exec() != QDialog::Accepted)
        return std::nullopt;
    return SoundUse{instead->isChecked() ? std::optional(chosen(*list)) : std::nullopt};
}

std::optional<std::map<std::size_t, std::optional<std::size_t>>> askSubstitutes(QWidget* parent, const BankContents& contents, const std::vector<std::size_t>& sounds)
{
    std::map<std::size_t, std::optional<std::size_t>> answer;
    std::vector<std::size_t> inUse;
    for (const std::size_t sound : sounds) {
        answer.emplace(sound, std::nullopt);
        if (!contents.playersOf(sound).empty())
            inUse.push_back(sound);
    }
    if (inUse.empty())
        return answer;
    if (contents.played->isFixed) {
        QMessageBox::information(parent, tr("Delete Sounds"), tr("%1 is played in every language, so it has to stay.").arg(nameOf(contents, inUse.front())));
        return std::nullopt;
    }

    QDialog dialog(parent);
    dialog.setWindowTitle(tr("Delete Sounds"));
    auto* layout = new QVBoxLayout(&dialog);
    layout->addWidget(new QLabel(inUse.size() == 1 ? tr("The game plays this sound. What should it play instead?") : tr("The game plays these sounds. What should it play instead?"), &dialog));
    auto* rows = new QWidget(&dialog);
    auto* form = new QFormLayout(rows);
    std::map<std::size_t, QComboBox*> lists;
    for (const std::size_t sound : inUse) {
        std::vector<std::size_t> choices;
        for (std::size_t i = 0; i < contents.bank->sounds().size(); ++i)
            if (!answer.contains(i) && isSameKind(contents.bank->sounds()[i], contents.bank->sounds()[sound]))
                choices.push_back(i);
        QComboBox* list = soundList(rows, contents, sound, choices, /*showPlayers=*/false);
        list->addItem(tr("Silence"));
        lists.emplace(sound, list);
        auto* name = new QLabel(QStringLiteral("<b>%1</b>").arg(nameOf(contents, sound).toHtmlEscaped()), rows);
        name->setToolTip(withPlayer(contents, sound));
        form->addRow(name, list);
    }
    auto* scroll = new QScrollArea(&dialog);
    scroll->setWidget(rows);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setMinimumHeight(std::min(rows->sizeHint().height() + 8, 360));
    layout->addWidget(scroll);
    layout->addWidget(buttonsFor(dialog, tr("Continue…")));
    dialog.setMinimumWidth(460);
    if (dialog.exec() != QDialog::Accepted)
        return std::nullopt;
    for (const auto& [sound, list] : lists)
        if (list->currentData().isValid())
            answer[sound] = chosen(*list);
    return answer;
}

} // namespace viewer::app
