// The buttons of Edit Mode, one after the other, and what is in the files afterwards.

#include "PreviewWindow.hpp"
#include "QtConvert.hpp"
#include "TextEditorWindow.hpp"
#include "TextureBrowser.hpp"
#include "UiPack.hpp"
#include "User.hpp"

#include "viewer/core/Image.hpp"

#include <catch2/catch_test_macros.hpp>

#include <QAbstractButton>
#include <QAction>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>

using namespace viewer;
using test::bytesOf;
using test::inPak;
namespace fs = std::filesystem;

namespace {

ByteBuffer textBytes(std::string_view text)
{
    const ByteSpan bytes = asBytes(text);
    return {bytes.begin(), bytes.end()};
}

/// Types a name into the next dialog and presses its button.
void typeName(test::User& user, const QString& name)
{
    user.whenAsked([name](QWidget* dialog) {
        auto* line = dialog->findChild<QLineEdit*>();
        REQUIRE(line);
        line->setText(name);
        QAbstractButton* go = test::buttonIn(dialog, "OK");
        REQUIRE(go);
        go->click();
        return true;
    });
}

} // namespace

TEST_CASE("Edit Mode: every button does what it says")
{
    const test::Things things("app_edit");
    const test::TempDir mine("app_edit_mine");
    const fs::path pak = things / "things.pak";
    const ByteBuffer original = bytesOf(pak), notes = inPak(pak, "text/notes.txt");
    test::write(mine.path / "notes.txt", asBytes(std::string_view("mine")));
    test::write(mine.path / "new.txt", asBytes(std::string_view("something new")));
    test::write(mine.path / "more" / "deep.txt", asBytes(std::string_view("deep")));
    test::User user;
    user.open(things.folder.path);
    const auto press = [&](const char* action) {
        INFO(action);
        REQUIRE(user.action(action)->isEnabled());
        user.action(action)->trigger();
        REQUIRE(user.finish());
    };

    // Explorer can show everything: a file in an archive by the archive.
    for (const char* place : {"notes.txt", "ui", "things.pak", "things.pak/text", "things.pak/text/notes.txt"}) {
        INFO(place);
        user.select(place);
        CHECK(user.action("Show in Explorer")->isEnabled());
    }

    // Without Edit Mode nothing can be changed.
    user.select("things.pak/text/notes.txt");
    for (const char* action : {"Replace…", "Rename…", "Delete…", "New Folder…", "Restore Original…"}) {
        INFO(action);
        CHECK_FALSE(user.action(action)->isEnabled());
    }
    user.whenAskedPress("Enable Edit Mode");
    press("Edit Mode");

    // The red banner
    QAbstractButton* backup = test::buttonIn(&user.window(), "Back Up Now");
    REQUIRE(backup);
    REQUIRE(backup->isVisible());
    backup->click();
    REQUIRE(user.finish());
    CHECK((bytesOf(things / "backup/things.pak") == original));
    CHECK_FALSE(backup->isVisible());

    user.whenAskedPick(mine.path / "notes.txt");
    user.whenAskedPress("Replace");
    press("Replace…");
    CHECK(inPak(pak, "text/notes.txt") == textBytes("mine"));
    CHECK(user.selected() == "notes.txt"); // still there

    user.whenAskedPress("Yes");
    press("Restore Original…");
    CHECK((inPak(pak, "text/notes.txt") == notes));

    user.select("things.pak/text"); // (selected, in the list of the archive)
    user.whenAskedPick(mine.path / "new.txt");
    user.whenAskedPress("Add");
    press("Add Files…");
    CHECK(inPak(pak, "text/new.txt") == textBytes("something new"));

    user.select("things.pak/text");
    user.whenAskedPick(mine.path / "more");
    user.whenAskedPress("Add");
    press("Add Folder…");
    CHECK(inPak(pak, "text/more/deep.txt") == textBytes("deep"));

    user.select("things.pak/text");
    typeName(user, "empty"); // (that is all it asks: there is a backup)
    press("New Folder…");
    CHECK(user.folder() == "empty");

    user.select("things.pak/text/new.txt");
    typeName(user, "other.txt");
    press("Rename…");
    CHECK(inPak(pak, "text/new.txt").empty());
    CHECK(inPak(pak, "text/other.txt") == textBytes("something new"));
    CHECK(user.selected() == "other.txt");

    user.whenAskedPress("Delete");
    press("Delete…");
    CHECK(inPak(pak, "text/other.txt").empty());

    user.select("things.pak");
    const auto before = fs::file_size(pak);
    user.whenAskedPress("Tidy Up");
    press("Tidy Up Archive…");
    CHECK(fs::file_size(pak) < before);
    CHECK((inPak(pak, "text/notes.txt") == notes));

    user.select("things.pak");
    user.whenAskedPick(mine.path / "copy.pak");
    press("Save Archive As…");
    CHECK((bytesOf(mine.path / "copy.pak") == bytesOf(pak)));

    // Many at once: a folder that is laid out like the archive
    test::write(mine.path / "all" / "text" / "notes.txt", asBytes(std::string_view("many")));
    user.select("things.pak");
    user.whenAskedPick(mine.path / "all");
    QString said;
    user.whenAsked([&said](QWidget* dialog) {
        said = test::wordsIn(dialog);
        for (const char* words : {"Replace", "Replace All"})
            if (QAbstractButton* go = test::buttonIn(dialog, words)) {
                go->click();
                return true;
            }
        return false;
    });
    press("Import Folder…");
    INFO(said.toStdString());
    CHECK(inPak(pak, "text/notes.txt") == textBytes("many"));

    // The whole archive as it was
    user.select("things.pak");
    user.whenAskedPress("Yes");
    press("Restore Original…");
    CHECK((bytesOf(pak) == original));
}

