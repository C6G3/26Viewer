// Going through folders: the three arrows, their keys, and the buttons at the side of a mouse.

#include "History.hpp"
#include "User.hpp"

#include <catch2/catch_test_macros.hpp>

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QLineEdit>
#include <QTest>
#include <QToolButton>
#include <QTreeView>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

using namespace viewer;
using app::History;

TEST_CASE("History: back and forward, and what is gone is passed over")
{
    History history;
    const auto all = [](const QString&) { return true; };
    CHECK_FALSE(history.next(History::Way::Back, all));
    history.enter("a");
    history.setSelected("a/x");
    history.enter("b");
    history.enter("b"); // still there
    history.enter("c");
    CHECK_FALSE(history.next(History::Way::Forward, all));
    CHECK(history.go(History::Way::Back, all)->folder == "b");
    const auto first = history.go(History::Way::Back, all);
    REQUIRE(first);
    CHECK(first->folder == "a");
    CHECK(first->selected == "a/x");
    CHECK_FALSE(history.go(History::Way::Back, all));
    CHECK(history.go(History::Way::Forward, [](const QString& folder) { return folder != "b"; })->folder == "c");
    history.go(History::Way::Back, all);
    history.enter("d"); // another way from here: c is forgotten
    CHECK_FALSE(history.next(History::Way::Forward, all));
    CHECK(history.go(History::Way::Back, all)->folder == "b");
    history.clear();
    CHECK_FALSE(history.next(History::Way::Back, all));
}

TEST_CASE("The arrows for folders and their keys and mouse buttons")
{
    const test::Things things("app_navigation");
    test::User user;
    user.open(things.folder.path);
    const QString top = user.folder();
    CHECK_FALSE(user.headerButton("Back")->isEnabled());
    CHECK_FALSE(user.headerButton("Forward")->isEnabled());
    CHECK_FALSE(user.headerButton("Up")->isEnabled());

    user.select("ui/deep");
    user.select("ui/deep/deeper");
    CHECK(user.folder() == "deeper");
    CHECK_FALSE(user.headerButton("Forward")->isEnabled());

    // The arrows
    user.headerButton("Back")->click();
    CHECK(user.folder() == "deep");
    CHECK(user.headerButton("Forward")->isEnabled());
    CHECK(user.headerButton("Forward")->toolTip().contains("deeper"));
    user.headerButton("Forward")->click();
    CHECK(user.folder() == "deeper");
    user.headerButton("Up")->click();
    CHECK(user.folder() == "deep");
    CHECK(user.selected() == "deeper"); // where he comes from
    user.headerButton("Back")->click();
    CHECK(user.folder() == "deeper"); // up was one more step

    // The buttons at the side of a mouse, wherever it is: over the list, the tree or the search box. Two quick clicks are two steps.
    user.select("ui");
    user.select("things.pak/fonts");
    auto* list = user.window().findChild<QTreeView*>("folderList");
    auto* tree = user.window().findChild<QTreeView*>("folderTree");
    REQUIRE((list && tree));
    QTest::mouseClick(list->viewport(), Qt::BackButton, {}, QPoint(30, 10));
    CHECK(user.folder() == "ui");
    QTest::mouseClick(tree->viewport(), Qt::ForwardButton, {}, QPoint(30, 10));
    CHECK(user.folder() == "fonts");
    QTest::mouseClick(list->viewport(), Qt::BackButton, {}, QPoint(30, 10));
    QTest::mouseDClick(list->viewport(), Qt::BackButton, {}, QPoint(30, 10)); // (only the second of the two, and it stays pressed)
    QTest::mouseRelease(list->viewport(), Qt::BackButton, {}, QPoint(30, 10));
    CHECK(user.folder() == "deeper");
    QTest::mouseClick(user.window().findChild<QLineEdit*>(), Qt::ForwardButton);
    CHECK(user.folder() == "ui");
    CHECK(user.selected().isEmpty()); // the click chose nothing in the list

    // The keys
    list->setFocus();
    QTest::keyClick(list, Qt::Key_Left, Qt::AltModifier);
    CHECK(user.folder() == "deeper");
    QTest::keyClick(list, Qt::Key_Right, Qt::AltModifier);
    CHECK(user.folder() == "ui");
    QTest::keyClick(list, Qt::Key_Back);
    CHECK(user.folder() == "deeper");
    QTest::keyClick(list, Qt::Key_Forward);
    CHECK(user.folder() == "ui");
    QTest::keyClick(list, Qt::Key_Backspace);
    CHECK(user.folder() == top);

    // What was selected comes back, too.
    user.select("ui/wheel.dds");
    CHECK(user.selected() == "wheel.dds");
    user.select("ui/deep");
    user.headerButton("Back")->click();
    CHECK(user.folder() == "ui");
    CHECK(user.selected() == "wheel.dds");
}

