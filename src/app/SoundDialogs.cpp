#include "SoundDialogs.hpp"

#include "QtConvert.hpp"
#include "Steady.hpp"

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

/// How many letters two names have in common, from the beginning.
int likeness(const std::string& one, const std::string& other)
{
    const std::string a = toLower(one), b = toLower(other);
    return static_cast<int>(std::ranges::mismatch(a, b).in1 - a.begin());
}

/// An empty list of sounds.
QComboBox* soundList(QWidget* parent)
{
    auto* list = new QComboBox(parent);
    list->setMaxVisibleItems(20);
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
    QComboBox* list = soundList(&dialog);
    const auto likenessTo = [&](std::size_t sound) { // (of several that are as much like it, the nearest one in the bank)
        const auto all = contents.bank->sounds();
        const int distance = std::abs(static_cast<int>(sounds.front()) - static_cast<int>(sound));
        return 1000 * likeness(all[sounds.front()].name, all[sound].name) - distance;
    };
    for (const std::size_t sound : played)
        list->addItem(withPlayer(contents, sound), static_cast<qulonglong>(sound));
    if (!played.empty())
        list->setCurrentIndex(static_cast<int>(std::ranges::max_element(played, {}, likenessTo) - played.begin()));
    list->setVisible(canReplace);
    auto* note = new QLabel(&dialog);
    note->setWordWrap(true);
    note->setForegroundRole(QPalette::PlaceholderText);
    note->setVisible(canReplace);
    const auto update = [&] {
        list->setEnabled(instead->isChecked());
        note->setText(instead->isChecked() ? tr("%1 stays in the bank, but isn't heard any more.").arg(nameOf(contents, chosen(*list))) : QString());
    };
    makeRoomFor(note, 2);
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

std::optional<Substitutes> askSubstitutes(QWidget* parent, const QString& question, const std::vector<LeavingSound>& leaving, const std::vector<SoundInfo>& others)
{
    QDialog dialog(parent);
    dialog.setWindowTitle(tr("Delete Sounds"));
    auto* layout = new QVBoxLayout(&dialog);
    auto* asked = new QLabel(question, &dialog);
    asked->setWordWrap(true);
    layout->addWidget(asked);
    auto* rows = new QWidget(&dialog);
    auto* form = new QFormLayout(rows);
    std::vector<std::pair<std::string, QComboBox*>> lists;
    for (const auto& [sound, player] : leaving) {
        QComboBox* list = soundList(rows);
        int best = -1;
        for (const SoundInfo& other : others) {
            if (!isSameKind(other, sound))
                continue;
            list->addItem(toQString(other.name), toQString(other.name));
            if (const int common = likeness(sound.name, other.name); common > best) {
                best = common;
                list->setCurrentIndex(list->count() - 1);
            }
        }
        list->addItem(tr("Silence"));
        lists.emplace_back(sound.name, list);
        auto* name = new QLabel(QStringLiteral("<b>%1</b>").arg(toQString(sound.name).toHtmlEscaped()), rows);
        name->setToolTip(tr("played by %1").arg(player));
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
    Substitutes answer;
    for (const auto& [sound, list] : lists)
        answer.emplace(sound, list->currentData().isValid() ? std::optional(list->currentData().toString().toStdString()) : std::nullopt);
    return answer;
}

} // namespace viewer::app
