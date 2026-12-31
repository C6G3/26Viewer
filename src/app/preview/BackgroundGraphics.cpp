#include "BackgroundGraphics.hpp"

#include <QCoreApplication>
#include <QThread>
#include <QThreadPool>

#include <atomic>
#include <utility>

namespace viewer::app {

CardMark CardMark::here()
{
    CardMark mark;
    QOpenGLContext* context = QOpenGLContext::currentContext();
    if (context->format().version() >= std::pair(3, 2) || context->hasExtension(QByteArrayLiteral("GL_ARB_sync")))
        mark.m_sync = context->extraFunctions()->glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    context->functions()->glFlush(); // (or the card would never hear of it)
    return mark;
}

void CardMark::wait() const
{
    if (!m_sync)
        return;
    QOpenGLExtraFunctions* gl = QOpenGLContext::currentContext()->extraFunctions();
    while (gl->glClientWaitSync(m_sync, 0, 0) == GL_TIMEOUT_EXPIRED)
        QThread::msleep(1);
    gl->glDeleteSync(m_sync);
}

namespace {

std::mutex s_warmUp;
std::atomic<bool> s_isWarmUpOver{false};

} // namespace

void BackgroundGraphics::warmUp()
{
    static bool isAsked = false;
    if (std::exchange(isAsked, true) || s_isWarmUpOver)
        return;
    const std::shared_ptr<QOffscreenSurface> surface(new QOffscreenSurface, [](QOffscreenSurface* gone) { gone->deleteLater(); }); // (where it was made)
    surface->create();
    QThreadPool::globalInstance()->start([surface] {
        const std::scoped_lock lock(s_warmUp);
        if (s_isWarmUpOver)
            return;
        QOpenGLContext context;
        if (!QOpenGLContext::supportsThreadedOpenGL() || !context.create() || !context.makeCurrent(surface.get()))
            return;
        context.functions()->glFinish();
        context.doneCurrent();
    });
}

void BackgroundGraphics::endWarmUp()
{
    if (s_isWarmUpOver.exchange(true))
        return;
    const std::scoped_lock lock(s_warmUp); // (until it is through, if it is in the middle of it)
}

std::shared_ptr<BackgroundGraphics> BackgroundGraphics::beside(QOpenGLContext& drawing)
{
    if (!QOpenGLContext::supportsThreadedOpenGL())
        return nullptr;
    // Whoever lets go of it last, it goes in the thread of the windows, like every other context.
    std::shared_ptr<BackgroundGraphics> made(new BackgroundGraphics, [](BackgroundGraphics* gone) {
        QMetaObject::invokeMethod(QCoreApplication::instance(), [gone] { delete gone; }, Qt::QueuedConnection);
    });
    made->m_surface.setFormat(drawing.format());
    made->m_surface.create();
    made->m_context = std::make_unique<QOpenGLContext>();
    made->m_context->setFormat(drawing.format());
    made->m_context->setShareContext(&drawing);
    const bool isUsable = made->m_surface.isValid() && made->m_context->create() && QOpenGLContext::areSharing(made->m_context.get(), &drawing);
    made->m_context->moveToThread(nullptr);
    return isUsable ? made : nullptr;
}

void BackgroundGraphics::run(Work work, std::function<void()> done)
{
    {
        const std::scoped_lock lock(m_mutex);
        m_waiting.push_back({std::move(work), std::move(done)});
        if (std::exchange(m_isWorking, true))
            return;
    }
    QThreadPool::globalInstance()->start([self = shared_from_this()] { self->workOff(); });
}

void BackgroundGraphics::workOff()
{
    for (;;) {
        std::deque<Job> now;
        {
            const std::scoped_lock lock(m_mutex);
            now.swap(m_waiting);
            if (now.empty()) {
                m_isWorking = false;
                return;
            }
        }
        m_context->moveToThread(QThread::currentThread());
        QOpenGLFunctions* gl = m_context->makeCurrent(&m_surface) ? m_context->functions() : nullptr;
        while (!now.empty()) {
            Job job = std::move(now.front());
            now.pop_front();
            job.work(gl);
            if (gl) { // (others can see what was made only after that)
                CardMark::here().wait();
                gl->glFinish();
            }
            if (job.done)
                QMetaObject::invokeMethod(QCoreApplication::instance(), std::move(job.done), Qt::QueuedConnection);
        }
        m_context->doneCurrent();
        m_context->moveToThread(nullptr);
    }
}

} // namespace viewer::app
