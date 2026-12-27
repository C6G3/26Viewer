// The main window's part in updates: "Updates" in the menu bar, the look for a new version at the start, and closing for one.

#include "MainWindow.hpp"

#include "MenuBar.hpp"
#include "QtConvert.hpp"
#include "TextEditorWindow.hpp"
#include "UpdateWindow.hpp"
#include "Updater.hpp"

#include <QApplication>
#include <QEventLoop>
#include <QFutureWatcher>
#include <QMessageBox>
#include <QProgressDialog>
#include <QSettings>
#include <QStatusBar>
#include <QTimer>
#include <QtConcurrentRun>

#include <algorithm>

namespace viewer::app {

namespace {

constexpr auto kVersionBeforeKey = "updates/versionBefore";
constexpr int kCountdown = 30;               ///< Seconds.
constexpr qint64 kBetweenChecks = 20 * 3600; ///< Seconds: once a day.

} // namespace

void MainWindow::buildUpdates(MenuBar* bar)
{
    m_updater = new Updater(this);
    m_updatesAction = bar->addAction(tr("&Updates"));
    connect(m_updatesAction, &QAction::triggered, this, &MainWindow::showUpdates);
    const auto mark = [this, bar] {
        const Release* next = m_updater->newer();
        // (The spaces are room for the dot.)
        m_updatesAction->setText(next ? tr("&Updates (%1)").arg(next->version.toString()) + QStringLiteral("   ") : tr("&Updates"));
        bar->highlight(next ? m_updatesAction : nullptr);
    };
    connect(m_updater, &Updater::changed, this, mark);
    mark(); // known from the last time
}

void MainWindow::lookForUpdates()
{
    QSettings settings;
    if (const QString before = settings.value(kVersionBeforeKey).toString(); !before.isEmpty()) {
        settings.remove(kVersionBeforeKey);
        if (before != QApplication::applicationVersion())
            statusBar()->showMessage(tr("26Viewer is updated to %1. What is new: Updates, in the menu bar").arg(QApplication::applicationVersion()), 15000);
    }
    const bool isAutomatic = Updater::isAutomatic() && Updater::copy() != Updater::Copy::Other;
    if (isAutomatic) {
        connect(m_updater, &Updater::checked, m_updater, &Updater::download, Qt::SingleShotConnection);
        connect(m_updater, &Updater::downloaded, this, [this] { offerRestart(kCountdown); }, Qt::SingleShotConnection);
    } else if (!Updater::checksAtStart()) {
        return;
    } else if (const QDateTime last = Updater::lastCheck(); last.isValid() && std::abs(last.secsTo(QDateTime::currentDateTime())) < kBetweenChecks) {
        return;
    }
    m_updater->check();
}

void MainWindow::showUpdates()
{
    if (!m_updateWindow) {
        m_updateWindow = new UpdateWindow(*m_updater, this);
        connect(m_updateWindow, &UpdateWindow::installRequested, this, [this] { offerRestart(0); });
    }
    m_updateWindow->show();
    m_updateWindow->raise();
    m_updateWindow->activateWindow();
}

void MainWindow::offerRestart(int seconds)
{
    const Release* next = m_updater->newer();
    if (!next || m_updater->state() != Updater::State::Ready)
        return;
    const bool isBusy = m_loadWatcher->isRunning() || m_extractWatcher->isRunning() || m_editWatcher->isRunning();
    if (seconds > 0 && (isBusy || QApplication::activeModalWidget())) { // not into the middle of something
        QTimer::singleShot(5000, this, [this, seconds] { offerRestart(seconds); });
        return;
    }
    const auto editors = editorWindows();
    const auto unsaved = std::ranges::count_if(editors, &TextEditorWindow::isModified);
    QWidget* parent = m_updateWindow && m_updateWindow->isVisible() ? static_cast<QWidget*>(m_updateWindow) : this;
    QApplication::alert(this);
    RestartDialog dialog(next->version.toString(), static_cast<int>(unsaved), seconds, parent);
    if (dialog.exec() == QDialog::Accepted)
        restartForUpdate();
}

void MainWindow::restartForUpdate()
{
    if (Updater::isOpenTwice()) {
        QMessageBox::warning(this, tr("Updates"), tr("26Viewer is open a second time. Close the other window first: its files are about to be replaced."));
        return;
    }
    QApplication::setQuitOnLastWindowClosed(false);
    if (!close()) { // there are changes to save after all
        QApplication::setQuitOnLastWindowClosed(true);
        return;
    }
    QSettings().setValue(kVersionBeforeKey, QApplication::applicationVersion());

    QProgressDialog progress(tr("Installing the new version…"), QString(), 0, 0);
    progress.setWindowTitle(tr("Updates"));
    progress.setCancelButton(nullptr);
    progress.setMinimumDuration(0);
    progress.show();
    QFutureWatcher<Result<void>> watcher;
    QEventLoop loop;
    connect(&watcher, &QFutureWatcherBase::finished, &loop, &QEventLoop::quit);
    watcher.setFuture(QtConcurrent::run([updater = m_updater] { return updater->install(); }));
    if (!watcher.isFinished())
        loop.exec();
    if (const auto done = watcher.result(); !done) {
        progress.close();
        QSettings().remove(kVersionBeforeKey);
        show();
        QApplication::setQuitOnLastWindowClosed(true);
        QMessageBox::warning(this, tr("Updates"), tr("The new version can't be installed: %1.\n\nThis one stays as it is.").arg(toQString(done.error().message)));
        return;
    }
    QApplication::quit();
}

} // namespace viewer::app
