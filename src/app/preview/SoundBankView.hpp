#pragma once

#include "../Background.hpp"
#include "../Session.hpp"
#include "../SoundBanks.hpp"

#include "viewer/core/Audio.hpp"

#include <QBuffer>
#include <QByteArray>
#include <QFutureWatcher>
#include <QList>
#include <QWidget>

#include <memory>
#include <optional>

class QAudioSink;
class QCheckBox;
class QLabel;
class QTimer;
class QToolButton;
class QTreeWidget;
class QTreeWidgetItem;

namespace viewer::app {

class BusyOverlay;
class SeekSlider;

/// Plays one decoded clip through the default audio output (Qt Multimedia).
class AudioPlayer : public QObject {
    Q_OBJECT
public:
    explicit AudioPlayer(QObject* parent = nullptr);
    ~AudioPlayer() override;

    void setClip(const AudioClip& clip);
    void play();
    void pause();
    void stop();
    void seek(double seconds);
    void setLooping(bool on) { m_loop = on; }

    [[nodiscard]] bool isPlaying() const noexcept { return m_playing; }
    [[nodiscard]] double position() const;
    [[nodiscard]] double duration() const noexcept { return m_duration; }

signals:
    void stateChanged(bool playing);
    /// Device problems (no output device, unsupported format...).
    void error(const QString& message);

private:
    void startAt(qint64 byteOffset);
    /// Stops and deletes the output and the buffer it was reading.
    void releaseSink();
    void onSinkState();

    QAudioSink* m_sink = nullptr;
    QByteArray m_pcm;
    QBuffer* m_device = nullptr; ///< Read by m_sink only; a new one for every start.
    qint64 m_startByte = 0;
    int m_bytesPerSecond = 0;
    double m_duration = 0;
    bool m_playing = false;
    bool m_loop = false;
    std::uint32_t m_rate = 0;
    std::uint16_t m_channels = 0;
};

/// Lists the sounds in a bank (or one .wav); double-click plays, Export
/// writes .wav files. Sounds are decoded on a worker thread on demand.
/// Those that nothing in the game plays are yellow, with a button to change that.
class SoundBankView : public QWidget {
    Q_OBJECT
public:
    explicit SoundBankView(QWidget* parent = nullptr);
    ~SoundBankView() override;

    /// `session` is the one the bank's file belongs to: sounds are read from it when they play.
    void setBank(std::shared_ptr<const BankContents> contents, std::shared_ptr<Session> session);
    /// The same bank once it is known who plays its sounds: that can take a while.
    void setPlayers(std::shared_ptr<const BankContents> contents);
    void clear();

signals:
    /// The user wants something done with these sounds (in bank order). Replace and Rename are for one.
    void actionRequested(SoundAction action, const QList<int>& sounds);

private:
    void addSound(std::size_t index);
    /// Goes to what is new in a bank that was read anew, or else to where the list was.
    void goBack();
    /// Marks a sound that nothing plays, or says what does.
    void showPlayers(QTreeWidgetItem* item, std::size_t index);
    void showContextMenu(const QPoint& pos);
    void playSelected();
    void decodePending();
    void exportSounds();
    void updateTime();
    void updateButtons();
    /// The popup: that a sound is being read, or how far the export is.
    void updateBusy();
    /// What the export button says with so many sounds selected.
    [[nodiscard]] static QString exportText(int selected, int all);
    /// Asks for it. What is asked for before it is known who plays the sounds is kept until then.
    void request(SoundAction action);
    [[nodiscard]] int currentSound() const;
    /// Whether this can be done with what is selected.
    [[nodiscard]] bool canDo(SoundAction action) const;
    /// Whether that isn't known yet: nobody has said who plays the sounds.
    [[nodiscard]] bool isOpen(SoundAction action) const;
    [[nodiscard]] QList<int> selectedSounds() const;

    std::shared_ptr<const BankContents> m_contents;
    std::shared_ptr<const SoundBank> m_bank; ///< The one in it.
    QString m_summary;                       ///< How many sounds there are, and how long they last.
    /// The list before it was emptied: the bank may only be read anew.
    struct Before {
        QStringList names;
        QString current;
        int place = 0; ///< How far it was scrolled.
    };
    Before m_before;
    bool m_arePlayersKnown = false; ///< setPlayers() has come for this bank.
    struct Wish {
        SoundAction action;
        QList<int> sounds;
    };
    std::optional<Wish> m_wish; ///< What was asked for until then.
    std::shared_ptr<Session> m_session;
    AudioPlayer* m_player;
    QFutureWatcher<Result<AudioClip>>* m_decode;
    JobWatcher<QString>* m_export;
    int m_playingIndex = -1;
    QString m_playingName;
    int m_decodingIndex = -1;
    int m_pendingIndex = -1; ///< What is to be heard next: the one being decoded, or another one by now. -1: nothing any more.
    QString m_pendingName;

    QLabel* m_info;
    QTreeWidget* m_list;
    QToolButton* m_play;
    QToolButton* m_stop;
    SeekSlider* m_position;
    QLabel* m_time;
    QCheckBox* m_loop;
    QToolButton* m_exportButton;
    QToolButton* m_replaceButton;
    QTimer* m_timer;
    BusyOverlay* m_busy;
};

} // namespace viewer::app
