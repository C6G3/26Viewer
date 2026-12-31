// What plays the sounds of Blur's banks: sound graphs, the list of the banks that they need, and the game's list of songs. The
// graphs and the little game around them are made here; with BLUR_DIR set, the real ones are checked too.

#include "BlurSounds.hpp"
#include "TestUtil.hpp"

#include "AudioEntity.hpp"
#include "BafBank.hpp"
#include "BankPlayers.hpp"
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
using test::bank, test::GraphMaker, test::kSongs, test::musicGraph, test::readFrom, test::real, test::textOf, test::writeArchive, test::writeFiles, test::Files;

namespace {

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
    const ByteBuffer list = test::bytesOfText("Music.dat,Music.baf,;\r\nquiet.dat,nil,;\r\n");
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

/// Tries what a list of songs does: each number starts its song, and in a list with an order the next one comes after it.
void checkPlays(const ByteBuffer& graph, const std::vector<std::string>& songs, bool isInOrder)
{
    Machine machine(graph);
    const std::size_t play = machine.find("Play"), what = machine.find(isInOrder ? "Index" : "Draw");
    for (std::size_t k = 0; k < songs.size(); ++k) {
        machine.set(what, static_cast<float>(k));
        machine.started.clear();
        machine.run(play);
        CHECK(machine.started == std::vector<std::string>{songs[k]});
        if (isInOrder)
            CHECK(machine.get(what) == static_cast<float>((k + 1) % songs.size())); // after the last comes the first
    }
    machine.set(what, static_cast<float>(songs.size()));
    machine.started.clear();
    machine.run(play);
    CHECK(machine.started.empty());
    machine.run(machine.find("Stop"));
    CHECK(std::set(machine.stopped.begin(), machine.stopped.end()) == std::set(songs.begin(), songs.end()));

    const AudioEntity& entity = machine.entity();
    CHECK(entity.components[machine.find("Draw")].lists.front().count == songs.size());
    CHECK(entity.components[machine.find("Mixer")].lists.back().count == songs.size());
    CHECK(decompileAudioEntity(graph));
    CHECK(MusicList::read(graph, "Music")->songs() == songs);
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
        std::vector<std::string> songs = list->songs();
        songs.insert(songs.end(), {"Fifth", "Sixth"});
        checkPlays(*six, songs, isInOrder);

        // The new one is in the mixer, and what follows a song follows it as well.
        const Machine machine(*six);
        const AudioEntity& entity = machine.entity();
        const std::size_t fresh = machine.find("Song05");
        CHECK(fresh == entity.components.size() - 1);
        CHECK(loadScalar<std::uint16_t>(*six, entity.components[machine.find("Mixer")].links.back()) == fresh);
        CHECK(loadScalar<std::uint16_t>(*six, entity.components[fresh].links.back()) == machine.find("Next"));
    }
    // A graph with songs that something else starts: that is left alone.
    ByteBuffer strange = musicGraph(true);
    const AudioEntity entity = parseAudioEntity(strange).value();
    const AudioEntity::List& words = entity.components[8].lists.front();
    storeScalar(strange, words.first + 4 * (21 + 8 + 4), real(3)); // the second song goes on with the fourth
    REQUIRE(MusicList::read(strange, "Music"));
    CHECK_FALSE(MusicList::read(strange, "Music")->withSong("Fifth"));
    CHECK_FALSE(MusicList::read(strange, "Music")->withoutSong(0));
}