TEST_CASE("The text editor saves what was typed")
{
    const test::Things things("app_edit_text");
    test::User user;
    app::TextEditorWindow* editor = nullptr;
    QObject::connect(&user.window(), &app::MainWindow::editorOpened, [&](app::TextEditorWindow* opened) { editor = opened; });
    user.open(things.folder.path);
    user.window().setEditMode(true, /*confirm=*/false);
    user.select("notes.txt");
    user.action("Edit Text…")->trigger();
    REQUIRE(user.waitFor([&] { return editor != nullptr; }));
    auto* text = editor->findChild<QPlainTextEdit*>();
    REQUIRE(text);
    REQUIRE(user.waitFor([&] { return text->toPlainText().startsWith("line 1"); }));
    const auto actionOf = [&](const char* name) -> QAction* {
        for (QAction* action : editor->findChildren<QAction*>())
            if (test::plain(action->text()) == name)
                return action;
        return nullptr;
    };
    REQUIRE((actionOf("Save") && actionOf("Undo") && actionOf("Redo")));
    CHECK_FALSE(actionOf("Save")->isEnabled()); // nothing is different
    text->selectAll();
    text->insertPlainText("only this");
    CHECK(actionOf("Save")->isEnabled());
    actionOf("Undo")->trigger();
    CHECK(text->toPlainText().startsWith("line 1"));
    actionOf("Redo")->trigger();
    CHECK(text->toPlainText() == "only this");
    // There is no backup: it says so, as long as somebody wants to hear it. It never makes one.
    QString said;
    user.whenAskedPress("Cancel", &said);
    actionOf("Save")->trigger();
    REQUIRE(user.finish());
    CHECK(said.contains("notes.txt is not backed up, so you can't undo this change"));
    CHECK(bytesOf(things / "notes.txt").size() > 1000);
    CHECK(editor->isModified());
    user.whenAskedTickAndPress("Do not show this backup reminder again", "Save");
    actionOf("Save")->trigger();
    REQUIRE(user.finish());
    CHECK(bytesOf(things / "notes.txt") == textBytes("only this"));
    CHECK_FALSE(fs::exists(things / "backup"));
    CHECK_FALSE(editor->isModified());
    CHECK_FALSE(actionOf("Save")->isEnabled());

    // What is typed while it is being written isn't saved yet.
    text->selectAll();
    text->insertPlainText("first");
    actionOf("Save")->trigger(); // (nothing asks any more)
    text->insertPlainText(" and second");
    REQUIRE(user.finish());
    CHECK(bytesOf(things / "notes.txt") == textBytes("first"));
    CHECK(text->toPlainText() == "first and second");
    CHECK(editor->isModified());
    CHECK(actionOf("Save")->isEnabled());
    user.whenAskedPress("Discard");
    editor->close();
}

