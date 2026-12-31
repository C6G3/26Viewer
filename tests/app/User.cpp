#include "User.hpp"

#include "FontFile.hpp"
#include "PakArchive.hpp"
#include "PakWriter.hpp"
#include "QtConvert.hpp"
#include "games/GameModules.hpp"

#include "viewer/core/Font.hpp"
#include "viewer/core/Image.hpp"
#include "viewer/core/RandomAccessFile.hpp"

#include <catch2/catch_test_macros.hpp>

#include <QAbstractButton>
#include <QAbstractSlider>
#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFileDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QProgressBar>
#include <QRadioButton>
#include <QProgressDialog>
#include <QScrollBar>
#include <QStatusBar>
#include <QTest>
#include <QSettings>
#include <QThreadPool>
#include <QToolButton>
#include <QTreeView>

using namespace viewer;

namespace test {

User::User()
{
    QSettings().remove(QStringLiteral("edit")); // what another test has ticked
    registerBuiltinGames(m_games);
    m_window = std::make_unique<app::MainWindow>(m_games, m_theme);
    m_window->setRememberSession(false);
    m_window->resize(1300, 800);
    if (QGuiApplication::platformName() == QLatin1String("windows")) { // not in front of whoever works on this PC
        m_window->setAttribute(Qt::WA_ShowWithoutActivating);
        m_window->move(-20000, -20000);
        m_window->setOffscreen(true); // the windows that it opens
    }
    m_window->show();
    QObject::connect(&m_looking, &QTimer::timeout, [this] { look(); });
    m_looking.start(15);
}

User::~User()
{
    m_looking.stop();
    m_window->close();
    QThreadPool::globalInstance()->waitForDone(); // (what closed windows were still reading needs the games)
}

bool User::waitFor(const std::function<bool()>& condition, int milliseconds)
{
    return QTest::qWaitFor(condition, milliseconds);
}

void User::pause(int milliseconds)
{
    QTest::qWait(milliseconds);
}

void User::open(const std::filesystem::path& place)
{
    int before = 0;
    const auto connection = QObject::connect(m_window.get(), &app::MainWindow::sessionChanged, [&before] { ++before; });
    const QString name = app::toQString(place.filename());
    QTimer::singleShot(0, m_window.get(), [this, place] { m_window->openPath(app::toQString(place)); });
    pause(60);
    const auto* progress = m_window->statusBar()->findChild<QProgressBar*>();
    REQUIRE(waitFor([&] { return progress->isHidden() && (before > 0 || m_window->windowTitle() != QStringLiteral("26Viewer")); }, 120'000));
    QObject::disconnect(connection);
    pause(60);
}

void User::select(const QString& path, bool openFile)
{
    INFO(path.toStdString());
    REQUIRE(m_window->selectPath(path, openFile));
    pause(20);
}

QString User::folder()
{
    const auto* title = m_window->findChild<QLabel*>(QStringLiteral("folderTitle"));
    return title ? title->text() : QString();
}

QString User::selected()
{
    const auto* list = m_window->findChild<QTreeView*>(QStringLiteral("folderList"));
    const auto rows = list ? list->selectionModel()->selectedRows() : QModelIndexList();
    return rows.size() == 1 ? rows.front().data().toString() : QString();
}

QString plain(QString text)
{
    return text.replace(QLatin1String("&&"), QLatin1String("\1")).remove(QLatin1Char('&')).replace(QLatin1Char('\1'), QLatin1Char('&'));
}

QAction* User::action(const QString& text)
{
    for (QAction* action : m_window->findChildren<QAction*>())
        if (plain(action->text()) == text)
            return action;
    FAIL("there is no action \"" << text.toStdString() << '"');
    return nullptr;
}

QToolButton* User::headerButton(const QString& text)
{
    const QAction* wanted = action(text);
    for (QToolButton* button : m_window->findChildren<QToolButton*>())
        if (button->defaultAction() == wanted && button->isVisible())
            return button;
    FAIL("there is no button \"" << text.toStdString() << '"');
    return nullptr;
}

QString wordsIn(const QWidget* widget)
{
    QStringList words{widget->windowTitle()};
    if (const auto* box = qobject_cast<const QMessageBox*>(widget))
        words << box->text() << box->informativeText() << box->detailedText();
    for (const QWidget* child : widget->findChildren<QWidget*>()) {
        if (const auto* label = qobject_cast<const QLabel*>(child))
            words << label->text();
        else if (const auto* button = qobject_cast<const QAbstractButton*>(child))
            words << plain(button->text());
        else if (const auto* combo = qobject_cast<const QComboBox*>(child))
            words << combo->currentText();
    }
    words.removeAll(QString());
    return words.join(QLatin1Char('\n'));
}

QList<QRect> places(const QWidget* widget)
{
    QList<QRect> out;
    for (const QWidget* child : widget->findChildren<QWidget*>())
        if (child->isVisible() && !qobject_cast<const QLineEdit*>(child->parent()) /* its x */ && !qobject_cast<const QScrollBar*>(child)
            && (qobject_cast<const QAbstractButton*>(child) || qobject_cast<const QLineEdit*>(child) || qobject_cast<const QComboBox*>(child)
                || qobject_cast<const QAbstractSlider*>(child)))
            out << QRect(child->mapTo(widget, QPoint()), child->size());
    return out;
}

QAbstractButton* buttonIn(const QWidget* widget, const QString& text)
{
    for (QAbstractButton* button : widget->findChildren<QAbstractButton*>())
        if (plain(button->text()) == text)
            return button;
    return nullptr;
}

// ---- Dialogs ----------------------------------------------------------------------------------------

void User::whenAsked(Answer answer)
{
    m_answers.push_back(std::move(answer));
}

void User::whenAskedPress(const QString& button, QString* said)
{
    whenAsked([button, said](QWidget* dialog) {
        if (said)
            *said = wordsIn(dialog);
        QAbstractButton* found = buttonIn(dialog, button);
        INFO(wordsIn(dialog).toStdString());
        REQUIRE(found);
        found->click();
        return true;
    });
}

void User::whenAskedTickAndPress(const QString& box, const QString& button, QString* said)
{
    whenAsked([box, button, said](QWidget* dialog) {
        if (said)
            *said = wordsIn(dialog);
        QAbstractButton *found = buttonIn(dialog, box), *go = buttonIn(dialog, button);
        INFO(wordsIn(dialog).toStdString());
        REQUIRE((found && go));
        found->click();
        go->click();
        return true;
    });
}

void User::whenAskedPick(const std::filesystem::path& place)
{
    whenAsked([place](QWidget* window) {
        auto* dialog = qobject_cast<QFileDialog*>(window);
        INFO(wordsIn(window).toStdString());
        REQUIRE(dialog);
        auto* line = dialog->findChild<QLineEdit*>(QStringLiteral("fileNameEdit"));
        REQUIRE(line);
        line->setText(app::toQString(place));
        QMetaObject::invokeMethod(dialog, "accept");
        return true;
    });
}

void User::whenAskedExport(const QStringList& formats, const std::filesystem::path& folder, QString* said)
{
    whenAsked([formats, folder, said](QWidget* dialog) {
        INFO(wordsIn(dialog).toStdString());
        if (said)
            *said = wordsIn(dialog);
        const bool asTheyAre = formats == QStringList{QStringLiteral("as they are")};
        for (QRadioButton* way : dialog->findChildren<QRadioButton*>())
            if (plain(way->text()).startsWith(QLatin1String("As ")) == asTheyAre)
                way->setChecked(true);
        for (const QString& format : asTheyAre ? QStringList() : formats) {
            bool isThere = false;
            for (QComboBox* box : dialog->findChildren<QComboBox*>())
                if (const int at = box->findData(format); at >= 0) {
                    box->setCurrentIndex(at);
                    isThere = true;
                }
            INFO(format.toStdString());
            REQUIRE(isThere);
        }
        QLineEdit* line = nullptr;
        for (QLineEdit* one : dialog->findChildren<QLineEdit*>())
            if (one->accessibleName() == "Folder")
                line = one;
        REQUIRE(line);
        line->setText(app::toQString(folder));
        QAbstractButton* go = buttonIn(dialog, QStringLiteral("Export"));
        REQUIRE(go);
        REQUIRE(go->isEnabled());
        go->click();
        return true;
    });
}

void User::look()
{
    QWidget* dialog = QApplication::activeModalWidget();
    if (!dialog || m_isLooking || !dialog->isVisible() || qobject_cast<QProgressDialog*>(dialog) || dialog->objectName() == QLatin1String("jobWindow"))
        return; // (nothing, or one that only says how far something is)
    m_isLooking = true;
    if (const QString pictures = qEnvironmentVariable("VIEWER_SHOTS"); !pictures.isEmpty()) {
        static int number = 0;
        dialog->grab().save(QStringLiteral("%1/%2.png").arg(pictures).arg(++number, 3, 10, QLatin1Char('0')));
    }
    if (m_answers.empty()) {
        m_surprises << wordsIn(dialog);
        UNSCOPED_INFO("not expected: " << wordsIn(dialog).toStdString());
        if (auto* one = qobject_cast<QDialog*>(dialog))
            one->reject();
        else
            dialog->close();
    } else {
        const Answer answer = m_answers.front();
        m_answers.erase(m_answers.begin()); // (the answer may bring up the next dialog before it returns)
        try {
            if (!answer(dialog))
                m_answers.insert(m_answers.begin(), answer);
        } catch (...) { // a check failed: not through Qt's event loop, see finish()
            m_problem = std::current_exception();
            m_answers.clear();
            dialog->close();
        }
    }
    m_isLooking = false;
}

bool User::finish(int milliseconds)
{
    const auto* progress = m_window->statusBar()->findChild<QProgressBar*>();
    pause(80);
    const bool done = waitFor([&] { return m_answers.empty() && !QApplication::activeModalWidget() && progress->isHidden() && !m_window->isBusy(); }, milliseconds);
    pause(80);
    if (m_problem)
        std::rethrow_exception(std::exchange(m_problem, nullptr));
    if (!done)
        WARN("still open after " << milliseconds << " ms: " << m_answers.size() << " answer(s) that nobody asked for, "
                      << (QApplication::activeModalWidget() ? "a dialog, " : "") << (progress->isHidden() ? "" : "the bar at the bottom, ")
                      << (m_window->isBusy() ? "the main window is busy" : "the main window has nothing to do"));
    if (!m_surprises.isEmpty())
        WARN("nobody expected: " << m_surprises.join(QStringLiteral("\n---\n")).toStdString());
    return done && m_surprises.isEmpty();
}

// ---- Files ------------------------------------------------------------------------------------------

Font smallFont(float height)
{
    const auto square = [](float width, float top) {
        return std::vector<std::vector<Font::Point>>{{{0, 0, Font::Point::Kind::On}, {width, 0, Font::Point::Kind::On}, {width, top, Font::Point::Kind::On}, {0, top, Font::Point::Kind::On}}};
    };
    Font font;
    font.name = "Small";
    font.lineHeight = height * 1.4f;
    font.glyphs = {{U' ', 0, 0, height * 0.3f, {}}, {U'H', height * 0.1f, height * 0.6f, height * 0.1f, square(height * 0.6f, height)},
                   {U'o', height * 0.1f, height * 0.5f, height * 0.1f, square(height * 0.5f, height * 0.7f)}};
    font.kerning = {{U'H', U'o', -height * 0.05f}};
    return font;
}

ByteBuffer bytesOf(const std::filesystem::path& file)
{
    return readFile(file).value_or(ByteBuffer());
}

ByteBuffer inPak(const std::filesystem::path& file, const std::string& path)
{
    const auto pak = games::blur::PakArchive::open(file);
    REQUIRE(pak);
    const auto entries = (*pak)->entries();
    for (std::size_t i = 0; i < entries.size(); ++i)
        if (entries[i].path == path)
            return (*pak)->read(i).value();
    return {};
}

void write(const std::filesystem::path& file, ByteSpan data)
{
    std::filesystem::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary).write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
}

Things::Things(const std::string& name) : folder(name)
{
    std::vector<std::string> notes;
    const auto font = games::blur::PfFontDecoder().rebuild({}, smallFont(700), "Swiss", notes);
    REQUIRE(font);
    Image picture;
    picture.width = picture.height = 8;
    picture.rgba.assign(8 * 8 * 4, 200);
    const auto pixels = image::encodeSurfaces(picture, image::PixelFormat::BC1, 1);
    REQUIRE(pixels);
    const ByteBuffer pack = uiPack({{"logo", 1, 1, 8, 8, pixels->data}, {"arrow", 1, 1, 8, 8, pixels->data}});
    const ByteBuffer texture = image::writeDds(*pixels).value();
    std::string text;
    for (int line = 1; line <= 400; ++line)
        text += "line " + std::to_string(line) + (line % 100 == 0 ? " with a needle" : "") + "\n";
    const ByteBuffer unknown = {std::byte{0}, std::byte{1}, std::byte{2}, std::byte{0xFF}, std::byte{0}, std::byte{9}, std::byte{0}, std::byte{3}};

    write(folder.path / "ui" / "swiss.pf", *font);
    write(folder.path / "ui" / "menu.bpr", pack);
    write(folder.path / "ui" / "wheel.dds", texture);
    write(folder.path / "ui" / "deep" / "deeper" / "end.txt", asBytes(std::string_view("the end")));
    write(folder.path / "notes.txt", asBytes(text));
    write(folder.path / "strange.xyz", unknown);
    const auto source = [](const std::string& path, const ByteBuffer& data) {
        return games::blur::PakSource{path, [data]() -> Result<ByteBuffer> { return data; }, std::chrono::system_clock::time_point{}};
    };
    const std::vector<games::blur::PakSource> parts{source("fonts/swiss.pf", *font), source("fonts/other.pf", *font), source("packs/menu.bpr", pack),
                                                    source("text/notes.txt", ByteBuffer(asBytes(text).begin(), asBytes(text).end()))};
    REQUIRE(games::blur::writePak(folder.path / "things.pak", parts));
}

} // namespace test
