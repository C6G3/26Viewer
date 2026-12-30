#include "SongReader.hpp"

#include "QtConvert.hpp"

#include "viewer/core/FileTypes.hpp"
#include "viewer/core/RandomAccessFile.hpp"

#include <QAudioBuffer>
#include <QAudioDecoder>
#include <QCoreApplication>
#include <QEventLoop>
#include <QMediaMetaData>
#include <QMediaPlayer>
#include <QTimer>
#include <QUrl>

namespace viewer::app {

namespace {

QString tr(const char* text)
{
    return QCoreApplication::translate("SongReader", text);
}

/// The samples. Qt hands them over by and by, through the event loop of this thread.
Result<AudioClip> decode(const QUrl& file, int rate, int channels)
{
    QAudioFormat format;
    format.setSampleFormat(QAudioFormat::Int16);
    format.setSampleRate(rate);
    format.setChannelCount(channels);
    AudioClip clip{static_cast<std::uint32_t>(rate), static_cast<std::uint16_t>(channels), {}};
    QString problem;

    QAudioDecoder decoder;
    QEventLoop loop;
    QObject::connect(&decoder, &QAudioDecoder::bufferReady, &loop, [&] {
        while (decoder.bufferAvailable()) {
            const QAudioBuffer buffer = decoder.read();
            if (buffer.format() != format) {
                problem = tr("The sound can't be converted to %1 Hz.").arg(rate);
                loop.quit();
                return;
            }
            const auto* samples = buffer.constData<std::int16_t>();
            clip.samples.insert(clip.samples.end(), samples, samples + buffer.sampleCount());
        }
    });
    QObject::connect(&decoder, &QAudioDecoder::finished, &loop, &QEventLoop::quit);
    QObject::connect(&decoder, qOverload<QAudioDecoder::Error>(&QAudioDecoder::error), &loop, [&] {
        problem = decoder.errorString();
        loop.quit();
    });
    decoder.setAudioFormat(format);
    decoder.setSource(file);
    decoder.start();
    if (problem.isEmpty())
        loop.exec();
    decoder.stop();
    if (problem.isEmpty() && clip.samples.empty())
        problem = tr("There is no sound in it.");
    if (!problem.isEmpty())
        return fail(ErrorCode::InvalidFormat, "{}", problem.toStdString());
    return clip;
}

/// Title and artist.
void readTags(const QUrl& file, Song& song)
{
    constexpr int kPatience = 10'000; // ms, for a file on a slow disk
    QMediaPlayer player;
    QEventLoop loop;
    const auto isDone = [&player] {
        const auto status = player.mediaStatus();
        return status == QMediaPlayer::LoadedMedia || status == QMediaPlayer::BufferedMedia || status == QMediaPlayer::InvalidMedia;
    };
    QObject::connect(&player, &QMediaPlayer::mediaStatusChanged, &loop, [&] {
        if (isDone())
            loop.quit();
    });
    QTimer::singleShot(kPatience, &loop, &QEventLoop::quit);
    player.setSource(file);
    if (!isDone())
        loop.exec();
    const QMediaMetaData tags = player.metaData();
    song.title = tags.stringValue(QMediaMetaData::Title).trimmed();
    for (const auto key : {QMediaMetaData::ContributingArtist, QMediaMetaData::AlbumArtist, QMediaMetaData::Author})
        if (song.artist.isEmpty())
            song.artist = tags.stringValue(key).trimmed();
}

} // namespace

Result<Song> readSong(const std::filesystem::path& file, int rate, int channels)
{
    const QUrl url = QUrl::fromLocalFile(toQString(file));
    Song song;
    bool isRead = false;
    if (extensionOf(toQString(file.filename()).toStdString()) == "wav") {
        const auto bytes = readFile(file);
        if (!bytes)
            return std::unexpected(bytes.error());
        if (auto clip = audio::decodeWav(*bytes); clip && !clip->samples.empty()) {
            song.clip = std::move(*clip);
            isRead = true;
        }
    }
    if (!isRead) {
        auto clip = decode(url, rate, channels);
        if (!clip)
            return std::unexpected(clip.error());
        song.clip = std::move(*clip);
    }
    readTags(url, song);
    return song;
}

} // namespace viewer::app
