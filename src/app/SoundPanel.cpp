#include "SoundPanel.hpp"

#include "Background.hpp"
#include "Icons.hpp"
#include "Media.hpp"
#include "PicturePanel.hpp"
#include "QtConvert.hpp"
#include "preview/SoundBankView.hpp"

#include <QComboBox>
#include <QCompleter>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QSettings>
#include <QSignalBlocker>
#include <QStandardItemModel>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace viewer::app {

namespace {

constexpr int kIdRole = Qt::UserRole;

/// Whether this is a recording, which is as it is.
bool isRecording(const std::string& id) { return toQString(id).endsWith(QLatin1String(".wav"), Qt::CaseInsensitive); }
/// Whether it is an add-on or something in one, and no car of the game.
bool isAddOn(const std::string& id) { return toPath(toQString(id)).is_absolute(); }

} // namespace

// ---- a sound -------------------------------------------------------------------------------------------------

SoundLine::SoundLine(const QString& title, QWidget* parent) : QWidget(parent), m_play(new QToolButton(this)), m_time(new QLabel(this))
{
    setAccessibleName(title);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    m_play->setAccessibleName(tr("Play “%1”").arg(title));
    m_play->setAutoRaise(true);
    connect(m_play, &QToolButton::clicked, this, &SoundLine::clicked);
    m_time->setForegroundRole(QPalette::PlaceholderText);
    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(4, 0, 8, 0);
    layout->addWidget(m_play);
    layout->addStretch(1);
    layout->addWidget(m_time);
    setClip({});
}

void SoundLine::setClip(AudioClip clip)
{
    m_clip = std::move(clip);
    m_play->setEnabled(!m_clip.samples.empty());
    m_time->setText(m_clip.samples.empty() ? QString() : tr("%1 s").arg(QLocale().toString(m_clip.seconds(), 'f', 1)));
    m_position = 0;
    setPosition(-1);
}

void SoundLine::setPosition(double seconds)
{
    if (seconds == m_position)
        return;
    if ((seconds < 0) != (m_position < 0) || m_play->icon().isNull())
        m_play->setIcon(seconds < 0 ? icons::theme(QIcon::ThemeIcon::MediaPlaybackStart, QStyle::SP_MediaPlay) : icons::theme(QIcon::ThemeIcon::MediaPlaybackStop, QStyle::SP_MediaStop));
    m_position = seconds;
    update();
}

void SoundLine::paintEvent(QPaintEvent*)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(palette().color(QPalette::Base));
    painter.drawRoundedRect(rect(), 4, 4);
    const QRect area = rect().adjusted(m_play->geometry().right() + 6, 6, -(m_time->width() + 14), -6);
    if (m_clip.samples.empty() || area.width() < 8)
        return;
    // One stroke for each four pixels, as high as the loudest there.
    constexpr int kStroke = 3, kApart = 4;
    const auto strokes = static_cast<std::size_t>(area.width() / kApart);
    const std::size_t each = std::max<std::size_t>(m_clip.samples.size() / strokes, 1);
    const QColor played = palette().color(QPalette::Highlight), other = palette().color(QPalette::PlaceholderText);
    for (std::size_t i = 0; i < strokes; ++i) {
        int most = 0;
        for (std::size_t at = i * each; at < std::min((i + 1) * each, m_clip.samples.size()); ++at)
            most = std::max(most, std::abs(int{m_clip.samples[at]}));
        const double height = std::max(2.0, std::sqrt(most / 32768.0) * area.height()); // (what is quiet can still be seen)
        const double share = static_cast<double>(i) / static_cast<double>(strokes);
        painter.setBrush(m_position < 0 || share * m_clip.seconds() <= m_position ? played : other);
        painter.drawRoundedRect(QRectF(area.left() + static_cast<double>(i) * kApart, area.center().y() - height / 2, kStroke, height), 1, 1);
    }
}

// ---- the panel -----------------------------------------------------------------------------------------------

