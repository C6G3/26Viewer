#pragma once

#include <QApplication>
#include <QEventLoop>
#include <QFutureWatcher>
#include <QObject>
#include <QProgressDialog>
#include <QTimer>
#include <QtConcurrentRun>

#include <atomic>
#include <functional>
#include <memory>
#include <type_traits>
#include <utility>

namespace viewer::app {

/// What a long job and the window that waits for it tell each other.
struct Progress {
    std::atomic<int> done{0};
    std::atomic<int> total{0};
    std::atomic<bool> isCancelled{false};
};

/// Runs `job` in the background, and `then` with what it brings when that is there.
template <typename Job, typename Then>
void inBackground(QObject* owner, Job job, Then then)
{
    using Out = std::invoke_result_t<Job>;
    auto* watcher = new QFutureWatcher<std::shared_ptr<Out>>(owner);
    QObject::connect(watcher, &QFutureWatcherBase::finished, owner, [watcher, then = std::move(then)] {
        watcher->deleteLater();
        then(std::move(*watcher->result()));
    });
    watcher->setFuture(QtConcurrent::run([job = std::move(job)] { return std::make_shared<Out>(job()); }));
}

/// Runs `job` on a worker thread while a small "please wait" dialog shows, and gives what it brings. With `progress` the dialog
/// shows how far the job is, and it can be cancelled.
template <typename T>
T runBusy(QWidget* parent, const QString& text, std::function<T()> job, const std::shared_ptr<Progress>& progress = nullptr)
{
    QProgressDialog dialog(text, progress ? QObject::tr("Cancel") : QString(), 0, 0, parent);
    dialog.setWindowTitle(QApplication::applicationDisplayName());
    dialog.setWindowModality(Qt::WindowModal);
    dialog.setMinimumDuration(400);
    dialog.setAutoReset(false);
    dialog.setAutoClose(false);
    QTimer timer;
    if (progress) {
        QObject::connect(&dialog, &QProgressDialog::canceled, [progress] { progress->isCancelled = true; });
        QObject::connect(&timer, &QTimer::timeout, &dialog, [&dialog, &progress] {
            if (dialog.wasCanceled())
                return;
            dialog.setMaximum(progress->total);
            dialog.setValue(progress->done);
        });
        timer.start(100);
    } else {
        dialog.setCancelButton(nullptr);
    }
    QFutureWatcher<T> watcher;
    QEventLoop loop;
    QObject::connect(&watcher, &QFutureWatcher<T>::finished, &loop, &QEventLoop::quit);
    watcher.setFuture(QtConcurrent::run(std::move(job)));
    if (!watcher.isFinished())
        loop.exec();
    return watcher.future().takeResult();
}

} // namespace viewer::app
