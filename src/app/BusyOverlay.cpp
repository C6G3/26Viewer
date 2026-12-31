#include "BusyOverlay.hpp"

#include <QEvent>
#include <QPainter>

#include <algorithm>

namespace viewer::app {

namespace {

constexpr int kRing = 34, kSmallRing = 18, kMargin = 16;

} // namespace

BusyOverlay::BusyOverlay(QWidget* parent, Kind kind) : QWidget(parent), m_kind(kind)
{
    setAttribute(Qt::WA_NoSystemBackground);
    setAttribute(Qt::WA_TransparentForMouseEvents, kind != Kind::Cover);
    setFocusPolicy(Qt::NoFocus);
    hide();
    parent->installEventFilter(this);
    m_delay.setSingleShot(true);
    connect(&m_delay, &QTimer::timeout, this, [this] {
        setGeometry(parentWidget()->rect());
        raise();
        show();
        m_spin.start();
    });
    m_spin.setInterval(16);
    connect(&m_spin, &QTimer::timeout, this, [this] {
        m_angle = (m_angle + 6) % 360;
        update(cardRect());
    });
}

BusyOverlay& BusyOverlay::of(QWidget* window)
{
    const QString name = QStringLiteral("busy");
    auto* known = window->findChild<BusyOverlay*>(name, Qt::FindDirectChildrenOnly);
    if (!known) {
        known = new BusyOverlay(window, Kind::Note);
        known->setObjectName(name);
    }
    return *known;
}

void BusyOverlay::start(const QString& text, int delayMs)
{
    const bool isNew = !std::exchange(m_busy, true);
    if (text != m_text) {
        m_text = text;
        update(); // (all of it: the card can be another size)
    }
    if (isNew) {
        m_share = -1;
        m_amount.clear();
        m_amountWidth = 0;
        m_delay.start(std::max(0, delayMs));
    }
}

void BusyOverlay::setShare(double share, const QString& amount)
{
    m_share = std::min(share, 1.0);
    m_amount = m_share < 0 ? QString() : amount;
    const int width = m_amount.isEmpty() ? 0 : fontMetrics().horizontalAdvance(m_amount) + kMargin;
    if (width > m_amountWidth) {
        m_amountWidth = width;
        update();
    }
}

void BusyOverlay::stop()
{
    m_busy = false;
    m_delay.stop();
    m_spin.stop();
    hide();
}

bool BusyOverlay::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == parentWidget() && event->type() == QEvent::Resize)
        setGeometry(parentWidget()->rect());
    return QWidget::eventFilter(watched, event);
}

QRect BusyOverlay::cardRect() const
{
    const int textWidth = fontMetrics().horizontalAdvance(m_text) + m_amountWidth;
    const int most = std::max(160, width() - 2 * kMargin);
    if (m_kind == Kind::Note) {
        const int h = std::max(kSmallRing, fontMetrics().height()) + 20;
        const int w = std::min(textWidth + kSmallRing + 3 * kMargin, most);
        return {(width() - w) / 2, height() - h - 2 * kMargin, w, h};
    }
    const int w = std::min(std::max(textWidth + 3 * kMargin, 220), most);
    const int h = kRing + fontMetrics().height() + 50;
    return {(width() - w) / 2, (height() - h) / 2, w, h};
}

void BusyOverlay::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QPalette& pal = palette();
    if (m_kind == Kind::Cover) { // what is under it is dimmed, in the colour of the theme
        QColor dim = pal.color(QPalette::Window);
        dim.setAlpha(150);
        p.fillRect(rect(), dim);
    }

    const QRect card = cardRect();
    QColor border = pal.color(QPalette::WindowText);
    border.setAlpha(m_kind == Kind::Cover ? 40 : 90); // (without the dimming it has to stand out by itself)
    p.setPen(QPen(border, 1));
    p.setBrush(pal.color(QPalette::Base));
    p.drawRoundedRect(QRectF(card).adjusted(0.5, 0.5, -0.5, -0.5), 10, 10);

    // A ring with an arc that turns, and the text under or beside it
    const bool isNote = m_kind == Kind::Note;
    const int d = isNote ? kSmallRing : kRing;
    const QRectF ring = isNote ? QRectF(card.left() + kMargin, card.top() + (card.height() - d) / 2.0, d, d)
                               : QRectF(card.center().x() - d / 2.0, card.top() + 20, d, d);
    const double thick = isNote ? 2.5 : 4;
    QColor track = pal.color(QPalette::Highlight);
    track.setAlpha(50);
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(track, thick, Qt::SolidLine, Qt::RoundCap));
    p.drawEllipse(ring);
    p.setPen(QPen(pal.color(QPalette::Highlight), thick, Qt::SolidLine, Qt::RoundCap));
    if (m_share < 0)
        p.drawArc(ring, -m_angle * 16, 100 * 16);
    else
        p.drawArc(ring, 90 * 16, -static_cast<int>(m_share * 360 * 16));

    p.setPen(pal.color(QPalette::Text));
    const int left = isNote ? static_cast<int>(ring.right()) + kMargin / 2 : card.left() + kMargin;
    const int top = isNote ? card.top() : static_cast<int>(ring.bottom()) + 10;
    const QRect place(QPoint(left, top), QPoint(card.right() - kMargin / (isNote ? 2 : 1), card.bottom()));
    p.drawText(place, Qt::TextSingleLine | (isNote ? Qt::AlignLeft | Qt::AlignVCenter : Qt::AlignHCenter | Qt::AlignTop),
               fontMetrics().elidedText(m_amount.isEmpty() ? m_text : m_text + QStringLiteral("  ") + m_amount, Qt::ElideMiddle, place.width()));
}

} // namespace viewer::app