SoundPanel::SoundPanel(QWidget* parent)
    : QWidget(parent), m_from(new QComboBox(this)), m_style(new QComboBox(this)), m_now(new SoundLine(tr("Now"), this)),
      m_new(new SoundLine(tr("New"), this)), m_player(new AudioPlayer(this)), m_timer(new QTimer(this)), m_state(new QLabel(this)),
      m_replace(new QPushButton(tr("Re&place"), this))
{
    m_from->setAccessibleName(tr("Made of"));
    m_from->setToolTip(tr("Whose engine it is. Type to search"));
    m_from->setEditable(true);
    m_from->setInsertPolicy(QComboBox::NoInsert);
    m_from->setMaxVisibleItems(18);
    m_from->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_from->setMinimumContentsLength(12);
    m_from->completer()->setCompletionMode(QCompleter::PopupCompletion);
    m_from->completer()->setFilterMode(Qt::MatchContains);
    connect(m_from, &QComboBox::activated, this, &SoundPanel::takeSource);
    connect(m_from->lineEdit(), &QLineEdit::editingFinished, this, [this] { m_from->setEditText(m_from->itemText(m_from->currentIndex())); });
    auto* browse = new QPushButton(tr("Bro&wse…"), this);
    browse->setToolTip(tr("A recording or an add-on that lies anywhere on this PC"));
    auto* menu = new QMenu(browse);
    connect(menu->addAction(icons::forCategory(FileCategory::Audio), tr("A &Sound (.wav)…")), &QAction::triggered, this, &SoundPanel::chooseSound);
    connect(menu->addAction(icons::folder(), tr("An Add-on in a &Folder…")), &QAction::triggered, this, &SoundPanel::chooseFolder);
    connect(menu->addAction(icons::archive(), tr("An Add-on in an &Archive…")), &QAction::triggered, this, &SoundPanel::chooseArchive);
    browse->setMenu(menu);
    auto* from = new QHBoxLayout;
    from->addWidget(m_from, 1);
    from->addWidget(browse);

    m_style->setAccessibleName(tr("Rev"));
    fillStyles({}, RevStyle::Once);
    connect(m_style, &QComboBox::activated, this, [this] { make(/*isPlayed=*/true); });
    auto* form = new QFormLayout;
    form->addRow(tr("Made of:"), from);
    form->addRow(tr("Rev:"), m_style);

    auto* sounds = new QVBoxLayout;
    sounds->setSpacing(4);
    for (const auto& [line, title] : {std::pair(m_now, tr("Now")), std::pair(m_new, tr("New"))}) {
        sounds->addWidget(new QLabel(title, this));
        sounds->addWidget(line);
        sounds->addSpacing(4);
        connect(line, &SoundLine::clicked, this, [this, one = line] { toggle(one); });
    }
    connect(m_player, &AudioPlayer::stateChanged, this, [this](bool isPlaying) {
        if (isPlaying)
            return;
        m_timer->stop();
        if (m_playing)
            m_playing->setPosition(-1);
        m_playing = nullptr;
    });
    connect(m_player, &AudioPlayer::error, this, &SoundPanel::say);
    m_timer->setInterval(40);
    connect(m_timer, &QTimer::timeout, this, [this] {
        if (m_playing)
            m_playing->setPosition(m_player->position());
    });

    connect(m_replace, &QPushButton::clicked, this, &SoundPanel::save);
    m_replace->setToolTip(tr("Puts the new sound into the add-on"));
    m_state->setWordWrap(true);
    auto* row = new QHBoxLayout;
    row->addWidget(m_state, 1);
    row->addWidget(m_replace, 0, Qt::AlignBottom); // (there it stays when the text beside it has more lines)
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(sectionTitle(tr("Sound"), this));
    layout->addLayout(form);
    layout->addSpacing(4);
    layout->addLayout(sounds);
    layout->addStretch(1);
    layout->addLayout(row);
    open(nullptr, {}, {});
}

