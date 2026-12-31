#include "SoundBankView.hpp"

#include "../BusyOverlay.hpp"
#include "../Icons.hpp"
#include "../ImportExportDialogs.hpp"
#include "../Media.hpp"
#include "../QtConvert.hpp"
#include "../SeekSlider.hpp"
#include "../SettingsDialog.hpp"
#include "../Steady.hpp"

#include "viewer/core/RandomAccessFile.hpp"
#include "viewer/core/Vfs.hpp"

#include <QAudioFormat>
#include <QAudioSink>
#include <QCheckBox>
#include <QDir>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLocale>
#include <QMediaDevices>
#include <QMenu>
#include <QPromise>
#include <QScrollBar>
#include <QSettings>
#include <QShortcut>
#include <QSlider>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>

#include <cstring>
#include <utility>

namespace viewer::app {

namespace {

/// Converts interleaved 16-bit audio to another rate / channel count (linear
/// interpolation), for output devices that don't accept the clip's own format.
QByteArray convertPcm(const std::vector<std::int16_t>& in, int inRate, int inChannels, int outRate, int outChannels)
{
    const std::size_t inFrames = in.size() / static_cast<std::size_t>(std::max(1, inChannels));
    const auto outFrames = static_cast<std::size_t>(static_cast<double>(inFrames) * outRate / std::max(1, inRate));
    QByteArray out(static_cast<qsizetype>(outFrames * static_cast<std::size_t>(outChannels) * 2), Qt::Uninitialized);
    auto* dst = reinterpret_cast<std::int16_t*>(out.data());
    auto sample = [&](std::size_t frame, int channel) {
        frame = std::min(frame, inFrames - 1);
        if (outChannels < inChannels) { // down-mix: average the input channels
            int sum = 0;
            for (int c = 0; c < inChannels; ++c)
                sum += in[frame * static_cast<std::size_t>(inChannels) + static_cast<std::size_t>(c)];
            return static_cast<float>(sum) / static_cast<float>(inChannels);
        }
        return static_cast<float>(in[frame * static_cast<std::size_t>(inChannels)
                                     + static_cast<std::size_t>(std::min(channel, inChannels - 1))]);
    };
    for (std::size_t f = 0; f < outFrames && inFrames > 0; ++f) {
        const double pos = static_cast<double>(f) * inRate / outRate;
        const auto i = static_cast<std::size_t>(pos);
        const auto t = static_cast<float>(pos - static_cast<double>(i));
        for (int c = 0; c < outChannels; ++c) {
            const float v = sample(i, c) * (1.0f - t) + sample(i + 1, c) * t;
            *dst++ = static_cast<std::int16_t>(std::clamp(v, -32768.0f, 32767.0f));
        }
    }
    return out;
}

enum Column { NameColumn, LengthColumn, ChannelsColumn, RateColumn, FormatColumn, LoopColumn, PlayersColumn };

/// For a name that stands out: readable on a light and on a dark background.
QColor yellow(const QPalette& palette)
{
    return palette.color(QPalette::Base).lightness() < 128 ? QColor(0xFF, 0xD0, 0x4A) : QColor(0x8F, 0x5F, 0x00);
}

QString timeText(double seconds)
{
    const int s = static_cast<int>(seconds + 0.5);
    return QStringLiteral("%1:%2").arg(s / 60).arg(s % 60, 2, 10, QLatin1Char('0'));
}

} // namespace

// ---- AudioPlayer -------------------------------------------------------------------------

AudioPlayer::AudioPlayer(QObject* parent) : QObject(parent) {}

AudioPlayer::~AudioPlayer()
{
    stop();
}

void AudioPlayer::setClip(const AudioClip& clip)
{
    stop();
    m_rate = clip.sampleRate;
    m_channels = clip.channels;
    m_pcm = QByteArray(reinterpret_cast<const char*>(clip.samples.data()),
                       static_cast<qsizetype>(clip.samples.size() * sizeof(std::int16_t)));
    // Not every output device takes every rate (game audio is often 22 or 32 kHz
    // mono): convert to what the device prefers instead of letting it garble.
    QAudioFormat format;
    format.setSampleRate(static_cast<int>(m_rate));
    format.setChannelCount(m_channels);
    format.setSampleFormat(QAudioFormat::Int16);
    // (Asking for the device loads all of Qt's media support, up to a second: not for an empty clip.)
    const QAudioDevice device = clip.samples.empty() ? QAudioDevice() : QMediaDevices::defaultAudioOutput();
    if (!device.isNull() && m_channels > 0 && !device.isFormatSupported(format)) {
        const QAudioFormat preferred = device.preferredFormat();
        const int rate = preferred.sampleRate() > 0 ? preferred.sampleRate() : 48000;
        const int channels = std::clamp(preferred.channelCount(), 1, 2);
        m_pcm = convertPcm(clip.samples, static_cast<int>(m_rate), m_channels, rate, channels);
        m_rate = static_cast<std::uint32_t>(rate);
        m_channels = static_cast<std::uint16_t>(channels);
    }
    m_bytesPerSecond = static_cast<int>(m_rate * m_channels * 2);
    m_duration = clip.seconds();
    m_startByte = 0;
}

void AudioPlayer::releaseSink()
{
    // deleteLater: this can run inside the sink's own stateChanged signal (looping).
    if (m_sink) {
        m_sink->disconnect(this);
        m_sink->stop();
        m_sink->deleteLater();
        m_sink = nullptr;
    }
    if (m_device) {
        m_device->deleteLater(); // after the sink (deleted first, queued first)
        m_device = nullptr;
    }
}

void AudioPlayer::startAt(qint64 byteOffset)
{
    releaseSink();
    QAudioFormat format;
    format.setSampleRate(static_cast<int>(m_rate));
    format.setChannelCount(m_channels);
    format.setSampleFormat(QAudioFormat::Int16);
    const QAudioDevice device = QMediaDevices::defaultAudioOutput();
    if (device.isNull()) {
        emit error(tr("No audio output device found."));
        return;
    }
    m_sink = new QAudioSink(device, format, this);
    connect(m_sink, &QAudioSink::stateChanged, this, &AudioPlayer::onSinkState);
    // A fresh buffer for every start: the audio output reads it on its own
    // thread, so it is never shared with (or seeked under) an earlier output.
    m_device = new QBuffer(this);
    m_device->setData(m_pcm);
    m_device->open(QIODevice::ReadOnly);
    const int frameBytes = m_channels * 2;
    m_startByte = std::clamp<qint64>(byteOffset - byteOffset % std::max(1, frameBytes), 0, m_pcm.size());
    m_device->seek(m_startByte);
    m_sink->start(m_device);
    m_playing = true;
    emit stateChanged(true);
}

void AudioPlayer::onSinkState()
{
    if (!m_sink)
        return;
    if (m_sink->state() == QAudio::IdleState && m_device && m_device->atEnd()) { // reached the end
        if (m_loop) {
            startAt(0);
            return;
        }
        stop();
        m_startByte = 0;
    } else if (m_sink->state() == QAudio::StoppedState && m_sink->error() != QAudio::NoError) {
        emit error(tr("Audio playback failed (error %1).").arg(static_cast<int>(m_sink->error())));
        stop();
    }
}

void AudioPlayer::play()
{
    if (m_pcm.isEmpty())
        return;
    if (m_sink && m_sink->state() == QAudio::SuspendedState) {
        m_sink->resume();
        m_playing = true;
        emit stateChanged(true);
        return;
    }
    startAt(m_startByte >= m_pcm.size() ? 0 : m_startByte);
}

void AudioPlayer::pause()
{
    if (m_sink && m_playing) {
        m_sink->suspend();
        m_playing = false;
        emit stateChanged(false);
    }
}

void AudioPlayer::stop()
{
    releaseSink();
    const bool was = m_playing;
    m_playing = false;
    m_startByte = 0;
    if (was)
        emit stateChanged(false);
}

void AudioPlayer::seek(double seconds)
{
    const auto byte = static_cast<qint64>(seconds * m_bytesPerSecond);
    if (m_playing) {
        startAt(byte);
        return;
    }
    releaseSink(); // (a paused one would go on where it was)
    m_startByte = byte - byte % std::max(1, m_channels * 2);
}

double AudioPlayer::position() const
{
    if (!m_bytesPerSecond)
        return 0;
    double seconds = static_cast<double>(m_startByte) / m_bytesPerSecond;
    if (m_sink)
        seconds += static_cast<double>(m_sink->processedUSecs()) / 1e6;
    return std::min(seconds, m_duration);
}

// ---- SoundBankView -----------------------------------------------------------------------

SoundBankView::SoundBankView(QWidget* parent)
    : QWidget(parent), m_player(new AudioPlayer(this)), m_decode(new QFutureWatcher<Result<AudioClip>>(this)),
      m_export(new JobWatcher<QString>(this)), m_info(new QLabel(this)), m_list(new QTreeWidget(this)),
      m_play(new QToolButton(this)), m_stop(new QToolButton(this)), m_position(new SeekSlider(this)),
      m_time(new QLabel(this)), m_loop(new QCheckBox(tr("Loop"), this)), m_exportButton(new QToolButton(this)),
      m_replaceButton(new QToolButton(this)), m_timer(new QTimer(this)), m_busy(new BusyOverlay(m_list, BusyOverlay::Kind::Popup))
{
    m_info->setTextInteractionFlags(Qt::TextSelectableByMouse);

    m_list->setHeaderLabels({tr("Sound"), tr("Length"), tr("Channels"), tr("Rate"), tr("Format"), tr("Loop"), tr("Played by")});
    m_list->setColumnHidden(PlayersColumn, true); // only there when something is known of them
    m_list->setRootIsDecorated(false);
    m_list->setUniformRowHeights(true);
    m_list->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_list->setAllColumnsShowFocus(true);
    m_list->setSortingEnabled(true);
    m_list->sortByColumn(-1, Qt::AscendingOrder); // bank order until the user sorts
    m_list->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_list->header()->setStretchLastSection(false);
    connect(m_list, &QTreeWidget::itemActivated, this, &SoundBankView::playSelected);
    m_list->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_list, &QWidget::customContextMenuRequested, this, &SoundBankView::showContextMenu);

