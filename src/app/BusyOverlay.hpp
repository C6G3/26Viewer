#pragma once

#include <QTimer>
#include <QWidget>

namespace viewer::app {

/// The "Loading…" popup of a window or a part of one, with a turning ring. It comes only when the work takes longer than a moment, so that
/// what is quick doesn't flash.
class BusyOverlay : public QWidget {
    Q_OBJECT
public:
    enum class Kind {
        Cover, ///< A card in the middle, for what isn't there yet: it dims its parent, and clicks don't reach that.
        Popup, ///< A card in the middle, but what is under it can be used on.
        Note,  ///< A line at the bottom, for work that goes on beside everything else.
    };
    explicit BusyOverlay(QWidget* parent, Kind kind = Kind::Cover);

    /// The one of a whole window (a Note), made when it is needed.
    [[nodiscard]] static BusyOverlay& of(QWidget* window);

    /// Shows `text` after `delayMs`, unless stop() comes first. When it is busy already, only the text is new.
    void start(const QString& text, int delayMs = 250);
    void stop();
    /// How much of the work is done, 0 to 1: the ring fills up, and `amount` ("120 of 395 MB") stands behind the text. Less than 0: nobody knows, it turns.
    void setShare(double share, const QString& amount);
    [[nodiscard]] bool isBusy() const noexcept { return m_busy; }
    [[nodiscard]] const QString& text() const noexcept { return m_text; }
    [[nodiscard]] const QString& amount() const noexcept { return m_amount; }

protected:
    void paintEvent(QPaintEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    [[nodiscard]] QRect cardRect() const;

    Kind m_kind;
    QString m_text, m_amount;
    int m_amountWidth = 0; ///< The most it has needed: the card doesn't change its size with every number.
    double m_share = -1;
    QTimer m_delay;
    QTimer m_spin;
    int m_angle = 0;
    bool m_busy = false;
};

} // namespace viewer::app
