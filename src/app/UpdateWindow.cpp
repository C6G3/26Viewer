#include "UpdateWindow.hpp"

#include "Steady.hpp"
#include "Updater.hpp"

#include <QCheckBox>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QLocale>
#include <QProgressBar>
#include <QPushButton>
#include <QRegularExpression>
#include <QSplitter>
#include <QTextBrowser>
#include <QTimer>
#include <QVBoxLayout>

namespace viewer::app {

namespace {

constexpr int kVersionRole = Qt::UserRole;

QString sizeText(qint64 bytes)
{
    return QLocale().formattedDataSize(bytes, 1, QLocale::DataSizeTraditionalFormat);
}

QString whenText(const QDateTime& moment)
{
    if (!moment.isValid())
        return UpdateWindow::tr("not checked yet");
    const QString time = QLocale().toString(moment.time(), QLocale::ShortFormat);
    return moment.date() == QDate::currentDate() ? UpdateWindow::tr("checked today at %1").arg(time)
                                                 : UpdateWindow::tr("checked on %1").arg(QLocale().toString(moment.date(), QLocale::ShortFormat));
}

} // namespace

UpdateWindow::UpdateWindow(Updater& updater, QWidget* parent)
    : QDialog(parent), m_updater(updater), m_status(new QLabel(this)), m_details(new QLabel(this)), m_action(new QPushButton(this)),
      m_progress(new QProgressBar(this)), m_list(new QListWidget(this)), m_notes(new QTextBrowser(this))
{
    setWindowTitle(tr("Updates"));
    QFont large = m_status->font();
    large.setPointSizeF(large.pointSizeF() * 1.25);
    large.setBold(true);
    m_status->setFont(large);
    m_status->setTextFormat(Qt::RichText);
    m_details->setWordWrap(true);
    makeRoomFor(m_details, 2);
    m_progress->setRange(0, 1000);
    m_progress->setTextVisible(false);
    QSizePolicy always = m_progress->sizePolicy(); // (what is under it stays in its place when it comes and goes)
    always.setRetainSizeWhenHidden(true);
    m_progress->setSizePolicy(always);
    makeRoomFor(m_action, {tr("Cancel"), tr("&Install and Restart"), tr("&Check Now"), tr("Open the &Download Page"), tr("&Download")});
    connect(m_action, &QPushButton::clicked, this, &UpdateWindow::act);

    auto* texts = new QVBoxLayout;
    texts->addWidget(m_status);
    texts->addWidget(m_details);
    auto* top = new QHBoxLayout;
    top->addLayout(texts, 1);
    top->addWidget(m_action, 0, Qt::AlignVCenter);

    m_list->setAccessibleName(tr("Versions"));
    m_notes->setAccessibleName(tr("What is new"));
    m_notes->setOpenExternalLinks(true);
    connect(m_list, &QListWidget::currentItemChanged, this, &UpdateWindow::showNotes);
    auto* splitter = new QSplitter(this);
    splitter->addWidget(m_list);
    splitter->addWidget(m_notes);
    splitter->setStretchFactor(1, 1);
    splitter->setSizes({190, 560});

    auto* atStart = new QCheckBox(tr("&Look for updates when 26Viewer starts"), this);
    auto* automatic = new QCheckBox(tr("&Install updates automatically"), this);
    automatic->setToolTip(tr("When 26Viewer starts, a new version is downloaded. You are told before 26Viewer closes to install it"));
    atStart->setChecked(Updater::checksAtStart() || Updater::isAutomatic());
    automatic->setChecked(Updater::isAutomatic());
    connect(atStart, &QCheckBox::toggled, this, [automatic](bool on) {
        Updater::setChecksAtStart(on);
        if (!on)
            automatic->setChecked(false);
    });
    connect(automatic, &QCheckBox::toggled, this, [atStart](bool on) {
        Updater::setAutomatic(on);
        if (on)
            atStart->setChecked(true);
    });

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::hide);
    auto* layout = new QVBoxLayout(this);
    layout->addLayout(top);
    layout->addWidget(m_progress);
    layout->addWidget(splitter, 1);
    layout->addWidget(atStart);
    layout->addWidget(automatic);
    layout->addWidget(buttons);
    resize(780, 540);

    connect(&m_updater, &Updater::changed, this, &UpdateWindow::refresh);
    refresh();
}