    using TI = QIcon::ThemeIcon;
    m_play->setIcon(icons::theme(TI::MediaPlaybackStart, QStyle::SP_MediaPlay));
    m_play->setToolTip(tr("Play / pause (double-click a sound to play it)"));
    m_stop->setIcon(icons::theme(TI::MediaPlaybackStop, QStyle::SP_MediaStop));
    m_stop->setToolTip(tr("Stop"));
    m_exportButton->setIcon(icons::theme(TI::DocumentSaveAs, QStyle::SP_DialogSaveButton));
    m_exportButton->setText(tr("Export as WAV…"));
    m_exportButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_exportButton->setToolTip(tr("Save the selected sounds as .wav files (Ctrl+A selects all of them)"));
    m_replaceButton->setIcon(icons::theme(TI::DocumentRevert, QStyle::SP_BrowserReload));
    m_replaceButton->setText(tr("Replace Sound…"));
    m_replaceButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_replaceButton->setToolTip(tr("Replace the selected sound with a song or sound of your own (.mp3, .wav, .flac…)"));
    m_replaceButton->hide();
    for (QToolButton* b : {m_play, m_stop, m_exportButton, m_replaceButton})
        b->setAutoRaise(true);
    m_loop->setToolTip(tr("Repeat the sound (Blur marks looping sounds in the Loop column)"));
    m_position->setRange(0, 1000);
    m_position->setEnabled(false);
    setSteadyText(m_time, timeText(0) + QStringLiteral(" / ") + timeText(0));

