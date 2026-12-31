// Songs and sounds in the windows: what is asked when one comes, goes or gets another name, and what else changes with it. The game
// around them is a small one that is made here, with a few add-ons.

#include "BlurSounds.hpp"
#include "MusicList.hpp"
#include "PreviewWindow.hpp"
#include "QtConvert.hpp"
#include "SoundGraphs.hpp"
#include "AddOnWindow.hpp"
#include "User.hpp"

#include "viewer/core/Audio.hpp"
#include "viewer/core/ByteSource.hpp"

#include <catch2/catch_test_macros.hpp>

#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QElapsedTimer>
#include <QLineEdit>
#include <QProgressDialog>
#include <QStatusBar>
#include <QSettings>
#include <QTest>
#include <QTreeWidget>

#include <algorithm>
#include <cmath>
#include <format>
#include <string>
#include <vector>

using namespace viewer;
using namespace viewer::games::blur;
using test::bank, test::bytesOf, test::Files, test::GraphMaker, test::readFrom;
namespace fs = std::filesystem;

namespace {

/// A car's own graph: its engine, and a sound of the game's pickups.
ByteBuffer carGraph(const std::string& own, const std::string& theirs)
{
    GraphMaker graph;
    graph.player(0x3F, "Engine", own, "idle");
    graph.player(0x3F, "Theirs", "Pickups", theirs);
    return graph.finish();
}

/// A game with its music in one archive and what plays it in another, and with three add-ons: a file and a folder that play the sound "hum"
/// of the game, and one that only plays what is its own.
struct SmallGame {
    test::TempDir folder;
    fs::path place, root, streaming;

    explicit SmallGame(const std::string& name) : folder(name), place(folder.path / "Blur"), root(place / "cache/root.pak"), streaming(place / "cache/root_streaming.pak")
    {
        GraphMaker pickups;
        pickups.player(0x3F, "Hum", "Pickups", "hum");
        pickups.player(0x3F, "Buzz", "Pickups", "buzz");
        test::writeFiles(place, {{"Blur.exe", test::bytesOfText("MZ")}});
        test::writeArchive(root, {{"audio/dat/music.dat", test::musicGraph(true)},
                                  {"audio/dat/pickups.dat", pickups.finish()},
                                  {"audio/pickups.baf", bank("Pickups", {"hum", "buzz", "spare"}, 1, true)},
                                  {"audio/datbanklists.wbl", test::bytesOfText("music.dat,Music.baf,;\r\npickups.dat,Pickups.baf,;\r\n")}});
        test::writeArchive(streaming, {{"music.baf", bank("Music", test::kSongs)}});
        test::writeArchive(place / "addons/red.pak", carFiles("Red", "hum"));
        test::writeFiles(place / "addons/blue", carFiles("Blue", "hum"));
        test::writeArchive(place / "addons/green.pak", carFiles("Green", "buzz"));
    }
    static Files carFiles(const std::string& name, const std::string& theirs)
    {
        const std::string small = toLower(name);
        return {{"audio/dat/" + small + ".dat", carGraph(name, theirs)},
                {"audio/" + small + ".baf", bank(name, {"idle"}, 1, true)},
                {"audio/" + small + ".wbl", test::bytesOfText(std::format("{}.dat,{}.baf,Pickups.baf,;\r\n", small, name))}};
    }
    [[nodiscard]] std::vector<std::string> songs() const { return MusicList::read(readFrom(root, "audio/dat/music.dat"), "Music")->songs(); }
    [[nodiscard]] std::vector<std::string> inBank(const fs::path& archive, std::string_view path) const
    {
        std::vector<std::string> names;
        const auto opened = BafFormat().open(memorySource(readFrom(archive, path))).value();
        for (const SoundInfo& sound : opened->sounds())
            names.push_back(sound.name);
        return names;
    }
};

/// What the graph of an add-on plays of the game's pickups.
std::string playedBy(ByteSpan graph)
{
    const auto players = playersOf(graph).value();
    const auto found = std::ranges::find(players, "Theirs", &SoundPlayer::name);
    REQUIRE(found != players.end());
    return found->sound;
}

/// The window of a bank, and its list.
class BankWindow {
public:
    BankWindow(test::User& user, const QString& path) : m_user(user)
    {
        QObject::connect(&user.window(), &app::MainWindow::previewOpened, &user.window(), [this](app::PreviewWindow* window) { m_window = window; });
        user.select(path, true);
        REQUIRE(user.waitFor([&] { return m_window && list() && list()->topLevelItemCount() > 0; }));
        user.pause(50);
    }
    [[nodiscard]] QStringList sounds() const
    {
        QStringList names;
        const QTreeWidget* const shown = list(); // (none for a moment, while the bank is read anew)
        for (int i = 0; shown && i < shown->topLevelItemCount(); ++i)
            names << shown->topLevelItem(i)->text(0);
        return names;
    }
    /// Selects these, and presses a key: it is for the list only when that has the keyboard.
    void press(const QStringList& names, Qt::Key key)
    {
        const bool isThere = m_user.waitFor([&] { return std::ranges::all_of(names, [&](const QString& name) { return sounds().contains(name); }); });
        INFO("in the window: " << sounds().join(", ").toStdString());
        REQUIRE(isThere);
        list()->clearSelection();
        for (int i = 0; i < list()->topLevelItemCount(); ++i)
            if (QTreeWidgetItem* item = list()->topLevelItem(i); names.contains(item->text(0)))
                item->setSelected(true);
        m_window->activateWindow();
        list()->setFocus();
        // (Until the other window is no longer the active one, the key could also be for that. Then it is for nobody.)
        REQUIRE(m_user.waitFor([&] { return QApplication::activeWindow() == m_window && QApplication::focusWidget() == list(); }));
        QTest::keyClick(list(), key);
    }

private:
    [[nodiscard]] QTreeWidget* list() const
    {
        for (QTreeWidget* one : m_window->findChildren<QTreeWidget*>())
            if (one->isVisible() && one->headerItem()->text(0) == QLatin1String("Sound"))
                return one;
        return nullptr;
    }

