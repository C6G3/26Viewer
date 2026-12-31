// Searching in a text and in bytes: what is found, what is said about it, and that nothing moves meanwhile.

#include "PreviewWindow.hpp"
#include "TextureBrowser.hpp"
#include "User.hpp"
#include "preview/HexView.hpp"
#include "preview/TextView.hpp"

#include <catch2/catch_test_macros.hpp>

#include <QAbstractButton>
#include <QCheckBox>
#include <QLabel>
#include <QLineEdit>
#include <QTest>
#include <QTextBlock>
#include <QToolButton>

using namespace viewer;
using test::places;

TEST_CASE("The search bar of a text keeps its buttons where they are")
{
    app::TextView view;
    view.resize(900, 600);
    QString text;
    for (int line = 1; line <= 300; ++line)
        text += QStringLiteral("line %1%2\n").arg(line).arg(line == 100 || line == 200 ? " with a Needle" : "");
    view.setText(text, TextSyntax::Plain, "info");
    view.show();
    view.openFind();
    auto* bar = view.findChild<app::FindBar*>();
    REQUIRE(bar);
    auto* box = bar->findChild<QLineEdit*>();
    REQUIRE(box);
    REQUIRE(QTest::qWaitForWindowExposed(&view));
    const auto line = [&] { return view.editor()->textCursor().blockNumber() + 1; };
    const auto said = [&] { return bar->findChild<QLabel*>()->text(); };
    const QList<QRect> before = places(bar);
    REQUIRE(before.size() >= 6);

    box->setText("needle");
    CHECK(line() == 100);
    CHECK(said().isEmpty());
    CHECK(places(bar) == before);
    QTest::keyClick(box, Qt::Key_Return);
    CHECK(line() == 200);
    QTest::keyClick(box, Qt::Key_Return);
    CHECK(line() == 100);
    CHECK(said().contains("Wrapped around"));
    QTest::qWait(30);
    CHECK(places(bar) == before);

    // Not found: it says so, and the text stays where it is.
    box->setText("needles");
    CHECK(said() == "Not found");
    CHECK(line() == 100);
    QTest::qWait(30);
    CHECK(places(bar) == before);

    // The words under the box are under it.
    const auto* label = bar->findChild<QLabel*>();
    CHECK(label->mapTo(bar, QPoint()).y() >= box->mapTo(bar, QPoint()).y() + box->height());

    // Another way to look for it searches again at once.
    box->setText("needle");
    CHECK(line() == 100);
    for (auto* choice : bar->findChildren<QCheckBox*>())
        if (choice->text() == "Match case")
            choice->click();
    CHECK(said() == "Not found");
    box->setText("Needle");
    CHECK(said().isEmpty());
    CHECK(line() == 100);

    // F3 and Shift+F3, also with the bar closed.
    bar->hide();
    QTest::keyClick(view.editor(), Qt::Key_F3);
    CHECK(line() == 200);
    QTest::keyClick(view.editor(), Qt::Key_F3, Qt::ShiftModifier);
    CHECK(line() == 100);
}

TEST_CASE("Replacing in a text")
{
    app::TextView view;
    view.resize(900, 600);
    view.setReadOnly(false);
    view.setText("one two one two one", TextSyntax::Plain, "info");
    view.show();
    view.openFind(/*replace=*/true);
    auto* bar = view.findChild<app::FindBar*>();
    const auto boxes = bar->findChildren<QLineEdit*>();
    REQUIRE(boxes.size() == 2);
    boxes[0]->setText("one");
    boxes[1]->setText("three");
    test::buttonIn(bar, "Replace")->click();
    CHECK(view.text() == "three two one two one");
    test::buttonIn(bar, "Replace All")->click();
    CHECK(view.text() == "three two three two three");
    CHECK(bar->findChild<QLabel*>()->text().startsWith("2 replaced"));
    view.editor()->undo(); // in one step
    CHECK(view.text() == "three two one two one");
}

TEST_CASE("Searching bytes: the first one counts, and nothing moves")
{
    app::HexPanel panel;
    panel.resize(900, 500);
    panel.view()->setData(QByteArray("KAP2") + QByteArray(500, 'x') + QByteArray("KAP2") + QByteArray(500, 'y'));
    panel.show();
    REQUIRE(QTest::qWaitForWindowExposed(&panel));
    const auto boxes = panel.findChildren<QLineEdit*>();
    REQUIRE(boxes.size() == 2);
    QLineEdit *goTo = boxes[0], *find = boxes[1];
    const QList<QRect> before = places(&panel);
    const QRect dump = panel.view()->geometry();

    find->setText("KAP2");
    QTest::keyClick(find, Qt::Key_Return);
    CHECK(panel.view()->selectionStart() == 0); // also at the very beginning
    QTest::keyClick(find, Qt::Key_Return);
    CHECK(panel.view()->selectionStart() == 504);
    QTest::keyClick(find, Qt::Key_Return);
    CHECK(panel.view()->selectionStart() == 0);
    CHECK(test::wordsIn(&panel).contains("Wrapped around"));
    find->setText("nowhere");
    QTest::keyClick(find, Qt::Key_Return);
    CHECK(test::wordsIn(&panel).contains("Not found"));
    goTo->setText("0x99999");
    QTest::keyClick(goTo, Qt::Key_Return);
    CHECK(test::wordsIn(&panel).contains("No offset"));
    goTo->setText("0x10");
    QTest::keyClick(goTo, Qt::Key_Return);
    CHECK(panel.view()->cursor() == 16);
    QTest::qWait(30);
    CHECK(places(&panel) == before);
    CHECK(panel.view()->geometry() == dump);
}

TEST_CASE("Typing into a search box moves nothing around it")
{
    const test::Things things("app_search_boxes");
    test::User user;
    app::PreviewWindow* preview = nullptr;
    QObject::connect(&user.window(), &app::MainWindow::previewOpened, [&](app::PreviewWindow* opened) { preview = opened; });
    user.open(things.folder.path);
    const auto check = [&](QWidget* window, const QString& placeholder, const QString& words) {
        INFO(placeholder.toStdString());
        QLineEdit* box = nullptr;
        for (QLineEdit* one : window->findChildren<QLineEdit*>())
            if (one->placeholderText().startsWith(placeholder))
                box = one;
        REQUIRE(box);
        const QList<QRect> before = places(window);
        box->setText(words);
        user.pause(300);
        CHECK(places(window) == before);
        box->clear();
        user.pause(300);
        CHECK(places(window) == before);
    };
    check(&user.window(), "Search this folder", "nothing is called like this");
    check(&user.window(), "Search this folder", "wheel");
    user.select("ui/menu.bpr", /*openFile=*/true);
    REQUIRE(preview);
    REQUIRE(user.waitFor([&] { return test::wordsIn(preview).contains("2 texture(s)"); }));
    check(preview, "Search textures", "nothing is called like this");
    preview->showTextures();
    REQUIRE(user.waitFor([&] { return test::wordsIn(preview->textureBrowser()).contains("2 texture(s)"); }));
    check(preview->textureBrowser(), "Search textures", "logo");
}
