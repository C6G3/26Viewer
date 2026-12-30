#pragma once

#include "viewer/core/Audio.hpp"

#include <QString>

#include <filesystem>

namespace viewer::app {

/// A song or another sound from a file, with what the file says about itself.
struct Song {
    AudioClip clip;
    QString title;
    QString artist;
};

/// Reads a sound file of any common kind (the FFmpeg that comes with Qt does it, nothing has to be installed) as `rate` samples
/// per second in so many `channels`. Ordinary .wav files keep their own, not a sample changes. Takes a second or two for a song:
/// run it on a worker thread.
Result<Song> readSong(const std::filesystem::path& file, int rate, int channels);

} // namespace viewer::app