void SoundPanel::open(const AddOnTools* tools, const std::filesystem::path& install, const std::filesystem::path& place)
{
    ++m_round;
    m_player->stop();
    m_isBusy = false;
    m_rev.reset();
    m_tools = tools;
    m_install = install;
    m_place = place;
    m_now->setClip({});
    m_new->setClip({});
    fillSources();
    say({});
    if (!tools || place.empty())
        return;
    loadSources();
    m_isBusy = true;
    say(tr("Opening it…"));
    static_cast<void>(QtConcurrent::run(media::load));
    inBackground(this, [tools, install, place] { return tools->rev(install, place); },
                 [this, round = m_round](Result<std::unique_ptr<AddOnRev>> opened) {
                     if (round != m_round)
                         return;
                     m_isBusy = false;
                     if (!opened) {
                         say(tr("Its sound can't be changed: %1").arg(toQString(opened.error().message)));
                         return;
                     }
                     m_rev = std::move(*opened);
                     m_now->setClip(m_rev->now());
                     fillSources();
                     say({});
                     if (!m_rev->own().empty()) {
                         m_from->setCurrentIndex(m_from->findData(toQString(m_rev->own().front().id)));
                         takeSource();
                     }
                 });
}

void SoundPanel::fillSources()
{
    const QString chosen = m_from->currentData(kIdRole).toString();
    const QSignalBlocker quiet(m_from);
    m_from->clear();
    auto* model = qobject_cast<QStandardItemModel*>(m_from->model());
    QString group;
    const auto add = [&](const AddOnStart& start) {
        if (toQString(start.id) == toQString(m_place) && !(m_rev && std::ranges::contains(m_rev->own(), start.id, &AddOnStart::id)))
            return;
        if (m_from->findData(toQString(start.id)) >= 0)
            return;
        if (const QString name = toQString(start.group); name != group) {
            group = name;
            auto* title = new QStandardItem(name);
            title->setFlags(Qt::NoItemFlags);
            QFont bold = title->font();
            bold.setBold(true);
            title->setFont(bold);
            model->appendRow(title);
        }
        m_from->addItem(toQString(start.name), toQString(start.id));
    };
    if (m_rev)
        for (const AddOnStart& start : m_rev->own())
            add(start);
    for (const std::vector<AddOnStart>* starts : {&m_added, &m_starts})
        for (const AddOnStart& start : *starts)
            add(start);
    m_from->setCurrentIndex(chosen.isEmpty() ? -1 : m_from->findData(chosen));
    m_from->lineEdit()->setPlaceholderText(tr("A car, an add-on or a recording"));
}

void SoundPanel::loadSources()
{
    if (m_listed == m_install)
        return;
    m_listed = m_install;
    m_starts.clear();
    inBackground(this, [tools = m_tools, install = m_install] { return tools->starts(install); }, [this, install = m_install](Result<std::vector<AddOnStart>> starts) {
        if (install != m_install)
            return;
        if (starts)
            m_starts = std::move(*starts);
        else
            m_listed.clear();
        fillSources();
    });
}

void SoundPanel::addSource(const QString& name, const std::string& id)
{
    if (!std::ranges::contains(m_added, id, &AddOnStart::id))
        m_added.push_back({id, name.toStdString(), tr("From somewhere else").toStdString()});
    fillSources();
    m_from->setCurrentIndex(m_from->findData(toQString(id)));
    takeSource();
}

void SoundPanel::chooseFolder()
{
    QSettings settings;
    const QString folder = QFileDialog::getExistingDirectory(this, tr("Made of an Add-on"), settings.value("paths/lastFolderDir").toString());
    if (folder.isEmpty())
        return;
    settings.setValue("paths/lastFolderDir", folder);
    addSource(QFileInfo(folder).fileName(), folder.toStdString());
}

void SoundPanel::chooseArchive()
{
    if (!m_tools)
        return;
    QSettings settings;
    const QString file = QFileDialog::getOpenFileName(this, tr("Made of an Add-on"), settings.value("paths/lastArchiveDir").toString(),
                                                      tr("Add-ons (*.%1)").arg(toQString(m_tools->packedExtension())));
    if (file.isEmpty())
        return;
    settings.setValue("paths/lastArchiveDir", QFileInfo(file).absolutePath());
    addSource(QFileInfo(file).fileName(), file.toStdString());
}