    auto* top = new QHBoxLayout;
    top->setContentsMargins(8, 4, 8, 4);
    top->setSpacing(6);
    top->addWidget(m_info, 1);
    top->addWidget(m_exportButton);
    top->addWidget(m_replaceButton);

    auto* controls = new QHBoxLayout;
    controls->setContentsMargins(8, 4, 8, 6);
    controls->setSpacing(6);
    controls->addWidget(m_play);
    controls->addWidget(m_stop);
    controls->addWidget(m_position, 1);
    controls->addWidget(m_time);
    controls->addWidget(m_loop);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addLayout(top);
    layout->addWidget(m_list, 1);
    layout->addLayout(controls);

    connect(m_play, &QToolButton::clicked, this, [this] {
        if (m_player->isPlaying())
            m_player->pause();
        else if (m_playingIndex >= 0 && m_playingIndex == currentSound())
            m_player->play();
        else
            playSelected();
    });
    connect(m_stop, &QToolButton::clicked, this, [this] {
        if (std::exchange(m_pendingIndex, -1) >= 0) // still being decoded
            m_info->setText(m_summary);
        updateBusy();
        m_player->stop();
    });
    connect(m_loop, &QCheckBox::toggled, m_player, &AudioPlayer::setLooping);
    connect(m_position, &SeekSlider::sought, this, [this](int place) {
        m_player->seek(m_player->duration() * place / 1000.0);
        updateTime();
    });
    connect(m_player, &AudioPlayer::stateChanged, this, [this](bool playing) {
        m_play->setIcon(icons::theme(playing ? QIcon::ThemeIcon::MediaPlaybackPause
                                             : QIcon::ThemeIcon::MediaPlaybackStart,
                                     playing ? QStyle::SP_MediaPause : QStyle::SP_MediaPlay));
        playing ? m_timer->start() : m_timer->stop();
        updateTime();
        if (const QString said = tr("Playing %1").arg(m_playingName); playing || m_info->text() == said)
            m_info->setText(playing ? said : m_summary);
    });
    connect(m_player, &AudioPlayer::error, this, [this](const QString& message) { m_info->setText(message); });
    m_timer->setInterval(50);
    connect(m_timer, &QTimer::timeout, this, &SoundBankView::updateTime);

