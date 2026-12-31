#include "BankPlayers.hpp"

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
    [[nodiscard]] bool hasBank(std::string_view name) const { return find(std::string(name) + ".baf").has_value(); }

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

/// What a bank is called, and the archive or add-on that it is in.
struct Home {
    std::string bank;
    fs::path place;

    static Home of(const SoundPlayers::Bank& bank)
    {
        const fs::path file = fs::absolute(bank.file);
        if (!bank.inside.empty())
            return {stemOf(bank.inside), file};
        // On the disk: the add-on is what is around its folder "audio".
        for (fs::path folder = file.parent_path(); folder.has_relative_path(); folder = folder.parent_path())
            if (toLower(u8(folder.filename())) == "audio")
                return {stemOf(u8(file)), folder.parent_path()};
        return {stemOf(u8(file)), file.parent_path()};
    }
};

/// A graph with the components that play from a bank.
struct Graph {
    const Place* place = nullptr;
    std::size_t file = 0;
    ByteBuffer data;
    std::vector<SoundPlayer> players;
};

void keepThoseOf(std::string_view bank, std::vector<SoundPlayer>& players)
{
    std::erase_if(players, [&](const SoundPlayer& player) { return !isBankName(player.bank, bank); });
}

std::vector<Graph> graphsIn(const Place& place, std::string_view bank)
{
    // The list says which graphs need the bank: most of them don't have to be read.
    std::map<std::string, std::vector<std::string>> needs;
    for (std::size_t i = 0; i < place.files().size(); ++i)
        if (isListPath(place.files()[i]))
            if (const auto list = place.read(i))
                needs.merge(readBankList(*list));
    std::vector<Graph> graphs;
    for (std::size_t i = 0; i < place.files().size(); ++i) {
        if (!isGraphPath(place.files()[i]))
            continue;
        const auto line = needs.find(toLower(nameIn(place.files()[i])));
        if (line != needs.end() && std::ranges::none_of(line->second, [&](const std::string& need) { return isBankName(need, bank); }))
            continue;
        auto data = place.read(i);
        auto players = data ? playersOf(*data) : std::unexpected(data.error());
        if (!players)
            continue;
        keepThoseOf(bank, *players);
        if (!players->empty())
            graphs.push_back({&place, i, std::move(*data), std::move(*players)});
    }
    return graphs;
}

/// A bank with all that plays from it.
struct Around {
    std::string bank;                           ///< Its name.
    std::vector<std::unique_ptr<Place>> places; ///< Its own first.
    std::vector<Graph> graphs;

    static Result<Around> of(const SoundPlayers::Bank& bank)
    {
        const Home home = Home::of(bank);
        std::vector<fs::path> wanted{home.place};
        std::error_code ec;
        if (const fs::path beside = home.place.parent_path() / "root.pak"; !bank.inside.empty() && fs::exists(beside, ec) && !fs::equivalent(beside, home.place, ec))
            wanted.push_back(beside);
        Around around{home.bank, {}, {}};
        for (const fs::path& path : wanted) {
            if (auto place = Place::open(path))
                around.places.push_back(std::move(place));
            else if (path == home.place)
                return fail(ErrorCode::NotFound, "{} can't be read", u8(home.place));
        }
        for (const auto& place : around.places)
            if (place == around.places.front() || !place->hasBank(around.bank)) // (otherwise it means its own)
                around.graphs.append_range(graphsIn(*place, around.bank));
        return around;
    }
    /// The same bank for an add-on. That plays nothing of it when it has one of this name itself.
    static Result<Around> ofAddOn(const fs::path& addOn, const SoundPlayers::Bank& bank)
    {
        Around around{Home::of(bank).bank, {}, {}};
        around.places.push_back(Place::open(addOn));
        if (!around.places.front())
            return fail(ErrorCode::NotFound, "{} can't be read", u8(addOn));
        if (!around.places.front()->hasBank(around.bank))
            around.graphs = graphsIn(*around.places.front(), around.bank);
        return around;
    }

    [[nodiscard]] bool hasGraphs() const
    {
        return std::ranges::any_of(places, [](const auto& place) { return place->hasGraphs(); });
    }
    [[nodiscard]] std::vector<SoundPlayers::Player> players() const
    {
        std::vector<SoundPlayers::Player> out;
        for (const Graph& graph : graphs) {
            const auto list = graph.players.size() >= MusicList::kFewest ? MusicList::read(graph.data, bank) : std::nullopt;
            for (const SoundPlayer& player : graph.players)
                out.push_back({player.name, player.sound, graph.place->path(), graph.place->files()[graph.file],
                               list && std::ranges::contains(list->components(), player.component)});
        }
        return out;
    }
};

