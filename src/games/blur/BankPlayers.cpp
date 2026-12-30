#include "BankPlayers.hpp"

#include "BafBank.hpp"
#include "Localisation.hpp"
#include "MusicList.hpp"
#include "PakArchive.hpp"
#include "SoundGraphs.hpp"

#include "viewer/core/FileTypes.hpp"
#include "viewer/core/RandomAccessFile.hpp"

#include <algorithm>
#include <format>
#include <memory>

namespace viewer::games::blur {

namespace fs = std::filesystem;

namespace {

std::string u8(const fs::path& path)
{
    const auto text = path.generic_u8string();
    return {reinterpret_cast<const char*>(text.data()), text.size()};
}

std::string nameIn(std::string_view path) { return std::string(path.substr(path.rfind('/') + 1)); }

/// "audio/Engine_V8.baf" -> "Engine_V8"
std::string stemOf(std::string_view path)
{
    const std::string name = nameIn(path);
    return name.substr(0, name.rfind('.'));
}

std::string_view textOf(ByteSpan data) { return {reinterpret_cast<const char*>(data.data()), data.size()}; }

ByteBuffer bytesOf(std::string_view text)
{
    const ByteSpan bytes = asBytes(text);
    return {bytes.begin(), bytes.end()};
}

/// An archive, or the folder of an unpacked add-on.
class Place {
public:
    /// Nothing when it can't be read.
    static std::unique_ptr<Place> open(const fs::path& path)
    {
        auto place = std::make_unique<Place>();
        place->m_path = path;
        std::error_code ec;
        if (fs::is_directory(path, ec)) {
            for (fs::recursive_directory_iterator it(path / "audio", fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec))
                if (it->is_regular_file(ec))
                    place->m_files.push_back(u8(it->path().lexically_relative(path)));
            std::ranges::sort(place->m_files);
            return place;
        }
        auto archive = PakArchive::open(path);
        if (!archive)
            return nullptr;
        place->m_archive = std::move(*archive);
        for (const ArchiveEntry& entry : place->m_archive->entries())
            place->m_files.push_back(entry.path);
        return place;
    }

    [[nodiscard]] const fs::path& path() const noexcept { return m_path; }
    /// In an archive, by their number there.
    [[nodiscard]] const std::vector<std::string>& files() const noexcept { return m_files; }
    [[nodiscard]] Result<ByteBuffer> read(std::size_t file) const { return m_archive ? m_archive->read(file) : readFile(m_path / fs::path(reinterpret_cast<const char8_t*>(m_files[file].c_str()))); }
    /// Why the file has to stay as it is, or nothing.
    [[nodiscard]] std::string refusal(std::size_t file) const
    {
        if (!m_archive)
            return {};
        return m_archive->lockReason().empty() ? m_archive->refusal(file, {}) : m_archive->lockReason();
    }
    [[nodiscard]] bool hasGraphs() const { return std::ranges::any_of(m_files, isGraphPath); }
    [[nodiscard]] std::optional<std::size_t> find(std::string_view end) const
    {
        const auto found = std::ranges::find_if(m_files, [&](const std::string& file) { return ("/" + toLower(file)).ends_with("/" + toLower(end)); });
        return found == m_files.end() ? std::nullopt : std::optional(static_cast<std::size_t>(found - m_files.begin()));
    }
    /// Whether it has the bank, with a sound of this name in it.
    [[nodiscard]] bool hasBank(std::string_view name) const { return find(std::string(name) + ".baf").has_value(); }
    [[nodiscard]] bool hasSound(std::string_view bank, std::string_view sound) const
    {
        const auto file = find(std::string(bank) + ".baf");
        auto data = file ? read(*file) : fail(ErrorCode::NotFound, "no bank");
        const auto opened = data ? BafFormat().open(memorySource(std::move(*data))) : std::unexpected(data.error());
        return opened && std::ranges::any_of((*opened)->sounds(), [&](const SoundInfo& one) { return toLower(one.name) == toLower(sound); });
    }

private:
    fs::path m_path;
    std::unique_ptr<PakArchive> m_archive; ///< Null for a folder.
    std::vector<std::string> m_files;
};

/// The game that a file belongs to, or nothing.
fs::path gameAround(const fs::path& file)
{
    std::error_code ec;
    for (fs::path folder = file.parent_path(); folder.has_relative_path(); folder = folder.parent_path())
        if (fs::exists(folder / "Blur.exe", ec) && fs::exists(folder / "cache" / "root.pak", ec))
            return folder;
    return {};
}

/// A bank with all that can play from it.
struct Around {
    std::string bank; ///< Its name.
    fs::path game;    ///< Empty when there is none.
    std::vector<std::unique_ptr<Place>> places; ///< Its own first, then those of the game, then add-ons.
    std::size_t addOns = 0;                     ///< Where these begin.