    test::User& m_user;
    app::PreviewWindow* m_window = nullptr;
};

/// Types another name for a sound into the next dialog.
void typeName(test::User& user, const QString& name)
{
    user.whenAsked([name](QWidget* dialog) {
        auto* line = dialog->findChild<QLineEdit*>();
        INFO(test::wordsIn(dialog).toStdString());
        REQUIRE(line);
        line->setText(name);
        test::buttonIn(dialog, "OK")->click();
        return true;
    });
}

/// Answers what is to be played instead.
void chooseInstead(test::User& user, const QString& name, QString* said, QStringList* offered = nullptr)
{
    user.whenAsked([name, said, offered](QWidget* dialog) {
        *said = test::wordsIn(dialog);
        auto* list = dialog->findChild<QComboBox*>();
        INFO(said->toStdString());
        REQUIRE(list);
        for (int i = 0; offered && i < list->count(); ++i)
            *offered << list->itemText(i);
        REQUIRE(list->findText(name) >= 0);
        list->setCurrentIndex(list->findText(name));
        test::buttonIn(dialog, "Continue…")->click();
        return true;
    });
}

} // namespace

TEST_CASE("Sounds: a song comes and goes with one question each, and leaves nothing behind")
{
    const SmallGame game("app_sounds_song");
    const test::TempDir mine("app_sounds_song_mine");
    AudioClip clip{44'100, 2, std::vector<std::int16_t>(2 * 22'050)};
    for (std::size_t i = 0; i < clip.samples.size(); ++i)
        clip.samples[i] = static_cast<std::int16_t>(8'000 * std::sin(static_cast<double>(i / 2) * 0.05));
    test::write(mine.path / "My Song.wav", audio::encodeWav(clip));
    const auto graph = readFrom(game.root, "audio/dat/music.dat"), list = readFrom(game.root, "audio/datbanklists.wbl");
    const auto songs = game.songs();

    test::User user;
    user.open(game.place);
    user.window().setEditMode(true, false);
    BankWindow music(user, "cache/root_streaming.pak/music.baf");
    CHECK(music.sounds() == QStringList{"First", "Second", "Third", "Fourth"});

    QString said;
    user.select("cache/root_streaming.pak/music.baf");
    user.whenAskedPick(mine.path / "My Song.wav");
    user.whenAskedPress("Import", &said);
    user.action("Import Files…")->trigger();
    REQUIRE(user.finish());
    INFO(said.toStdString());
    CHECK(said.contains("1 song(s) join the game's music"));
    CHECK(said.contains("music.dat in cache\\root.pak")); // what follows
    std::vector<std::string> more = songs;
    more.push_back("MySong"); // (the game's own songs have no spaces either)
    CHECK(game.songs() == more);
    CHECK(game.inBank(game.streaming, "music.baf").back() == "MySong");

    // Out again: the opposite. Nobody is asked what to play instead, because a song of the list simply goes. Only whether add-ons are to be looked at:
    // one of them could play it.
    QString question, addOns;
    user.whenAskedPress("Delete", &question);
    user.whenAskedPress("Not Now", &addOns);
    music.press({"MySong"}, Qt::Key_Delete);
    REQUIRE(user.finish());
    INFO(question.toStdString());
    CHECK(question.contains("Delete <b>MySong</b> from <b>music.baf</b>?"));
    CHECK(question.contains("1 song(s) leave the game's music, and 4 stay in it"));
    CHECK_FALSE(question.contains("instead"));
    CHECK(game.songs() == songs);
    CHECK((readFrom(game.root, "audio/dat/music.dat") == graph)); // not a byte is different
    CHECK((readFrom(game.root, "audio/datbanklists.wbl") == list));
    CHECK(game.inBank(game.streaming, "music.baf") == test::kSongs);
    CHECK(user.waitFor([&] { return music.sounds() == QStringList{"First", "Second", "Third", "Fourth"}; }));

    CHECK(addOns.contains("26Viewer looks for add-ons that play MySong"));

    // Nothing is backed up unless somebody asks for it.
    CHECK_FALSE(fs::exists(game.place / "backup"));
}

