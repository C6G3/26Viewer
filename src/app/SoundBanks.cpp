#include "SoundBanks.hpp"

#include "QtConvert.hpp"
#include "SongReader.hpp"

#include "viewer/core/FileTypes.hpp"
#include "viewer/core/Vfs.hpp"

#include <QCoreApplication>
#include <QFileInfo>
#include <QThreadPool>
#include <QtConcurrent/QtConcurrentMap>

#include <algorithm>
#include <cmath>
#include <format>
#include <functional>
#include <set>

namespace viewer::app {

namespace {

QString tr(const char* text) { return QCoreApplication::translate("SoundBanks", text); }

SoundPlayers::Bank placeOf(const VfsNode& node)
{
    const VfsNode* archive = node.container();
    return archive ? SoundPlayers::Bank{archive->diskPath(), node.pathRelativeTo(archive)} : SoundPlayers::Bank{node.diskPath(), {}};
}

/// The one that knows something about the bank `node`, or null.
const SoundPlayers* playersFor(const Session& session, const VfsNode& node, std::optional<SoundPlayers::Answer>& answer)
{
    for (const auto& players : session.content.soundPlayers())
        if (auto found = players->lookUp(placeOf(node)); found && *found) {
            answer = std::move(*found);
            return players.get();
        }
    return nullptr;
}

/// A title for games that show one: "Artist - Title".
std::string titleOf(const QString& title, const QString& artist, const std::string& otherwise)
{
    if (title.isEmpty())
        return otherwise;
    return (artist.isEmpty() || title.startsWith(artist, Qt::CaseInsensitive) ? title : artist + QStringLiteral(" - ") + title).toStdString();
}

/// What a job on a bank has to work with.
struct BankJob {
    const SoundBankFormat& format;
    const SoundBank& bank;
    std::span<const SoundInfo> sounds;
    const SoundPlayers* players = nullptr; ///< Null when nobody knows who plays them.
    SoundPlayers::Answer played;

    [[nodiscard]] bool isPlayed(std::size_t index) const
    {
        return std::ranges::contains(played.players, toLower(sounds[index].name), [](const SoundPlayers::Player& player) { return toLower(player.sound); });
    }
    /// Sound `index` as something for a player.
    [[nodiscard]] SoundPlayers::Song song(std::size_t index) const
    {
        const SoundInfo& sound = sounds[index];
        return {sound.name, sound.name, sound.seconds()};
    }
};

/// Finds out with `choose` what is to be done to the bank `node`, and makes that of it.
Result<BankEdit> editBank(const Session& session, const VfsNode& node, const std::function<Result<BankChange>(const BankJob&, BankEdit&)>& choose)
{
    const SoundBankFormat* format = bankFormat(session, node);
    if (!format || !format->canRebuild())
        return fail(ErrorCode::Unsupported, "{} can't be rebuilt", node.name());
    const auto source = Vfs::source(node); // (of a bank with all the music, only the list is read for now)
    const auto bank = source ? format->open(*source) : std::unexpected(source.error());
    if (!bank)
        return std::unexpected(bank.error());

    BankEdit edit;
    std::optional<SoundPlayers::Answer> played;
    const SoundPlayers* players = playersFor(session, node, played);
    const auto sounds = (*bank)->sounds();
    const BankJob job{*format, **bank, sounds, players, played.value_or(SoundPlayers::Answer{})};
    const auto change = choose(job, edit);
    if (!change)
        return std::unexpected(change.error());
    edit.kept = static_cast<int>(sounds.size() - change->removed.size()) - edit.replaced;
    if (!change->empty()) {
        const auto data = session.vfs.read(node);
        if (!data)
            return std::unexpected(data.error());
        auto rebuilt = format->rebuild(*data, *change);
        if (!rebuilt)
            return std::unexpected(rebuilt.error());
        edit.data = std::move(*rebuilt);
    } else if (edit.along.empty()) {
        const QString name = toQString(node.name());
        return fail(ErrorCode::NotFound, "{}",
                    (edit.failed.isEmpty() ? tr("There is nothing new for %1.").arg(name)
                                           : tr("Nothing goes into %1:").arg(name) + QLatin1Char('\n') + edit.failed.mid(0, 10).join(QLatin1Char('\n')))
                        .toStdString());
    }
    return edit;
}

/// Has the files follow in which these sounds are played: old name -> what is played there now.
Result<void> follow(const BankJob& job, const VfsNode& node, const std::map<std::string, SoundPlayers::Song>& sounds, BankEdit& edit)
{
    if (!job.players || sounds.empty())
        return {};
    auto along = job.players->playOthers(placeOf(node), sounds);
    if (!along)
        return std::unexpected(along.error());
    edit.along = std::move(*along);
    return {};
}

/// Songs of a playlist that have other contents now: some games keep their lengths and titles in a list.
Result<void> followLengths(const BankJob& job, const VfsNode& node, const std::map<std::string, SoundPlayers::Song>& songs, BankEdit& edit)
{
    return job.played.isPlaylist ? follow(job, node, songs, edit) : Result<void>{};
}

/// How a sound that a bank doesn't have yet is stored in it: like most of the others.
struct Shape {
    std::uint32_t sampleRate = 48'000;
    std::uint16_t channels = 2;
    bool isLooped = false;

