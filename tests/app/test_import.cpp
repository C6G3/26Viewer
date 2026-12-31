// Import: the user's own fonts and pictures become the game's, whether they are chosen in a dialog or dropped somewhere.

#include "FontFile.hpp"
#include "FontSheets.hpp"
#include "PreviewWindow.hpp"
#include "QtConvert.hpp"
#include "TextureBrowser.hpp"
#include "UiPack.hpp"
#include "User.hpp"

#include "viewer/core/Font.hpp"
#include "viewer/core/Image.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QDropEvent>
#include <QMimeData>
#include <QTreeView>
#include <QUrl>

#include <algorithm>

using namespace viewer;
using test::inPak;
namespace fs = std::filesystem;

namespace {

/// Files dragged over a row of a list (or, without a name, over the free place under them) and dropped there.
void drop(QTreeView* list, const QString& name, const std::vector<fs::path>& files)
{
    QPoint at(40, list->viewport()->height() - 4);
    for (int row = 0; row < list->model()->rowCount(list->rootIndex()); ++row)
        if (const QModelIndex index = list->model()->index(row, 0, list->rootIndex()); index.data().toString() == name)
            at = list->visualRect(index).center();
    QMimeData dragged;
    QList<QUrl> urls;
    for (const fs::path& file : files)
        urls << QUrl::fromLocalFile(app::toQString(file));
    dragged.setUrls(urls);
    QDragEnterEvent enter(at, Qt::CopyAction, &dragged, Qt::LeftButton, {});
    QApplication::sendEvent(list->viewport(), &enter);
    QDropEvent event(at, Qt::CopyAction, &dragged, Qt::LeftButton, {});
    QApplication::sendEvent(list->viewport(), &event);
}

/// A font other programs know, with a wider H than the one in Things.
fs::path fontFile(const fs::path& folder)
{
    Font font = test::smallFont(1000);
    font.glyphs[1].width = 900;
    for (auto& contour : font.glyphs[1].contours)
        for (Font::Point& p : contour)
            p.x *= 1.5f;
    const fs::path file = folder / "My Letters.ttf";
    test::write(file, fonts::toTrueType(font).value());
    return file;
}

} // namespace

TEST_CASE("A font is imported into one of the game")
{
    const test::Things things("app_import_font");
    const test::TempDir mine("app_import_font_mine");
    const fs::path file = fontFile(mine.path);
    const fs::path pak = things / "things.pak";
    test::User user;
    user.open(things.folder.path);
    user.select("things.pak/fonts/swiss.pf");
    const Font before = games::blur::PfFontDecoder().decode(inPak(pak, "fonts/swiss.pf")).value();

    QString said;
    user.whenAskedPick(file);
    user.whenAskedPress("Enable Edit Mode");
    user.whenAskedTickAndPress("Do not show this backup reminder again", "Replace", &said);
    user.action("Import Files…")->trigger();
    REQUIRE(user.finish());
    CHECK(said.contains("My Letters.ttf"));
    CHECK(said.contains("things.pak is not backed up"));
    const auto after = games::blur::PfFontDecoder().decode(inPak(pak, "fonts/swiss.pf"));
    REQUIRE(after);
    CHECK(after->name == "Swiss"); // the game asks for it by that
    CHECK(after->find(U'H')->width == Catch::Approx(1.5 * before.find(U'H')->width).margin(1)); // as high as before, and wider
    CHECK(after->baseline == Catch::Approx(before.baseline).margin(1));

    // Dropped on one: the same.
    user.select("things.pak/fonts");
    user.whenAskedPress("Replace", &said);
    drop(user.window().findChild<QTreeView*>("folderList"), "other.pf", {file});
    REQUIRE(user.finish());
    CHECK(games::blur::PfFontDecoder().decode(inPak(pak, "fonts/other.pf"))->find(U'H')->width == Catch::Approx(after->find(U'H')->width));
    CHECK_FALSE(said.contains("backed up"));

    // Dropped beside them: a new one.
    user.whenAskedPress("Import", &said);
    drop(user.window().findChild<QTreeView*>("folderList"), "", {file});
    REQUIRE(user.finish());
    CHECK(said.contains("My Letters.pf"));
    const auto fresh = games::blur::PfFontDecoder().decode(inPak(pak, "fonts/my letters.pf"));
    REQUIRE(fresh);
    CHECK(fresh->name == "My Letters");
    CHECK(fresh->glyphs.size() == 3);

    // Something else isn't for a font.
    user.whenAskedPress("OK", &said);
    drop(user.window().findChild<QTreeView*>("folderList"), "swiss.pf", {things / "ui/wheel.dds"});
    REQUIRE(user.finish());
    CHECK(said.contains("Only fonts go into swiss.pf"));
}