    connect(m_decode, &QFutureWatcher<Result<AudioClip>>::finished, this, [this] {
        if (m_decode->future().resultCount() == 0)
            return;
        if (m_pendingIndex < 0) // stopped, or it was of another bank
            return;
        if (m_pendingIndex != m_decodingIndex) {
            decodePending();
            return;
        }
        const auto result = m_decode->result();
        const int index = std::exchange(m_pendingIndex, -1);
        updateBusy();
        if (!result) {
            m_info->setText(tr("Could not decode: %1").arg(toQString(result.error().message)));
            return;
        }
        m_playingIndex = index;
        m_playingName = m_pendingName;
        m_player->setClip(*result);
        m_player->setLooping(m_loop->isChecked());
        m_position->setEnabled(true);
        m_player->play();
    });
    connect(m_export, &QFutureWatcher<QString>::progressValueChanged, this, &SoundBankView::updateBusy);
    connect(m_export, &QFutureWatcher<QString>::finished, this, [this] {
        updateBusy();
        m_exportButton->setEnabled(true);
        if (m_export->future().resultCount())
            m_info->setText(m_export->result());
    });
    connect(m_exportButton, &QToolButton::clicked, this, &SoundBankView::exportSounds);
    connect(m_replaceButton, &QToolButton::clicked, this, [this] { request(SoundAction::Replace); });
    connect(m_list, &QTreeWidget::itemSelectionChanged, this, &SoundBankView::updateButtons);
    for (const auto& [key, action] : {std::pair(Qt::Key_F2, SoundAction::Rename), std::pair(Qt::Key_Delete, SoundAction::Remove)})
        connect(new QShortcut(QKeySequence(key), m_list, nullptr, nullptr, Qt::WidgetShortcut), &QShortcut::activated, this,
                [this, action] { request(action); });
}

QList<int> SoundBankView::selectedSounds() const
{
    QList<int> sounds;
    for (const QTreeWidgetItem* item : m_list->selectedItems())
        sounds << item->data(NameColumn, Qt::UserRole).toInt();
    std::ranges::sort(sounds);
    return sounds;
}

