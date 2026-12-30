// What plays the sounds of Blur's banks: sound graphs, the list of the banks that they need, and the game's list of songs. The
// graphs and the little game around them are made here; with BLUR_DIR set, the real ones are checked too.

#include "TestUtil.hpp"

#include "AudioEntity.hpp"
#include "BafBank.hpp"
#include "BankPlayers.hpp"
#include "Localisation.hpp"
#include "MusicList.hpp"
#include "PakArchive.hpp"
#include "PakWriter.hpp"
#include "SoundGraphs.hpp"
#include "viewer/core/ContentRegistry.hpp"
#include "viewer/core/Pack.hpp"
#include "viewer/core/RandomAccessFile.hpp"
#include "viewer/core/Vfs.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdlib>
#include <format>
#include <map>
#include <set>

using namespace viewer;
using namespace viewer::games::blur;

namespace {

std::string textOf(ByteSpan data) { return {reinterpret_cast<const char*>(data.data()), data.size()}; }

ByteBuffer bytesOf(std::string_view text)
{
    const ByteSpan bytes = asBytes(text);
    return {bytes.begin(), bytes.end()};
}

/// Puts a sound graph together, part by part. Every part gets the next number.
class GraphMaker {
public:
    GraphMaker()
    {
        m_out.put("JBOA");
        m_out.put<std::uint16_t>(11);
        m_out.put<std::uint16_t>(2);
        m_out.put<std::uint32_t>(0);
        text("Test");
        m_out.put<std::uint32_t>(0);
        m_out.put<std::uint32_t>(6);
    }
    std::uint16_t variable(std::string_view name)
    {
        part(0x14, name);
        m_out.put(0.0f);
        return m_count++;
    }
    /// `type` 0x3C: a stereo sound that plays once, 0x3F: a mono loop.
    std::uint16_t player(std::uint32_t type, std::string_view name, std::string_view bank, std::string_view sound, std::uint16_t atItsEnd = 0xFFFF)
    {
        part(type, name);
        text(bank);
        text(sound);
        for (int i = 0; i < (type == 0x3F ? 5 : 4); ++i)
            fixed(0);
        link(atItsEnd);
        m_out.put<std::uint32_t>(0);
        return m_count++;
    }
    /// Draws one of `count` numbers.
    std::uint16_t selector(std::string_view name, std::uint16_t count)
    {
        part(0x21, name);
        fixed(0);
        m_out.put<std::uint32_t>(count);
        for (std::uint16_t i = 0; i < count; ++i)
            for (const float value : {static_cast<float>(i), 1.0f, 0.0f, 1.0f})
                fixed(value);
        return m_count++;
    }
    std::uint16_t mixer(std::string_view name, const std::vector<std::uint16_t>& from)
    {
        part(0x49, name);
        fixed(0);
        fixed(1);
        m_out.put<std::uint16_t>(0);
        m_out.put(static_cast<std::uint16_t>(from.size()));
        for (const std::uint16_t one : from) {
            for (int i = 0; i < 2; ++i)
                fixed(0);
            for (int i = 0; i < 2; ++i) {
                link(0xFFFF);
                m_out.put<std::uint32_t>(0);
                fixed(0);
            }
            for (int i = 0; i < 2; ++i)
                fixed(1);
            link(one, 19);
        }
        return m_count++;
    }
    std::uint16_t script(std::string_view name, const std::vector<std::uint32_t>& words)
    {
        part(0xBD, name);
        m_out.put(static_cast<std::uint32_t>(words.size()));
        for (const std::uint32_t word : words)
            m_out.put(word);
        return m_count++;
    }
    [[nodiscard]] std::uint16_t next() const noexcept { return m_count; }
    ByteBuffer finish()
    {
        m_out.patch<std::uint32_t>(0x10, m_count);
        m_out.patch<std::uint32_t>(8, static_cast<std::uint32_t>(m_out.bytes.size()));
        m_out.put(m_pool);
        return std::move(m_out.bytes);
    }

private:
    void part(std::uint32_t type, std::string_view name)
    {
        m_out.put(type);
        text(name);
    }
    void text(std::string_view words)
    {
        m_out.put(static_cast<std::uint32_t>(m_pool.size()));
        m_pool.append(words).push_back('\0');
    }
    void link(std::uint16_t part, std::uint16_t port = 0)
    {
        m_out.put(part);
        m_out.put(port);
    }
    void fixed(float value)
    {
        link(0xFFFF);
        m_out.put(value);
    }

