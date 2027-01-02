// Nothing moves under the mouse while a window works, Enter presses no button by accident, and time lines go where one clicks.

#include "AddOnWindow.hpp"
#include "GamePickerDialog.hpp"
#include "HashWindow.hpp"
#include "McpWindow.hpp"
#include "PakWriter.hpp"
#include "PicturePanel.hpp"
#include "PreviewWindow.hpp"
#include "QtConvert.hpp"
#include "SeekSlider.hpp"
#include "UpdateWindow.hpp"
#include "Updater.hpp"
#include "User.hpp"
#include "games/GameModules.hpp"
#include "preview/SoundBankView.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <QAbstractButton>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTabWidget>
#include <QTest>
#include <QThread>
#include <QToolButton>
#include <QTreeWidget>
#include <QUrl>

#include <algorithm>
#include <mutex>

using namespace viewer;
using test::places;

namespace {

/// Three sounds without a tone, which take a while to be decoded.
class SlowBank final : public SoundBank {
public:
    SlowBank()
    {
        for (const char* name : {"one", "two", "three"})
            m_sounds.push_back({.name = name, .sampleRate = 8000, .channels = 1, .frames = 3 * 8000, .codec = "PCM"});
    }
    std::string_view formatName() const noexcept override { return "Test bank"; }
    std::span<const SoundInfo> sounds() const noexcept override { return m_sounds; }
    Result<AudioClip> decode(std::size_t index) const override
    {
        QThread::msleep(150);
        const std::scoped_lock lock(m_busy);
        m_decoded.push_back(index);
        return AudioClip{8000, 1, std::vector<std::int16_t>(3 * 8000)};
    }
    std::vector<std::size_t> decoded() const
    {
        const std::scoped_lock lock(m_busy);
        return m_decoded;
    }

private:
    std::vector<SoundInfo> m_sounds;
    mutable std::mutex m_busy;
    mutable std::vector<std::size_t> m_decoded;
};

} // namespace

TEST_CASE("Enter in a field of a window with tools presses none of its buttons")
{
    const test::Things things("app_enter");
    test::User user;
    user.open(things / "things.pak");
    QApplication::clipboard()->setText("mine");

    user.action("Hashes…")->trigger();
    auto* hashes = user.windowOf<app::HashWindow>();
    auto* query = hashes->findChild<QLineEdit*>();
    REQUIRE(query->isEnabled());
    query->setFocus();
    QTest::keyClicks(query, "InGameMusic01");
    QTest::keyClick(query, Qt::Key_Return);
    CHECK(user.waitFor([&] { return test::buttonIn(hashes, "Copy Value")->isEnabled(); })); // it was looked up
    user.pause(50);
    CHECK(hashes->isVisible());
    CHECK(QApplication::clipboard()->text() == "mine");
    test::buttonIn(hashes, "Copy Value")->setFocus();
    QTest::keyClick(test::buttonIn(hashes, "Copy Value"), Qt::Key_Return); // but a button that has the keys is meant
    CHECK(QApplication::clipboard()->text() != "mine");
    hashes->close();

    user.action("Addon Tools…")->trigger();
    auto* addOns = user.windowOf<app::AddOnWindow>();
    for (int page = 0; page < 3; ++page) {
        addOns->showPage(page);
        user.pause(50);
        for (QLineEdit* field : addOns->findChildren<QLineEdit*>()) {
            if (!field->isVisible())
                continue;
            INFO("page " << page << ", " << field->accessibleName().toStdString());
            field->setFocus();
            QTest::keyClick(field, Qt::Key_Return);
            user.pause(30);
            CHECK(addOns->isVisible());
        }
    }
    CHECK(user.surprises().isEmpty());
}