TEST_CASE("Saved again and again into an archive: the last text is in it, and all the rest is as before")
{
    const test::Things things("app_edit_again");
    const fs::path pak = things / "things.pak";
    const ByteBuffer swiss = inPak(pak, "fonts/swiss.pf"), other = inPak(pak, "fonts/other.pf");
    REQUIRE_FALSE(swiss.empty());
    test::User user;
    app::TextEditorWindow* editor = nullptr;
    QObject::connect(&user.window(), &app::MainWindow::editorOpened, [&](app::TextEditorWindow* opened) { editor = opened; });
    user.open(things.folder.path);
    user.window().setEditMode(true, /*confirm=*/false);
    user.select("things.pak/text/notes.txt");
    user.action("Edit Text…")->trigger();
    REQUIRE(user.waitFor([&] { return editor && !editor->findChild<QPlainTextEdit*>()->toPlainText().isEmpty(); }));
    auto* text = editor->findChild<QPlainTextEdit*>();
    QAction* save = nullptr;
    for (QAction* action : editor->findChildren<QAction*>())
        if (test::plain(action->text()) == "Save")
            save = action;
    REQUIRE(save);
    user.whenAskedTickAndPress("Do not show this backup reminder again", "Save");
    for (int i = 0; i < 25; ++i) {
        text->selectAll();
        text->insertPlainText(QString("again %1 ").arg(i).repeated(1 + i * 40));
        save->trigger();
        // It can be pressed again as soon as the file is written. The window may not have looked at the archive yet by then: it does that first.
        REQUIRE(user.waitFor([&] { return !editor->isModified(); }));
    }
    REQUIRE(user.finish());
    CHECK(inPak(pak, "text/notes.txt") == textBytes(QString("again 24 ").repeated(1 + 24 * 40).toStdString()));
    CHECK((inPak(pak, "fonts/swiss.pf") == swiss));
    CHECK((inPak(pak, "fonts/other.pf") == other));
    CHECK_FALSE(editor->isModified());
}

TEST_CASE("The Textures window: replace, add, rename and remove")
{
    const test::Things things("app_edit_textures");
    const test::TempDir mine("app_edit_textures_mine");
    const fs::path file = things / "ui/menu.bpr";
    for (const auto& [name, size] : {std::pair("red", 16), std::pair("fresh", 32)}) {
        Image picture;
        picture.width = picture.height = static_cast<std::uint32_t>(size);
        for (int i = 0; i < size * size; ++i)
            picture.rgba.insert(picture.rgba.end(), {255, 0, 0, 255});
        test::write(mine.path / (std::string(name) + ".png"), image::encodePng(picture).value());
    }
    test::User user;
    app::PreviewWindow* preview = nullptr;
    QObject::connect(&user.window(), &app::MainWindow::previewOpened, [&](app::PreviewWindow* opened) { preview = opened; });
    user.open(things.folder.path);
    user.window().setEditMode(true, /*confirm=*/false);
    user.select("ui/menu.bpr", /*openFile=*/true);
    REQUIRE(preview);
    REQUIRE(user.waitFor([&] { return test::wordsIn(preview).contains("2 texture(s)"); }));
    preview->showTextures();
    app::TextureBrowser* textures = preview->textureBrowser();
    REQUIRE(textures);
    auto* list = textures->findChild<QListWidget*>();
    const auto names = [&] {
        QStringList out;
        for (const DictionaryTexture& t : games::blur::UiPackTextures().list(bytesOf(file)).value())
            out << app::toQString(t.name);
        return out;
    };
    const auto rowOf = [&](const QString& name) {
        for (int row = 0; row < list->count(); ++row)
            if (list->item(row)->toolTip().contains(name) || list->item(row)->text().contains(name))
                return row;
        return -1;
    };
    const auto choose = [&](const QString& name) { // (the list is read again after every change)
        INFO(name.toStdString());
        REQUIRE(user.waitFor([&] { return test::buttonIn(textures, "Export All…")->isEnabled() && rowOf(name) >= 0; }));
        list->clearSelection();
        list->setCurrentRow(rowOf(name));
    };
    const auto press = [&](const char* text) {
        INFO(text);
        for (QAction* action : textures->findChildren<QAction*>())
            if (test::plain(action->text()) == text) {
                REQUIRE(action->isEnabled());
                action->trigger();
                REQUIRE(user.finish());
                return;
            }
        QAbstractButton* button = test::buttonIn(textures, text);
        REQUIRE(button);
        REQUIRE(button->isEnabled());
        button->click();
        REQUIRE(user.finish());
    };

    choose("logo");
    user.whenAskedPick(mine.path / "red.png");
    user.whenAskedTickAndPress("Do not show this backup reminder again", "Replace");
    press("Replace…");
    CHECK(names() == QStringList{"logo", "arrow"});
    CHECK_FALSE(fs::exists(things / "backup"));
    CHECK(games::blur::UiPackTextures().list(bytesOf(file)).value()[0].width == 16);

    choose("logo");
    user.whenAskedPick(mine.path / "fresh.png");
    user.whenAskedPress("Save");
    press("Add…");
    CHECK(names() == QStringList{"logo", "arrow", "fresh"});

    choose("arrow");
    typeName(user, "pointer");
    press("Rename…");
    CHECK(names() == QStringList{"logo", "pointer", "fresh"});

    choose("fresh");
    user.whenAskedPress("Save");
    press("Remove");
    CHECK(names() == QStringList{"logo", "pointer"});
}