    test::Writer m_out;
    std::string m_pool;
    std::uint16_t m_count = 0;
};

std::uint32_t real(float value) { return std::bit_cast<std::uint32_t>(value); }
std::uint32_t part(std::uint32_t number) { return number << 16; }

const std::vector<std::string> kSongs{"First", "Second", "Third", "Fourth"};

/// What plays the music: one of four songs is drawn by lot (as the game does it), or they come one after the other in an order
/// of their own (as Blur Map Builder does it).
ByteBuffer musicGraph(bool isInOrder)
{
    GraphMaker graph;
    const std::uint16_t index = graph.variable("Index");
    const std::uint16_t ended = 1 + 4 + 1 + 1; // the script behind the songs, the draw and the mixer
    std::vector<std::uint16_t> songs;
    for (std::size_t i = 0; i < kSongs.size(); ++i)
        songs.push_back(graph.player(0x3C, std::format("Song{:02}", i), "Music", kSongs[i], ended));
    const std::uint16_t draw = graph.selector("Draw", 4);
    graph.mixer("Mixer", songs);
    const std::uint16_t play = ended + 1;
    REQUIRE(graph.next() == ended);
    graph.script("Next", {0x1000, part(draw), 0, 0x1200, part(play), 0x1202});
    const std::vector<std::size_t> order = isInOrder ? std::vector<std::size_t>{2, 0, 3, 1} : std::vector<std::size_t>{0, 1, 2, 3};
    const std::uint32_t caseSize = isInOrder ? 8 : 4;
    std::vector<std::uint32_t> words;
    for (std::uint32_t i = 0; i < 4; ++i)
        for (const std::uint32_t word : {0x1317u, part(isInOrder ? index : draw), real(static_cast<float>(i)), 0x1101u, 21 + caseSize * i})
            words.push_back(word);
    words.push_back(0x1202);
    for (std::size_t i = 0; i < 4; ++i) {
        for (const std::uint32_t word : {0x1000u, part(songs[order[i]]), 0u})
            words.push_back(word);
        if (isInOrder)
            for (const std::uint32_t word : {0x1004u, real(static_cast<float>((i + 1) % 4)), 0x1002u, part(index)})
                words.push_back(word);
        words.push_back(0x1202);
    }
    REQUIRE(graph.script("Play", words) == play);
    words.clear();
    for (const std::uint16_t song : songs)
        for (const std::uint32_t word : {0x1000u, part(song), 1u})
            words.push_back(word);
    words.push_back(0x1202);
    graph.script("Stop", words);
    return graph.finish();
}

/// Runs the scripts of a graph and notes what they tell the sounds.
class Machine {
public:
    explicit Machine(ByteBuffer graph) : m_graph(std::move(graph)), m_entity(parseAudioEntity(m_graph).value())
    {
        for (const SoundPlayer& player : playersOf(m_graph).value())
            m_sounds[player.component] = player.sound;
    }
    /// The number of a component.
    [[nodiscard]] std::size_t find(std::string_view name) const
    {
        const auto found = std::ranges::find(m_entity.components, name, &AudioEntity::Component::name);
        REQUIRE(found != m_entity.components.end());
        return static_cast<std::size_t>(found - m_entity.components.begin());
    }
    void set(std::size_t component, float value) { m_values[component] = value; }
    [[nodiscard]] float get(std::size_t component) const { return m_values.contains(component) ? m_values.at(component) : 0.0f; }
    /// The sounds that a script starts, and those that it stops.
    std::vector<std::string> started, stopped;
    void run(std::size_t script, int depth = 0)
    {
        REQUIRE(depth < 10);
        const AudioEntity::List& words = m_entity.components[script].lists.front();
        const auto word = [&](std::size_t i) { return loadScalar<std::uint32_t>(m_graph, words.first + 4 * i); };
        float pushed = 0;
        bool isEqual = false;
        for (std::size_t at = 0, steps = 0; at < words.count; ++steps) {
            REQUIRE(steps < 5000);
            switch (word(at)) {
            case 0x1000: {
                const std::size_t target = word(at + 1) >> 16;
                if (m_sounds.contains(target))
                    (word(at + 2) == 1 ? stopped : started).push_back(m_sounds.at(target));
                at += 3;
                break;
            }
            case 0x1002: m_values[word(at + 1) >> 16] = pushed; at += 2; break;
            case 0x1004: pushed = std::bit_cast<float>(word(at + 1)); at += 2; break;
            case 0x1317: isEqual = get(word(at + 1) >> 16) == std::bit_cast<float>(word(at + 2)); at += 3; break;
            case 0x1101: at = isEqual ? word(at + 1) : at + 2; break;
            case 0x1102: at = isEqual ? at + 2 : word(at + 1); break;
            case 0x1200: run(word(at + 1) >> 16, depth + 1); at += 2; break;
            case 0x1202: return;
            default: FAIL("unknown instruction " << word(at));
            }
        }
        FAIL("the script runs past its end");
    }
    const AudioEntity& entity() const noexcept { return m_entity; }

private:
    ByteBuffer m_graph;
    AudioEntity m_entity;
    std::map<std::size_t, std::string> m_sounds;
    std::map<std::size_t, float> m_values;
};

/// A bank with these sounds, a tenth of a second each.
ByteBuffer bank(std::string_view name, const std::vector<std::string>& sounds, std::uint16_t channels = 2, bool isLooped = false)
{
    test::Writer empty;
    empty.put("BANK");
    empty.put<std::uint32_t>(0x34);
    empty.put<std::uint32_t>(4);
    empty.put<std::uint32_t>(0);
    empty.put<std::uint16_t>(0);
    empty.put(name);
    empty.bytes.resize(0x34);
    BankChange change;
    for (const std::string& sound : sounds) {
        PackedSound packed = BafFormat().pack({48'000, channels, std::vector<std::int16_t>(4'800u * channels, 1'000)}, nullptr);
        packed.isLooped = isLooped;
        change.additions.push_back({sound, std::move(packed)});
    }
    return BafFormat().rebuild(empty.bytes, change).value();
}

using Files = std::map<std::string, ByteBuffer>;

void writeFiles(const std::filesystem::path& folder, const Files& files)
{
    for (const auto& [path, data] : files)
        REQUIRE(writeFile(folder / path, data));
}

void writeArchive(const std::filesystem::path& path, const Files& files)
{
    std::vector<PakSource> sources;
    for (const auto& [name, data] : files)
        sources.push_back({name, [data] { return Result<ByteBuffer>(data); }, std::chrono::system_clock::now()});
    std::filesystem::create_directories(path.parent_path());
    REQUIRE(writePak(path, sources));
}

ByteBuffer readFrom(const std::filesystem::path& archive, std::string_view path)
{
    const auto pak = PakArchive::open(archive).value();
    const auto found = std::ranges::find(pak->entries(), path, &ArchiveEntry::path);
    REQUIRE(found != pak->entries().end());
    return pak->read(static_cast<std::size_t>(found - pak->entries().begin())).value();
}

/// The changes that belong to a place, or none.
const std::vector<ArchiveChange>* changesAt(const std::vector<PlaceChange>& changes, const std::filesystem::path& place)
{
    const auto found = std::ranges::find(changes, place, &PlaceChange::place);
    return found == changes.end() ? nullptr : &found->changes;
}

/// Who plays a sound: "Song00@root.pak", in alphabetical order.
std::vector<std::string> playing(const SoundPlayers::Answer& answer, std::string_view sound)
{
    std::vector<std::string> out;
    for (const SoundPlayers::Player& player : answer.players)
        if (toLower(player.sound) == toLower(sound))
            out.push_back(player.name + "@" + player.place.filename().string());
    std::ranges::sort(out);
    return out;
}

} // namespace

TEST_CASE("Sound graphs say which sounds they play")
{
    const ByteBuffer graph = musicGraph(false);
    const auto players = playersOf(graph);
    REQUIRE(players);
    REQUIRE(players->size() == 4);
    CHECK((*players)[1].name == "Song01");
    CHECK((*players)[1].bank == "Music");
    CHECK((*players)[1].sound == "Second");
    CHECK((*players)[1].component == 2);
    CHECK((*players)[1].channels == 2);
    CHECK_FALSE((*players)[1].isLooping);

    // Another name: a text that is there is used again, a new one comes behind the others.
    const auto same = withNames(graph, {{(*players)[0].soundAt, "Third"}});
    REQUIRE(same);
    CHECK(same->size() == graph.size());
    CHECK(playersOf(*same)->front().sound == "Third");
    const auto longer = withNames(graph, {{(*players)[0].soundAt, "Anthem"}, {(*players)[1].bankAt, "Others"}});
    REQUIRE(longer);
    CHECK(longer->size() == graph.size() + 14);
    CHECK(playersOf(*longer)->at(0).sound == "Anthem");
    CHECK(playersOf(*longer)->at(1).bank == "Others");
    CHECK(playersOf(*longer)->at(2).sound == "Third");

    CHECK(isBankName("Music", "music"));
    CHECK_FALSE(isBankName("Music", "MusicB"));
    CHECK(isBankName("VoiceOverUI_[LNG]", "voiceoverui_de"));
    CHECK_FALSE(isBankName("VoiceOverUI_[LNG]", "voiceoverui"));
    CHECK(isGraphPath("audio/dat/x.dat"));
    CHECK(isGraphPath("C:\\Games\\addons\\car\\audio\\dat\\X.DAT"));
    CHECK_FALSE(isGraphPath("audio/x.dat"));
    CHECK_FALSE(isGraphPath("myaudio/dat/x.dat"));
    CHECK_FALSE(isGraphPath("audio/dat/old/x.dat"));
}

TEST_CASE("The list of the banks follows the graphs")
{
    const ByteBuffer list = bytesOf("Music.dat,Music.baf,;\r\nquiet.dat,nil,;\r\n");
    const auto needs = readBankList(list);
    CHECK(needs.at("music.dat") == std::vector<std::string>{"Music"});
    CHECK(needs.at("quiet.dat").empty());

    const ByteBuffer graph = musicGraph(false);
    CHECK_FALSE(listFollowing(list, {{"music.dat", graph}})); // it is right already
    GraphMaker other;
    other.player(0x3F, "Engine", "Engine_V8", "idle");
    other.player(0x3C, "Bang", "Pickups", "bang");
    other.player(0x3C, "Bang2", "PICKUPS", "bang2");
    const auto changed = listFollowing(list, {{"music.dat", other.finish()}, {"new.dat", graph}, {"quiet.dat", std::nullopt}});
    REQUIRE(changed);
    CHECK(textOf(*changed) == "Music.dat,Engine_V8.baf,Pickups.baf,;\r\nnew.dat,Music.baf,;\r\n");
    GraphMaker silent;
    silent.variable("Nothing");
    CHECK(textOf(listFollowing(list, {{"music.dat", silent.finish()}}).value()) == "Music.dat,nil,;\r\nquiet.dat,nil,;\r\n");
}

TEST_CASE("A song more in the game's list of songs")
{
    for (const bool isInOrder : {false, true}) {
        INFO((isInOrder ? "in order" : "by lot"));
        const ByteBuffer graph = musicGraph(isInOrder);
        auto list = MusicList::read(graph, "music");
        REQUIRE(list);
        CHECK(list->songs() == (isInOrder ? std::vector<std::string>{"Third", "First", "Fourth", "Second"} : kSongs));
        CHECK_FALSE(MusicList::read(graph, "Other"));

        // Two more, the second into the result of the first.
        const auto five = list->withSong("Fifth");
        REQUIRE(five);
        const auto six = MusicList::read(*five, "Music")->withSong("Sixth");
        REQUIRE(six);
        const auto songs = MusicList::read(*six, "Music")->songs();
        REQUIRE(songs.size() == 6);
        CHECK(songs[3] == list->songs()[3]);
        CHECK(songs[4] == "Fifth");
        CHECK(songs[5] == "Sixth");

        Machine machine(*six);
        const std::size_t play = machine.find("Play");
        const std::size_t what = machine.find(isInOrder ? "Index" : "Draw");
        for (std::size_t k = 0; k < 6; ++k) {
            machine.set(what, static_cast<float>(k));
            machine.started.clear();
            machine.run(play);
            CHECK(machine.started == std::vector<std::string>{songs[k]});
            if (isInOrder)
                CHECK(machine.get(what) == static_cast<float>((k + 1) % 6)); // after the last comes the first
        }
        machine.set(what, 6);
        machine.started.clear();
        machine.run(play);
        CHECK(machine.started.empty());
        machine.run(machine.find("Stop"));
        CHECK(std::set(machine.stopped.begin(), machine.stopped.end()) == std::set<std::string>{"First", "Second", "Third", "Fourth", "Fifth", "Sixth"});

        // The new one is in the draw and in the mixer, and what follows a song follows it as well.
        const AudioEntity& entity = machine.entity();
        CHECK(entity.components[machine.find("Draw")].lists.front().count == 6);
        CHECK(entity.components[machine.find("Mixer")].lists.back().count == 6);
        const std::size_t fresh = machine.find("Song05");
        CHECK(fresh == entity.components.size() - 1);
        CHECK(loadScalar<std::uint16_t>(*six, entity.components[machine.find("Mixer")].links.back()) == fresh);
        CHECK(loadScalar<std::uint16_t>(*six, entity.components[fresh].links.back()) == machine.find("Next"));
        CHECK(decompileAudioEntity(*six));
    }
    // A graph with songs that something else starts: that is left alone.
    ByteBuffer strange = musicGraph(true);
    const AudioEntity entity = parseAudioEntity(strange).value();
    const AudioEntity::List& words = entity.components[8].lists.front();
    storeScalar(strange, words.first + 4 * (21 + 8 + 4), real(3)); // the second song goes on with the fourth
    REQUIRE(MusicList::read(strange, "Music"));
    CHECK_FALSE(MusicList::read(strange, "Music")->withSong("Fifth"));
}

TEST_CASE("The table of the music plugin")
{
    const std::string plugin = "local M = {}\nlocal TRACKS = { { 100, 340.0 }, { 101, 208.6, 555, 556 } }   -- { {title, seconds}, ... }\nreturn M\n";
    auto tracks = readTracks(plugin);
    REQUIRE(tracks);
    REQUIRE(tracks->size() == 2);
    CHECK((*tracks)[1].title == 101);
    CHECK((*tracks)[1].seconds == 208.6);
    CHECK((*tracks)[1].more == ", 555, 556");
    CHECK(withTracks(plugin, *tracks) == plugin);
    tracks->push_back({102, 61.25, {}});
    CHECK(withTracks(plugin, *tracks).contains("{ 101, 208.6, 555, 556 }, { 102, 61.2 } }   -- "));
    CHECK_FALSE(readTracks("return {}"));
    CHECK(readTracks("local TRACKS = {}")->empty());
}

TEST_CASE("Graphs follow the sounds of a bank, in the game and in add-ons")
{
    // A game with its music in one archive and what plays it in another, twice: "rebrn" is a second version of the game.
    const test::TempDir folder("sound_game");
    const std::filesystem::path game = folder.path / "Blur";
    GraphMaker pickups;
    pickups.player(0x3F, "Hum", "Pickups", "hum");
    pickups.player(0x3C, "Voice", "Voices_[LNG]", "hello");
    const Files root{{"audio/dat/music.dat", musicGraph(true)},
                     {"audio/dat/pickups.dat", pickups.finish()},
                     {"audio/pickups.baf", bank("Pickups", {"hum", "spare"}, 1, true)},
                     {"audio/voices_en.baf", bank("Voices_en", {"hello"})},
                     {"audio/datbanklists.wbl", bytesOf("music.dat,Music.baf,;\r\npickups.dat,Pickups.baf,Voices_[LNG].baf,;\r\n")}};
    writeFiles(game, {{"Blur.exe", bytesOf("MZ")}});
    writeArchive(game / "cache" / "root.pak", root);
    writeArchive(game / "rebrn" / "root.pak", root);
    writeArchive(game / "cache" / "root_streaming.pak", {{"music.baf", bank("Music", {"First", "Second", "Third", "Fourth", "Spare"})}});
    // An add-on in one file and another as a folder: both also play a sound of the game's.
    const auto carGraph = [](const std::string& own) {
        GraphMaker graph;
        graph.player(0x3F, "Engine", own, "idle");
        graph.player(0x3F, "TheirHum", "Pickups", "HUM");
        graph.player(0x3C, "Radio", "Music", "second");
        return graph.finish();
    };
    writeArchive(game / "addons" / "red.pak", {{"audio/dat/red.dat", carGraph("Red")},
                                               {"audio/red.baf", bank("Red", {"idle", "new"}, 1, true)},
                                               {"audio/red.wbl", bytesOf("red.dat,Red.baf,Pickups.baf,Music.baf,;\r\n")}});
    writeFiles(game / "addons" / "blue", {{"audio/dat/blue.dat", carGraph("Blue")},
                                          {"audio/blue.baf", bank("Blue", {"idle"}, 1, true)},
                                          {"audio/blue.wbl", bytesOf("blue.dat,Blue.baf,Pickups.baf,Music.baf,;\r\n")}});
    const BankPlayers graphs;
    const SoundPlayers::Bank music{game / "cache" / "root_streaming.pak", "music.baf"};

    SECTION("who plays what")
    {
        const auto answer = graphs.lookUp(music).value();
        REQUIRE(answer);
        CHECK(answer->isPlaylist);
        CHECK_FALSE(answer->isFixed);
        CHECK(playing(*answer, "Second") == std::vector<std::string>{"Radio@blue", "Radio@red.pak", "Song01@root.pak", "Song01@root.pak"});
        CHECK(playing(*answer, "Spare").empty());

        const auto hum = graphs.lookUp({game / "cache" / "root.pak", "audio/pickups.baf"}).value();
        REQUIRE(hum);
        CHECK_FALSE(hum->isPlaylist);
        CHECK(playing(*hum, "hum") == std::vector<std::string>{"Hum@root.pak", "TheirHum@blue", "TheirHum@red.pak"}); // (rebrn has its own)
        CHECK(graphs.lookUp({game / "cache" / "root.pak", "audio/voices_en.baf"}).value()->isFixed);

        const auto red = graphs.lookUp({game / "addons" / "red.pak", "audio/red.baf"}).value();
        CHECK(playing(*red, "idle") == std::vector<std::string>{"Engine@red.pak"});
        CHECK(playing(*red, "new").empty());
        const auto blue = graphs.lookUp({game / "addons" / "blue" / "audio" / "blue.baf", ""}).value();
        CHECK(playing(*blue, "idle") == std::vector<std::string>{"Engine@blue"});

        // On its own, nobody can know.
        writeArchive(folder.path / "sub" / "alone.pak", {{"music.baf", bank("Music", {"First"})}});
        CHECK_FALSE(graphs.lookUp({folder.path / "sub" / "alone.pak", "music.baf"}).value());
        CHECK_FALSE(graphs.lookUp({folder.path / "sub" / "none.pak", "music.baf"}));
    }
    SECTION("another name")
    {
        const auto changes = graphs.playOthers(music, {{"Second", {"Encore", "", 0}}});
        REQUIRE(changes);
        CHECK(changes->size() == 4); // both versions of the game, and both add-ons
        const auto* red = changesAt(*changes, game / "addons" / "red.pak");
        REQUIRE(red);
        REQUIRE(red->size() == 1);
        CHECK(red->front().path == "audio/dat/red.dat");
        CHECK(playersOf(red->front().data)->back().sound == "Encore");
        const auto* first = changesAt(*changes, game / "cache" / "root.pak");
        REQUIRE(first);
        CHECK(MusicList::read(first->front().data, "Music")->songs() == std::vector<std::string>{"Third", "First", "Fourth", "Encore"});

        // A bank that both versions of the game have: with another name in one, add-ons still find the old one in the other.
        const auto hum = graphs.playOthers({game / "cache" / "root.pak", "audio/pickups.baf"}, {{"hum", {"buzz", "", 0}}});
        REQUIRE(hum);
        REQUIRE(hum->size() == 1);
        CHECK(hum->front().place == game / "cache" / "root.pak");
        CHECK(playersOf(hum->front().changes.front().data)->front().sound == "buzz");
        // …but they can play one that is in both.
        CHECK(graphs.playOthers({game / "cache" / "root.pak", "audio/pickups.baf"}, {{"hum", {"spare", "", 0}}})->size() == 3);
        CHECK_FALSE(graphs.playOthers({game / "cache" / "root.pak", "audio/voices_en.baf"}, {{"hello", {"bye", "", 0}}}));
        CHECK(graphs.playOthers(music, {{"Spare", {"Other", "", 0}}})->empty());
    }
    SECTION("a song more, with the music plugin")
    {
        LocTable texts{{"en", "de"}, {{7, "HUD_LAP", {"Lap", "Runde"}}}};
        for (std::uint32_t i = 0; i < 4; ++i)
            texts.strings.push_back({900 + i, std::format("BLURMUSIC_TRACK_{}_0", i), {"Old", "Alt"}});
        writeArchive(game / "rebrn" / "gamedata.pak", {{"gamedata/xt/loc/hud.loc", writeLocTable(texts)}});
        writeFiles(game / "amax" / "plugins" / "musicctl", {{"musicctl.lua", bytesOf("local TRACKS = { { 900, 1.0 }, { 901, 2.0 }, { 902, 3.0 }, { 903, 4.0 } }\n")}});

        const std::vector<SoundPlayers::Song> songs{{"Spare", "A Band - Spare", 12.34}, {"First", "It is there", 1}};
        const auto changes = graphs.addSongs(music, songs);
        REQUIRE(changes);
        CHECK(changes->size() == 4);
        for (const char* version : {"cache", "rebrn"}) {
            const auto* graph = changesAt(*changes, game / version / "root.pak");
            REQUIRE(graph);
            CHECK(MusicList::read(graph->front().data, "Music")->songs() == std::vector<std::string>{"Third", "First", "Fourth", "Second", "Spare"});
        }
        const auto* plugin = changesAt(*changes, game / "amax" / "plugins" / "musicctl");
        REQUIRE(plugin);
        CHECK(textOf(plugin->front().data) == "local TRACKS = { { 900, 1.0 }, { 901, 2.0 }, { 902, 3.0 }, { 903, 4.0 }, { 904, 12.3 } }\n");
        const auto* loc = changesAt(*changes, game / "rebrn" / "gamedata.pak");
        REQUIRE(loc);
        const LocTable after = readLocTable(loc->front().data).value();
        const auto title = std::ranges::find(after.strings, 904u, &LocString::id);
        REQUIRE(title != after.strings.end());
        CHECK(title->key == "BLURMUSIC_TRACK_4_0");
        CHECK(title->texts == std::vector<std::string>{"A Band - Spare", "A Band - Spare"});

        // Instead of another: its place in the table gets the new time and title.
        const auto instead = graphs.playOthers(music, {{"Fourth", {"Spare", "Spare Song", 50}}});
        REQUIRE(instead);
        CHECK(textOf(changesAt(*instead, game / "amax" / "plugins" / "musicctl")->front().data).contains("{ 901, 2.0 }, { 902, 50.0 }, { 903, 4.0 }"));
        // Only another name: they stay as they are.
        CHECK_FALSE(changesAt(graphs.playOthers(music, {{"Fourth", {"Four", "", 0}}}).value(), game / "amax" / "plugins" / "musicctl"));

        CHECK_FALSE(graphs.addSongs({game / "cache" / "root.pak", "audio/pickups.baf"}, songs));

        // A new one, while another one gets other contents: both are in the same table.
        const std::vector<SoundPlayers::Song> fresh{{"Spare", "A Band - Spare", 12.34}}, changed{{"first", "First, Longer", 77}, {"Unheard", "Not in the list", 5}};
        const auto both = graphs.addSongs(music, fresh, changed);
        REQUIRE(both);
        CHECK(textOf(changesAt(*both, game / "amax" / "plugins" / "musicctl")->front().data)
              == "local TRACKS = { { 900, 1.0 }, { 901, 77.0 }, { 902, 3.0 }, { 903, 4.0 }, { 904, 12.3 } }\n");
        const LocTable titles = readLocTable(changesAt(*both, game / "rebrn" / "gamedata.pak")->front().data).value();
        CHECK(std::ranges::find(titles.strings, 901u, &LocString::id)->texts.front() == "First, Longer");
        CHECK(std::ranges::find(titles.strings, 904u, &LocString::id)->texts.front() == "A Band - Spare");
    }
    SECTION("a bank with another name")
    {
        const auto changes = graphs.renameBank(music, "Radio.baf");
        REQUIRE(changes);
        CHECK(changes->size() == 4);
        const auto* blue = changesAt(*changes, game / "addons" / "blue");
        REQUIRE(blue);
        CHECK(blue->front().path == "audio/dat/blue.dat");
        CHECK(playersOf(blue->front().data)->back().bank == "Radio");
        CHECK(graphs.renameBank({game / "cache" / "root.pak", "audio/pickups.baf"}, "Things.baf")->size() == 1); // rebrn still has the old one
        CHECK_FALSE(graphs.renameBank({game / "cache" / "root.pak", "audio/voices_en.baf"}, "Voices_gb.baf"));
    }
    SECTION("the list of an archive follows its graphs")
    {
        const std::filesystem::path red = game / "addons" / "red.pak";
        const auto change = [&red](ArchiveChange one) { return PakArchive::open(red).value()->change(std::span(&one, 1)); };
        const auto list = [&red] { return textOf(readFrom(red, "audio/red.wbl")); };
        GraphMaker graph;
        graph.player(0x3F, "Engine", "Blue", "idle");
        const ByteBuffer fresh = graph.finish();

        auto pak = PakArchive::open(red).value();
        const auto entries = pak->entries();
        const auto index = static_cast<std::size_t>(std::ranges::find(entries, "audio/dat/red.dat", &ArchiveEntry::path) - entries.begin());
        auto report = pak->replace(index, fresh);
        REQUIRE(report);
        CHECK(report->along == std::vector<std::string>{"audio/red.wbl"});
        CHECK(list() == "red.dat,Blue.baf,;\r\n");
        CHECK(readFrom(red, "audio/dat/red.dat") == fresh);
        CHECK(PakArchive::open(red).value()->replace(index, fresh)->along.empty()); // nothing new

        report = change({.kind = ArchiveChange::Kind::Write, .path = "audio/dat/horn.dat", .name = {}, .data = musicGraph(false)});
        REQUIRE(report);
        CHECK(report->along == std::vector<std::string>{"audio/red.wbl"});
        CHECK(list() == "red.dat,Blue.baf,;\r\nhorn.dat,Music.baf,;\r\n");
        REQUIRE(change({.kind = ArchiveChange::Kind::Rename, .path = "audio/dat/horn.dat", .name = "loud.dat", .data = {}}));
        CHECK(list() == "red.dat,Blue.baf,;\r\nloud.dat,Music.baf,;\r\n");
        REQUIRE(change({.kind = ArchiveChange::Kind::Remove, .path = "audio/dat/red.dat", .name = {}, .data = {}}));
        CHECK(list() == "loud.dat,Music.baf,;\r\n");
        report = change({.kind = ArchiveChange::Kind::Write, .path = "readme.txt", .name = {}, .data = bytesOf("hello")});
        REQUIRE(report);
        CHECK(report->along.empty());
    }
    SECTION("and that of a folder")
    {
        const std::filesystem::path blue = game / "addons" / "blue" / "audio";
        GraphMaker graph;
        graph.player(0x3F, "Engine", "Red", "idle");
        ContentRegistry content;
        content.addListKeeper(std::make_shared<BankListKeeper>());
        Vfs vfs;
        vfs.mountDirectory(game / "addons" / "blue", content);
        const VfsNode* node = vfs.findByName("blue.dat");
        REQUIRE(node);
        const auto report = vfs.replace(*node, graph.finish());
        REQUIRE(report);
        CHECK(report->along == std::vector<std::string>{"blue.wbl"});
        CHECK(textOf(readFile(blue / "blue.wbl").value()) == "blue.dat,Red.baf,;\r\n");

        std::filesystem::remove(blue / "dat" / "blue.dat");
        const std::vector<std::filesystem::path> gone{blue / "dat" / "blue.dat"};
        std::vector<std::string> warnings;
        CHECK(content.keepLists(gone, warnings) == std::vector<std::filesystem::path>{blue / "blue.wbl"});
        CHECK(warnings.empty());
        CHECK(readFile(blue / "blue.wbl")->empty());
    }
    SECTION("the names in the text of a graph")
    {
        ContentRegistry content;
        content.addArchiveFormat(std::make_shared<PakFormat>());
        Vfs vfs;
        vfs.mountDirectory(game, content);
        const VfsNode* node = vfs.findByName("red.dat");
        REQUIRE(node);
        const ByteBuffer graph = vfs.read(*node).value();
        const DecompileContext context = vfs.decompileContext(*node);
        const std::string text = decompileAudioEntity(graph).value();
        const auto with = [&](std::string_view before, std::string_view now, const DecompileContext& around) {
            std::string edited = text;
            edited.replace(edited.find(before), before.size(), now);
            return AudioEntityDecompiler().recompile(graph, edited, around);
        };
        const auto fresh = with("wave      \"idle\"", "wave \"new\"", context);
        REQUIRE(fresh);
        CHECK(playersOf(*fresh)->front().sound == "new");
        CHECK(playersOf(*fresh)->back().sound == "second");
        const auto missing = with("\"idle\"", "\"idel\"", context);
        REQUIRE_FALSE(missing);
        CHECK(missing.error().message == "line 14: there is no sound called idel in Red.baf");
        const auto noBank = with("\"Red\"", "\"Rad\"", context);
        REQUIRE_FALSE(noBank);
        CHECK(noBank.error().message == "line 13: there is no Rad.baf in the open files");
        const auto stereo = with("bank      \"Red\"\n    wave      \"idle\"", "bank \"Music\"\n wave \"First\"", context);
        REQUIRE_FALSE(stereo);
        CHECK(stereo.error().message == "line 14: First is stereo, and Engine only plays mono sounds");
        CHECK_FALSE(with("\"idle\"", "new", context)); // no quotes
        CHECK(with("\"idle\"", "\"idel\"", {})); // without the game nobody can know
    }
}

TEST_CASE("Changes in several places are made, or none of them")
{
    const test::TempDir folder("places");
    const std::filesystem::path pak = folder.path / "root.pak", loose = folder.path / "addon";
    const ByteBuffer graph = musicGraph(false), other = musicGraph(true);
    const std::string list = "x.dat,Music.baf,;\r\n";
    writeArchive(pak, {{"audio/dat/x.dat", graph}, {"audio/list.wbl", bytesOf(list)}, {"songs/a.jpg", bytesOf("cover")}});
    writeFiles(loose, {{"audio/dat/x.dat", graph}, {"audio/list.wbl", bytesOf(list)}, {"old.txt", bytesOf("old")}});
    ContentRegistry content;
    content.addArchiveFormat(std::make_shared<PakFormat>());
    content.addListKeeper(std::make_shared<BankListKeeper>());
    using Kind = ArchiveChange::Kind;
    const auto write = [](std::string path, ByteBuffer data) { return ArchiveChange{.kind = Kind::Write, .path = std::move(path), .name = {}, .data = std::move(data)}; };
    const PlaceChange inPak{pak, {write("audio/dat/y.dat", other), {.kind = Kind::Rename, .path = "songs/a.jpg", .name = "b.jpg", .data = {}}}};
    const PlaceChange inFolder{loose, {write("audio/dat/y.dat", other), write("old.txt", bytesOf("new")), {.kind = Kind::Remove, .path = "audio/dat/x.dat", .name = {}, .data = {}}}};
    const auto isAsBefore = [&] {
        const auto files = PakArchive::open(pak).value();
        return files->entries().size() == 3 && readFrom(pak, "songs/a.jpg") == bytesOf("cover") && textOf(readFrom(pak, "audio/list.wbl")) == list
               && textOf(readFile(loose / "old.txt").value()) == "old" && textOf(readFile(loose / "audio" / "list.wbl").value()) == list
               && readFile(loose / "audio" / "dat" / "x.dat").value() == graph && !std::filesystem::exists(loose / "audio" / "dat" / "y.dat");
    };
    REQUIRE(isAsBefore());

    // The last one can't be made: the others are taken back.
    const PlaceChange impossible{folder.path / "none.pak", {write("a.txt", bytesOf("a"))}};
    CHECK_FALSE(pack::change(std::vector{inPak, inFolder, impossible}, content));
    CHECK(isAsBefore());

    const auto done = pack::change(std::vector{inPak, inFolder}, content);
    REQUIRE(done);
    CHECK(done->along == std::vector<std::string>{"audio/list.wbl", "audio/list.wbl"});
    CHECK(textOf(readFrom(pak, "audio/list.wbl")) == list + "y.dat,Music.baf,;\r\n");
    CHECK(readFrom(pak, "songs/b.jpg") == bytesOf("cover"));
    CHECK(textOf(readFile(loose / "audio" / "list.wbl").value()) == "y.dat,Music.baf,;\r\n");
    CHECK(textOf(readFile(loose / "old.txt").value()) == "new");
}

TEST_CASE("Real Blur sounds and what plays them (set BLUR_DIR to enable)")
{
    const char* dir = std::getenv("BLUR_DIR");
    if (!dir) {
        SUCCEED("BLUR_DIR not set; skipping");
        return;
    }
    const std::filesystem::path game = dir;
    const auto pak = PakArchive::open(game / "cache" / "root.pak").value();
    const auto entries = pak->entries();
    std::map<std::string, ByteBuffer> graphs;
    ByteBuffer list;
    for (std::size_t i = 0; i < entries.size(); ++i) {
        if (isGraphPath(entries[i].path))
            graphs.emplace(entries[i].path.substr(entries[i].path.rfind('/') + 1), pak->read(i).value());
        else if (entries[i].path == "audio/datbanklists.wbl")
            list = pak->read(i).value();
    }
    REQUIRE(graphs.size() >= 365);
    std::map<std::string, std::optional<ByteBuffer>> all;
    for (const auto& [name, graph] : graphs)
        all.emplace(name, graph);
    CHECK_FALSE(listFollowing(list, all)); // every line of the game's own list is what this makes of its graphs

    // Every sound of a graph is in its bank, and is what the player needs.
    const BankPlayers players;
    std::size_t looked = 0, silent = 0;
    for (std::size_t i = 0; i < entries.size(); ++i) {
        if (extensionOf(entries[i].path) != "baf")
            continue;
        INFO(entries[i].path);
        const auto answer = players.lookUp({game / "cache" / "root.pak", entries[i].path});
        REQUIRE(answer);
        REQUIRE(*answer);
        const auto opened = BafFormat().open(memorySource(pak->read(i).value())).value();
        for (const SoundInfo& sound : opened->sounds())
            silent += playing(**answer, sound.name).empty();
        ++looked;
    }
    CHECK(looked >= 126);
    CHECK(silent == 59); // left over from when the game was made

    // The music: another song gets what the others have.
    const auto music = MusicList::read(graphs.at("music_controller.dat"), "InGameMusic");
    REQUIRE(music);
    const std::size_t count = music->songs().size();
    CHECK(count >= 23);
    const auto longer = music->withSong("BLUR_menu");
    REQUIRE(longer);
    const auto again = MusicList::read(*longer, "InGameMusic");
    REQUIRE(again);
    CHECK(again->songs().size() == count + 1);
    CHECK(again->songs().back() == "BLUR_menu");
    Machine machine(*longer);
    machine.run(machine.find("InGameLicensedMusicStopScript"));
    CHECK(machine.stopped.size() == count + 1);
    CHECK(decompileAudioEntity(*longer).value().contains(std::format("\"InGameMusic{:02}\"", count)));
}
