#pragma once

#include <QOffscreenSurface>
#include <QOpenGLContext>
#include <QOpenGLExtraFunctions>
#include <QOpenGLFunctions>

#include <deque>
#include <functional>
#include <memory>
#include <mutex>

namespace viewer::app {

/// How far the graphics card has to come with what it was asked for. A driver waits for that by itself when it must, before it frees something say,
/// but with the one lock it has for everybody in its hand. So whoever isn't in a hurry waits first.
class CardMark {
public:
    /// All that the current context has asked for by now.
    [[nodiscard]] static CardMark here();
    /// Waits, in this or another context that shares with it. (Once.)
    void wait() const;

private:
    GLsync m_sync = nullptr;
};

/// Work on the graphics card in the background, beside a view that draws: what is made here can be used there. (A track is a GB in thousands of
/// textures. Handing it over takes seconds, and so does getting rid of it.)
class BackgroundGraphics : public std::enable_shared_from_this<BackgroundGraphics> {
public:
    /// Loads the driver in the background, once, so that the first model doesn't have to wait for it. For the thread of the windows.
    static void warmUp();
    /// To be called before a view that draws is made: that must not happen while the driver is being loaded (Qt crashes when two threads make
    /// a context at the same time). When that hasn't begun yet, it isn't done any more.
    static void endWarmUp();
    /// What there is to do. `gl` is null when it can't be done here after all.
    using Work = std::function<void(QOpenGLFunctions* gl)>;

    /// Beside the view that draws with this context, which isn't current now. For the thread of the windows. Null: the driver has no such thing.
    [[nodiscard]] static std::shared_ptr<BackgroundGraphics> beside(QOpenGLContext& drawing);

    /// Does it after everything that was asked for before, and then calls `done` in the thread of the windows: what was made is there now.
    void run(Work work, std::function<void()> done = {});

private:
    struct Job {
        Work work;
        std::function<void()> done;
    };

    BackgroundGraphics() = default;
    void workOff();

    QOffscreenSurface m_surface;
    std::unique_ptr<QOpenGLContext> m_context; ///< Of the thread that works with it; of none in between.
    std::mutex m_mutex;       ///< For what follows.
    std::deque<Job> m_waiting;
    bool m_isWorking = false;
};

} // namespace viewer::app
