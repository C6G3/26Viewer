#include "MainWindow.hpp"

#include "Background.hpp"
#include "NameLists.hpp"
#include "QtConvert.hpp"
#include "SoundBanks.hpp"
#include "SoundDialogs.hpp"

#include <QApplication>
#include <QMessageBox>
#include <QProgressDialog>
#include <QPushButton>
#include <QStatusBar>
#include <QTimer>

#include <algorithm>
#include <ranges>

/// The part of the main window that has add-ons follow when a sound of the game gets another name or goes (SoundBanks.hpp, "Add-ons"). There can
/// be hundreds of them. So the user is asked before one is opened, can go on working while they are looked at, and is asked again before one changes.

namespace viewer::app {

namespace {

/// "Click", "Click and 2 more", or "the sounds of menu.baf".
QString meantBy(const AddOnNews& news)
{
    if (!news.fileName.empty())
        return MainWindow::tr("the sounds of %1").arg(toQString(news.fileName));
    QStringList names;
    for (const std::string& name : news.sounds | std::views::keys)
        names << toQString(name);
    return shortList(names, 3);
}

QStringList namesOf(const std::vector<AddOnUse>& uses)
{
    QStringList names;
    for (const AddOnUse& use : uses)
        names << toQString(use.addOn.filename());
    return names;
}

} // namespace

std::shared_ptr<const AddOnNews> MainWindow::newsFor(std::optional<AddOnNews> news, const QString& location)
{
    if (!news)
        return nullptr;
    news->location = location;
    return std::make_shared<const AddOnNews>(std::move(*news));
}

void MainWindow::whenFree(std::function<void()> then)
{
    ++m_waiting;
    QTimer::singleShot(isReadyForChange() && !isRefreshing() ? 0 : 200, this, [this, session = std::weak_ptr(m_session), then = std::move(then)]() mutable {
        --m_waiting;
        if (!m_session || session.lock() != m_session)
            return;
        if (isReadyForChange() && !isRefreshing() && !QApplication::activeModalWidget())
            then();
        else
            whenFree(std::move(then));
    });
}

void MainWindow::offerAddOns(const std::shared_ptr<const AddOnNews>& news)
{
    QMessageBox box(QMessageBox::Question, tr("Add-ons"), tr("Check your %n add-on(s), too?", nullptr, static_cast<int>(news->addOns.size())), QMessageBox::NoButton, this);
    box.setInformativeText(tr("An add-on can also play sounds of the game. 26Viewer looks for add-ons that play %1. You can go on working, and stop it at any time.")
                               .arg(meantBy(*news)));
    QPushButton* check = box.addButton(tr("Check Add-ons"), QMessageBox::AcceptRole);
    box.addButton(tr("Not Now"), QMessageBox::RejectRole);
    box.setDefaultButton(check);
    box.exec();
    if (box.clickedButton() == check)
        searchAddOns(news);
}

void MainWindow::searchAddOns(const std::shared_ptr<const AddOnNews>& news)
{
    const auto progress = std::make_shared<Progress>();
    const int count = static_cast<int>(news->addOns.size());
    QPointer<QProgressDialog> popup = new QProgressDialog(this);
    popup->setObjectName(QStringLiteral("addOnSearch"));
    popup->setWindowTitle(tr("Add-ons"));
    popup->setCancelButtonText(tr("Stop"));
    popup->setRange(0, count);
    popup->setAutoClose(false);
    popup->setAutoReset(false);
    popup->setMinimumDuration(400);
    const auto show = [popup, progress, count] {
        popup->setLabelText(tr("Looking at add-on %1 of %2…").arg(std::min(progress->done + 1, count)).arg(count));
        popup->setValue(progress->done);
    };
    show();
    auto* timer = new QTimer(popup);
    connect(timer, &QTimer::timeout, popup, show);
    timer->start(100);
    // (Also when 26Viewer is closed: nobody waits for it then.)
    connect(popup, &QProgressDialog::canceled, popup, [progress] { progress->isCancelled = true; });
    connect(popup, &QObject::destroyed, [progress] { progress->isCancelled = true; });

    inBackground(
        this, [news, progress] { return lookThroughAddOns(*news, *progress); },
        [this, popup, news, progress](const std::vector<AddOnUse>& uses) {
            const bool isStopped = progress->isCancelled;
            delete popup;
            if (isStopped)
                statusBar()->showMessage(tr("Stopped. No add-on was changed."), 8000);
            else
                whenFree([this, news, uses] { changeAddOns(*news, uses); });
        });
}

void MainWindow::changeAddOns(const AddOnNews& news, const std::vector<AddOnUse>& uses)
{
    if (uses.empty()) {
        QMessageBox::information(this, tr("Add-ons"), tr("No add-on plays %1. There is nothing to change.").arg(meantBy(news)));
        return;
    }
    const VfsNode* node = findLocation(news.location); // (it can have gone meanwhile)
    if (!node) {
        QMessageBox::information(this, tr("Add-ons"), tr("%1 isn't there any more, so the add-ons stay as they are.").arg(news.location));
        return;
    }
    if (!ensureEditMode())
        return;

    // For what is gone, something has to come in its place.
    std::vector<LeavingSound> leaving;
    for (const SoundInfo& sound : news.gone) {
        QStringList names;
        for (const AddOnUse& use : uses)
            if (std::ranges::contains(use.sounds, sound.name))
                names << toQString(use.addOn.filename());
        if (!names.isEmpty())
            leaving.push_back({sound, shortList(names, 3)});
    }
    Substitutes substitutes;
    if (!leaving.empty()) {
        const auto answer = askSubstitutes(this,
                                           leaving.size() == 1 ? tr("An add-on plays this sound, and the game doesn't have it any more. What should the add-on play instead?")
                                                               : tr("Add-ons play these sounds, and the game doesn't have them any more. What should the add-ons play instead?"),
                                           leaving, soundsOf(*m_session, *node));
        if (!answer || !isReadyForChange())
            return;
        substitutes = *answer;
    }

    auto session = m_session;
    auto edit = runBusy<Result<BankEdit>>(this, tr("Preparing the add-ons…"), [session, reading = session->reading, node, &news, &uses, &substitutes] {
        return planAddOnUpdate(*session, *node, news, uses, substitutes);
    });
    if (!edit) {
        QMessageBox::warning(this, tr("Add-ons"), toQString(edit.error().message));
        return;
    }
    const int count = static_cast<int>(uses.size());
    QString text = tr("Change these add-ons (%n), which play %1?", nullptr, count).arg(meantBy(news).toHtmlEscaped()) + QStringLiteral("<br>") + bulletList(namesOf(uses));
    for (const auto& [before, now] : substitutes)
        text += QStringLiteral("<br>") + tr("instead of %1 they play %2").arg(toQString(before), now ? toQString(*now) : tr("silence")).toHtmlEscaped();
    makeLinkedChange(node, {.own = ownChange(*node, *edit), .along = std::move(edit->along), .done = tr("Changed %n add-on(s)", nullptr, count)},
                     {.title = tr("Change Add-ons"), .text = text, .select = news.location}, this);
}

} // namespace viewer::app