TEST_CASE("Sounds: whoever has chosen his songs isn't asked again, unless something of the game's goes")
{
    const SmallGame game("app_sounds_once");
    const test::TempDir mine("app_sounds_once_mine");
    const AudioClip clip{44'100, 2, std::vector<std::int16_t>(2 * 22'050, 900)};
    for (const char* name : {"My Song.wav", "Other Song.wav", "Second.wav"})
        test::write(mine.path / name, audio::encodeWav(clip));
    const auto songs = game.songs();

    test::User user;
    QSettings().setValue("edit/backupReminder", false);
    user.open(game.place);
    user.window().setEditMode(true, false);
    user.select("cache/root_streaming.pak/music.baf");
    user.whenAskedPick(mine.path / "My Song.wav");
    user.action("Import Files…")->trigger(); // (a window that nobody expects fails the test)
    REQUIRE(user.finish());
    CHECK(game.songs().size() == songs.size() + 1);
    CHECK(game.inBank(game.streaming, "music.baf").back() == "MySong");

    // "Second" is one of the game's: that one would be gone.
    QString said;
    user.select("cache/root_streaming.pak/music.baf");
    user.whenAskedPick(mine.path / "Second.wav");
    user.whenAskedPress("Cancel", &said);
    user.action("Import Files…")->trigger();
    REQUIRE(user.finish());
    CHECK(said.contains("1 sound(s) replaced"));
    CHECK(game.songs().size() == songs.size() + 1);
    QSettings().remove("edit/backupReminder"); // (the settings are the same for all tests)
}

TEST_CASE("Sounds: what the game plays is only deleted with something in its place")
{
    const SmallGame game("app_sounds_instead");
    test::User user;
    user.open(game.place);
    user.window().setEditMode(true, false);
    BankWindow pickups(user, "cache/root.pak/audio/pickups.baf");
    const auto before = readFrom(game.root, "audio/dat/pickups.dat");

    // One that nothing plays: only the question whether. (It is asked for as soon as the bank is there. Who plays its sounds takes a little
    // longer, and what was asked for until then isn't lost.)
    QString said;
    user.whenAskedPress("Cancel", &said);
    pickups.press({"spare"}, Qt::Key_Delete);
    REQUIRE(user.finish());
    CHECK_FALSE(said.contains("instead"));

    // One that is played. Cancelled: nothing has changed.
    user.whenAskedPress("Cancel", &said);
    pickups.press({"hum"}, Qt::Key_Delete);
    REQUIRE(user.finish());
    CHECK(said.contains("The game plays this sound. What should it play instead?"));
    CHECK((readFrom(game.root, "audio/dat/pickups.dat") == before));

    QStringList offered;
    QString question, addOns;
    chooseInstead(user, "spare", &said, &offered);
    user.whenAskedPress("Delete", &question);
    user.whenAskedPress("Not Now", &addOns);
    pickups.press({"hum"}, Qt::Key_Delete);
    REQUIRE(user.finish());
    CHECK(offered == QStringList{"buzz", "spare", "Silence"});
    INFO(question.toStdString());
    CHECK(question.contains("instead of hum the game plays spare"));
    CHECK(game.inBank(game.root, "audio/pickups.baf") == std::vector<std::string>{"buzz", "spare"});
    const auto players = playersOf(readFrom(game.root, "audio/dat/pickups.dat")).value();
    CHECK(players[0].sound == "spare");
    CHECK(players[1].sound == "buzz");
    CHECK(addOns.contains("Check your 3 add-on(s), too?"));
    CHECK(playedBy(readFrom(game.place / "addons/red.pak", "audio/dat/red.dat")) == "hum"); // not now
}

