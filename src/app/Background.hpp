#pragma once

#include <QEventLoop>
#include <QFutureWatcher>
#include <QObject>
#include <QThreadPool>
#include <QtConcurrentRun>

#include <atomic>
#include <functional>
#include <memory>
#include <type_traits>
#include <utility>

class QProgressDialog;

namespace viewer::app {

/// What a long job and the window that waits for it tell each other.
struct Progress {
    std::atomic<int> done{0};
    std::atomic<int> total{0};
    std::atomic<bool> isCancelled{false};
};

/// Watches one job after the other, and says that one is running until what it brings has been handed over. A QFutureWatcher says no as soon as the
/// work is done. That is a moment before finished() comes, and whoever starts the next job in this moment throws the result of the last one away.
template <typename T>
class JobWatcher : public QFutureWatcher<T> {
public:
    explicit JobWatcher(QObject* owner = nullptr) : QFutureWatcher<T>(owner)
    {
        QObject::connect(this, &QFutureWatcherBase::finished, this, [this] { m_isRunning = false; }); // (the first to hear of it)
    }
    void setFuture(const QFuture<T>& job)
    {
        m_isRunning = true;
        QFutureWatcher<T>::setFuture(job);
    }
    [[nodiscard]] bool isRunning() const noexcept { return m_isRunning; }

private:
    bool m_isRunning = false;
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

/// Shares something that takes a while to go (hundreds of MB in thousands of pieces): that happens in the background, whoever lets go of it last.
template <typename T>
std::shared_ptr<const T> shareLarge(T what)
{
    return std::shared_ptr<const T>(new T(std::move(what)), [](const T* gone) { QThreadPool::globalInstance()->start([gone] { delete gone; }); });
}

/// Lets nothing be pressed or typed in any window until `popup`, which is modal, is there and holds them up by itself.
class InputGate : public QObject {
    Q_OBJECT
public:
    explicit InputGate(const QWidget& popup);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    const QWidget& m_popup;
};

/// Holds the windows of the app while something is waited for. After a moment a popup says what goes on; with `progress` it shows how
/// far that is, and has a button to cancel.
class Waiting : public QObject {
    Q_OBJECT
public:
    Waiting(QWidget* parent, const QString& text, std::shared_ptr<Progress> progress = nullptr);
    ~Waiting() override;

    void until(const QFutureWatcherBase& watcher);

private:
    std::unique_ptr<QProgressDialog> m_dialog;
    InputGate m_gate;
    std::shared_ptr<Progress> m_progress;
};

/// Runs `job` on a worker thread while the windows wait for it, and gives what it brings.
template <typename T>
T runBusy(QWidget* parent, const QString& text, std::function<T()> job, const std::shared_ptr<Progress>& progress = nullptr)
{
    QFutureWatcher<T> watcher;
    Waiting waiting(parent, text, progress);
    watcher.setFuture(QtConcurrent::run(std::move(job)));
    waiting.until(watcher);
    return watcher.future().takeResult();
}

} // namespace viewer::app