    /// A graph with the components that play from the bank.
    struct Graph {
        std::size_t place = 0;
        std::size_t file = 0;
        ByteBuffer data;
        std::vector<SoundPlayer> players;
    };
    std::vector<Graph> graphs;

    static Result<Around> of(const SoundPlayers::Bank& bank)
    {
        Around around;
        const fs::path file = fs::absolute(bank.file);
        fs::path home = file;
        if (bank.inside.empty()) { // on the disk: the add-on is what is around its folder "audio"
            around.bank = stemOf(u8(file));
            home = file.parent_path();
            for (fs::path folder = home; folder.has_relative_path(); folder = folder.parent_path())
                if (toLower(u8(folder.filename())) == "audio") {
                    home = folder.parent_path();
                    break;
                }
        } else {
            around.bank = stemOf(bank.inside);
        }
        around.game = gameAround(home);
        std::vector<fs::path> more;
        std::size_t ofGame = 0;
        const std::string folder = around.game.empty() ? std::string() : toLower(u8(*home.lexically_relative(around.game).begin()));
        if (folder == "cache" || folder == "rebrn") {
            for (const char* place : {"cache", "rebrn"})
                more.push_back(around.game / place / "root.pak");
            ofGame = more.size();
            std::error_code ec;
            for (fs::directory_iterator it(around.game / "addons", ec), end; !ec && it != end; it.increment(ec))
                if (it->is_directory(ec) || toLower(u8(it->path().extension())) == ".pak")
                    more.push_back(it->path());
            std::sort(more.begin() + static_cast<std::ptrdiff_t>(ofGame), more.end());
        } else if (around.game.empty() && !bank.inside.empty()) {
            more.push_back(home.parent_path() / "root.pak"); // a copy of the game's archives
            ofGame = more.size();
        }
        around.places.push_back(Place::open(home));
        if (!around.places.front())
            return fail(ErrorCode::NotFound, "{} can't be read", u8(home));
        for (std::size_t i = 0; i < more.size(); ++i) {
            if (i == ofGame)
                around.addOns = around.places.size();
            std::error_code ec;
            if (!fs::exists(more[i], ec) || fs::equivalent(more[i], home, ec))
                continue;
            if (auto place = Place::open(more[i]))
                around.places.push_back(std::move(place));
        }
        if (ofGame >= more.size())
            around.addOns = around.places.size();
        around.readGraphs();
        return around;
    }

    [[nodiscard]] bool hasGraphs() const
    {
        return std::ranges::any_of(places, [](const auto& place) { return place->hasGraphs(); });
    }