TEST_CASE("The windows with tools keep their buttons where they are")
{
    const test::Things things("app_steady");
    test::User user;
    GameRegistry games;
    registerBuiltinGames(games);

    SECTION("the paint of a car")
    {
        app::StyleField field("Reflections:", nullptr);
        field.show();
        user.pause(50);
        const auto before = places(&field);
        auto* reset = test::buttonIn(&field, "Reset");
        REQUIRE(reset);
        CHECK_FALSE(reset->isEnabled());
        field.paint().setPaint(0xDDDDDD);
        user.pause(50);
        CHECK(places(&field) == before);
        reset->click();
        CHECK_FALSE(field.paint().paint());
        user.pause(50);
        CHECK(places(&field) == before);
    }
    SECTION("which game to open")
    {
        app::GamePickerDialog dialog(games);
        dialog.show();
        user.pause(50);
        const auto before = places(&dialog);
        auto* line = dialog.findChild<QLineEdit*>();
        for (const QString& folder : {QString(), QStringLiteral("Z:/not there"), app::toQString(things.folder.path)}) {
            line->setText(folder);
            user.pause(50);
            INFO(folder.toStdString());
            CHECK(places(&dialog) == before);
            CHECK(test::buttonIn(&dialog, "Open")->isEnabled() == (folder == app::toQString(things.folder.path)));
        }
    }
    SECTION("the assistant's window")
    {
        app::McpWindow empty;
        for (const QPushButton* button : empty.findChildren<QPushButton*>())
            if (test::plain(button->text()) == "Copy")
                CHECK_FALSE(button->isEnabled()); // there is nothing to copy yet
        user.open(things / "things.pak");
        user.action("AI Assistant (MCP)…")->trigger();
        auto* window = user.windowOf<app::McpWindow>();
        user.pause(50);
        const auto before = places(window);
        auto* test = test::buttonIn(window, "Test Connection");
        REQUIRE(test);
        if (test->isEnabled()) { // (not without the command line program beside this one)
            QApplication::clipboard()->clear();
            for (QPushButton* button : window->findChildren<QPushButton*>())
                if (button->isVisible() && test::plain(button->text()) == "Copy")
                    button->click();
            CHECK(QApplication::clipboard()->text().contains("claude mcp add"));
            test->click();
            CHECK(user.waitFor([&] { return test->isEnabled(); }, 60'000));
            CHECK(test::wordsIn(window).contains("Works"));
            user.pause(50);
            CHECK(places(window) == before);
        }
    }
    SECTION("updates")
    {
        const test::TempDir folder("app_updates");
        QApplication::instance()->setProperty("settingsFolder", app::toQString(folder.path));
        test::write(folder.path / "list.json", asBytes(std::string_view(R"([{"tag_name":"v99.0.0","body":"## New\nEverything","html_url":"https://example.com/99","published_at":"2030-01-01T00:00:00Z","assets":[]}])")));
        qputenv("VIEWER_UPDATE_SOURCE", QUrl::fromLocalFile(app::toQString(folder.path / "list.json")).toEncoded());
        {
            app::Updater updater;
            app::UpdateWindow window(updater, nullptr);
            window.show();
            user.pause(50);
            const auto before = places(&window);
            CHECK(test::buttonIn(&window, "Check Now"));
            updater.check();
            CHECK(places(&window) == before);
            CHECK(user.waitFor([&] { return updater.newer() != nullptr; }, 5000));
            user.pause(50);
            CHECK(updater.problem() == "");
            CHECK(places(&window) == before);
            CHECK(test::buttonIn(&window, "Open the Download Page")); // it has no file for this copy, so a download would do nothing
        }
        qunsetenv("VIEWER_UPDATE_SOURCE");
        QApplication::instance()->setProperty("settingsFolder", {});
    }
    SECTION("add-ons")
    {
        const std::vector<games::blur::PakSource> parts{{"bluraddons.json", []() -> Result<ByteBuffer> { return ByteBuffer(8, std::byte{'\n'}); }, std::chrono::system_clock::time_point{}}};
        REQUIRE(games::blur::writePak(things / "other.pak", parts));
        user.open(things / "things.pak");
        user.action("Addon Tools…")->trigger();
        auto* window = user.windowOf<app::AddOnWindow>();
        window->showPage(0);
        user.pause(50);
        const auto before = places(window);
        CHECK_FALSE(test::buttonIn(window, "Show in 26Viewer")->isEnabled());
        user.whenAskedPick(things / "other.pak");
        for (QAction* action : window->findChildren<QAction*>())
            if (test::plain(action->text()) == "Unpack an Archive…")
                action->trigger();
        CHECK(user.waitFor([&] { return test::buttonIn(window, "Show in 26Viewer")->isEnabled(); }));
        user.pause(100);
        CHECK(test::wordsIn(window).contains("is ready"));
        CHECK(places(window) == before);
        CHECK(std::filesystem::exists(things / "other" / "bluraddons.json"));
    }
    CHECK(user.finish());
    INFO(user.surprises().join('\n').toStdString());
    CHECK(user.surprises().isEmpty());
}

TEST_CASE("A time line goes where one clicks")
{
    app::SeekSlider line;
    line.setRange(0, 1000);
    line.setSingleStep(5);
    line.resize(500, 24);
    line.show();
    REQUIRE(QTest::qWaitForWindowExposed(&line));
    std::vector<int> sought, moved;
    QObject::connect(&line, &app::SeekSlider::sought, [&](int place) { sought.push_back(place); });
    QObject::connect(&line, &QSlider::sliderMoved, [&](int place) { moved.push_back(place); });

    QTest::mouseClick(&line, Qt::LeftButton, {}, QPoint(375, 12));
    REQUIRE(sought.size() == 1); // once, at the press
    CHECK(sought[0] == Catch::Approx(750).margin(20));
    CHECK(line.value() == sought[0]);

    // Dragged on from there
    QTest::mousePress(&line, Qt::LeftButton, {}, QPoint(100, 12));
    CHECK(line.isSliderDown());
    QTest::mouseMove(&line, QPoint(200, 12));
    QTest::mouseRelease(&line, Qt::LeftButton, {}, QPoint(200, 12));
    REQUIRE(sought.size() == 3);
    CHECK(sought[1] == Catch::Approx(195).margin(20));
    CHECK(sought[2] == Catch::Approx(400).margin(25));
    CHECK_FALSE(moved.empty());

    QTest::keyClick(&line, Qt::Key_Right);
    CHECK(sought.back() == sought[2] + 5);
    QTest::mouseClick(&line, Qt::RightButton, {}, QPoint(450, 12));
    CHECK(sought.size() == 4);
}

TEST_CASE("Sounds play when they are asked for, and stop when they are told to")
{
    test::User user;
    auto bank = std::make_shared<SlowBank>();
    auto contents = std::make_shared<app::BankContents>();
    contents->bank = bank;
    app::SoundBankView view;
    view.resize(900, 400);
    view.show();
    view.setBank(contents, std::make_shared<app::Session>());
    auto* list = view.findChild<QTreeWidget*>();
    QToolButton *play = nullptr, *stop = nullptr;
    for (QToolButton* button : view.findChildren<QToolButton*>())
        (button->toolTip().startsWith("Play") ? play : button->toolTip() == "Stop" ? stop : *std::make_unique<QToolButton*>()) = button;
    REQUIRE(play);
    REQUIRE(stop);
    const auto says = [&](const char* words) { return test::wordsIn(&view).contains(words); };
    user.pause(50);
    const auto before = places(&view);

    // The export button counts what is selected, and stays where it is.
    list->selectAll();
    user.pause(30);
    CHECK(says("Export All 3 as WAV…"));
    CHECK(places(&view) == before);
    list->clearSelection();
    list->setCurrentItem(list->topLevelItem(0));
    user.pause(30);
    CHECK(says("Export 1 of 3 as WAV…"));
    CHECK(places(&view) == before);

    // Stopped before it is decoded: not a sound.
    play->click();
    CHECK(says("Decoding one"));
    stop->click();
    CHECK_FALSE(says("Decoding"));
    CHECK(user.waitFor([&] { return bank->decoded() == std::vector<std::size_t>{0}; })); // what has begun goes on to its end
    user.pause(100);
    CHECK_FALSE(says("Playing"));

    // Another one while the first is being decoded: it is that one that is heard.
    play->click();
    list->setCurrentItem(list->topLevelItem(2));
    play->click();
    CHECK(says("Decoding three"));
    CHECK(user.waitFor([&] { return std::ranges::contains(bank->decoded(), std::size_t{2}); })); // (how often the first one is depends on how busy the PC is)
    user.pause(200);
    CHECK_FALSE(says("Playing one"));
    stop->click();
    CHECK(places(&view) == before);
}

TEST_CASE("A sound that is paused goes on from the place one goes to")
{
    app::AudioPlayer player;
    player.setClip({8000, 1, std::vector<std::int16_t>(4 * 8000)}); // four seconds of nothing
    player.seek(1.5);
    CHECK(player.position() == Catch::Approx(1.5));
    player.play();
    if (!player.isPlaying()) {
        SUCCEED("there is no sound card");
        return;
    }
    QTest::qWait(150);
    player.pause();
    player.seek(3);
    CHECK(player.position() == Catch::Approx(3).margin(0.01));
    player.play();
    CHECK(player.position() >= 2.99);
    player.stop();
    CHECK(player.position() == 0);
}
