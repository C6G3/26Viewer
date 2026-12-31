// Every button and every entry of a menu does something: a click on it goes somewhere.

#include "AddOnWindow.hpp"
#include "HashWindow.hpp"
#include "McpWindow.hpp"
#include "PreviewWindow.hpp"
#include "SettingsDialog.hpp"
#include "TextEditorWindow.hpp"
#include "TextureBrowser.hpp"
#include "UpdateWindow.hpp"
#include "User.hpp"

#include "viewer/core/Audio.hpp"
#include "viewer/core/Gltf.hpp"

#include <catch2/catch_test_macros.hpp>

#include <QAbstractButton>
#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QButtonGroup>
#include <QCheckBox>
#include <QDialogButtonBox>
#include <QLineEdit>
#include <QMenu>
#include <QMetaMethod>
#include <QRadioButton>
#include <QTabBar>
#include <QToolButton>

using namespace viewer;

namespace {

/// (Which signals somebody listens to is known to an object only.)
struct Peek : QObject {
    using QObject::isSignalConnected;
};

template <typename... Events>
bool isHeard(const QObject* object, Events... events)
{
    return ((object->*&Peek::isSignalConnected)(QMetaMethod::fromSignal(events)) || ...);
}

/// Entries and buttons in `window` that do nothing.
QStringList dead(const QWidget* window)
{
    QStringList out;
    for (const QAction* action : window->findChildren<QAction*>()) {
        if (action->isSeparator() || action->menu() || action->text().isEmpty() || QString::fromLatin1(action->metaObject()->className()) != "QAction")
            continue;
        if (qobject_cast<const QLineEdit*>(action->parent()) || qobject_cast<const QTabBar*>(action->parent())) // Qt's own
            continue;
        if (!isHeard(action, &QAction::triggered, &QAction::toggled) && !action->actionGroup())
            out << QStringLiteral("action \"%1\"").arg(action->text());
    }
    for (const QAbstractButton* button : window->findChildren<QAbstractButton*>()) {
        const auto* tool = qobject_cast<const QToolButton*>(button);
        if (button->objectName().startsWith("qt_") || (button->text().isEmpty() && button->icon().isNull()))
            continue;
        if (tool && (tool->defaultAction() || tool->menu()))
            continue;
        const bool isChoice = button->isCheckable(); // it is asked for its state later
        if (!isChoice && !isHeard(button, &QAbstractButton::clicked, &QAbstractButton::pressed, &QAbstractButton::toggled) && !button->group())
            out << QStringLiteral("button \"%1\" (%2)").arg(button->text(), button->toolTip());
    }
    return out;
}

/// Buttons that nobody can tell what they are for.
QStringList unnamed(const QWidget* window)
{
    QStringList out;
    for (const QAbstractButton* button : window->findChildren<QAbstractButton*>())
        if (button->isVisible() && button->text().isEmpty() && button->toolTip().isEmpty() && !button->icon().isNull()
            && !button->objectName().startsWith("qt_") && !qobject_cast<const QLineEdit*>(button->parent()))
            out << QStringLiteral("%1 in %2").arg(button->metaObject()->className(), button->parent() ? button->parent()->metaObject()->className() : "nothing");
    return out;
}

void check(const QWidget* window, const char* what)
{
    INFO(what);
    INFO(dead(window).join(", ").toStdString());
    CHECK(dead(window).isEmpty());
    INFO(unnamed(window).join(", ").toStdString());
    CHECK(unnamed(window).isEmpty());
}

} // namespace

TEST_CASE("Every button and every entry of a menu does something")
{
    const test::Things things("app_buttons");
    test::write(things / "ui" / "quiet.wav", audio::encodeWav({8000, 1, std::vector<std::int16_t>(800)}));
    Mesh triangle;
    triangle.positions = {0, 0, 0, 1, 0, 0, 0, 1, 0};
    triangle.indices = {0, 1, 2};
    triangle.parts.emplace_back().lods = {{0, 3}};
    test::write(things / "ui" / "triangle.glb", mesh::toGlb(triangle).value());
    test::User user;
    check(&user.window(), "the empty main window");
    app::PreviewWindow* preview = nullptr;
    app::TextEditorWindow* editor = nullptr;
    QObject::connect(&user.window(), &app::MainWindow::previewOpened, [&](app::PreviewWindow* opened) { preview = opened; });
    QObject::connect(&user.window(), &app::MainWindow::editorOpened, [&](app::TextEditorWindow* opened) { editor = opened; });
    user.open(things.folder.path);
    user.window().setEditMode(true, /*confirm=*/false);
    user.pause(50);
    check(&user.window(), "the main window");

    for (const char* file : {"notes.txt", "ui/wheel.dds", "ui/menu.bpr", "ui/swiss.pf", "strange.xyz", "ui/quiet.wav", "ui/triangle.glb"}) {
        user.select(file, /*openFile=*/true);
        REQUIRE(preview);
        user.pause(300);
        check(preview, file);
        if (std::string_view(file) == "ui/menu.bpr") {
            REQUIRE(user.waitFor([&] { return test::wordsIn(preview).contains("2 texture(s)"); }));
            preview->showTextures();
            REQUIRE(user.waitFor([&] { return preview->textureBrowser() != nullptr; }));
            check(preview->textureBrowser(), "the Textures window");
        }
    }
    user.select("notes.txt");
    user.action("Edit Text…")->trigger();
    REQUIRE(user.waitFor([&] { return editor != nullptr; }));
    check(editor, "the text editor");

    // Windows that open with an entry of a menu
    for (const char* entry : {"Settings…", "Open Game…", "About 26Viewer"}) {
        INFO(entry);
        user.whenAsked([entry](QWidget* dialog) {
            check(dialog, entry);
            dialog->close();
            return true;
        });
        user.action(entry)->trigger();
        CHECK(user.finish());
    }

    // Windows with tools, for a file of a game that has them all
    test::User other;
    other.open(things / "things.pak");
    const auto checkTool = [&]<typename Window>(const char* entry, const Window*) {
        INFO(entry);
        other.action(entry)->trigger();
        auto* window = other.template windowOf<Window>();
        check(window, entry);
        window->close();
    };
    checkTool("Hashes…", static_cast<app::HashWindow*>(nullptr));
    checkTool("Addon Tools…", static_cast<app::AddOnWindow*>(nullptr));
    checkTool("AI Assistant (MCP)…", static_cast<app::McpWindow*>(nullptr));
    checkTool("Updates", static_cast<app::UpdateWindow*>(nullptr));
}