/// Changes in several places, those of one place together.
class Changes {
public:
    Result<void> add(const Graph& graph, ByteBuffer data)
    {
        const std::string& file = graph.place->files()[graph.file];
        const fs::path& place = graph.place->path();
        if (const std::string why = graph.place->refusal(graph.file); !why.empty())
            return fail(ErrorCode::Unsupported, "{} in {} plays it, and has to stay as it is: {}", nameIn(file), u8(place.filename()), why);
        auto there = std::ranges::find(m_out, place, &PlaceChange::place);
        if (there == m_out.end())
            there = m_out.insert(m_out.end(), PlaceChange{place, {}});
        there->changes.push_back({.kind = ArchiveChange::Kind::Write, .path = file, .name = {}, .data = std::move(data)});
        return {};
    }
    std::vector<PlaceChange> take() { return std::move(m_out); }

private:
    std::vector<PlaceChange> m_out;
};

SoundPlayers::Names inSmallLetters(const SoundPlayers::Names& names)
{
    SoundPlayers::Names out;
    for (const auto& [before, now] : names)
        out.emplace(toLower(before), now);
    return out;
}

/// The graph with other sounds of the bank in the place of these (in small letters), and with another name for the bank itself unless
/// `fileName` is empty.
Result<ByteBuffer> withOthers(const ByteBuffer& graph, std::string_view bank, const SoundPlayers::Names& sounds, std::string_view fileName)
{
    auto players = playersOf(graph);
    if (!players)
        return std::unexpected(players.error());
    keepThoseOf(bank, *players);
    std::map<std::size_t, std::string> names;
    for (const SoundPlayer& player : *players) {
        const auto now = sounds.find(toLower(player.sound));
        if (now == sounds.end() && fileName.empty())
            continue;
        if (isForAllLanguages(player.bank)) {
            if (now == sounds.end())
                return fail(ErrorCode::Unsupported, "the game finds this bank by its name in every language, so it has to stay");
            return fail(ErrorCode::Unsupported, "{} is played by this name in every language, so it has to stay", player.sound);
        }
        if (now != sounds.end()) {
            if (now->second.empty())
                return fail(ErrorCode::Unsupported, "{} still plays {}", player.name, player.sound);
            names.emplace(player.soundAt, now->second);
        }
        if (!fileName.empty())
            names.emplace(player.bankAt, stemOf(fileName));
    }
    return names.empty() ? Result<ByteBuffer>(graph) : withNames(graph, names);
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
    Answer answer{.players = around->players(), .isPlaylist = false, .isFixed = false};
    answer.isPlaylist = std::ranges::any_of(answer.players, &Player::isSong);
    for (const Graph& graph : around->graphs)
        answer.isFixed = answer.isFixed || std::ranges::any_of(graph.players, [](const SoundPlayer& player) { return isForAllLanguages(player.bank); });
    return answer;
}

Result<std::vector<PlaceChange>> BankPlayers::playOthers(const Bank& bank, const Names& sounds) const
{
    const auto around = Around::of(bank);
    if (!around)
        return std::unexpected(around.error());
    const Names wanted = inSmallLetters(sounds);
    Changes changes;
    for (const Graph& graph : around->graphs) {
        auto data = withOthers(graph.data, around->bank, wanted, {});
        if (!data)
            return std::unexpected(data.error());
        if (*data != graph.data)
            if (auto done = changes.add(graph, std::move(*data)); !done)
                return std::unexpected(done.error());
    }
    return changes.take();
}