#ifdef Q_OS_WIN
namespace {

/// Hears the keys that a browser goes back and forward with.
struct Keys : QObject {
    int count = 0;
    bool eventFilter(QObject*, QEvent* event) override
    {
        if (event->type() == QEvent::KeyPress || event->type() == QEvent::ShortcutOverride)
            if (const int key = static_cast<QKeyEvent*>(event)->key(); key == Qt::Key_Back || key == Qt::Key_Forward)
                ++count;
        return false;
    }
};

} // namespace

/// To be run by hand, with QT_QPA_PLATFORM=windows: only there do Windows' own messages arrive. (The window is far beside the screen.)
TEST_CASE("A side button of a mouse is one step, the way Windows sends it", "[.windows]")
{
    REQUIRE(QGuiApplication::platformName() == "windows");
    const test::Things things("app_side_buttons");
    test::User user;
    user.open(things.folder.path);
    user.select("ui/deep");
    user.select("ui/deep/deeper");
    auto* list = user.window().findChild<QTreeView*>("folderList");
    const QPoint at = list->viewport()->mapTo(&user.window(), QPoint(30, 10)) * user.window().devicePixelRatioF();
    const HWND window = reinterpret_cast<HWND>(user.window().winId());
    Keys keys;
    qApp->installEventFilter(&keys);
    const auto press = [&](WORD button) {
        SendMessageW(window, WM_XBUTTONDOWN, MAKEWPARAM(button == XBUTTON1 ? MK_XBUTTON1 : MK_XBUTTON2, button), MAKELPARAM(at.x(), at.y()));
        SendMessageW(window, WM_XBUTTONUP, MAKEWPARAM(0, button), MAKELPARAM(at.x(), at.y()));
        user.pause(150);
    };
    press(XBUTTON1);
    CHECK(user.folder() == "deep");
    press(XBUTTON2);
    CHECK(user.folder() == "deeper");
    CHECK(keys.count == 0); // Windows would make them of a button that nobody took, and they would be a second step

    // What keyboards and the programs of some mice send instead comes as such a key.
    SendMessageW(window, WM_KEYDOWN, VK_BROWSER_BACK, 1);
    SendMessageW(window, WM_KEYUP, VK_BROWSER_BACK, static_cast<LPARAM>(0xC0000001));
    user.pause(150);
    CHECK(keys.count > 0);
}
#endif

TEST_CASE("Something opened alongside: paths are copied as Go to Path takes them")
{
    const test::Things things("app_paths");
    const test::Things others("app_paths_other");
    test::User user;
    user.open(things.folder.path);
    user.open(others.folder.path);
    REQUIRE(user.folder().contains("app_paths_other"));
    const QString there = QString::fromStdString(others.folder.path.string());
    user.select(there + "|ui/wheel.dds");
    user.action("Copy Path")->trigger();
    const QString copied = QApplication::clipboard()->text();
    CHECK(copied == QString::fromStdString(others.folder.path.filename().string()) + "/ui/wheel.dds");

    user.select("notes.txt");
    CHECK(user.folder() != "ui");
    user.whenAsked([&](QWidget* dialog) {
        auto* line = dialog->findChild<QLineEdit*>();
        const QRect before = test::buttonIn(dialog, "Go")->geometry();
        line->setText("not/there");
        test::buttonIn(dialog, "Go")->click();
        CHECK(test::wordsIn(dialog).contains("Nothing is at"));
        user.pause(50);
        CHECK(test::buttonIn(dialog, "Go")->geometry() == before); // nothing moves
        line->setText(copied);
        test::buttonIn(dialog, "Go")->click();
        return true;
    });
    user.action("Go to Path…")->trigger();
    REQUIRE(user.finish());
    CHECK(user.folder() == "ui");
    CHECK(user.selected() == "wheel.dds");
}