TEST_CASE("Sounds: add-ons are only opened when the user wants that, and only those change that have to")
{
    const SmallGame game("app_sounds_addons");
    const auto addOn = [&](const char* file) { return bytesOf(game.place / "addons" / file); };
    const auto red = addOn("red.pak"), green = addOn("green.pak"), blue = addOn("blue/audio/dat/blue.dat");
    test::User user;
    user.open(game.place);
    user.window().setEditMode(true, false);
    BankWindow pickups(user, "cache/root.pak/audio/pickups.baf");

    // Another name: what plays it in the game follows by itself. For the add-ons it asks.
    QString said;
    typeName(user, "drone");
    user.whenAskedPress("Rename");
    user.whenAskedPress("Not Now", &said);
    pickups.press({"hum"}, Qt::Key_F2);
    REQUIRE(user.finish());
    CHECK(playersOf(readFrom(game.root, "audio/dat/pickups.dat"))->front().sound == "drone");
    CHECK(game.inBank(game.root, "audio/pickups.baf").front() == "drone");
    CHECK(said.contains("26Viewer looks for add-ons that play hum"));
    CHECK((addOn("red.pak") == red));
    CHECK((addOn("blue/audio/dat/blue.dat") == blue));

    // And back: these play "hum" again, so there is nothing for them to do.
    typeName(user, "hum");
    user.whenAskedPress("Rename");
    user.whenAskedPress("Check Add-ons");
    user.whenAskedPress("OK", &said);
    pickups.press({"drone"}, Qt::Key_F2);
    REQUIRE(user.finish());
    CHECK(said.contains("No add-on plays drone. There is nothing to change."));
    CHECK(game.inBank(game.root, "audio/pickups.baf").front() == "hum");

    // Now with them. It says which, and asks before one changes.
    typeName(user, "drone");
    user.whenAskedPress("Rename");
    user.whenAskedPress("Check Add-ons");
    user.whenAskedPress("Change Add-ons", &said);
    pickups.press({"hum"}, Qt::Key_F2);
    REQUIRE(user.finish());
    INFO(said.toStdString());
    CHECK(said.contains("Change these add-ons (2), which play hum?"));
    CHECK(said.contains("red.pak"));
    CHECK(said.contains("blue"));
    CHECK_FALSE(said.contains("green.pak"));
    CHECK(playedBy(readFrom(game.place / "addons/red.pak", "audio/dat/red.dat")) == "drone");
    CHECK(playedBy(addOn("blue/audio/dat/blue.dat")) == "drone");
    CHECK((addOn("green.pak") == green));

    // Deleted: the add-ons get to say what they play instead, too.
    QString theirs, change;
    chooseInstead(user, "buzz", &said);
    user.whenAskedPress("Delete");
    user.whenAskedPress("Check Add-ons");
    user.whenAskedPress("Change Add-ons", &change);
    pickups.press({"drone"}, Qt::Key_Delete);
    REQUIRE(user.finish());
    CHECK(playedBy(readFrom(game.place / "addons/red.pak", "audio/dat/red.dat")) == "buzz");
    CHECK(playedBy(addOn("blue/audio/dat/blue.dat")) == "buzz");
    CHECK((addOn("green.pak") == green));
}