void UpdateWindow::refresh()
{
    using State = Updater::State;
    const State state = m_updater.state();
    const Release* next = m_updater.newer();
    const QString own = Updater::ownVersion().toString();

    m_status->setText(state == State::Checking ? tr("Looking for updates…")
                      : next                   ? tr("<span style='color:#1F9D55'>●</span> 26Viewer %1 is available").arg(next->version.toString())
                      : m_updater.releases().empty() ? tr("26Viewer %1").arg(own)
                                                     : tr("26Viewer %1 is the newest version").arg(own));
    QString details = tr("You have %1 · %2").arg(own, whenText(Updater::lastCheck()));
    if (state == State::Downloading) {
        const auto [received, total, perSecond] = m_updater.progress();
        details = tr("%1 of %2 · %3 per second").arg(sizeText(received), sizeText(total), sizeText(perSecond));
        m_progress->setValue(total > 0 ? static_cast<int>(received * 1000 / total) : 0);
    } else if (state == State::Ready) {
        details = tr("Downloaded. 26Viewer closes to install it and starts again. Your settings stay");
    }
    if (!m_updater.problem().isEmpty())
        details = m_updater.problem();
    m_details->setText(details.endsWith(QLatin1Char('?')) ? details : details + QLatin1Char('.'));
    m_progress->setVisible(state == State::Downloading);
    m_action->setEnabled(state != State::Checking);
    m_action->setText(state == State::Downloading ? tr("Cancel")
                      : state == State::Ready     ? tr("&Install and Restart")
                      : !next                     ? tr("&Check Now")
                      : m_updater.canDownload()   ? tr("&Download")
                                                  : tr("Open the &Download Page"));
    m_action->setDefault(true);
    refreshList();
}

void UpdateWindow::refreshList()
{
    QString all;
    for (const Release& release : m_updater.releases())
        all += release.version.toString() + QLatin1Char(' ');
    if (all == m_listed)
        return;
    m_listed = all;
    m_list->clear();
    for (const Release& release : m_updater.releases()) {
        const bool isOwn = release.version == Updater::ownVersion(), isNew = release.version > Updater::ownVersion();
        const QString version = release.version.toString();
        auto* item = new QListWidgetItem(tr("%1%2\n%3").arg(version, isOwn ? tr("  (this one)") : isNew ? tr("  (new)") : QString(),
                                                            QLocale().toString(release.published.date(), QLocale::ShortFormat)),
                                         m_list);
        item->setData(kVersionRole, version);
        if (isNew)
            item->setForeground(QColor(0x1F, 0x9D, 0x55));
        if (isOwn || isNew) {
            QFont font = item->font();
            font.setBold(true);
            item->setFont(font);
        }
    }
    m_list->setCurrentRow(0);
    showNotes();
}

void UpdateWindow::showNotes()
{
    const QListWidgetItem* item = m_list->currentItem();
    const QString version = item ? item->data(kVersionRole).toString() : QString();
    for (const Release& release : m_updater.releases())
        if (release.version.toString() == version) {
            static const QRegularExpression pictures(QStringLiteral(R"(!\[[^\]]*\]\([^)]*\))")); // (they would have to be downloaded)
            m_notes->setMarkdown(QString(release.notes).remove(pictures));
            return;
        }
    m_notes->setPlainText(m_updater.releases().empty() ? tr("What is new in each version appears here after the first check.") : QString());
}

void UpdateWindow::act()
{
    switch (m_updater.state()) {
    case Updater::State::Downloading: m_updater.cancel(); break;
    case Updater::State::Ready: emit installRequested(); break;
    default:
        if (const Release* next = m_updater.newer(); !next)
            m_updater.check();
        else if (m_updater.canDownload())
            m_updater.download();
        else
            QDesktopServices::openUrl(next->page);
    }
}

// ---- before it closes ----------------------------------------------------------------------------------------

RestartDialog::RestartDialog(const QString& version, int unsaved, int seconds, QWidget* parent)
    : QDialog(parent), m_countdown(new QLabel(this)), m_timer(new QTimer(this)), m_seconds(unsaved > 0 ? 0 : seconds)
{
    setWindowTitle(tr("26Viewer Is About to Close"));
    QString text = tr("<b>26Viewer %1 is ready.</b><br><br>26Viewer closes now, installs it and starts again. Your settings stay, and what is "
                      "open opens again.")
                       .arg(version);
    if (unsaved > 0)
        text += unsaved == 1 ? tr("<br><br>A file has changes that aren't saved. You are asked about it first.")
                             : tr("<br><br>%1 files have changes that aren't saved. You are asked about them first.").arg(unsaved);
    auto* label = new QLabel(text, this);
    label->setWordWrap(true);
    label->setMinimumWidth(420);
    auto* buttons = new QDialogButtonBox(this);
    QPushButton* now = buttons->addButton(tr("&Restart Now"), QDialogButtonBox::AcceptRole);
    buttons->addButton(tr("&Later"), QDialogButtonBox::RejectRole);
    now->setDefault(true);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto* layout = new QVBoxLayout(this);
    layout->addWidget(label);
    layout->addWidget(m_countdown);
    layout->addWidget(buttons);
    m_countdown->setVisible(m_seconds > 0);
    if (m_seconds > 0) {
        connect(m_timer, &QTimer::timeout, this, [this] {
            --m_seconds;
            count();
        });
        count();
        m_timer->start(1000);
    }
}

void RestartDialog::count()
{
    if (m_seconds <= 0) {
        m_timer->stop();
        accept();
        return;
    }
    m_countdown->setText(tr("It goes on by itself in %1 s.").arg(m_seconds));
}

} // namespace viewer::app