bool SoundBankView::canDo(SoundAction action) const
{
    const QList<int> sounds = selectedSounds();
    if (!m_contents || sounds.isEmpty())
        return false;
    switch (action) {
    case SoundAction::Replace: return m_contents->canReplace && sounds.size() == 1;
    case SoundAction::Rename: return m_contents->canChange && sounds.size() == 1;
    case SoundAction::Remove: return m_contents->canChange && sounds.size() < m_list->topLevelItemCount();
    case SoundAction::Use:
        return m_contents->canChange && std::ranges::all_of(sounds, [this](int sound) { return m_contents->isUnused(static_cast<std::size_t>(sound)); });
    }
    return false;
}

bool SoundBankView::isOpen(SoundAction action) const
{
    const auto count = selectedSounds().size();
    return m_contents && !m_arePlayersKnown && (action == SoundAction::Rename ? count == 1 : action == SoundAction::Remove && count > 0);
}

void SoundBankView::request(SoundAction action)
{
    if (canDo(action)) {
        emit actionRequested(action, selectedSounds());
    } else if (isOpen(action)) {
        m_wish = {action, selectedSounds()};
        m_info->setText(tr("Looking for what plays it…"));
    }
}

void SoundBankView::updateButtons()
{
    m_replaceButton->setVisible(m_contents && m_contents->canReplace);
    m_replaceButton->setEnabled(canDo(SoundAction::Replace));
    m_exportButton->setText(exportText(static_cast<int>(m_list->selectedItems().size()), m_list->topLevelItemCount()));
}

QString SoundBankView::exportText(int selected, int all)
{
    return all < 2                              ? tr("Export as WAV…")
           : selected == 0 || selected == all ? tr("Export All %1 as WAV…").arg(all)
                                              : tr("Export %1 of %2 as WAV…").arg(selected).arg(all);
}

void SoundBankView::showContextMenu(const QPoint& pos)
{
    QTreeWidgetItem* item = m_list->itemAt(pos);
    if (!m_bank || !item)
        return;
    if (!item->isSelected())
        m_list->setCurrentItem(item);
    using TI = QIcon::ThemeIcon;
    QMenu menu(this);
    QAction* play = menu.addAction(icons::theme(TI::MediaPlaybackStart, QStyle::SP_MediaPlay), tr("&Play"));
    connect(play, &QAction::triggered, this, &SoundBankView::playSelected);
    menu.setDefaultAction(play);
    menu.addSeparator();
    const int selected = static_cast<int>(m_list->selectedItems().size());
    QAction* exportWav = menu.addAction(icons::theme(TI::DocumentSaveAs, QStyle::SP_DialogSaveButton),
                                        tr("&Export %n Sound(s) as WAV…", nullptr, selected));
    connect(exportWav, &QAction::triggered, this, &SoundBankView::exportSounds);
    const auto add = [&](SoundAction action, const QIcon& icon, const QString& text, const QKeySequence& key = {}) {
        QAction* entry = menu.addAction(icon, text);
        entry->setShortcut(key);
        entry->setEnabled(canDo(action) || isOpen(action));
        connect(entry, &QAction::triggered, this, [this, action] { request(action); });
    };
    if (m_contents->canReplace)
        add(SoundAction::Replace, icons::theme(TI::DocumentRevert, QStyle::SP_BrowserReload), tr("&Replace…"));
    if (m_contents->canChange || !m_arePlayersKnown) {
        if (canDo(SoundAction::Use))
            add(SoundAction::Use, icons::theme(TI::MediaPlaybackStart, QStyle::SP_MediaPlay), tr("&Use in Game…"));
        menu.addSeparator();
        add(SoundAction::Rename, icons::theme(TI::EditSelectAll, QStyle::SP_FileDialogDetailedView), tr("Rena&me…"), QKeySequence(Qt::Key_F2));
        add(SoundAction::Remove, icons::theme(TI::EditDelete, QStyle::SP_TrashIcon), tr("&Delete…"), QKeySequence(Qt::Key_Delete));
    }
    menu.exec(m_list->viewport()->mapToGlobal(pos));
}

SoundBankView::~SoundBankView()
{
    m_player->stop(); // (what is being read or exported is finished without it)
}

