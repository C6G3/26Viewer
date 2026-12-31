#include "BackupBanner.hpp"

#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QStyle>

namespace viewer::app {

BackupBanner::BackupBanner(QWidget* parent)
    : QFrame(parent), m_text(new QLabel(this)), m_button(new QPushButton(tr("Back Up Now"), this))
{
    // Fixed colours read the same in both light and dark themes, so they
    // deliberately ignore the palette.
    setObjectName(QStringLiteral("backupBanner"));
    setStyleSheet(QStringLiteral(
        "QFrame#backupBanner { background: #C42B1C; border-radius: 6px; }"
        "QFrame#backupBanner[look=\"locked\"] { background: #5B6068; }"
        "QFrame#backupBanner[look=\"fine\"] { background: transparent; border: 1px solid palette(mid); }"
        "QFrame#backupBanner QLabel { color: white; }"
        "QFrame#backupBanner[look=\"fine\"] QLabel { color: palette(placeholder-text); }"
        "QFrame#backupBanner QPushButton { background: white; color: #C42B1C; border: none;"
        "  border-radius: 4px; padding: 5px 14px; font-weight: 600; }"
        "QFrame#backupBanner QPushButton:hover { background: #FDE7E9; }"
        "QFrame#backupBanner QPushButton:disabled { background: #F1B9B3; color: #7A1A10; }"));
    m_text->setWordWrap(true);
    m_text->setTextFormat(Qt::RichText);
    m_text->setMinimumHeight(2 * m_text->fontMetrics().lineSpacing()); // (always as high as with the longest of them)
    m_button->setCursor(Qt::PointingHandCursor);

    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(12, 8, 8, 8);
    layout->addWidget(m_text, 1);
    layout->addWidget(m_button);
    hide();
    connect(m_button, &QPushButton::clicked, this, &BackupBanner::backupRequested);
}

void BackupBanner::setNotice(const EditNotice& notice)
{
    const QString look = !notice.locked.isEmpty() ? QStringLiteral("locked") : !notice.notBackedUp.isEmpty() ? QStringLiteral("warning") : QStringLiteral("fine");
    if (look == "fine" && notice.fine.isEmpty()) {
        hide();
        return;
    }
    if (property("look").toString() != look) {
        setProperty("look", look);
        for (QWidget* part : {static_cast<QWidget*>(this), static_cast<QWidget*>(m_text)}) { // (their colours go by that)
            style()->unpolish(part);
            style()->polish(part);
        }
    }
    m_button->setVisible(look == "warning");
    m_text->setText(look == "locked"    ? tr("<b>Read-only.</b> %1.").arg(notice.locked.toHtmlEscaped())
                    : look == "warning" ? tr("<b>⚠ %1 is not backed up.</b><br>You can't undo changes without a backup.")
                                              .arg(notice.notBackedUp.toHtmlEscaped())
                                        : notice.fine.toHtmlEscaped());
    show();
}

void BackupBanner::setInProgress(bool running)
{
    m_button->setEnabled(!running);
    m_button->setText(running ? tr("Backing up…") : tr("Back Up Now"));
}

} // namespace viewer::app
