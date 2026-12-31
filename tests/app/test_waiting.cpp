// Nothing holds the window up: how long it doesn't answer while it works, with the real game.

#include "AddOnWindow.hpp"
#include "HashWindow.hpp"
#include "PreviewWindow.hpp"
#include "TextEditorWindow.hpp"
#include "TextureBrowser.hpp"
#include "User.hpp"
#include "Witness.hpp"
#include "preview/ModelCanvas.hpp"
#include "preview/PreviewPane.hpp"

#include <catch2/catch_get_random_seed.hpp>
#include <catch2/catch_test_macros.hpp>

#include <QAction>
#include <QApplication>
#include <QAudioSink>
#include <QElapsedTimer>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QTabWidget>
#include <QTest>
#include <QTimer>
#include <QTreeWidget>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <print>
#include <random>
#include <utility>
#include <vector>

using namespace viewer;

namespace {

/// Ticks as long as the window answers, and remembers the longest time without a tick.
class Pulse : public QObject {
public:
    Pulse()
    {
        connect(&m_timer, &QTimer::timeout, this, &Pulse::tick);
        m_timer.setTimerType(Qt::PreciseTimer);
        m_timer.start(5);
        m_since.start();
        m_all.start();
    }
    void restart()
    {
        m_witness.restart();
        m_longest = 0;
        m_since.restart();
        m_all.restart();
    }
    qint64 longest()
    {
        tick();
        return m_longest;
    }
    [[nodiscard]] qint64 all() const { return m_all.elapsed(); }
    /// What it did all that time.
    [[nodiscard]] std::string report() { return m_witness.report(); }

private:
    void tick()
    {
        m_witness.alive();
        m_longest = std::max(m_longest, m_since.restart());
    }

    test::Witness m_witness;
    QTimer m_timer;
    QElapsedTimer m_since, m_all;
    qint64 m_longest = 0;
};

/// Does the window say this, for the user to see?
bool isTelling(const QWidget* window, const char* words)
{
    return std::ranges::any_of(window->findChildren<QLabel*>(), [words](const QLabel* label) { return label->isVisible() && label->text().contains(words); });
}

/// Somebody with the game open and a watch in the hand: what they do is timed, and printed as a line of a table.
struct Timekeeper {
    Pulse pulse;
    test::User user;
    app::PreviewWindow* preview = nullptr;  ///< The last one that opened.
    app::TextEditorWindow* editor = nullptr;
    qint64 tooLong = qEnvironmentVariableIntegerValue("VIEWER_TOO_LONG").value_or(150); ///< Milliseconds: from there on it's said what took so long.

    Timekeeper()
    {
        const char* game = std::getenv("BLUR_DIR");
        REQUIRE(game);
        measure("open the game", [&] { user.open(std::filesystem::path(game)); });
        QObject::connect(&user.window(), &app::MainWindow::previewOpened, &pulse, [this](app::PreviewWindow* opened) { preview = opened; });
        QObject::connect(&user.window(), &app::MainWindow::editorOpened, &pulse, [this](app::TextEditorWindow* opened) { editor = opened; });
    }

