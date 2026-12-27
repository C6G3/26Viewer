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
        "QFrame#backupBanner[locked=\"true\"] { background: #5B6068; }"
        "QFrame#backupBanner QLabel { color: white; }"
        "QFrame#backupBanner QPushButton { background: white; color: #C42B1C; border: none;"
        "  border-radius: 4px; padding: 5px 14px; font-weight: 600; }"
        "QFrame#backupBanner QPushButton:hover { background: #FDE7E9; }"
        "QFrame#backupBanner QPushButton:disabled { background: #F1B9B3; color: #7A1A10; }"));
    m_text->setWordWrap(true);
    m_text->setTextFormat(Qt::RichText);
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
    const bool isLocked = !notice.locked.isEmpty();
    if (!isLocked && notice.notBackedUp.isEmpty()) {
        hide();
        return;
    }
    if (property("locked").toBool() != isLocked) {
        setProperty("locked", isLocked);
        style()->unpolish(this); // (its colour goes by that)
        style()->polish(this);
    }
    m_button->setVisible(!isLocked);
    m_text->setText(isLocked ? tr("<b>Read-only.</b> %1.").arg(notice.locked.toHtmlEscaped())
                             : tr("<b>⚠ %1 is not backed up.</b><br>Changes made in Edit Mode can't be undone "
                                  "without a backup.")
                                   .arg(notice.notBackedUp.toHtmlEscaped()));
    show();
}

void BackupBanner::setInProgress(bool running)
{
    m_button->setEnabled(!running);
    m_button->setText(running ? tr("Backing up…") : tr("Back Up Now"));
}

} // namespace viewer::app
