#pragma once

#include <QFutureWatcher>
#include <QtConcurrentRun>

#include <memory>
#include <type_traits>
#include <utility>

namespace viewer::app {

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

} // namespace viewer::app