    /// Whether a graph of an add-on goes on to find `before` in another copy of the bank (another version of the game has one),
    /// and wouldn't find `now` there.
    [[nodiscard]] bool isElsewhere(std::string_view before, std::string_view now) const
    {
        for (std::size_t i = 1; i < addOns; ++i)
            if (places[i]->hasSound(bank, before) && !places[i]->hasSound(bank, now))
                return true;
        return false;
    }

private:
    void readGraphs()
    {
        for (std::size_t p = 0; p < places.size(); ++p) {
            const Place& place = *places[p];
            if (p > 0 && place.hasBank(bank))
                continue; // it means its own
            // The list says which graphs need the bank: most of them don't have to be read.
            std::map<std::string, std::vector<std::string>> needs;
            for (std::size_t i = 0; i < place.files().size(); ++i)
                if (isListPath(place.files()[i]))
                    if (const auto list = place.read(i))
                        needs.merge(readBankList(*list));
            for (std::size_t i = 0; i < place.files().size(); ++i) {
                if (!isGraphPath(place.files()[i]))
                    continue;
                const auto line = needs.find(toLower(nameIn(place.files()[i])));
                if (line != needs.end() && std::ranges::none_of(line->second, [this](const std::string& need) { return isBankName(need, bank); }))
                    continue;
                auto data = place.read(i);
                auto players = data ? playersOf(*data) : std::unexpected(data.error());
                if (!players)
                    continue;
                std::erase_if(*players, [this](const SoundPlayer& player) { return !isBankName(player.bank, bank); });
                if (!players->empty())
                    graphs.push_back({p, i, std::move(*data), std::move(*players)});
            }
        }
    }
};

/// Changes in several places, those of one place together.
class Changes {
public:
    void add(const fs::path& place, std::string file, ByteBuffer data)
    {
        auto there = std::ranges::find(m_out, place, &PlaceChange::place);
        if (there == m_out.end())
            there = m_out.insert(m_out.end(), PlaceChange{place, {}});
        there->changes.push_back({.kind = ArchiveChange::Kind::Write, .path = std::move(file), .name = {}, .data = std::move(data)});
    }
    std::vector<PlaceChange> take() { return std::move(m_out); }

private:
    std::vector<PlaceChange> m_out;
};

Result<void> change(const Around& around, const Around::Graph& graph, ByteBuffer data, Changes& changes)
{
    const Place& place = *around.places[graph.place];
    const std::string& file = place.files()[graph.file];
    if (const std::string why = place.refusal(graph.file); !why.empty())
        return fail(ErrorCode::Unsupported, "{} in {} plays it, and has to stay as it is: {}", nameIn(file), u8(place.path().filename()), why);
    changes.add(place.path(), file, std::move(data));
    return {};
}

/// With the music plugin of Blur Map Builder, the game takes the times and titles of the songs from two more files. Changes
/// them for `songs` (their place in the list -> what is played there now), when the plugin is there and has `count` songs.
void followPlugin(const fs::path& game, std::size_t count, const std::map<std::size_t, SoundPlayers::Song>& songs, Changes& changes)
{
    if (game.empty() || songs.empty())
        return;
    const fs::path folder = game / "amax" / "plugins" / "musicctl";
    const auto plugin = readFile(folder / "musicctl.lua");
    auto tracks = plugin ? readTracks(textOf(*plugin)) : std::nullopt;
    if (!tracks || tracks->size() != count || tracks->empty())
        return;
    std::uint32_t next = 0;
    for (const MusicTrack& track : *tracks)
        next = std::max(next, track.title + 1);
    const auto archive = Place::open(game / "rebrn" / "gamedata.pak");
    const auto file = archive ? archive->find("loc/hud.loc") : std::nullopt;
    const auto data = file ? archive->read(*file) : fail(ErrorCode::NotFound, "no texts");
    auto texts = data ? readLocTable(*data) : std::unexpected(data.error());
    for (const auto& [place, song] : songs) {
        if (place >= tracks->size())
            tracks->push_back({texts ? next++ : tracks->back().title, 0, {}});
        MusicTrack& track = (*tracks)[place];
        track.seconds = song.seconds;
        track.more.clear();
        if (!texts)
            continue;
        auto text = std::ranges::find(texts->strings, track.title, &LocString::id);
        if (text == texts->strings.end())
            text = texts->strings.insert(text, {track.title, std::format("BLURMUSIC_TRACK_{}_0", place), {}});
        text->texts.assign(texts->languages.size(), song.title);
    }
    changes.add(folder, "musicctl.lua", bytesOf(withTracks(textOf(*plugin), *tracks)));
    if (texts)
        changes.add(archive->path(), archive->files()[*file], writeLocTable(*texts));
}

} // namespace

Result<std::optional<SoundPlayers::Answer>> BankPlayers::lookUp(const Bank& bank) const
{
    if (extensionOf(bank.inside.empty() ? u8(bank.file) : bank.inside) != "baf")
        return std::nullopt;
    const auto around = Around::of(bank);
    if (!around)
        return std::unexpected(around.error());
    if (!around->hasGraphs())
        return std::nullopt;
    Answer answer;
    for (const Around::Graph& graph : around->graphs) {
        const Place& place = *around->places[graph.place];
        for (const SoundPlayer& player : graph.players) {
            answer.players.push_back({player.name, player.sound, place.path(), place.files()[graph.file]});
            answer.isFixed = answer.isFixed || isForAllLanguages(player.bank);
        }
        answer.isPlaylist = answer.isPlaylist || (graph.players.size() > 2 && MusicList::read(graph.data, around->bank));
    }
    return answer;
}

Result<std::vector<PlaceChange>> BankPlayers::playOthers(const Bank& bank, const std::map<std::string, Song>& sounds) const
{
    const auto around = Around::of(bank);
    if (!around)
        return std::unexpected(around.error());
    std::map<std::string, const Song*> wanted;
    for (const auto& [before, now] : sounds)
        wanted.emplace(toLower(before), &now);
    Changes changes;
    std::map<std::size_t, Song> tracks;
    std::size_t count = 0;
    for (const Around::Graph& graph : around->graphs) {
        std::map<std::size_t, std::string> names;
        for (const SoundPlayer& player : graph.players) {
            const auto now = wanted.find(toLower(player.sound));
            if (now == wanted.end())
                continue;
            if (isForAllLanguages(player.bank))
                return fail(ErrorCode::Unsupported, "{} is played by this name in every language, so it has to stay", player.sound);
            if (graph.place < around->addOns || !around->isElsewhere(player.sound, now->second->sound))
                names.emplace(player.soundAt, now->second->sound);
        }
        if (names.empty())
            continue;
        auto data = withNames(graph.data, names);
        if (!data)
            return std::unexpected(data.error());
        if (auto done = change(*around, graph, std::move(*data), changes); !done)
            return std::unexpected(done.error());
        const auto list = MusicList::read(graph.data, around->bank);
        if (!list)
            continue;
        tracks.clear(); // (the last one counts: that is the version of the game which has the plugin)
        count = list->songs().size();
        for (std::size_t k = 0; k < count; ++k)
            if (const auto now = wanted.find(toLower(list->songs()[k])); now != wanted.end() && !now->second->title.empty())
                tracks.emplace(k, *now->second);
    }
    followPlugin(around->game, count, tracks, changes);
    return changes.take();
}

Result<std::vector<PlaceChange>> BankPlayers::addSongs(const Bank& bank, std::span<const Song> songs, std::span<const Song> changed) const
{
    const auto around = Around::of(bank);
    if (!around)
        return std::unexpected(around.error());
    Changes changes;
    std::map<std::size_t, Song> tracks;
    std::size_t count = 0;
    bool isPlaylist = false;
    for (const Around::Graph& graph : around->graphs) {
        auto list = MusicList::read(graph.data, around->bank);
        if (!list)
            continue;
        isPlaylist = true;
        tracks.clear();
        count = list->songs().size();
        for (std::size_t k = 0; k < count; ++k)
            for (const Song& song : changed)
                if (toLower(song.sound) == toLower(list->songs()[k]))
                    tracks.emplace(k, song);
        ByteBuffer data = graph.data;
        for (const Song& song : songs) {
            if (std::ranges::contains(list->songs(), toLower(song.sound), [](const std::string& one) { return toLower(one); }))
                continue; // it is in it already
            tracks.emplace(list->songs().size(), song);
            auto longer = list->withSong(song.sound);
            if (!longer)
                return std::unexpected(longer.error());
            data = std::move(*longer);
            list = MusicList::read(data, around->bank);
            if (!list || toLower(list->songs().back()) != toLower(song.sound))
                return fail(ErrorCode::Unsupported, "{} can't be added to the game's list of songs", song.sound);
        }
        if (data != graph.data)
            if (auto done = change(*around, graph, std::move(data), changes); !done)
                return std::unexpected(done.error());
    }
    if (!isPlaylist)
        return fail(ErrorCode::NotFound, "nothing plays the sounds of {} one after the other", around->bank);
    followPlugin(around->game, count, tracks, changes);
    return changes.take();
}

Result<std::vector<PlaceChange>> BankPlayers::renameBank(const Bank& bank, std::string_view fileName) const
{
    const auto around = Around::of(bank);
    if (!around)
        return std::unexpected(around.error());
    bool isThere = false; // another copy of it, under the old name
    for (std::size_t i = 1; i < around->addOns; ++i)
        isThere = isThere || around->places[i]->hasBank(around->bank);
    Changes changes;
    for (const Around::Graph& graph : around->graphs) {
        if (graph.place > 0 && isThere)
            continue;
        std::map<std::size_t, std::string> names;
        for (const SoundPlayer& player : graph.players) {
            if (isForAllLanguages(player.bank))
                return fail(ErrorCode::Unsupported, "the game finds this bank by its name in every language, so it has to stay");
            names.emplace(player.bankAt, stemOf(fileName));
        }
        auto data = withNames(graph.data, names);
        if (!data)
            return std::unexpected(data.error());
        if (auto done = change(*around, graph, std::move(*data), changes); !done)
            return std::unexpected(done.error());
    }
    return changes.take();
}

Result<std::vector<fs::path>> BankListKeeper::keepUp(std::span<const fs::path> files) const
{
    std::map<fs::path, std::map<std::string, std::optional<ByteBuffer>>> graphs; // by the folder with the list
    for (const fs::path& file : files) {
        if (!isGraphPath(u8(file)))
            continue;
        auto data = readFile(file); // (or else it is gone)
        graphs[file.parent_path().parent_path()][u8(file.filename())] = data ? std::optional(std::move(*data)) : std::nullopt;
    }
    std::vector<fs::path> changed;
    for (const auto& [folder, those] : graphs) {
        std::error_code ec;
        for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
            if (!isListPath(u8(it->path())) || std::ranges::contains(files, it->path())) // (one that came along is as it should be)
                continue;
            const auto list = readFile(it->path());
            const auto fresh = list ? listFollowing(*list, those) : std::nullopt;
            if (!fresh)
                continue;
            if (auto written = replaceFile(it->path(), *fresh); !written)
                return std::unexpected(written.error());
            changed.push_back(it->path());
        }
    }
    return changed;
}

} // namespace viewer::games::blur
