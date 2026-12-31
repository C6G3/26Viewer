// What takes a while says so, and holds nothing up that doesn't need it.

#include "Application.hpp"
#include "Background.hpp"
#include "BusyOverlay.hpp"
#include "PreviewWindow.hpp"
#include "User.hpp"
#include "preview/ModelOnCard.hpp"
#include "preview/PreviewPane.hpp"
#include "preview/SoundBankView.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <QApplication>
#include <QElapsedTimer>
#include <QLineEdit>
#include <QPointer>
#include <QProgressDialog>
#include <QPushButton>
#include <QSemaphore>
#include <QSplitter>
#include <QTest>
#include <QThreadPool>
#include <QTimer>
#include <QTreeView>
#include <QTreeWidget>

#include <algorithm>
#include <atomic>
#include <functional>
#include <memory>
#include <thread>

using namespace viewer;

namespace {

/// All threads that work in the background are busy with something else, until this goes: what is asked for stays in the queue.
class NobodyWorks {
public:
    NobodyWorks() : m_most(QThreadPool::globalInstance()->maxThreadCount())
    {
        QThreadPool::globalInstance()->waitForDone();
        QThreadPool::globalInstance()->setMaxThreadCount(1);
        QThreadPool::globalInstance()->start([gate = m_gate] { gate->acquire(); });
    }
    ~NobodyWorks()
    {
        m_gate->release();
        QThreadPool::globalInstance()->setMaxThreadCount(m_most);
        QThreadPool::globalInstance()->waitForDone();
    }

private:
    int m_most;
    std::shared_ptr<QSemaphore> m_gate = std::make_shared<QSemaphore>();
};

bool isTelling(const QWidget* window, const QString& words)
{
    return std::ranges::any_of(window->findChildren<app::BusyOverlay*>(),
                               [&](const app::BusyOverlay* popup) { return popup->isVisible() && popup->text().contains(words); });
}

/// A sound that takes its time.
class SlowSound final : public SoundBank {
public:
    std::string_view formatName() const noexcept override { return "Test bank"; }
    std::span<const SoundInfo> sounds() const noexcept override { return m_sounds; }
    Result<AudioClip> decode(std::size_t) const override
    {
        gate->acquire();
        return AudioClip{8000, 1, std::vector<std::int16_t>(800)};
    }

    std::shared_ptr<QSemaphore> gate = std::make_shared<QSemaphore>();

private:
    std::vector<SoundInfo> m_sounds{{.name = "one", .sampleRate = 8000, .channels = 1, .frames = 800, .codec = "PCM"}};
};

} // namespace

TEST_CASE("Popups: they come after a moment, and only one kind keeps the mouse away")
{
    QWidget window;
    window.resize(600, 400);
    auto* button = new QPushButton("Go on", &window);
    button->setGeometry(200, 150, 200, 100);
    window.show();
    app::BusyOverlay cover(&window), popup(&window, app::BusyOverlay::Kind::Popup);
    app::BusyOverlay& note = app::BusyOverlay::of(&window);
    CHECK(&note == &app::BusyOverlay::of(&window)); // one per window
    for (app::BusyOverlay* one : {&cover, &popup, &note}) {
        one->start("Loading a thing…", 30);
        CHECK(one->isBusy());
        CHECK_FALSE(one->isVisible()); // what is quick doesn't flash
        REQUIRE(QTest::qWaitFor([&] { return one->isVisible(); }, 5000));
        CHECK(one->size() == window.size());
        one->start("Loading another thing…", 5000); // it is up already
        CHECK(one->isVisible());
        CHECK(one->text() == "Loading another thing…");
        const bool isThrough = window.childAt(button->geometry().center()) == button;
        CHECK(isThrough == (one != &cover));
        window.resize(window.width() + 20, 400);
        CHECK(one->size() == window.size());
        one->stop();
        CHECK_FALSE(one->isVisible());
    }
    popup.start("Quick", 50);
    popup.stop();
    QTest::qWait(120);
    CHECK_FALSE(popup.isVisible());
}

