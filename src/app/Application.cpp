#include "Application.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>

namespace viewer::app {

namespace {

std::atomic<bool> s_isAtWork{false};
std::atomic<int> s_waiting{0};
std::mutex s_mutex;
std::condition_variable s_isDone;

} // namespace

bool Application::notify(QObject* receiver, QEvent* event)
{
    // (Where a dialog is open, events come in the middle of another one, which then only waits: so no counting how deep it is.)
    struct AtWork {
        AtWork() { s_isAtWork = true; }
        ~AtWork()
        {
            s_isAtWork = false;
            if (s_waiting == 0)
                return;
            {
                const std::scoped_lock lock(s_mutex); // (nobody is between looking and falling asleep)
            }
            s_isDone.notify_all();
        }
    };
    const AtWork atWork;
    return QApplication::notify(receiver, event);
}

void Application::letWindowsGoFirst()
{
    using namespace std::chrono_literals;
    ++s_waiting;
    {
        std::unique_lock lock(s_mutex);
        s_isDone.wait_for(lock, 100ms, [] { return !s_isAtWork; }); // (not for ever: they may be waiting for this very thread)
    }
    --s_waiting;
}

} // namespace viewer::app
