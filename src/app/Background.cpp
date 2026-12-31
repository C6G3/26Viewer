#include "Background.hpp"

#include <QApplication>
#include <QEvent>
#include <QProgressDialog>
#include <QTimer>
#include <QWidget>

namespace viewer::app {

namespace {

constexpr int kBeforePopup = 300; // milliseconds

} // namespace

InputGate::InputGate(const QWidget& popup) : m_popup(popup)
{
    qApp->installEventFilter(this);
}

bool InputGate::eventFilter(QObject* watched, QEvent* event)
{
    if (m_popup.isVisible())
        return false;
    switch (event->type()) {
    case QEvent::MouseButtonPress:
    case QEvent::MouseButtonDblClick:
    case QEvent::Wheel:
    case QEvent::KeyPress:
    case QEvent::ShortcutOverride:
    case QEvent::Shortcut:
    case QEvent::ContextMenu:
    case QEvent::DragEnter:
    case QEvent::Drop: return true;
    case QEvent::Close: // the X of a window (not what the program closes itself)
        if (!event->spontaneous())
            return false;
        event->ignore();
        return true;
    default: return QObject::eventFilter(watched, event);
    }
}

Waiting::Waiting(QWidget* parent, const QString& text, std::shared_ptr<Progress> progress)
    : m_dialog(std::make_unique<QProgressDialog>(text, progress ? tr("Cancel") : QString(), 0, 0, parent)), m_gate(*m_dialog), m_progress(std::move(progress))
{
    // Every window waits: a job may be about what another one shows, and none of them may go while this one is in the middle of something.
    m_dialog->setWindowModality(Qt::ApplicationModal);
    m_dialog->setWindowTitle(QApplication::applicationDisplayName());
    m_dialog->setMinimumDuration(kBeforePopup);
    m_dialog->setAutoReset(false);
    m_dialog->setAutoClose(false);
    if (m_progress) {
        connect(m_dialog.get(), &QProgressDialog::canceled, this, [this] { m_progress->isCancelled = true; });
        auto* timer = new QTimer(this);
        connect(timer, &QTimer::timeout, this, [this] {
            if (m_dialog->wasCanceled())
                return;
            m_dialog->setMaximum(m_progress->total);
            m_dialog->setValue(m_progress->done);
        });
        timer->start(100);
    } else {
        m_dialog->setCancelButton(nullptr);
    }
}

Waiting::~Waiting() = default;

void Waiting::until(const QFutureWatcherBase& watcher)
{
    if (watcher.isFinished())
        return;
    QEventLoop loop;
    connect(&watcher, &QFutureWatcherBase::finished, &loop, &QEventLoop::quit);
    loop.exec();
}

} // namespace viewer::app
