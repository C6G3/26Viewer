// There is one way to each thing: a file opens where it can be used, one button takes files out and one puts them in, and a window has no
// tab, button or line that says what stands elsewhere already.

#include "PreviewWindow.hpp"
#include "QtConvert.hpp"
#include "TextEditorWindow.hpp"
#include "TextureBrowser.hpp"
#include "User.hpp"
#include "preview/PreviewPane.hpp"

#include <catch2/catch_test_macros.hpp>

#include <QApplication>
#include <QClipboard>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMenuBar>
#include <QPlainTextEdit>
#include <QStatusBar>
#include <QTabWidget>
#include <QToolBar>
#include <QToolButton>
#include <QTreeView>
#include <QTreeWidget>

#include <algorithm>
#include <string>

using namespace viewer;
namespace fs = std::filesystem;

namespace {

/// A lid that waits, slides back and stays there, and a door that opens and shuts: two seconds, 30 frames each.
constexpr std::string_view kClip =
    "0f000000000000000000000000000000000000000000803f0000000000000000000000000000803f0000803f0000803f000000000000000000000000"
    "0000803f0000000000000000000000000000803f0000803f0000803f000000003d000000000070420000f0410200000000000200000005000000655f"
    "4c69640b000000655f446f6f725f4c656674000002000000000000000100000000000100000000000100400000000000020000007000000000000000"
    "3c0050003c00000000002000000000000000803f00000000018002000600020000000000010000000000020f2d011e000000000000803f0000000000"
    "0000006666863fcdccccbe018002b50600000000006666863fcdccccbe018002000600";

ByteBuffer bytesFrom(std::string_view hex)
{
    ByteBuffer out;
    const auto digit = [](char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
    for (std::size_t i = 0; i + 1 < hex.size(); i += 2)
        out.push_back(static_cast<std::byte>(digit(hex[i]) * 16 + digit(hex[i + 1])));
    return out;
}

/// The windows that open for files.
struct Opened {
    app::PreviewWindow* preview = nullptr;
    app::TextEditorWindow* editor = nullptr;

    explicit Opened(test::User& user)
    {
        QObject::connect(&user.window(), &app::MainWindow::previewOpened, [this](app::PreviewWindow* window) { preview = window; });
        QObject::connect(&user.window(), &app::MainWindow::editorOpened, [this](app::TextEditorWindow* window) { editor = window; });
    }
    void forget()
    {
        preview = nullptr;
        editor = nullptr;
    }
};

QStringList tabsOf(const QWidget* window)
{
    QStringList shown;
    const auto* tabs = window->findChild<QTabWidget*>();
    REQUIRE(tabs);
    for (int i = 0; i < tabs->count(); ++i)
        if (tabs->isTabVisible(i))
            shown << tabs->tabText(i);
    return shown;
}

QStringList buttonsOf(const QWidget* window)
{
    QStringList texts;
    const auto* bar = window->findChild<QToolBar*>();
    REQUIRE(bar);
    for (const QToolButton* button : bar->findChildren<QToolButton*>())
        if (!button->isHidden() && !button->text().isEmpty())
            texts << test::plain(button->text());
    return texts;
}

/// Everything in the menus of the menu bar.
QStringList entriesOf(const QList<QAction*>& actions)
{
    QStringList texts;
    for (const QAction* action : actions) {
        if (action->menu())
            texts << entriesOf(action->menu()->actions());
        else if (!action->isSeparator() && action->isVisible())
            texts << test::plain(action->text());
    }
    return texts;
}

} // namespace

TEST_CASE("One way: a text opens where it can be changed, and nothing is before it")
{
    const test::Things things("app_one_way_text");
    test::User user;
    Opened opened(user);
    user.open(things.folder.path);
    user.select("notes.txt");
    user.action("Open")->trigger();
    REQUIRE(user.waitFor([&] { return opened.editor != nullptr; }));
    CHECK(opened.preview == nullptr);
    CHECK_FALSE(opened.editor->findChild<QPlainTextEdit*>()->isReadOnly());

    // What else there is to know of the file is one click away, in a window of its own.
    for (QAction* action : opened.editor->findChildren<QAction*>())
        if (test::plain(action->text()) == "Properties")
            action->trigger();
    REQUIRE(user.waitFor([&] { return opened.preview != nullptr; }));
    REQUIRE(user.waitFor([&] { return !opened.preview->pane()->isReading(); }));
    user.pause(50);
    CHECK(tabsOf(opened.preview) == QStringList{"Preview", "Hex", "Properties"});

    // Something to look at still opens in its preview.
    opened.forget();
    user.select("ui/wheel.dds");
    user.action("Open")->trigger();
    REQUIRE(user.waitFor([&] { return opened.preview != nullptr; }));
    CHECK(opened.editor == nullptr);
    CHECK(user.finish());
}

TEST_CASE("One way: a pack of textures opens with all its tools")
{
    const test::Things things("app_one_way_pack");
    test::User user;
    Opened opened(user);
    user.open(things.folder.path);
    user.select("ui/menu.bpr");
    user.action("Open")->trigger();
    REQUIRE(user.waitFor([&] { return opened.preview != nullptr; }));
    REQUIRE(user.waitFor([&] { return opened.preview->textureBrowser() && !opened.preview->textureBrowser()->isReading(); }));
    app::TextureBrowser* textures = opened.preview->textureBrowser();
    CHECK(textures->window() == opened.preview);
    for (const char* tool : {"Export All…", "Export Selected…", "Replace…", "Import Folder…"}) {
        INFO(tool);
        CHECK(test::buttonIn(textures, tool));
    }
    CHECK_FALSE(test::buttonIn(textures, "Close")); // that of the window is enough
    CHECK_FALSE(test::buttonIn(textures, "Extract…"));
    CHECK_FALSE(buttonsOf(opened.preview).contains("Textures…"));
    const auto* list = textures->findChild<QListWidget*>();
    REQUIRE(list);
    CHECK(user.waitFor([&] { return list->count() == 2; }));
    CHECK(list->currentRow() == 0); // one of them is shown large at once

    // Another file in the same window: the textures of the last one are gone.
    opened.preview->showNode(nullptr);
    CHECK(opened.preview->textureBrowser() == nullptr);
    CHECK(user.finish());
}

TEST_CASE("One way: a tab is only there when it has something")
{
    const test::Things things("app_one_way_tabs");
    test::write(things / "nothing.xyz", {});
    test::User user;
    Opened opened(user);
    user.open(things.folder.path);
    const auto tabs = [&](const char* file) {
        user.select(file, /*openFile=*/true);
        REQUIRE(opened.preview);
        REQUIRE(user.waitFor([&] { return !opened.preview->pane()->isReading(); }));
        user.pause(50);
        return tabsOf(opened.preview);
    };
    CHECK(tabs("strange.xyz") == QStringList{"Hex", "Properties"});
    CHECK(tabs("nothing.xyz") == QStringList{"Preview", "Properties"});
    CHECK(tabs("ui/wheel.dds").contains("Preview"));
    CHECK(user.finish());
}

TEST_CASE("One way: every tool has one place in the main window")
{
    const test::Things things("app_one_way_main");
    test::User user;
    user.open(things / "things.pak");
    const QStringList buttons = buttonsOf(&user.window());
    INFO(buttons.join(" | ").toStdString());
    for (const char* tool : {"Open Game…", "Open Archive…", "Open Folder…", "Export…", "Import…", "Edit Mode"})
        CHECK(buttons.count(tool) == 1);
    for (const char* gone : {"Extract Selected…", "Extract All…", "Replace…", "Add…"})
        CHECK_FALSE(buttons.contains(gone));

    const QStringList entries = entriesOf(user.window().menuBar()->actions());
    INFO(entries.join(" | ").toStdString());
    for (const char* once : {"Export…", "Export All…", "Import Files…", "Import Folder…", "Hashes…", "Settings…"})
        CHECK(entries.count(once) == 1);
    for (const char* gone : {"Extract Selected…", "Replace from Folder…", "Edit Text…", "Reopen Last Game at Startup", "Dark"})
        CHECK_FALSE(entries.contains(gone));

    // The tree has folders and archives. The files are in the list beside it.
    const auto* tree = user.window().findChild<QTreeView*>("folderTree");
    REQUIRE(tree);
    const QAbstractItemModel* rows = tree->model();
    QStringList names;
    for (int row = 0; row < rows->rowCount(rows->index(0, 0)); ++row)
        names << rows->index(row, 0, rows->index(0, 0)).data().toString();
    CHECK(names.contains("text"));

    // Edit Mode shows in its button and in the red banner, and nowhere else.
    user.window().setEditMode(true, /*confirm=*/false);
    user.pause(50);
    CHECK_FALSE(test::wordsIn(user.window().statusBar()).contains("EDIT MODE", Qt::CaseInsensitive));
    CHECK(test::buttonIn(&user.window(), "Back Up Now")->isVisible());
}

TEST_CASE("A folder is imported: the same names replace, and the rest is converted")
{
    const test::Things things("app_one_way_import");
    const test::TempDir mine("app_one_way_import_mine");
    test::write(mine.path / "notes.txt", asBytes(std::string_view("mine")));
    test::User user;
    user.open(things.folder.path);
    user.window().setEditMode(true, /*confirm=*/false);
    user.select("notes.txt");
    user.select("");
    user.whenAskedPick(mine.path);
    QString said;
    user.whenAskedTickAndPress("Do not show this backup reminder again", "Replace", &said);
    user.action("Import Folder…")->trigger();
    REQUIRE(user.finish());
    INFO(said.toStdString());
    CHECK(said.contains("Replace"));
    CHECK(test::bytesOf(things / "notes.txt").size() == 4);
}

TEST_CASE("An animation says how long it is, what it moves, and how it is used")
{
    const test::TempDir game("app_animation");
    const fs::path addOn = game.path / "addons" / "my_car";
    test::write(addOn / "animations" / "roof.cycle", bytesFrom(kClip));
    test::write(addOn / "BlurAddOns.json", asBytes(std::string_view("{ \"addon\": { \"id\": \"falcon\" } }\r\n")));
    test::write(addOn / "models" / "vehicles" / "my_car.model", asBytes(std::string_view("a model with e_LID in it and e_door_left_2")));
    test::User user;
    Opened opened(user);
    user.open(game.path);
    user.select("addons/my_car/animations/roof.cycle");
    user.action("Open")->trigger();
    REQUIRE(user.waitFor([&] { return opened.preview != nullptr; }));
    REQUIRE(user.waitFor([&] { return test::wordsIn(opened.preview).contains("frame"); }));
    const QString words = test::wordsIn(opened.preview);
    INFO(words.toStdString());
    CHECK(words.contains(QLocale().toString(2.0, 'f', 2) + " seconds"));
    CHECK(words.contains("61 frame(s)"));
    CHECK(words.contains("30 each second"));
    CHECK(words.contains("2 part(s) that move"));
    CHECK(words.contains("different position"));
    CHECK(words.contains("my_car.model does not have these parts: e_Door_Left."));

    const QTreeWidget* parts = nullptr;
    for (const QTreeWidget* tree : opened.preview->findChildren<QTreeWidget*>())
        if (tree->topLevelItemCount() == 2 && tree->topLevelItem(0)->text(0) == "e_Lid")
            parts = tree;
    REQUIRE(parts);
    const QTreeWidgetItem *lid = parts->topLevelItem(0), *door = parts->topLevelItem(1);
    CHECK(lid->text(1).isEmpty());
    CHECK(lid->text(3).contains("back"));
    CHECK(lid->text(5) == QStringLiteral("%1 to %2 s").arg(QLocale().toString(0.5, 'f', 2), QLocale().toString(1.5, 'f', 2)));
    CHECK(door->text(1) == QStringLiteral("60°"));
    CHECK(door->text(2).contains("up"));

    QStringList lines;
    for (const QLineEdit* line : opened.preview->findChildren<QLineEdit*>())
        lines << line->text();
    CHECK(lines.contains("\"clip\": \"roof.cycle\""));
    CHECK(lines.contains("car.animate(\"falcon/roof.cycle\")"));
    CHECK(lines.contains("animations/falcon/roof.cycle"));
    QAbstractButton* copy = test::buttonIn(opened.preview, "Copy");
    REQUIRE(copy);
    copy->click();
    CHECK(QApplication::clipboard()->text() == "\"clip\": \"roof.cycle\"");
    CHECK(user.finish());
}