TEST_CASE("Sounds: hundreds of add-ons are looked at while one goes on working, and it can be stopped")
{
    const SmallGame game("app_sounds_many");
    constexpr int kMany = 500;
    for (int i = 0; i < kMany - 3; ++i)
        test::writeArchive(game.place / std::format("addons/car {:03}.pak", i), SmallGame::carFiles(std::format("Car{:03}", i), "buzz"));
    test::User user;
    user.open(game.place);
    user.window().setEditMode(true, false);
    BankWindow pickups(user, "cache/root.pak/audio/pickups.baf");

    // Stopped in the middle
    typeName(user, "drone");
    user.whenAskedPress("Rename");
    user.whenAskedPress("Check Add-ons");
    pickups.press({"hum"}, Qt::Key_F2);
    QProgressDialog* popup = nullptr;
    REQUIRE(user.waitFor([&] {
        popup = user.window().findChild<QProgressDialog*>("addOnSearch");
        return popup != nullptr;
    }));
    CHECK_FALSE(popup->isModal()); // nothing is locked meanwhile
    test::buttonIn(popup, "Stop")->click();
    REQUIRE(user.waitFor([&] { return user.window().statusBar()->currentMessage().contains("No add-on was changed"); }));
    REQUIRE(user.finish());
    CHECK(playedBy(readFrom(game.place / "addons/red.pak", "audio/dat/red.dat")) == "hum");

    // To the end. (The two that play it say "hum" still, so the name goes back first.)
    typeName(user, "hum");
    user.whenAskedPress("Rename");
    user.whenAskedPress("Not Now");
    pickups.press({"drone"}, Qt::Key_F2);
    REQUIRE(user.finish());
    QElapsedTimer clock;
    qint64 took = 0;
    typeName(user, "drone");
    user.whenAskedPress("Rename");
    user.whenAsked([&](QWidget* dialog) {
        clock.start();
        test::buttonIn(dialog, "Check Add-ons")->click();
        return true;
    });
    user.whenAsked([&](QWidget* dialog) {
        took = clock.elapsed();
        INFO(test::wordsIn(dialog).toStdString());
        test::buttonIn(dialog, "Change Add-ons")->click();
        return true;
    });
    pickups.press({"hum"}, Qt::Key_F2);
    REQUIRE(user.finish());
    WARN(kMany << " add-ons were looked at in " << took << " ms");
    CHECK(took < 20'000);
    CHECK(playedBy(readFrom(game.place / "addons/red.pak", "audio/dat/red.dat")) == "drone");
}

TEST_CASE("Add-ons: which base model is chosen stands under the list")
{
    const char* place = std::getenv("BLUR_DIR"); // (it takes the tables of a whole game to know its cars)
    if (!place || !fs::exists(fs::path(place) / "addons" / "chiron"))
        SKIP("BLUR_DIR isn't set, or it has no add-on called chiron");
    test::User user;
    user.open(place);
    user.action("Addon Tools…")->trigger();
    auto* window = user.windowOf<app::AddOnWindow>();
    window->showPage(2);
    QLineEdit* shown = nullptr;
    for (QLineEdit* field : window->findChildren<QLineEdit*>())
        if (field->accessibleName() == "Selected")
            shown = field;
    REQUIRE(shown);
    CHECK(shown->text().isEmpty());
    QTreeWidget* list = nullptr;
    QTreeWidgetItem *addOn = nullptr, *ofTheGame = nullptr;
    REQUIRE(user.waitFor([&] {
        for (QTreeWidget* one : window->findChildren<QTreeWidget*>())
            for (QTreeWidgetItem* item : one->findItems("*", Qt::MatchWildcard | Qt::MatchRecursive))
                if (one->isVisible() && item->parent()) {
                    list = one;
                    (item->text(0).contains("chiron", Qt::CaseInsensitive) ? addOn : ofTheGame) = item;
                }
        return addOn && ofTheGame;
    }));
    list->setCurrentItem(addOn);
    CHECK(shown->text().toStdString() == addOn->text(0).toStdString() + "  ·  " + (fs::path(place) / "addons" / "chiron").make_preferred().string());
    if (const char* pictures = std::getenv("VIEWER_SHOTS"))
        window->grab().save(QString::fromLocal8Bit(pictures) + "/base model.png");
    list->setCurrentItem(ofTheGame);
    WARN(shown->text().toStdString());
    list->setCurrentItem(nullptr);
    CHECK(shown->text().isEmpty());
}

TEST_CASE("Backups: the red banner is there for add-ons too, and nothing is backed up without a click")
{
    const SmallGame game("app_sounds_backup");
    test::User user;
    user.open(game.place);
    user.window().setEditMode(true, false);
    for (const char* place : {"addons/red.pak", "addons/blue"}) {
        INFO(place);
        user.select(QString(place) + "/audio");
        user.pause(50);
        QAbstractButton* backup = test::buttonIn(&user.window(), "Back Up Now");
        REQUIRE(backup);
        CHECK(backup->isVisible());
        CHECK_FALSE(fs::exists(game.place / "backup" / place));
        backup->click();
        REQUIRE(user.finish());
        CHECK_FALSE(backup->isVisible());
        CHECK(fs::exists(game.place / "backup" / place));
    }
    CHECK((bytesOf(game.place / "backup/addons/red.pak") == bytesOf(game.place / "addons/red.pak")));
    CHECK((bytesOf(game.place / "backup/addons/blue/audio/dat/blue.dat") == bytesOf(game.place / "addons/blue/audio/dat/blue.dat")));
    CHECK_FALSE(fs::exists(game.place / "backup/cache")); // only what was asked for
}
