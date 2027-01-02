#pragma once

#include "viewer/core/AddOns.hpp"

#include <QWidget>

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

class QComboBox;
class QLabel;
class QPushButton;
class QTimer;
class QToolButton;

namespace viewer::app {

class AudioPlayer;

/// A sound that one sees and, with a click, hears.
class SoundLine : public QWidget {
    Q_OBJECT
public:
    explicit SoundLine(const QString& title, QWidget* parent = nullptr);

    void setClip(AudioClip clip);
    [[nodiscard]] const AudioClip& clip() const noexcept { return m_clip; }
    /// Where it is being played, in seconds. Below 0: it isn't.
    void setPosition(double seconds);

    [[nodiscard]] QSize sizeHint() const override { return {220, 62}; }

signals:
    void clicked();

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    QToolButton* m_play;
    QLabel* m_time;
    AudioClip m_clip;
    double m_position = -1;
};

/// Addon Tools > Showroom: gives the car of an add-on another sound for when it is chosen there. It is made of its own engine, or of
/// that of a car of the game, another add-on, or a recording.
class SoundPanel : public QWidget {
    Q_OBJECT
public:
    explicit SoundPanel(QWidget* parent = nullptr);

    /// Lets the add-on at `place` be heard, and makes a new sound of its own engine. Without a place, there is none.
    void open(const AddOnTools* tools, const std::filesystem::path& install, const std::filesystem::path& place);

signals:
    /// The add-on has the new one.
    void saved();

private:
    /// Fills the list: what the add-on has itself, then the game's cars and the other add-ons, once these are read.
    void fillSources();
    void loadSources();
    /// Adds one that lies anywhere, and takes it.
    void addSource(const QString& name, const std::string& id);
    void chooseFolder();
    void chooseArchive();
    void chooseSound();
    /// Another one of the list was chosen: with the kind of rev that suits it.
    void takeSource();
    /// What can be made of this source: of an engine all of it, of a recording only what it is.
    void fillStyles(const std::string& id, RevStyle chosen);
    [[nodiscard]] RevStyle style() const;
    void make(bool isPlayed);
    void save();
    void toggle(SoundLine* line);
    void say(const QString& text);
    [[nodiscard]] std::string source() const;

    const AddOnTools* m_tools = nullptr;
    std::filesystem::path m_install, m_place;
    std::filesystem::path m_listed; ///< The game that m_starts are of.
    std::vector<AddOnStart> m_starts, m_added;
    std::shared_ptr<AddOnRev> m_rev;
    int m_round = 0; ///< What an older job brings doesn't count.
    bool m_isBusy = false;

    QComboBox* m_from;
    QComboBox* m_style;
    SoundLine* m_now;
    SoundLine* m_new;
    SoundLine* m_playing = nullptr;
    AudioPlayer* m_player;
    QTimer* m_timer;
    QLabel* m_state;
    QPushButton* m_replace;
};

} // namespace viewer::app