    auto operator<=>(const Shape&) const = default;
};
Shape usualShape(std::span<const SoundInfo> sounds)
{
    std::map<Shape, int> votes;
    for (const SoundInfo& sound : sounds)
        ++votes[{sound.sampleRate, sound.channels, sound.looped}];
    const auto most = std::ranges::max_element(votes, {}, [](const auto& vote) { return vote.second; });
    return most == votes.end() ? Shape{} : most->first;
}

/// Which sound of a bank a file belongs to.
class SoundFinder {
public:
    SoundFinder(const SoundBankFormat& format, std::span<const SoundInfo> sounds) : m_format(format)
    {
        const auto names = audio::soundFileNames(sounds);
        for (std::size_t i = 0; i < names.size(); ++i)
            m_byFileName.try_emplace(toLower(names[i]), i);
        for (std::size_t i = 0; i < names.size(); ++i)
            m_bySongName.try_emplace(toLower(format.nameFor(sounds[i].name)), i);
    }
    /// The sound that Export would write as "`stem`.wav", or that a song file of this name became when it was put in.
    [[nodiscard]] std::optional<std::size_t> guess(const std::string& stem) const
    {
        if (const auto it = m_byFileName.find(toLower(stem)); it != m_byFileName.end())
            return it->second;
        const auto it = m_bySongName.find(toLower(m_format.nameFor(stem)));
        return it != m_bySongName.end() ? std::optional(it->second) : std::nullopt;
    }
    /// The same once the file's length is known: the names of songs are cut, so one that lasts longer or shorter may be another
    /// song that only begins alike.
    [[nodiscard]] std::optional<std::size_t> find(const std::string& stem, double seconds, std::span<const SoundInfo> sounds) const
    {
        const std::optional<std::size_t> index = guess(stem);
        const bool isCut = !m_byFileName.contains(toLower(stem)) && m_format.nameFor(stem) == m_format.nameFor(stem + "0");
        return index && isCut && m_format.canAdd() && !isAsLong(seconds, sounds[*index]) ? std::nullopt : index;
    }
    [[nodiscard]] static bool isAsLong(double seconds, const SoundInfo& sound) { return std::abs(seconds - sound.seconds()) < 0.5; }

private:
    const SoundBankFormat& m_format;
    std::map<std::string, std::size_t> m_byFileName, m_bySongName; ///< In small letters.
};

/// `wanted` as a name that no other sound has.
std::string freeName(const SoundBankFormat& format, const std::string& wanted, std::set<std::string>& taken)
{
    const std::string name = format.nameFor(wanted);
    std::string free = name;
    for (int number = 2; !taken.insert(toLower(free)).second; ++number) {
        const std::string end = std::to_string(number);
        free = name.substr(0, std::max(name.size(), end.size()) - end.size()) + end;
    }
    return free;
}

/// A file for a bank, read and packed.
struct ReadSound {
    QString file; ///< Its name.
    std::string stem;
    QString problem;                  ///< Empty when all went well.
    std::optional<std::size_t> index; ///< The sound it belongs to; none for a new one.
    bool isKnown = false;             ///< The song is in the bank already.
    Song song;                        ///< Without its samples.
    double seconds = 0;
    PackedSound sound;                ///< Nothing for a known one.
};

/// The same sound in one channel or in two.
AudioClip withChannels(AudioClip clip, std::uint16_t channels)
{
    if (clip.channels == channels || clip.channels == 0)
        return clip;
    AudioClip out{clip.sampleRate, channels, std::vector<std::int16_t>(clip.frames() * channels)};
    for (std::size_t i = 0; i < clip.frames(); ++i) {
        int sum = 0;
        for (std::size_t c = 0; c < clip.channels; ++c)
            sum += clip.samples[i * clip.channels + c];
        for (std::size_t c = 0; c < channels; ++c)
            out.samples[i * channels + c] = static_cast<std::int16_t>(sum / clip.channels);
    }
    return out;
}

} // namespace

const SoundBankFormat* bankFormat(const Session& session, const VfsNode& node)
{
    const std::string extension = extensionOf(node.name());
    const auto start = extension != "wav" ? session.vfs.read(node, 4096) : fail(ErrorCode::Unsupported, "one sound");
    return start ? session.content.findSoundBankFormat(extension, *start) : nullptr;
}

std::optional<SoundPlayers::Answer> soundPlayers(const Session& session, const VfsNode& node)
{
    std::optional<SoundPlayers::Answer> answer;
    playersFor(session, node, answer);
    return answer;
}

std::vector<const SoundPlayers::Player*> BankContents::playersOf(std::size_t sound) const
{
    std::vector<const SoundPlayers::Player*> out;
    if (played && sound < bank->sounds().size())
        for (const SoundPlayers::Player& player : played->players)
            if (toLower(player.sound) == toLower(bank->sounds()[sound].name))
                out.push_back(&player);
    return out;
}

// ---- Putting sounds in ----------------------------------------------------------------------------

Result<BankEdit> planBankImport(const Session& session, const VfsNode& node, const QStringList& files, Progress& progress)
{
    return editBank(session, node, [&](const BankJob& job, BankEdit& result) -> Result<BankChange> {
        const auto& [format, bank, sounds, players, played] = job;
        const SoundFinder finder(format, sounds);
        Shape usual = usualShape(sounds);
        // The songs of a playlist are all alike, and a new one is played with them.
        const auto like = std::ranges::find_if(sounds, [&](const SoundInfo& sound) { return job.isPlayed(static_cast<std::size_t>(&sound - sounds.data())); });
        const bool isPlaylist = players && played.isPlaylist && like != sounds.end();
        if (isPlaylist)
            usual = {like->sampleRate, like->channels, like->looped};
        const auto read = [&](const QString& path) {
            const QFileInfo info(path);
            ReadSound out;
            out.file = info.fileName();
            out.stem = info.completeBaseName().toStdString();
            if (progress.isCancelled)
                return out;
            const std::optional<std::size_t> guess = finder.guess(out.stem);
            if (!guess && !format.canAdd()) {
                out.problem = tr("no sound has this name");
                return out;
            }
            auto song = guess ? readSong(toPath(path), static_cast<int>(sounds[*guess].sampleRate), sounds[*guess].channels)
                              : readSong(toPath(path), static_cast<int>(usual.sampleRate), usual.channels);
            if (!song) {
                out.problem = toQString(song.error().message);
                return out;
            }
            out.seconds = song->clip.seconds();
            const bool isWave = info.suffix().compare(QLatin1String("wav"), Qt::CaseInsensitive) == 0; // (exported, edited and now back)
            out.index = finder.find(out.stem, out.seconds, sounds);
            out.isKnown = out.index && !isWave && !song->title.isEmpty() && SoundFinder::isAsLong(out.seconds, sounds[*out.index]); // once more wouldn't make it better
            if (!out.index && isPlaylist)
                song->clip = withChannels(std::move(song->clip), usual.channels); // (a .wav keeps its own)
            if (!out.isKnown && !progress.isCancelled)
                out.sound = format.pack(song->clip, out.index ? &sounds[*out.index] : nullptr);
            if (!out.index)
                out.sound.isLooped = usual.isLooped;
            song->clip = {};
            out.song = std::move(*song);
            ++progress.done;
            return out;
        };
        progress.total = static_cast<int>(files.size());
        QThreadPool pool; // a few at once: a song needs some 50 MB until it is packed
        pool.setMaxThreadCount(std::clamp(QThread::idealThreadCount() / 2, 1, 4));
        const QList<ReadSound> all = QtConcurrent::blockingMapped<QList<ReadSound>>(&pool, files, read);
        if (progress.isCancelled)
            return fail(ErrorCode::Unsupported, "{}", tr("Stopped. Nothing was changed.").toStdString());

        std::set<std::string> taken;
        for (const SoundInfo& sound : sounds)
            taken.insert(toLower(sound.name));
        BankChange change;
        std::set<std::size_t> done;
        std::map<std::string, SoundPlayers::Song> others;
        std::vector<SoundPlayers::Song> more; // for the playlist
        for (const ReadSound& one : all) {
            const std::string title = titleOf(one.song.title, one.song.artist, one.stem);
            if (!one.problem.isEmpty()) {
                result.failed << QStringLiteral("%1: %2").arg(one.file, one.problem);
            } else if (one.index && !done.insert(*one.index).second) {
                result.failed << tr("%1: another file for this sound was used").arg(one.file);
            } else if (one.index) {
                if (one.isKnown) {
                    result.known << one.file;
                    if (isPlaylist && !job.isPlayed(*one.index) && isSameKind(sounds[*one.index], *like))
                        more.push_back({sounds[*one.index].name, title, one.seconds});
                    continue;
                }
                change.replacements.emplace(*one.index, one.sound);
                const std::string& name = sounds[*one.index].name;
                others.emplace(name, SoundPlayers::Song{name, title, one.seconds});
                ++result.replaced;
            } else {
                const std::string name = freeName(format, one.stem, taken);
                result.added << toQString(name);
                change.additions.push_back({name, one.sound});
                if (isPlaylist)
                    more.push_back({name, title, one.seconds});
            }
        }
        if (!more.empty()) {
            std::vector<SoundPlayers::Song> changed;
            for (const auto& [name, song] : others)
                changed.push_back(song);
            auto along = players->addSongs(placeOf(node), more, changed);
            if (along) {
                result.along = std::move(*along);
                result.joined = static_cast<int>(more.size());
                return change;
            }
            result.notJoined = toQString(along.error().message); // they are in the bank all the same
        }
        if (auto ok = followLengths(job, node, others, result); !ok)
            return std::unexpected(ok.error());
        return change;
    });
}

Result<BankEdit> planSoundReplace(const Session& session, const VfsNode& node, std::size_t index, const QString& file)
{
    return editBank(session, node, [&](const BankJob& job, BankEdit& result) -> Result<BankChange> {
        if (index >= job.sounds.size())
            return fail(ErrorCode::NotFound, "sound {} isn't in this bank", index + 1);
        const SoundInfo& before = job.sounds[index];
        const auto song = readSong(toPath(file), static_cast<int>(before.sampleRate), before.channels);
        if (!song)
            return std::unexpected(song.error());
        result.replaced = 1;
        const std::string title = titleOf(song->title, song->artist, QFileInfo(file).completeBaseName().toStdString());
        if (auto ok = followLengths(job, node, {{before.name, {before.name, title, song->clip.seconds()}}}, result); !ok)
            return std::unexpected(ok.error());
        BankChange change;
        change.replacements.emplace(index, job.format.pack(song->clip, &before));
        return change;
    });
}

// ---- Other names, and taking sounds out --------------------------------------------------------------

Result<BankEdit> planSoundRename(const Session& session, const VfsNode& node, std::size_t index, const QString& name)
{
    return editBank(session, node, [&](const BankJob& job, BankEdit& result) -> Result<BankChange> {
        if (index >= job.sounds.size() || !job.format.canAdd())
            return fail(ErrorCode::Unsupported, "{} can't have other names", node.name());
        const std::string fresh = name.trimmed().toStdString();
        const std::string& before = job.sounds[index].name;
        if (auto ok = follow(job, node, {{before, {fresh, {}, 0}}}, result); !ok)
            return std::unexpected(ok.error());
        BankChange change;
        change.names.emplace(index, fresh);
        return change;
    });
}

bool isSameKind(const SoundInfo& one, const SoundInfo& other) noexcept
{
    return one.channels == other.channels && one.looped == other.looped;
}

Result<BankEdit> planSoundRemoval(const Session& session, const VfsNode& node, const std::map<std::size_t, std::optional<std::size_t>>& sounds)
{
    return editBank(session, node, [&](const BankJob& job, BankEdit& result) -> Result<BankChange> {
        if (!job.format.canAdd())
            return fail(ErrorCode::Unsupported, "sounds can't be taken out of {}", node.name());
        BankChange change;
        std::map<std::string, SoundPlayers::Song> others;
        for (const auto& [index, instead] : sounds) {
            if (index >= job.sounds.size() || (instead && (*instead >= job.sounds.size() || sounds.contains(*instead))))
                return fail(ErrorCode::NotFound, "that sound isn't in this bank");
            change.removed.insert(index);
            if (!job.isPlayed(index))
                continue;
            const SoundInfo& before = job.sounds[index];
            if (instead) {
                others.emplace(before.name, job.song(*instead));
                continue;
            }
            // Silence of the same kind: one sound is enough for all that are to be silent.
            const std::string name = std::format("silence_{}{}", before.channels == 1 ? "mono" : "stereo", before.looped ? "_loop" : "");
            const auto isIt = [&name](const std::string& other) { return toLower(other) == name; };
            if (std::ranges::none_of(change.additions, isIt, &NewSound::name) && std::ranges::none_of(job.sounds, isIt, &SoundInfo::name)) {
                PackedSound silence = job.format.pack({before.sampleRate, before.channels, std::vector<std::int16_t>(before.sampleRate / 2 * before.channels)}, nullptr);
                silence.isLooped = before.looped;
                change.additions.push_back({name, std::move(silence)});
            }
            others.emplace(before.name, SoundPlayers::Song{name, tr("Silence").toStdString(), 0.5});
        }
        if (auto ok = follow(job, node, others, result); !ok)
            return std::unexpected(ok.error());
        return change;
    });
}

// ---- Having them played ------------------------------------------------------------------------------

namespace {

/// Sound `index` as another kind of sound, when it is one.
Result<void> convert(const BankJob& job, std::size_t index, std::uint16_t channels, bool isLooped, BankChange& change, BankEdit& result)
{
    const SoundInfo& sound = job.sounds[index];
    if (sound.channels == channels && sound.looped == isLooped)
        return {};
    const auto clip = job.bank.decode(index);
    if (!clip)
        return std::unexpected(clip.error());
    PackedSound packed = job.format.pack(withChannels(*clip, channels), &sound);
    packed.isLooped = isLooped;
    change.replacements.emplace(index, std::move(packed));
    ++result.replaced;
    return {};
}

} // namespace

Result<BankEdit> planSoundUse(const Session& session, const VfsNode& node, std::size_t index, std::size_t instead)
{
    return editBank(session, node, [&](const BankJob& job, BankEdit& result) -> Result<BankChange> {
        if (index >= job.sounds.size() || instead >= job.sounds.size() || index == instead)
            return fail(ErrorCode::NotFound, "that sound isn't in this bank");
        const SoundInfo& before = job.sounds[instead];
        BankChange change;
        if (auto ok = convert(job, index, before.channels, before.looped, change, result); !ok)
            return std::unexpected(ok.error());
        if (auto ok = follow(job, node, {{before.name, job.song(index)}}, result); !ok)
            return std::unexpected(ok.error());
        return change;
    });
}

Result<BankEdit> planSongsUse(const Session& session, const VfsNode& node, const std::vector<std::size_t>& songs)
{
    return editBank(session, node, [&](const BankJob& job, BankEdit& result) -> Result<BankChange> {
        if (!job.players || !job.played.isPlaylist)
            return fail(ErrorCode::Unsupported, "{} has no list of songs", node.name());
        // They become what the others are.
        const auto played = std::ranges::find_if(job.sounds, [&](const SoundInfo& sound) { return job.isPlayed(static_cast<std::size_t>(&sound - job.sounds.data())); });
        BankChange change;
        std::vector<SoundPlayers::Song> more;
        for (const std::size_t index : songs) {
            if (index >= job.sounds.size())
                return fail(ErrorCode::NotFound, "that sound isn't in this bank");
            if (played != job.sounds.end())
                if (auto ok = convert(job, index, played->channels, played->looped, change, result); !ok)
                    return std::unexpected(ok.error());
            more.push_back(job.song(index));
        }
        auto along = job.players->addSongs(placeOf(node), more);
        if (!along)
            return std::unexpected(along.error());
        result.along = std::move(*along);
        return change;
    });
}

// ---- What it all comes to ------------------------------------------------------------------------------

PlaceChange ownChange(const VfsNode& node, BankEdit& edit)
{
    const VfsNode* archive = node.container();
    PlaceChange own{archive ? archive->diskPath() : node.diskPath().parent_path(), {}};
    if (!edit.data.empty())
        own.changes.push_back({.kind = ArchiveChange::Kind::Write, .path = node.name(), .name = {}, .data = std::move(edit.data)});
    if (archive && node.parent() != archive)
        for (ArchiveChange& change : own.changes)
            change.path = node.parent()->pathRelativeTo(archive) + '/' + change.path;
    return own;
}

Result<BankRename> planBankRename(const Session& session, const VfsNode& node, const QString& name)
{
    const SoundBankFormat* format = bankFormat(session, node);
    const VfsNode* archive = node.container();
    if (!format || !archive)
        return fail(ErrorCode::Unsupported, "{} isn't a bank in an archive", node.name());
    const std::string fresh = name.toStdString(), path = node.pathRelativeTo(archive);
    BankRename rename{{archive->diskPath(), {}}, {}};
    std::optional<SoundPlayers::Answer> played;
    if (const SoundPlayers* players = playersFor(session, node, played)) {
        auto along = players->renameBank(placeOf(node), fresh);
        if (!along)
            return std::unexpected(along.error());
        rename.along = std::move(*along);
    }
    rename.own.changes.push_back({.kind = ArchiveChange::Kind::Rename, .path = path, .name = fresh, .data = {}});
    const auto data = session.vfs.read(node);
    if (!data)
        return std::unexpected(data.error());
    if (auto renamed = format->renamed(*data, fresh))
        rename.own.changes.push_back({.kind = ArchiveChange::Kind::Write, .path = path.substr(0, path.rfind('/') + 1) + fresh, .name = {}, .data = std::move(*renamed)});
    return rename;
}

} // namespace viewer::app