TEST_CASE("A song fewer in the game's list of songs")
{
    for (const bool isInOrder : {false, true}) {
        INFO((isInOrder ? "in order" : "by lot"));
        const ByteBuffer graph = musicGraph(isInOrder);
        const MusicList list = MusicList::read(graph, "Music").value();

        // Each of them can go, and come back at the end of the list.
        for (std::size_t place = 0; place < 4; ++place) {
            INFO(place);
            const auto shorter = list.withoutSong(place);
            REQUIRE(shorter);
            std::vector<std::string> songs = list.songs();
            const std::string gone = songs[place];
            songs.erase(songs.begin() + static_cast<std::ptrdiff_t>(place));
            checkPlays(*shorter, songs, isInOrder);
            CHECK_FALSE(textOf(*shorter).contains(gone));
            const auto again = MusicList::read(*shorter, "Music")->withSong(gone);
            REQUIRE(again);
            songs.push_back(gone);
            checkPlays(*again, songs, isInOrder);
            CHECK(Machine(*again).entity().components.size() == Machine(graph).entity().components.size()); // it has taken the place that was left
        }

        // Put in and taken out again: not a byte is different. The same with several, whichever goes first.
        const auto five = list.withSong("Fifth").value();
        CHECK(MusicList::read(five, "Music")->withoutSong(4).value() == graph);
        const auto six = MusicList::read(five, "Music")->withSong("Sixth").value();
        for (const std::size_t first : {4, 5}) {
            const auto one = MusicList::read(six, "Music")->withoutSong(first).value();
            CHECK(MusicList::read(one, "Music")->songs().back() == (first == 4 ? "Sixth" : "Fifth"));
            CHECK(MusicList::read(one, "Music")->withoutSong(4).value() == graph);
        }

        // Three of them stay.
        const auto three = list.withoutSong(0).value();
        const auto two = MusicList::read(three, "Music")->withoutSong(0);
        REQUIRE_FALSE(two);
        CHECK(two.error().message.contains("at least 3 songs"));
        CHECK_FALSE(list.withoutSong(4));
    }
}