TEST_CASE("A font goes onto the letter sheets of a game: into the table and the pack together")
{
    const test::Things things("app_import_sheets");
    const test::TempDir mine("app_import_sheets_mine");
    const test::Sheets game;
    const fs::path table = things / "ui/letters.dat", pack = things / "ui/letters.bpr";
    test::write(table, game.table);
    test::write(pack, game.pack);
    const fs::path file = fontFile(mine.path);
    test::User user;
    user.open(things.folder.path);
    user.select("ui/letters.dat");

    // For one of the two.
    QString fonts, said;
    user.whenAskedPick(file);
    user.whenAskedPress("Enable Edit Mode");
    user.whenAsked([&fonts](QWidget* dialog) {
        fonts = test::wordsIn(dialog);
        for (QCheckBox* box : dialog->findChildren<QCheckBox*>())
            if (box->text().startsWith("Other"))
                box->click();
        QAbstractButton* go = test::buttonIn(dialog, "Continue");
        REQUIRE(go);
        go->click();
        return true;
    });
    user.whenAskedPress("Import", &said);
    user.action("Import Files…")->trigger();
    REQUIRE(user.finish());
    CHECK(fonts.contains("My Letters.ttf"));
    CHECK(fonts.contains("Main"));
    INFO(said.toStdString());
    CHECK(said.contains("letters.dat and letters.bpr get new contents"));
    auto now = test::readFontTable(test::bytesOf(table));
    CHECK(now[0].find(U'o'));
    CHECK(now[0].find(U'A')); // only the old one has it
    CHECK_FALSE(now[1].find(U'o'));
    CHECK(test::bytesOf(pack) != game.pack);
    CHECK_FALSE(fs::exists(things / "backup"));

    // Dropped on the sheets, for both.
    user.whenAskedPress("Continue");
    user.whenAskedPress("Import", &said);
    drop(user.window().findChild<QTreeView*>("folderList"), "letters.bpr", {file});
    REQUIRE(user.finish());
    now = test::readFontTable(test::bytesOf(table));
    CHECK(now[0].find(U'o'));
    CHECK(now[1].find(U'o'));
}

TEST_CASE("An import says when what it overwrites has no backup, and makes none")
{
    const test::Things things("app_import_loose");
    const test::TempDir mine("app_import_loose_mine");
    Image picture;
    picture.width = picture.height = 16;
    picture.rgba.assign(16 * 16 * 4, 255);
    test::write(mine.path / "wheel.png", image::encodePng(picture).value());
    test::User user;
    user.open(things.folder.path);
    user.select("ui");
    QString said;
    user.whenAskedPick(mine.path / "wheel.png");
    user.whenAskedPress("Enable Edit Mode");
    user.whenAskedPress("Import", &said);
    user.action("Import Files…")->trigger();
    REQUIRE(user.finish());
    INFO(said.toStdString());
    CHECK(said.contains("wheel.dds is not backed up"));
    CHECK(image::readDds(test::bytesOf(things / "ui/wheel.dds"))->width == 16);
    CHECK_FALSE(fs::exists(things / "backup"));
}

TEST_CASE("Any single file can be opened to look at it")
{
    const test::Things things("app_open_one");
    const test::TempDir mine("app_open_one_mine");
    const fs::path file = fontFile(mine.path);
    test::User user;
    app::PreviewWindow* preview = nullptr;
    QObject::connect(&user.window(), &app::MainWindow::previewOpened, [&](app::PreviewWindow* opened) { preview = opened; });
    user.open(file); // with nothing open
    REQUIRE(user.waitFor([&] { return preview != nullptr; }));
    CHECK(user.selected() == "My Letters.ttf");
    CHECK(user.folder() == app::toQString(mine.path.filename()));
    CHECK(user.waitFor([&] { return test::wordsIn(preview).contains("Small"); }));

    // Beside something that is open, and one that lies in it.
    preview = nullptr;
    test::User other;
    QObject::connect(&other.window(), &app::MainWindow::previewOpened, [&](app::PreviewWindow* opened) { preview = opened; });
    other.open(things.folder.path);
    other.open(file);
    REQUIRE(other.waitFor([&] { return preview != nullptr; }));
    CHECK(other.selected() == "My Letters.ttf");
    preview = nullptr;
    other.window().openPath(app::toQString(things / "ui" / "wheel.dds"));
    REQUIRE(other.waitFor([&] { return preview != nullptr; }));
    CHECK(other.folder() == "ui");
    CHECK(other.selected() == "wheel.dds");
}

TEST_CASE("Pictures go into a pack of the menus: one in the place of another, of any size, and a new one")
{
    const test::Things things("app_import_pack");
    const test::TempDir mine("app_import_pack_mine");
    Image picture;
    picture.width = 32;
    picture.height = 16;
    picture.rgba.assign(32 * 16 * 4, 255);
    test::write(mine.path / "logo.png", image::encodePng(picture).value());
    test::write(mine.path / "extra.png", image::encodePng(picture).value());
    test::User user;
    user.open(things.folder.path);
    user.select("things.pak/packs");
    QString said;
    user.whenAskedPress("Enable Edit Mode");
    user.whenAskedPress("Save", &said);
    drop(user.window().findChild<QTreeView*>("folderList"), "menu.bpr", {mine.path / "logo.png", mine.path / "extra.png"});
    REQUIRE(user.finish());
    INFO(said.toStdString());
    const ByteBuffer pack = inPak(things / "things.pak", "packs/menu.bpr");
    const auto list = games::blur::UiPackTextures().list(pack);
    REQUIRE(list);
    REQUIRE(list->size() == 3);
    const auto logo = std::ranges::find(*list, "logo", &DictionaryTexture::name);
    REQUIRE(logo != list->end());
    CHECK(logo->width == 32);
    CHECK(std::ranges::contains(*list, "extra", &DictionaryTexture::name));
    CHECK(std::ranges::contains(*list, "arrow", &DictionaryTexture::name));
}