void SoundPanel::chooseSound()
{
    QSettings settings;
    const QString file = QFileDialog::getOpenFileName(this, tr("Made of a Recording"), settings.value("paths/lastSoundDir").toString(), tr("Sounds (*.wav)"));
    if (file.isEmpty())
        return;
    settings.setValue("paths/lastSoundDir", QFileInfo(file).absolutePath());
    addSource(QFileInfo(file).fileName(), file.toStdString());
}

std::string SoundPanel::source() const { return m_from->currentData(kIdRole).toString().toStdString(); }

void SoundPanel::takeSource()
{
    const std::string id = source();
    if (id.empty())
        return;
    // An engine of its own gets revved. The cars of the game and other add-ons have a finished sound, and a recording is one.
    const bool isOwnEngine = id == toQString(m_place).toStdString();
    fillStyles(id, isOwnEngine ? RevStyle::Once : isAddOn(id) ? RevStyle::AsIs : RevStyle::Recorded);
    make(/*isPlayed=*/!isOwnEngine);
}

void SoundPanel::fillStyles(const std::string& id, RevStyle chosen)
{
    const QSignalBlocker quiet(m_style);
    m_style->clear();
    const auto add = [this](RevStyle style, const QString& name) { m_style->addItem(name, static_cast<int>(style)); };
    if (!isRecording(id)) {
        add(RevStyle::Recorded, tr("Recording of the game"));
        add(RevStyle::Once, tr("One rev"));
        add(RevStyle::Twice, tr("Two revs"));
        add(RevStyle::Full, tr("Full throttle"));
    }
    if (isAddOn(id))
        add(RevStyle::AsIs, tr("As it is"));
    m_style->setCurrentIndex(std::max(m_style->findData(static_cast<int>(chosen)), 0));
    m_style->setEnabled(m_style->count() > 1);
}

RevStyle SoundPanel::style() const { return static_cast<RevStyle>(m_style->currentData().toInt()); }

void SoundPanel::make(bool isPlayed)
{
    const std::string from = source();
    if (!m_rev || from.empty())
        return;
    m_player->stop();
    m_isBusy = true;
    say(tr("Making the sound…"));
    inBackground(this, [tools = m_tools, install = m_install, from, style = style()] { return tools->revOf(install, from, style); },
                 [this, isPlayed, round = ++m_round](Result<AudioClip> made) {
                     if (round != m_round)
                         return;
                     m_isBusy = false;
                     m_new->setClip(made ? std::move(*made) : AudioClip());
                     say(made ? QString() : toQString(made.error().message));
                     if (made && isPlayed)
                         toggle(m_new);
                 });
}

void SoundPanel::save()
{
    if (!m_rev || m_isBusy || m_new->clip().samples.empty())
        return;
    m_isBusy = true;
    say(tr("Putting it into the add-on…"));
    inBackground(this, [rev = m_rev, sound = m_new->clip()] { return rev->save(sound); }, [this, rev = m_rev, round = ++m_round](Result<void> done) {
        if (rev == m_rev)
            m_now->setClip(rev->now());
        if (round == m_round) {
            m_isBusy = false;
            say({});
        }
        if (done)
            emit saved();
        else
            QMessageBox::warning(this, window()->windowTitle(), toQString(done.error().message));
    });
}

void SoundPanel::toggle(SoundLine* line)
{
    const bool wasThis = m_playing == line;
    m_player->stop();
    if (wasThis || line->clip().samples.empty())
        return;
    m_player->setClip(line->clip());
    m_player->play();
    if (!m_player->isPlaying())
        return;
    m_playing = line;
    m_timer->start();
}

void SoundPanel::say(const QString& text)
{
    m_state->setText(text);
    m_replace->setEnabled(m_rev && !m_isBusy && !m_new->clip().samples.empty());
}

} // namespace viewer::app