TEST_CASE("Graphs follow the sounds of a bank, in the game and in add-ons")
{
    // A game with its music in one archive and what plays it in another. "mod" has a copy of both, which is a world of its own.
    const test::TempDir folder("sound_game");
    const std::filesystem::path game = folder.path / "Blur";
    GraphMaker pickups;
    pickups.player(0x3F, "Hum", "Pickups", "hum");
    pickups.player(0x3C, "Voice", "Voices_[LNG]", "hello");
    const Files root{{"audio/dat/music.dat", musicGraph(true)},
                     {"audio/dat/pickups.dat", pickups.finish()},
                     {"audio/pickups.baf", bank("Pickups", {"hum", "spare"}, 1, true)},
                     {"audio/voices_en.baf", bank("Voices_en", {"hello"})},
                     {"audio/datbanklists.wbl", test::bytesOfText("music.dat,Music.baf,;\r\npickups.dat,Pickups.baf,Voices_[LNG].baf,;\r\n")}};
    writeFiles(game, {{"Blur.exe", test::bytesOfText("MZ")}});
    writeArchive(game / "cache" / "root.pak", root);
    writeArchive(game / "mod" / "root.pak", root);
    for (const char* world : {"cache", "mod"})
        writeArchive(game / world / "root_streaming.pak", {{"music.baf", bank("Music", {"First", "Second", "Third", "Fourth", "Spare"})}});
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
                                               {"audio/red.wbl", test::bytesOfText("red.dat,Red.baf,Pickups.baf,Music.baf,;\r\n")}});
    writeFiles(game / "addons" / "blue", {{"audio/dat/blue.dat", carGraph("Blue")},
                                          {"audio/blue.baf", bank("Blue", {"idle"}, 1, true)},
                                          {"audio/blue.wbl", test::bytesOfText("blue.dat,Blue.baf,Pickups.baf,Music.baf,;\r\n")}});
    const BankPlayers graphs;
    const SoundPlayers::Bank music{game / "cache" / "root_streaming.pak", "music.baf"}, theirs{game / "mod" / "root_streaming.pak", "music.baf"};
    const SoundPlayers::Bank things{game / "cache" / "root.pak", "audio/pickups.baf"}, voices{game / "cache" / "root.pak", "audio/voices_en.baf"};

    SECTION("who plays what")
    {
        const auto answer = graphs.lookUp(music).value();
        REQUIRE(answer);
        CHECK(answer->isPlaylist);
        CHECK_FALSE(answer->isFixed);
        CHECK(playing(*answer, "Second") == std::vector<std::string>{"Song01@root.pak"});
        CHECK(playing(*answer, "Spare").empty());
        CHECK(std::ranges::all_of(answer->players, [&](const SoundPlayers::Player& player) { return player.isSong && player.place == game / "cache" / "root.pak"; }));
        const auto other = graphs.lookUp(theirs).value();
        REQUIRE(other);
        CHECK(std::ranges::all_of(other->players, [&](const SoundPlayers::Player& player) { return player.isSong && player.place == game / "mod" / "root.pak"; }));

        const auto hum = graphs.lookUp(things).value();
        REQUIRE(hum);
        CHECK_FALSE(hum->isPlaylist);
        CHECK(playing(*hum, "hum") == std::vector<std::string>{"Hum@root.pak"});
        CHECK_FALSE(hum->players.front().isSong);
        CHECK(graphs.lookUp(voices).value()->isFixed);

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
        for (const auto& [bank, world] : {std::pair(music, "cache"), std::pair(theirs, "mod")}) {
            const auto changes = graphs.playOthers(bank, {{"Second", "Encore"}});
            REQUIRE(changes);
            REQUIRE(changes->size() == 1);
            CHECK(changes->front().place == game / world / "root.pak");
            CHECK(MusicList::read(changes->front().changes.front().data, "Music")->songs() == std::vector<std::string>{"Third", "First", "Fourth", "Encore"});
        }
        const auto hum = graphs.playOthers(things, {{"hum", "buzz"}});
        REQUIRE(hum);
        REQUIRE(hum->size() == 1);
        CHECK(hum->front().place == game / "cache" / "root.pak");
        CHECK(playersOf(hum->front().changes.front().data)->front().sound == "buzz");
        CHECK_FALSE(graphs.playOthers(voices, {{"hello", "bye"}}));
        CHECK(graphs.playOthers(music, {{"Spare", "Other"}})->empty());
    }
    SECTION("songs more, and fewer")
    {
        const std::vector<std::string> songs{"Spare", "First"}; // (one of them is in the list already)
        for (const auto& [bank, world] : {std::pair(music, "cache"), std::pair(theirs, "mod")}) {
            const auto more = graphs.addSongs(bank, songs);
            REQUIRE(more);
            REQUIRE(more->size() == 1);
            CHECK(more->front().place == game / world / "root.pak");
            REQUIRE(more->front().changes.size() == 1);
            CHECK(more->front().changes.front().path == "audio/dat/music.dat");
            CHECK(MusicList::read(more->front().changes.front().data, "Music")->songs() == std::vector<std::string>{"Third", "First", "Fourth", "Second", "Spare"});
        }
        CHECK_FALSE(graphs.addSongs(things, songs));

        const auto fewer = graphs.dropSounds(music, {{"SECOND", ""}});
        REQUIRE(fewer);
        REQUIRE(fewer->size() == 1);
        CHECK(fewer->front().place == game / "cache" / "root.pak");
        CHECK(MusicList::read(fewer->front().changes.front().data, "Music")->songs() == std::vector<std::string>{"Third", "First", "Fourth"});
        CHECK_FALSE(graphs.dropSounds(music, {{"First", ""}, {"Second", ""}})); // three have to stay
        CHECK(graphs.dropSounds(music, {{"Spare", ""}})->empty());

        // What isn't a song of a list needs another sound in its place.
        const auto instead = graphs.dropSounds(things, {{"hum", "spare"}});
        REQUIRE(instead);
        REQUIRE(instead->size() == 1);
        CHECK(playersOf(instead->front().changes.front().data)->front().sound == "spare");
        CHECK_FALSE(graphs.dropSounds(things, {{"hum", ""}}));
    }
    SECTION("add-ons that play sounds of the game")
    {
        const std::filesystem::path red = game / "addons" / "red.pak", blue = game / "addons" / "blue";
        CHECK(graphs.addOns(music) == std::vector{blue, red});
        CHECK(graphs.addOns({red, "audio/red.baf"}).empty()); // its own bank: nobody else plays that
        for (const auto& addOn : {blue, red}) {
            const auto radio = graphs.playersIn(addOn, music);
            REQUIRE(radio);
            REQUIRE(radio->size() == 1);
            CHECK(radio->front().name == "Radio");
            CHECK(radio->front().sound == "second");
            CHECK(graphs.playersIn(addOn, things)->front().name == "TheirHum");
            CHECK(graphs.playersIn(addOn, voices)->empty());

            const auto follows = graphs.followIn(addOn, music, {{"Second", "Encore"}}, {});
            REQUIRE(follows);
            REQUIRE(*follows);
            CHECK((*follows)->place == addOn);
            CHECK((*follows)->changes.front().path == (addOn == red ? "audio/dat/red.dat" : "audio/dat/blue.dat"));
            const auto players = playersOf((*follows)->changes.front().data).value();
            CHECK(players.back().sound == "Encore");
            CHECK(players[1].sound == "HUM");
            CHECK(playersOf(graphs.followIn(addOn, music, {}, "Radio.baf").value()->changes.front().data)->back().bank == "Radio");
            CHECK_FALSE(graphs.followIn(addOn, music, {{"First", "Encore"}}, {}).value());
        }
        // One with a bank of the same name plays that.
        writeFiles(game / "addons" / "own", {{"audio/dat/own.dat", carGraph("Own")},
                                             {"audio/music.baf", bank("Music", {"second"})},
                                             {"audio/own.wbl", test::bytesOfText("own.dat,Own.baf,Pickups.baf,Music.baf,;\r\n")}});
        CHECK(graphs.playersIn(game / "addons" / "own", music)->empty());
        CHECK(graphs.playersIn(game / "addons" / "own", things)->size() == 1);
        CHECK_FALSE(graphs.playersIn(game / "addons" / "none.pak", music));
    }
    SECTION("a bank with another name")
    {
        const auto changes = graphs.renameBank(music, "Radio.baf");
        REQUIRE(changes);
        REQUIRE(changes->size() == 1);
        CHECK(changes->front().place == game / "cache" / "root.pak");
        CHECK(playersOf(changes->front().changes.front().data)->back().bank == "Radio");
        CHECK(graphs.renameBank(things, "Things.baf")->size() == 1);
        CHECK_FALSE(graphs.renameBank(voices, "Voices_gb.baf"));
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
        report = change({.kind = ArchiveChange::Kind::Write, .path = "readme.txt", .name = {}, .data = test::bytesOfText("hello")});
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
    writeArchive(pak, {{"audio/dat/x.dat", graph}, {"audio/list.wbl", test::bytesOfText(list)}, {"songs/a.jpg", test::bytesOfText("cover")}});
    writeFiles(loose, {{"audio/dat/x.dat", graph}, {"audio/list.wbl", test::bytesOfText(list)}, {"old.txt", test::bytesOfText("old")}});
    ContentRegistry content;
    content.addArchiveFormat(std::make_shared<PakFormat>());
    content.addListKeeper(std::make_shared<BankListKeeper>());
    using Kind = ArchiveChange::Kind;
    const auto write = [](std::string path, ByteBuffer data) { return ArchiveChange{.kind = Kind::Write, .path = std::move(path), .name = {}, .data = std::move(data)}; };
    const PlaceChange inPak{pak, {write("audio/dat/y.dat", other), {.kind = Kind::Rename, .path = "songs/a.jpg", .name = "b.jpg", .data = {}}}};
    const PlaceChange inFolder{loose, {write("audio/dat/y.dat", other), write("old.txt", test::bytesOfText("new")), {.kind = Kind::Remove, .path = "audio/dat/x.dat", .name = {}, .data = {}}}};
    const auto isAsBefore = [&] {
        const auto files = PakArchive::open(pak).value();
        return files->entries().size() == 3 && readFrom(pak, "songs/a.jpg") == test::bytesOfText("cover") && textOf(readFrom(pak, "audio/list.wbl")) == list
               && textOf(readFile(loose / "old.txt").value()) == "old" && textOf(readFile(loose / "audio" / "list.wbl").value()) == list
               && readFile(loose / "audio" / "dat" / "x.dat").value() == graph && !std::filesystem::exists(loose / "audio" / "dat" / "y.dat");
    };
    REQUIRE(isAsBefore());

    // The last one can't be made: the others are taken back.
    const PlaceChange impossible{folder.path / "none.pak", {write("a.txt", test::bytesOfText("a"))}};
    CHECK_FALSE(pack::change(std::vector{inPak, inFolder, impossible}, content));
    CHECK(isAsBefore());

    const auto done = pack::change(std::vector{inPak, inFolder}, content);
    REQUIRE(done);
    CHECK(done->along == std::vector<std::string>{"audio/list.wbl", "audio/list.wbl"});
    CHECK(textOf(readFrom(pak, "audio/list.wbl")) == list + "y.dat,Music.baf,;\r\n");
    CHECK(readFrom(pak, "songs/b.jpg") == test::bytesOfText("cover"));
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
    CHECK(again->withoutSong(count).value() == graphs.at("music_controller.dat")); // and as it was before

    // Any of them can go.
    for (std::size_t place = 0; place < count; ++place) {
        INFO(music->songs()[place]);
        const auto shorter = music->withoutSong(place);
        REQUIRE(shorter);
        std::vector<std::string> rest = music->songs();
        rest.erase(rest.begin() + static_cast<std::ptrdiff_t>(place));
        CHECK(MusicList::read(*shorter, "InGameMusic")->songs() == rest);
        CHECK(decompileAudioEntity(*shorter));
    }
    for (const auto& [name, graph] : graphs) {
        INFO(name);
        CHECK(withoutUnusedNames(graph) == graph);
    }
}