void SoundBankView::addSound(std::size_t index)
{
    const SoundInfo& s = m_bank->sounds()[index];
    auto* item = new QTreeWidgetItem(m_list);
    item->setText(NameColumn, toQString(s.name));
    item->setData(NameColumn, Qt::UserRole, static_cast<int>(index));
    item->setText(LengthColumn, timeText(s.seconds()));
    item->setData(LengthColumn, Qt::UserRole, s.seconds());
    item->setText(ChannelsColumn, s.channels == 1 ? tr("Mono") : s.channels == 2 ? tr("Stereo") : QString::number(s.channels));
    item->setText(RateColumn, QStringLiteral("%1 Hz").arg(s.sampleRate));
    item->setText(FormatColumn, toQString(s.codec));
    item->setText(LoopColumn, s.looped ? tr("Yes") : QString());
    item->setIcon(NameColumn, icons::forCategory(FileCategory::Audio));
}

void SoundBankView::showPlayers(QTreeWidgetItem* item, std::size_t index)
{
    // The same one can be in several versions of the game: it counts once.
    QMap<QString, QStringList> places;
    QString first;
    for (const SoundPlayers::Player* player : m_contents->playersOf(index)) {
        const QString file = toQString(player->file);
        const QString who = tr("%1 in %2").arg(toQString(player->name), file.mid(file.lastIndexOf(QLatin1Char('/')) + 1));
        if (first.isEmpty())
            first = toQString(player->name);
        const std::filesystem::path around = player->place.parent_path().filename();
        places[who] << QDir::toNativeSeparators(toQString(around / player->place.filename()));
    }
    if (!places.isEmpty()) {
        item->setText(PlayersColumn, places.size() > 1 ? tr("%1 and %n more", nullptr, static_cast<int>(places.size()) - 1).arg(first) : first);
        QStringList lines;
        for (const auto& [who, where] : places.asKeyValueRange())
            lines << QStringLiteral("%1  (%2)").arg(who, where.join(QStringLiteral(", ")));
        constexpr int kMost = 15;
        if (lines.size() > kMost)
            lines = lines.mid(0, kMost) << QStringLiteral("…");
        item->setToolTip(PlayersColumn, lines.join(QLatin1Char('\n')));
        return;
    }
    const QString why = tr("Nothing in the game plays this sound yet");
    item->setForeground(NameColumn, yellow(palette()));
    item->setBackground(NameColumn, QColor(255, 200, 0, 40));
    item->setToolTip(NameColumn, why);
    if (!m_contents->canChange) {
        item->setText(PlayersColumn, tr("Nothing yet"));
        return;
    }
    auto* use = new QToolButton(m_list);
    use->setText(tr("Use in Game…"));
    use->setToolTip(why + QStringLiteral(". ") + tr("Click to say what it is for."));
    connect(use, &QToolButton::clicked, this, [this, item] {
        if (!item->isSelected())
            m_list->setCurrentItem(item);
        if (canDo(SoundAction::Use))
            request(SoundAction::Use);
        else
            emit actionRequested(SoundAction::Use, {item->data(NameColumn, Qt::UserRole).toInt()});
    });
    m_list->setItemWidget(item, PlayersColumn, use);
}

void SoundBankView::setBank(std::shared_ptr<const BankContents> contents, std::shared_ptr<Session> session)
{
    clear();
    if (!contents || !contents->bank)
        return;
    m_contents = std::move(contents);
    m_bank = m_contents->bank;
    m_session = std::move(session);
    double total = 0;
    const auto sounds = m_bank->sounds();
    m_list->setSortingEnabled(false);
    for (std::size_t i = 0; i < sounds.size(); ++i) {
        addSound(i);
        total += sounds[i].seconds();
    }
    m_list->setColumnHidden(PlayersColumn, true);
    m_list->setSortingEnabled(true);
    for (int c = 1; c < m_list->columnCount(); ++c)
        m_list->resizeColumnToContents(c);
    m_summary = tr("%1  ·  %n sound(s)  ·  %2 in total", nullptr, static_cast<int>(sounds.size())).arg(toQString(m_bank->formatName()), timeText(total));
    m_info->setText(m_summary);
    const int all = static_cast<int>(sounds.size());
    makeRoomFor(m_exportButton, {exportText(0, all), exportText(std::max(all - 1, 1), all)}); // (it stays where it is while sounds are selected)
    goBack();
    updateButtons();
    static_cast<void>(QtConcurrent::run(media::load)); // one of them is going to be played, most likely
}