    void measure(const std::string& what, const std::function<void()>& act, const std::function<bool()>& isDone = {})
    {
        QApplication::processEvents();
        pulse.restart();
        act();
        if (isDone)
            CHECK(QTest::qWaitFor(isDone, 20'000));
        const qint64 took = pulse.all();
        QTest::qWait(300); // what comes right after it counts, too
        const qint64 longest = pulse.longest();
        std::println("{:>6} ms  of {:>6}   {}", longest, took, what);
        if (longest > tooLong)
            std::print("{}", pulse.report());
        std::fflush(stdout);
    }

    void open(const std::string& what, const char* path)
    {
        preview = nullptr;
        measure("open " + what, [&] { CHECK(user.window().selectPath(path, /*openFile=*/true)); },
                [&] { return preview && !preview->pane()->isReading() && !isTelling(preview, "Loading"); });
    }
};

} // namespace

// Both by hand, with BLUR_DIR set to the game. Each prints a table: how long the window didn't answer, and how long it all took.
// QT_QPA_PLATFORM=windows is for the PC's own graphics card, which the off-screen windows of the tests don't use.

TEST_CASE("How long the window doesn't answer", "[.game]")
{
    Timekeeper timed;
    test::User& user = timed.user;

    timed.open("a bank of engine sounds", "cache/root.pak/audio/toyota_i6.baf");
    const auto play = [&](const std::string& what, int row) {
        QTreeWidget* list = nullptr;
        for (QTreeWidget* one : timed.preview->findChildren<QTreeWidget*>())
            if (one->headerItem()->text(0) == "Sound")
                list = one;
        REQUIRE((list && list->topLevelItemCount() > row));
        list->setCurrentItem(list->topLevelItem(row));
        const std::string says = "Playing " + list->topLevelItem(row)->text(0).toStdString();
        timed.measure("play " + what, [&] { emit list->itemActivated(list->topLevelItem(row), 0); }, // (a double-click)
                      [&] {
                          for (QAudioSink* sink : timed.preview->findChildren<QAudioSink*>())
                              sink->setVolume(0); // nobody asked for music
                          return isTelling(timed.preview, says.c_str()) || isTelling(timed.preview, "No audio");
                      });
    };
    play("its first sound", 0);
    play("another", 1);
    timed.open("a bank of music", "cache/root_streaming.pak/ingamemusic.baf");
    play("a song", 0);
    timed.open("a texture", "cache/root.pak/graphics/textures/skies/v09.texture");
    timed.open("a pack of 226 textures", "cache/root.pak/ui/data/ui_frontend.bpr");
    timed.open("a drawing", "cache/root.pak/ui/data/ipf/minimap/jpn_mharuna_ui.ipf");
    timed.open("a font", "cache/root.pak/ui/data/pf/swis721_hv_bt.pf");
    timed.open("a table", "cache/gamedata.pak/gamedata/xt/vehicles.bin");
    timed.open("the largest table", "cache/gamedata.pak/gamedata/xt/amax.bin");
    timed.open("a list of texts", "cache/gamedata.pak/gamedata/xt/loc/multiplayer.loc");
    timed.open("a video", "UI/movies/04_FanTarget.bik");
    timed.preview->close();

    timed.measure("Hashes", [&] { user.action("Hashes…")->trigger(); });
    auto* hashes = user.windowOf<app::HashWindow>();
    const auto isFound = [&] { return hashes->findChild<QTreeWidget*>()->topLevelItemCount() > 0; };
    timed.measure("the first name in it", [&] { hashes->search("Viper ACR"); }, isFound);
    timed.measure("another name", [&] { hashes->search("VEH_MOD_VIPERACR"); }, isFound);
    hashes->close();

    timed.measure("Addon Tools", [&] { user.action("Addon Tools…")->trigger(); });
    auto* addOns = user.windowOf<app::AddOnWindow>();
    for (int page = 1; page < 4; ++page)
        timed.measure("its page " + std::to_string(page + 1), [&] { addOns->showPage(page); }, [&] { return !test::wordsIn(addOns).contains("Reading"); });
    QTest::qWait(1500);
    addOns->close();

    user.window().setEditMode(true, /*confirm=*/false);
    for (const auto& [what, file] : {std::pair("a table", "vehicles.bin"), std::pair("the largest table", "amax.bin")}) {
        CHECK(user.window().selectPath(QStringLiteral("Blur Map Builder/base/unpacked/gamedata/xt/") + file, false));
        timed.editor = nullptr;
        timed.measure(std::string("the text editor for ") + what, [&] { user.action("Edit Text…")->trigger(); }, [&] { return timed.editor != nullptr; });
        REQUIRE(timed.editor);
        timed.editor->close();
    }

    CHECK(user.window().selectPath("", false));
    auto* search = [&]() -> QLineEdit* {
        for (QLineEdit* one : user.window().findChildren<QLineEdit*>())
            if (one->placeholderText().startsWith("Search this folder"))
                return one;
        return nullptr;
    }();
    REQUIRE(search);
    const auto type = [&](const QString& words) { // (it begins when nothing is typed for a moment)
        search->setText(words);
        user.pause(1500);
    };
    timed.measure("search the whole game", [&] { type("audi"); });
    timed.measure("no search any more", [&] { type({}); });
    timed.measure("search for one letter", [&] { type("a"); });
    timed.measure("two letters", [&] { type("ab"); });
    timed.measure("no search any more", [&] { type({}); });
}

TEST_CASE("How long the window doesn't answer in 3D", "[.game]")
{
    Timekeeper timed;
    timed.user.pause(1000); // (nobody finds a car in less than that)
    timed.open("a car", "cache/root.pak/models/vehicles/audi_r8v10_stock.model");
    if (auto* tabs = timed.preview->findChild<QTabWidget*>()) {
        timed.measure("its structure", [&] { tabs->setCurrentIndex(1); }, [&] { return tabs->isVisible(); });
        timed.measure("its bytes", [&] { tabs->setCurrentIndex(2); });
        tabs->setCurrentIndex(0);
    }
    timed.measure("its Textures window", [&] { timed.preview->showTextures(); },
                  [&] { return timed.preview->textureBrowser() && !isTelling(timed.preview->textureBrowser(), "Loading"); });
    timed.measure("close it", [&] { timed.preview->close(); });
    timed.open("another car", "cache/root.pak/models/vehicles/bmw_x548msport_stock.model");
    timed.measure("close it", [&] { timed.preview->close(); });

    const char* track = "levels/usa_ny_dumbo/Level.levelrender";
    timed.open("a track", track);
    if (auto* canvas = timed.preview->findChild<app::ModelCanvas*>()) {
        timed.measure("turn it five times", [&] {
            for (int turn = 0; turn < 5; ++turn) {
                canvas->setCamera(static_cast<float>(turn), 20, 1, std::nullopt);
                QTest::qWait(1);
            }
        });
        const auto draw = [&](const std::string& what, float yaw, float pitch, float zoom) { // (reading it back waits for the graphics card)
            canvas->setCamera(yaw, pitch, zoom, std::nullopt);
            timed.measure("five pictures of it, " + what, [&] {
                for (int picture = 0; picture < 5; ++picture)
                    static_cast<void>(canvas->grabFramebuffer());
            });
        };
        const qint64 tooLong = std::exchange(timed.tooLong, 100'000); // (these are meant to be waited for)
        draw("all of it", -35, 20, 1);
        draw("the town", 40, 14, 14);
        draw("a street", 40, 10, 60);
        timed.tooLong = tooLong;
        const auto areEdgesThere = [&] { return canvas->work() == app::ModelCanvas::Work::None; };
        timed.measure("its edges", [&] { canvas->setShowWireframe(true); QTest::qWait(50); }, areEdgesThere);
        canvas->setShowWireframe(false);
    }
    timed.user.pause(1000);
    timed.measure("close it", [&] { timed.preview->close(); });
    timed.user.pause(1000);
    timed.measure("open a track and close it at once", [&] {
        CHECK(timed.user.window().selectPath(track, true));
        timed.user.pause(400);
        timed.preview->close();
    });
}

/// By hand as well, for the sake of the graphics driver: what is made in the background meets what is made for the next window.
TEST_CASE("Views in 3D come and go at any moment", "[.game]")
{
    Timekeeper timed;
    std::mt19937 random(static_cast<unsigned>(Catch::getSeed()));
    const auto upTo = [&](int most) { return std::uniform_int_distribution<int>(0, most)(random); };
    std::vector<QPointer<app::PreviewWindow>> open;
    QObject::connect(&timed.user.window(), &app::MainWindow::previewOpened, &timed.pulse, [&](app::PreviewWindow* opened) { open.emplace_back(opened); });
    const std::array files{"levels/usa_ny_dumbo/Level.levelrender", "levels/jpn_mharuna/Level.levelrender", "cache/root.pak/models/vehicles/audi_r8v10_stock.model",
                           "cache/root.pak/models/vehicles/bmw_x548msport_stock.model", "levels/usa_ny_dumbo/Level.levelphysics"};
    const int steps = qEnvironmentVariableIntegerValue("VIEWER_STEPS").value_or(40);
    for (int step = 0; step < steps; ++step) {
        std::erase_if(open, [](const auto& window) { return window.isNull(); });
        const int what = upTo(9);
        if (open.empty() || (what < 4 && open.size() < 3)) {
            const char* file = files[static_cast<std::size_t>(upTo(static_cast<int>(files.size()) - 1))];
            CHECK(timed.user.window().selectPath(file, /*openFile=*/true));
        } else if (what < 7) {
            open[static_cast<std::size_t>(upTo(static_cast<int>(open.size()) - 1))]->close();
        } else if (auto* canvas = open.back()->findChild<app::ModelCanvas*>()) {
            canvas->setCamera(static_cast<float>(upTo(360)), 20, static_cast<float>(1 + upTo(20)), std::nullopt);
            canvas->setShowWireframe(what == 9);
        }
        timed.user.pause(upTo(upTo(1) ? 60 : 1500));
    }
    for (const auto& window : open)
        if (window)
            window->close();
    timed.user.pause(200);
    CHECK(timed.user.surprises().isEmpty());
}