Result<std::vector<PlaceChange>> BankPlayers::addSongs(const Bank& bank, std::span<const std::string> songs) const
{
    const auto around = Around::of(bank);
    if (!around)
        return std::unexpected(around.error());
    Changes changes;
    bool isPlaylist = false;
    for (const Graph& graph : around->graphs) {
        auto list = MusicList::read(graph.data, around->bank);
        if (!list)
            continue;
        isPlaylist = true;
        ByteBuffer data = graph.data;
        for (const std::string& song : songs) {
            if (std::ranges::contains(list->songs(), toLower(song), [](const std::string& one) { return toLower(one); }))
                continue; // it is in it already
            auto longer = list->withSong(song);
            if (!longer)
                return std::unexpected(longer.error());
            data = std::move(*longer);
            list = MusicList::read(data, around->bank);
            if (!list || toLower(list->songs().back()) != toLower(song))
                return fail(ErrorCode::Unsupported, "{} can't be added to the game's list of songs", song);
        }
        if (data != graph.data)
            if (auto done = changes.add(graph, std::move(data)); !done)
                return std::unexpected(done.error());
    }
    if (!isPlaylist)
        return fail(ErrorCode::NotFound, "nothing plays the sounds of {} one after the other", around->bank);
    return changes.take();
}

Result<std::vector<PlaceChange>> BankPlayers::dropSounds(const Bank& bank, const Names& sounds) const
{
    const auto around = Around::of(bank);
    if (!around)
        return std::unexpected(around.error());
    const Names wanted = inSmallLetters(sounds);
    Changes changes;
    for (const Graph& graph : around->graphs) {
        ByteBuffer data = graph.data;
        auto list = MusicList::read(data, around->bank);
        for (std::size_t k = list ? list->songs().size() : 0; k-- > 0;) {
            if (!wanted.contains(toLower(list->songs()[k])))
                continue;
            std::vector<std::string> rest = list->songs();
            const std::string song = rest[k];
            rest.erase(rest.begin() + static_cast<std::ptrdiff_t>(k));
            auto shorter = list->withoutSong(k);
            if (!shorter)
                return std::unexpected(shorter.error());
            data = std::move(*shorter);
            list = MusicList::read(data, around->bank);
            if (!list || list->songs() != rest)
                return fail(ErrorCode::Unsupported, "{} can't be taken out of the game's list of songs", song);
        }
        auto others = withOthers(data, around->bank, wanted, {});
        if (!others)
            return std::unexpected(others.error());
        if (*others != graph.data)
            if (auto done = changes.add(graph, std::move(*others)); !done)
                return std::unexpected(done.error());
    }
    return changes.take();
}

Result<std::vector<PlaceChange>> BankPlayers::renameBank(const Bank& bank, std::string_view fileName) const
{
    const auto around = Around::of(bank);
    if (!around)
        return std::unexpected(around.error());
    Changes changes;
    for (const Graph& graph : around->graphs) {
        auto data = withOthers(graph.data, around->bank, {}, fileName);
        if (!data)
            return std::unexpected(data.error());
        if (auto done = changes.add(graph, std::move(*data)); !done)
            return std::unexpected(done.error());
    }
    return changes.take();
}

// ---- Add-ons ---------------------------------------------------------------------------------------

std::vector<fs::path> BankPlayers::addOns(const Bank& bank) const
{
    const fs::path home = Home::of(bank).place, game = gameAround(home), folder = game / "addons";
    std::vector<fs::path> out;
    if (game.empty() || home.parent_path() == game || home.parent_path() == folder) // (one of an add-on is its own)
        return out;
    std::error_code ec;
    for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec))
        if (it->is_directory(ec) || toLower(u8(it->path().extension())) == ".pak")
            out.push_back(it->path());
    std::ranges::sort(out);
    return out;
}

Result<std::vector<SoundPlayers::Player>> BankPlayers::playersIn(const fs::path& addOn, const Bank& bank) const
{
    const auto around = Around::ofAddOn(addOn, bank);
    if (!around)
        return std::unexpected(around.error());
    return around->players();
}

Result<std::optional<PlaceChange>> BankPlayers::followIn(const fs::path& addOn, const Bank& bank, const Names& sounds, std::string_view fileName) const
{
    const auto around = Around::ofAddOn(addOn, bank);
    if (!around)
        return std::unexpected(around.error());
    const Names wanted = inSmallLetters(sounds);
    Changes changes;
    for (const Graph& graph : around->graphs) {
        auto data = withOthers(graph.data, around->bank, wanted, fileName);
        if (!data)
            return std::unexpected(data.error());
        if (*data != graph.data)
            if (auto done = changes.add(graph, std::move(*data)); !done)
                return std::unexpected(done.error());
    }
    auto out = changes.take();
    return out.empty() ? std::nullopt : std::optional(std::move(out.front()));
}

// ---- The list of an unpacked add-on ----------------------------------------------------------------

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
