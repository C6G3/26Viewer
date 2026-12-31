// Extract and Export: what the buttons write, for every kind of file, and what they say about it.

#include "PreviewWindow.hpp"
#include "TextureBrowser.hpp"
#include "User.hpp"

#include "viewer/core/Image.hpp"

#include <catch2/catch_test_macros.hpp>

#include <QAction>
#include <QElapsedTimer>
#include <QLabel>
#include <QPushButton>
#include <QSettings>
#include <QToolButton>

#include <cstdlib>
#include <filesystem>
#include <set>

using namespace viewer;
namespace fs = std::filesystem;

namespace {

/// Everything in a folder: "a/b.png".
std::set<std::string> filesIn(const fs::path& folder)
{
    std::set<std::string> out;
    for (const auto& entry : fs::recursive_directory_iterator(folder))
        if (entry.is_regular_file())
            out.insert(entry.path().lexically_relative(folder).generic_string());
    return out;
}

bool startsWith(const ByteBuffer& data, std::string_view what)
{
    return data.size() >= what.size() && std::memcmp(data.data(), what.data(), what.size()) == 0;
}

} // namespace

/// To be run by hand, with BLUR_DIR set to the game: says how long the window takes to come for all of it.
TEST_CASE("Export: the whole game is looked at in no time", "[.game]")
{
    const char* game = std::getenv("BLUR_DIR");
    REQUIRE(game);
    test::User user;
    user.open(fs::path(game));
    user.select("");
    QElapsedTimer timer;
    qint64 milliseconds = 0;
    QString said;
    user.whenAsked([&](QWidget* dialog) {
        milliseconds = timer.elapsed();
        said = test::wordsIn(dialog);
        dialog->close();
        return true;
    });
    timer.start();
    user.action("Export…")->trigger();
    REQUIRE(user.finish(600'000));
    WARN(milliseconds << " ms\n" << said.toStdString());
    CHECK(milliseconds < 60'000);
}

TEST_CASE("Export: every kind of file becomes what was chosen for it")
{
    const test::Things things("app_export");
    const test::TempDir out("app_export_out");
    fs::remove(out.path / "sub");
    test::User user;
    user.open(things.folder.path);
    user.select("");

    QString said;
    user.whenAskedExport({"png"}, out.path / "new folder", &said);
    user.action("Export…")->trigger();
    REQUIRE(user.finish());

    // The window says what there is, and what nothing can be done with.
    INFO(said.toStdString());
    CHECK(said.contains("3 fonts"));
    CHECK(said.contains("2 packs of textures"));
    CHECK(said.contains("1 texture"));
    CHECK(said.contains(".xyz"));
    const auto files = filesIn(out.path / "new folder");
    CHECK(files.contains("ui/swiss.ttf"));
    CHECK(files.contains("ui/menu/logo.png"));
    CHECK(files.contains("ui/menu/arrow.png"));
    CHECK(files.contains("ui/wheel.png"));
    CHECK(files.contains("notes.txt"));
    CHECK(files.contains("strange.xyz"));
    CHECK(files.contains("things.pak/fonts/other.ttf"));
    CHECK(files.contains("things.pak/packs/menu/logo.png"));
    for (const std::string& file : files) // nothing is called like a game's file any more
        CHECK_FALSE((file.ends_with(".pf") || file.ends_with(".bpr") || file.ends_with(".dds")));
    CHECK(startsWith(test::bytesOf(out.path / "new folder" / "ui" / "wheel.png"), "\x89PNG"));
    CHECK(startsWith(test::bytesOf(out.path / "new folder" / "ui" / "swiss.ttf"), std::string_view("\0\1\0\0", 4)));
    CHECK(test::bytesOf(out.path / "new folder" / "strange.xyz") == test::bytesOf(things / "strange.xyz"));
}

TEST_CASE("Export: a single file, with the format that was taken the last time")
{
    const test::Things things("app_export_one");
    const test::TempDir out("app_export_one_out");
    test::User user;
    user.open(things.folder.path);
    user.select("ui/wheel.dds");
    user.whenAskedExport({"jpg"}, out.path);
    user.action("Export…")->trigger();
    REQUIRE(user.finish());
    CHECK(startsWith(test::bytesOf(out.path / "wheel.jpg"), "\xFF\xD8\xFF"));
    CHECK(QSettings().value("export/imageFormat").toString() == "jpg");

    // The same again: it is there already.
    QString said;
    user.whenAskedExport({}, out.path);
    user.whenAskedPress("Cancel", &said);
    user.action("Export…")->trigger();
    REQUIRE(user.finish());
    CHECK(said.contains("wheel.jpg"));

    // Texture and texture in another folder, of one name: nothing is lost.
    QSettings().setValue("export/imageFormat", "png");
}

TEST_CASE("Export: files that are there already are kept, or replaced")
{
    const test::Things things("app_export_again");
    const test::TempDir out("app_export_again_out");
    test::write(out.path / "ui" / "wheel.png", asBytes(std::string_view("mine")));
    test::User user;
    user.open(things.folder.path);
    user.select("ui");
    user.whenAskedExport({"png"}, out.path);
    user.whenAskedPress("Keep Those");
    user.action("Export…")->trigger();
    REQUIRE(user.finish());
    CHECK(test::bytesOf(out.path / "ui" / "wheel.png").size() == 4);
    CHECK(fs::exists(out.path / "ui" / "swiss.ttf"));

    user.whenAskedExport({"png"}, out.path);
    user.whenAskedPress("Replace");
    user.action("Export…")->trigger();
    REQUIRE(user.finish());
    CHECK(startsWith(test::bytesOf(out.path / "ui" / "wheel.png"), "\x89PNG"));
}

TEST_CASE("Export: files as they are, laid out like there")
{
    const test::Things things("app_extract");
    const test::TempDir out("app_extract_out");
    test::User user;
    user.open(things.folder.path);
    user.select("things.pak");
    user.whenAskedExport({"as they are"}, out.path);
    user.action("Export…")->trigger();
    REQUIRE(user.finish());
    CHECK(test::bytesOf(out.path / "things.pak" / "packs" / "menu.bpr") == test::bytesOf(things / "ui/menu.bpr"));
    CHECK(filesIn(out.path / "things.pak").size() == 4);

    user.whenAskedExport({"as they are"}, out.path / "sub");
    user.action("Export All…")->trigger();
    REQUIRE(user.finish());
    CHECK(fs::exists(out.path / "sub" / "ui" / "deep" / "deeper" / "end.txt"));
}

TEST_CASE("Textures are written under names of their own, and it says so")
{
    const test::Things things("app_textures");
    const test::TempDir out("app_textures_out");
    test::User user;
    app::PreviewWindow* preview = nullptr;
    QObject::connect(&user.window(), &app::MainWindow::previewOpened, [&](app::PreviewWindow* opened) { preview = opened; });
    user.open(things.folder.path);
    user.select("ui/menu.bpr", /*openFile=*/true);
    REQUIRE(preview);
    REQUIRE(user.waitFor([&] { return test::wordsIn(preview).contains("2 texture(s)"); }));
    preview->showTextures();
    app::TextureBrowser* textures = preview->textureBrowser();
    REQUIRE(textures);
    auto* all = qobject_cast<QPushButton*>(test::buttonIn(textures, "Export All…"));
    REQUIRE(user.waitFor([&] { return all->isEnabled(); }));

    user.whenAskedExport({"png"}, out.path);
    all->click();
    REQUIRE(user.finish());
    CHECK(fs::exists(out.path / "logo.png"));
    CHECK(fs::exists(out.path / "arrow.png"));
    CHECK(test::wordsIn(textures).contains("Written: 2 texture(s)"));

    // One, as a .dds with the stored pixels.
    user.whenAskedPick(out.path / "one.dds");
    test::buttonIn(textures, "Export Selected…")->click();
    REQUIRE(user.finish());
    const auto dds = image::readDds(test::bytesOf(out.path / "one.dds"));
    REQUIRE(dds);
    CHECK(dds->format == image::PixelFormat::BC1);
}

TEST_CASE("Export of the game's own files (set BLUR_DIR to enable)")
{
    const char* game = std::getenv("BLUR_DIR");
    if (!game)
        SKIP("BLUR_DIR isn't set");
    const test::TempDir out("app_export_game");
    test::User user;
    user.open(game);

    // A car as .obj: with its materials and its textures.
    user.select("cache/root.pak/models/vehicles/audi_s3_stock.model");
    user.whenAskedExport({"obj"}, out.path / "obj");
    user.action("Export…")->trigger();
    REQUIRE(user.finish());
    CHECK(fs::exists(out.path / "obj" / "audi_s3_stock.obj"));
    CHECK(fs::exists(out.path / "obj" / "audi_s3_stock.mtl"));
    CHECK(filesIn(out.path / "obj").size() > 5);
    const ByteBuffer mtl = test::bytesOf(out.path / "obj" / "audi_s3_stock.mtl");
    CHECK(std::string_view(reinterpret_cast<const char*>(mtl.data()), mtl.size()).contains("map_Kd audi_s3_stock_textures/"));
}
