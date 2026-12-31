// Several windows at once: none stays in front of the others for good, each comes to the front when it is chosen, and all of them go together.

#include "AddOnWindow.hpp"
#include "HashWindow.hpp"
#include "McpWindow.hpp"
#include "PreviewWindow.hpp"
#include "TextEditorWindow.hpp"
#include "TextureBrowser.hpp"
#include "UpdateWindow.hpp"
#include "User.hpp"
#include "Windows.hpp"
#include "preview/TextView.hpp"

#include <catch2/catch_test_macros.hpp>

#include <QAction>
#include <QApplication>
#include <QMenu>
#include <QMenuBar>
#include <QPlainTextEdit>
#include <QPointer>
#include <QWindow>

using namespace viewer;

namespace {

/// The menu "Window" as it is when it opens.
QMenu* windowMenu(test::User& user)
{
    for (const QAction* action : user.window().menuBar()->actions())
        if (test::plain(action->text()) == "Window") {
            emit action->menu()->aboutToShow();
            return action->menu();
        }
    FAIL("there is no such menu");
    return nullptr;
}

QStringList entries(const QMenu* menu)
{
    QStringList out;
    for (const QAction* action : menu->actions())
        if (!action->isSeparator())
            out << test::plain(action->text());
    return out;
}

QAction* entry(const QMenu* menu, const QString& text)
{
    for (QAction* action : menu->actions())
        if (test::plain(action->text()) == text)
            return action;
    FAIL("no entry \"" << text.toStdString() << '"');
    return nullptr;
}

/// Everything that can be open beside the main window.
struct AllOpen {
    test::User& user;
    QPointer<app::PreviewWindow> preview;
    QPointer<app::TextEditorWindow> editor;

    explicit AllOpen(test::User& person) : user(person)
    {
        auto& window = user.window();
        QObject::connect(&window, &app::MainWindow::previewOpened, &window, [this](app::PreviewWindow* opened) { preview = opened; });
        QObject::connect(&window, &app::MainWindow::editorOpened, &window, [this](app::TextEditorWindow* opened) { editor = opened; });
        user.select("things.pak/packs/menu.bpr", /*openFile=*/true);
        REQUIRE(preview);
        user.select("things.pak/text/notes.txt");
        user.action("Edit Text…")->trigger();
        REQUIRE(user.waitFor([this] { return editor != nullptr; }));
        for (const char* tool : {"Hashes…", "Addon Tools…", "AI Assistant (MCP)…", "Updates"})
            user.action(tool)->trigger();
        user.pause(50);
    }
    [[nodiscard]] QList<QWidget*> all()
    {
        return {preview, editor, user.windowOf<app::HashWindow>(), user.windowOf<app::AddOnWindow>(),
                user.windowOf<app::McpWindow>(), user.windowOf<app::UpdateWindow>()};
    }
};

} // namespace

TEST_CASE("Windows: one that is open can stay behind what one works in")
{
    const test::Things things("app_windows");
    test::User user;
    user.open(things / "things.pak");
    AllOpen open(user);
    for (const QWidget* window : open.all()) {
        INFO(window->windowTitle().toStdString());
        CHECK(window->isVisible());
        CHECK(window->parentWidget() == nullptr); // (the system keeps a window in front of its parent)
        CHECK(window->windowHandle()->transientParent() == nullptr);
        CHECK_FALSE(window->isModal());
    }

    // None of them came between: the user goes on in the main window.
    app::bringUp(&user.window());
    REQUIRE(user.waitFor([&] { return QApplication::activeWindow() == &user.window(); }));
    user.select("things.pak/fonts/swiss.pf");
    CHECK(QApplication::activeWindow() == &user.window());
    CHECK(user.surprises().isEmpty());
}

TEST_CASE("Windows: the menu lists them, and brings one to the front")
{
    const test::Things things("app_window_menu");
    test::User user;
    CHECK(entries(windowMenu(user)) == QStringList{"No other window is open"});
    CHECK_FALSE(windowMenu(user)->actions().front()->isEnabled());

    user.open(things / "things.pak");
    AllOpen open(user);
    const QStringList listed = entries(windowMenu(user));
    INFO(listed.join('\n').toStdString());
    CHECK(listed.size() == open.all().size() + 1);
    CHECK(listed.contains("menu.bpr"));
    CHECK(listed.contains("notes.txt — Edit"));
    CHECK(listed.last() == "Close All");

    app::bringUp(&user.window());
    REQUIRE(user.waitFor([&] { return QApplication::activeWindow() == &user.window(); }));
    entry(windowMenu(user), "menu.bpr")->trigger();
    CHECK(user.waitFor([&] { return QApplication::activeWindow() == open.preview; }));

    // Also when it was put away.
    open.editor->showMinimized();
    user.pause(50);
    entry(windowMenu(user), "notes.txt — Edit")->trigger();
    CHECK(user.waitFor([&] { return QApplication::activeWindow() == open.editor && !open.editor->isMinimized(); }));

    // And a file that is opened again has its window already.
    auto* before = open.preview.data();
    user.select("things.pak/packs/menu.bpr", /*openFile=*/true);
    CHECK(open.preview == before);
    CHECK(user.waitFor([&] { return QApplication::activeWindow() == before; }));

    // What the user has typed isn't thrown away without a question.
    open.editor->findChild<app::TextView*>()->editor()->insertPlainText("new ");
    REQUIRE(open.editor->isModified());
    QString said;
    user.whenAskedPress("Cancel", &said);
    entry(windowMenu(user), "Close All")->trigger();
    CHECK(user.isDone());
    CHECK(said.contains("Save your changes"));
    user.pause(50);
    CHECK(entries(windowMenu(user)) == QStringList{"notes.txt — Edit", "Close All"});
    user.whenAskedPress("Discard");
    entry(windowMenu(user), "Close All")->trigger();
    user.pause(50);
    CHECK(entries(windowMenu(user)) == QStringList{"No other window is open"});
    CHECK(user.window().isVisible());
}

TEST_CASE("Windows: they go with the main one")
{
    const test::Things things("app_windows_close");
    test::User user;
    user.open(things / "things.pak");
    AllOpen open(user);
    user.window().close();
    user.pause(50);
    for (const QWidget* window : QApplication::topLevelWidgets()) {
        INFO(window->metaObject()->className());
        CHECK_FALSE(window->isVisible()); // (one that stays would keep the program running, with nothing to be seen of it)
    }
}