void SoundBankView::goBack()
{
    const int count = m_list->topLevelItemCount();
    QTreeWidgetItem* current = m_list->topLevelItem(0);
    QTreeWidgetItem* fresh = nullptr;
    int known = 0;
    for (int row = 0; row < count; ++row) {
        QTreeWidgetItem* item = m_list->topLevelItem(row);
        const QString name = item->text(NameColumn);
        if (name == m_before.current)
            current = item;
        if (m_before.names.contains(name))
            ++known;
        else if (!fresh)
            fresh = item;
    }
    const bool isSameBank = 2 * known > count;
    if (isSameBank && fresh) {
        m_list->setCurrentItem(fresh);
        m_list->scrollToItem(fresh, QAbstractItemView::PositionAtCenter);
    } else if (current) {
        m_list->setCurrentItem(isSameBank ? current : m_list->topLevelItem(0));
        m_list->verticalScrollBar()->setValue(isSameBank ? m_before.place : 0);
    }
}

void SoundBankView::setPlayers(std::shared_ptr<const BankContents> contents)
{
    if (!contents || contents->bank != m_bank)
        return;
    m_contents = std::move(contents);
    m_arePlayersKnown = true;
    updateButtons();
    if (const std::optional<Wish> wish = std::exchange(m_wish, std::nullopt)) {
        m_info->setText(m_summary);
        QTimer::singleShot(0, this, [this, wish = *wish] { // (it opens a dialog)
            if (wish.sounds == selectedSounds())
                request(wish.action);
        });
    }
    if (!m_contents->played)
        return;
    int unused = 0;
    m_list->setSortingEnabled(false); // (the rows stay where they are while their texts change)
    for (int row = 0; row < m_list->topLevelItemCount(); ++row) {
        QTreeWidgetItem* item = m_list->topLevelItem(row);
        const auto index = static_cast<std::size_t>(item->data(NameColumn, Qt::UserRole).toInt());
        showPlayers(item, index);
        unused += m_contents->isUnused(index);
    }
    m_list->setSortingEnabled(true);
    m_list->setColumnHidden(PlayersColumn, false);
    m_list->resizeColumnToContents(PlayersColumn);
    if (unused > 0) {
        const bool isShown = m_info->text() == m_summary;
        m_summary += QStringLiteral("  ·  ") + tr("%n not used by the game yet", nullptr, unused);
        if (isShown)
            m_info->setText(m_summary);
    }
}

void SoundBankView::clear()
{
    m_player->stop();
    m_player->setClip({});
    m_decode->setFuture({}); // whatever comes of the last bank, nobody wants it any more
    if (const QTreeWidgetItem* item = m_list->currentItem()) {
        m_before = {{}, item->text(NameColumn), m_list->verticalScrollBar()->value()};
        for (int row = 0; row < m_list->topLevelItemCount(); ++row)
            m_before.names << m_list->topLevelItem(row)->text(NameColumn);
    }
    m_list->clear();
    m_info->clear();
    m_contents.reset();
    m_arePlayersKnown = false;
    m_wish.reset();
    m_bank.reset();
    m_session.reset();
    m_playingIndex = m_pendingIndex = m_decodingIndex = -1;
    updateBusy();
    m_position->setValue(0);
    m_position->setEnabled(false);
    updateTime();
}

int SoundBankView::currentSound() const
{
    const QTreeWidgetItem* item = m_list->currentItem();
    return item ? item->data(0, Qt::UserRole).toInt() : -1;
}

void SoundBankView::playSelected()
{
    const int index = currentSound();
    if (!m_bank || index < 0)
        return;
    m_player->stop();
    m_pendingIndex = index;
    m_pendingName = m_list->currentItem()->text(0);
    m_info->setText(tr("Decoding %1…").arg(m_pendingName));
    updateBusy();
    if (!m_decode->isRunning()) // (it comes after the one that is)
        decodePending();
}