TEST_CASE("Popups: while the app waits for something, no window takes a click, and none can be closed")
{
    QWidget window, other;
    QPushButton button("Click", &window), otherButton("Click", &other);
    window.show();
    other.show();
    int clicks = 0;
    for (QPushButton* one : {&button, &otherButton})
        QObject::connect(one, &QPushButton::clicked, one, [&clicks] { ++clicks; });
    bool isPopup = false, isModal = false, hasClosed = false;
    QString said;
    const auto progress = std::make_shared<app::Progress>();
    QTimer::singleShot(20, &window, [&] { // before the popup is there
        QTest::mouseClick(&button, Qt::LeftButton);
        QTest::mouseClick(&otherButton, Qt::LeftButton);
        QTest::keyClick(&button, Qt::Key_Space);
    });
    QTimer look;
    QObject::connect(&look, &QTimer::timeout, &window, [&] {
        const auto* dialog = qobject_cast<QProgressDialog*>(QApplication::activeModalWidget());
        if (!dialog || !dialog->isVisible())
            return;
        isPopup = true;
        isModal = dialog->windowModality() == Qt::ApplicationModal;
        said = dialog->labelText();
        progress->isCancelled = true; // (lets it go on)
        hasClosed = !window.isVisible();
    });
    look.start(10);
    const int answer = app::runBusy<int>(&window, "Counting…", [progress] {
        QElapsedTimer clock;
        clock.start();
        while (!progress->isCancelled && clock.elapsed() < 10'000)
            QThread::msleep(5);
        return 42;
    });
    CHECK(answer == 42);
    CHECK(isPopup);
    CHECK(isModal);
    CHECK(said == "Counting…");
    CHECK(clicks == 0);
    CHECK_FALSE(hasClosed);
    QTest::mouseClick(&button, Qt::LeftButton);
    CHECK(clicks == 1); // now it does
}

TEST_CASE("Popups: a window that opens something says so and keeps its shape")
{
    const test::Things things("app_loading"), others("app_loading_beside");
    test::User user;
    user.open(things.folder.path);
    for (const auto* popup : user.window().findChildren<app::BusyOverlay*>()) // (a splitter would make a pane of it)
        CHECK_FALSE(qobject_cast<const QSplitter*>(popup->parentWidget()));
    auto* list = user.window().findChild<QTreeView*>("folderList");
    auto* tree = user.window().findChild<QTreeView*>("folderTree");
    CHECK(list->width() > 400);
    CHECK(tree->width() > 150);
    const QRect before = list->geometry(), treeBefore = tree->geometry();

    const NobodyWorks nobody;
    QTimer::singleShot(0, &user.window(), [&] { user.window().openPath(QString::fromStdString(others.folder.path.string())); });
    REQUIRE(user.waitFor([&] { return isTelling(&user.window(), "app_loading_beside"); }));
    CHECK(list->geometry() == before);
    CHECK(tree->geometry() == treeBefore);
}

TEST_CASE("Loading: a preview says what it loads, and closes without waiting for that")
{
    const test::Things things("app_loading_preview");
    test::User user;
    user.open(things.folder.path);
    QPointer<app::PreviewWindow> preview;
    QObject::connect(&user.window(), &app::MainWindow::previewOpened, &user.window(), [&](app::PreviewWindow* opened) { preview = opened; });
    {
        const NobodyWorks nobody; // (whoever waits for a job now, waits for ever)
        user.select("ui/wheel.dds", /*openFile=*/true);
        REQUIRE(preview);
        CHECK(user.waitFor([&] { return isTelling(preview, "Loading wheel.dds"); }));
        CHECK(preview->pane()->isReading());
        preview->close();
        user.pause(20);
        CHECK(preview.isNull());

        // Nor does another folder, or the end.
        user.select("ui/menu.bpr", /*openFile=*/true);
        user.select("ui/deep");
        CHECK(user.folder() == "deep");
        CHECK(preview);
        user.window().close();
        user.pause(20);
        CHECK(preview.isNull());
    }
}

TEST_CASE("Loading: a sound that takes a while has a popup over the list")
{
    auto bank = std::make_shared<SlowSound>();
    auto contents = std::make_shared<app::BankContents>();
    contents->bank = bank;
    app::SoundBankView view;
    view.resize(900, 500);
    view.setBank(contents, std::make_shared<app::Session>());
    view.show();
    auto* list = view.findChild<QTreeWidget*>();
    REQUIRE((list && list->topLevelItemCount() == 1));
    emit list->itemActivated(list->topLevelItem(0), 0);
    CHECK(QTest::qWaitFor([&] { return isTelling(&view, "Loading one"); }, 10'000));
    bank->gate->release();
    CHECK(QTest::qWaitFor([&] { return !isTelling(&view, "Loading one"); }, 10'000));
    bank->gate->release(8); // (whatever is still asked for)
}

TEST_CASE("Loading: a search finds what is there, and what comes while it stands")
{
    const test::Things things("app_loading_search");
    test::User user;
    user.open(things.folder.path);
    QLineEdit* box = nullptr;
    for (QLineEdit* one : user.window().findChildren<QLineEdit*>())
        if (one->placeholderText().startsWith("Search this folder"))
            box = one;
    REQUIRE(box);
    const auto* list = user.window().findChild<QTreeView*>("folderList");
    const auto shown = [&] { // the files in the list, in all its folders
        QStringList names;
        const std::function<void(const QModelIndex&)> walk = [&](const QModelIndex& parent) {
            for (int row = 0; row < list->model()->rowCount(parent); ++row) {
                const QModelIndex index = list->model()->index(row, 0, parent);
                if (list->model()->hasChildren(index))
                    walk(index);
                else
                    names << index.data().toString();
            }
        };
        walk(list->rootIndex());
        names.sort();
        return names;
    };
    box->setText("MENU");
    CHECK(user.waitFor([&] { return shown() == QStringList{"menu.bpr", "menu.bpr"}; })); // in a folder, and in the archive
    test::write(things / "ui" / "a menu.txt", asBytes(std::string_view("soup")));
    CHECK(user.waitFor([&] { return shown() == QStringList{"a menu.txt", "menu.bpr", "menu.bpr"}; }));
    box->setText("nothing is called like this");
    CHECK(user.waitFor([&] { return shown().isEmpty(); }));
    box->clear();
    CHECK(user.waitFor([&] { return shown().size() > 3; }));
}

TEST_CASE("Loading: a job is over when somebody has its result, not a moment before")
{
    app::JobWatcher<int> watcher;
    std::vector<int> brought;
    QObject::connect(&watcher, &QFutureWatcherBase::finished, [&] {
        CHECK_FALSE(watcher.isRunning()); // the next one can start from here
        brought.push_back(watcher.result());
    });
    CHECK_FALSE(watcher.isRunning());
    watcher.setFuture(QtConcurrent::run([] { return 7; }));
    watcher.future().waitForFinished();
    CHECK(brought.empty());        // done, but nobody has heard of it yet: whoever starts another one now…
    CHECK(watcher.isRunning());    // …is told to wait
    QTest::qWait(30);
    CHECK(brought == std::vector<int>{7});
    CHECK_FALSE(watcher.isRunning());
}

TEST_CASE("Loading: work in the background waits while the windows are at theirs")
{
    app::Application::letWindowsGoFirst(); // nobody is at work: it doesn't wait
    std::atomic<bool> isThrough = false;
    bool wasThrough = true, isPcBusy = false;
    std::thread other;
    QTimer::singleShot(0, qApp, [&] {
        other = std::thread([&] {
            app::Application::letWindowsGoFirst();
            isThrough = true;
        });
        QElapsedTimer clock;
        clock.start();
        QThread::msleep(40);
        wasThrough = isThrough;
        isPcBusy = clock.elapsed() > 90; // (it waits for 0.1 s at the most)
    });
    CHECK(QTest::qWaitFor([&] { return isThrough.load(); }, 5000));
    other.join();
    CHECK((isPcBusy || !wasThrough));
}

TEST_CASE("Loading: what the 3D view knows of a model beforehand")
{
    // Four squares in a row, as four parts with vertices of their own; the last one is collision, and the second has a second level.
    Mesh mesh;
    for (std::uint32_t square = 0; square < 4; ++square) {
        const auto x = static_cast<float>(10 * square);
        mesh.positions.insert(mesh.positions.end(), {x, 0, 0, x + 1, 0, 0, x + 1, 1, 0, x, 1, 0});
        const std::uint32_t first = 4 * square;
        Mesh::Part& part = mesh.parts.emplace_back();
        part.lods.push_back({static_cast<std::uint32_t>(mesh.indices.size()), 6});
        mesh.indices.insert(mesh.indices.end(), {first, first + 1, first + 2, first, first + 2, first + 3});
    }
    mesh.parts[3].collision = true;
    mesh.parts[1].lods.push_back({static_cast<std::uint32_t>(mesh.indices.size()), 3});
    mesh.indices.insert(mesh.indices.end(), {4, 5, 6});

    const auto outline = app::ModelOutline::of(mesh);
    CHECK(outline->isHelper == std::vector<bool>{false, false, false, true});
    CHECK(outline->low == QVector3D(0, 0, 0));
    CHECK(outline->high == QVector3D(21, 1, 0)); // without the collision
    REQUIRE(outline->balls.size() == 4);
    CHECK(outline->balls[1].middle == QVector3D(10.5f, 0.5f, 0));
    CHECK(outline->balls[1].radius == Catch::Approx(0.7071f).epsilon(0.001));
    REQUIRE(outline->normals.size() == mesh.positions.size()); // the file has none
    CHECK(outline->normals[2] == 1);

    // All in one piece: first what is drawn at the most detailed level, one part after the other.
    REQUIRE(outline->pieces.size() == 1);
    CHECK(outline->pieces[0].vertexCount == 16);
    CHECK(outline->places[3].lods[0].firstIndex == 18);
    REQUIRE(outline->places[1].lods.size() == 2);
    CHECK(outline->places[1].lods[1].firstIndex == 24);
    CHECK(outline->places[1].lods[1].indexCount == 3);

    std::vector<float> vertex(app::kVertexFloats);
    app::fillVertices(mesh, *outline, 5, 1, vertex.data());
    CHECK(vertex == std::vector<float>{11, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 1});
}

TEST_CASE("Loading: a large model goes to the graphics card in pieces, unless its parts share their vertices")
{
    // Strips of triangles, each with 100,000 vertices
    constexpr std::uint32_t kParts = 7, kEach = 100'000;
    Mesh mesh;
    mesh.positions.resize(std::size_t{3} * kParts * kEach);
    for (std::size_t v = 0; v < std::size_t{kParts} * kEach; ++v)
        mesh.positions[3 * v] = static_cast<float>(v);
    mesh.normals.assign(mesh.positions.size(), 0);
    for (std::size_t v = 0; v < mesh.normals.size(); v += 3)
        mesh.normals[v] = 1;
    const bool isShared = GENERATE(false, true);
    for (std::uint32_t p = 0; p < kParts; ++p) {
        Mesh::Part& part = mesh.parts.emplace_back();
        part.lods.push_back({static_cast<std::uint32_t>(mesh.indices.size()), 0});
        for (std::uint32_t v = 0; v + 2 < kEach; v += 3)
            for (std::uint32_t corner = 0; corner < 3; ++corner)
                mesh.indices.push_back(isShared ? (v + corner) * kParts + p : p * kEach + v + corner);
        part.lods[0].indexCount = static_cast<std::uint32_t>(mesh.indices.size()) - part.lods[0].firstIndex;
    }
    CHECK(app::ModelOnCard::isLarge(mesh));
    const auto outline = app::ModelOutline::of(mesh);
    CHECK(outline->normals.empty()); // those of the file are good
    if (isShared) {
        REQUIRE(outline->pieces.size() == 1);
        CHECK(outline->pieces[0].vertexCount == std::size_t{kParts} * kEach);
        return;
    }
    REQUIRE(outline->pieces.size() == 4); // two parts each: 262,144 vertices are the limit
    std::size_t next = 0;
    for (const app::ModelOutline::Piece& piece : outline->pieces) {
        CHECK(piece.firstPart == next);
        next += piece.partCount;
        CHECK(piece.vertexCount <= (std::size_t{1} << 18));
        for (std::size_t p = piece.firstPart; p < next; ++p)
            for (std::uint32_t i = 0; i < 6; ++i) {
                const std::uint32_t v = mesh.indices[mesh.parts[p].lods[0].firstIndex + i];
                CHECK((v >= piece.firstVertex && v < piece.firstVertex + piece.vertexCount));
            }
    }
    CHECK(next == kParts);
    CHECK(outline->places[1].piece == 0);
    CHECK(outline->places[1].lods[0].firstIndex == outline->places[0].lods[0].indexCount);
    CHECK(outline->places[2].piece == 1);
    CHECK(outline->places[2].lods[0].firstIndex == 0); // each piece counts from its own start
}