void SoundBankView::decodePending()
{
    m_decodingIndex = m_pendingIndex;
    m_decode->setFuture(QtConcurrent::run([bank = m_bank, session = m_session, reading = m_session->reading, index = m_decodingIndex] {
        media::load();
        return bank->decode(static_cast<std::size_t>(index));
    }));
}

void SoundBankView::updateBusy()
{
    if (m_pendingIndex >= 0)
        m_busy->start(tr("Loading %1…").arg(m_pendingName));
    else if (m_export->isRunning())
        m_busy->start(tr("Exporting sound %1 of %2…").arg(std::min(m_export->progressValue() + 1, m_export->progressMaximum())).arg(m_export->progressMaximum()));
    else
        m_busy->stop();
}

void SoundBankView::updateTime()
{
    const double pos = m_player->position();
    const double len = m_player->duration();
    setSteadyText(m_time, timeText(pos) + QStringLiteral(" / ") + timeText(len));
    if (!m_position->isSliderDown())
        m_position->setValue(len > 0 ? static_cast<int>(1000.0 * pos / len) : 0);
}

void SoundBankView::exportSounds()
{
    if (!m_bank || m_export->isRunning())
        return;
    std::vector<int> indices;
    for (const QTreeWidgetItem* item : m_list->selectedItems())
        indices.push_back(item->data(0, Qt::UserRole).toInt());
    if (indices.empty())
        for (int i = 0; i < static_cast<int>(m_bank->sounds().size()); ++i)
            indices.push_back(i);

    const auto bank = m_bank;
    const QString dir = QFileDialog::getExistingDirectory(this, tr("Export %n sound(s) as WAV to", nullptr, static_cast<int>(indices.size())),
                                                          AppSettings::startFolder());
    if (dir.isEmpty() || bank != m_bank) // (a dialog was open: the file may have changed)
        return;
    QSettings().setValue("paths/lastExtractDir", dir);
    // The same names Export/Import use, so edited files can be imported back.
    const auto names = audio::soundFileNames(m_bank->sounds());
    const auto fileOf = [folder = toPath(dir), names](int index) { return folder / toPath(toQString(names[static_cast<std::size_t>(index)] + ".wav")); };
    std::error_code ec;
    const auto isThere = [&](int index) { return std::filesystem::exists(fileOf(index), ec); };
    QStringList there;
    for (const int index : indices)
        if (isThere(index))
            there << toQString(fileOf(index).filename());
    if (!there.isEmpty()) {
        const Existing wanted = askAboutExisting(this, tr("Export"), toPath(dir), there, static_cast<int>(indices.size()) - static_cast<int>(there.size()));
        if (wanted == Existing::Cancel || bank != m_bank)
            return;
        if (wanted == Existing::Skip)
            std::erase_if(indices, isThere);
    }
    m_exportButton->setEnabled(false);
    m_info->setText(tr("Exporting %n sound(s)…", nullptr, static_cast<int>(indices.size())));
    m_export->setFuture(QtConcurrent::run([bank = m_bank, session = m_session, reading = m_session->reading, indices, fileOf,
                                           target = toPath(dir)](QPromise<QString>& promise) {
        promise.setProgressRange(0, static_cast<int>(indices.size()));
        int written = 0, done = 0;
        QStringList errors;
        for (const int i : indices) {
            promise.setProgressValue(done++);
            auto clip = bank->decode(static_cast<std::size_t>(i));
            if (!clip) {
                errors << toQString(clip.error().message);
                continue;
            }
            if (auto ok = writeFile(fileOf(i), audio::encodeWav(*clip)); ok)
                ++written;
            else
                errors << toQString(ok.error().message);
        }
        QString text = QObject::tr("Exported %n sound(s) to %1", nullptr, written)
                           .arg(QDir::toNativeSeparators(toQString(target)));
        if (!errors.isEmpty())
            text += QObject::tr("  ·  %n failed: ", nullptr, static_cast<int>(errors.size())) + errors.front();
        promise.addResult(text);
    }));
    updateBusy();
}

} // namespace viewer::app
