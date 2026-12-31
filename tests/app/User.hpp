#pragma once

#include "MainWindow.hpp"
#include "Theme.hpp"

#include "TestUtil.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_tostring.hpp>

#include <QApplication>
#include <QList>
#include <QRect>
#include <QString>
#include <QStringList>
#include <QTimer>

#include <exception>
#include <filesystem>
#include <format>
#include <functional>
#include <memory>
#include <string>
#include <vector>

template <>
struct Catch::StringMaker<QString> {
    static std::string convert(const QString& text) { return '"' + text.toStdString() + '"'; }
};
template <>
struct Catch::StringMaker<QRect> {
    static std::string convert(const QRect& r) { return std::format("{}x{} at {},{}", r.width(), r.height(), r.x(), r.y()); }
};

class QAbstractButton;
class QAction;
class QToolButton;
class QWidget;

namespace test {

/// Somebody who uses the app: opens things, clicks buttons and answers what the windows ask. With the environment variable
/// VIEWER_SHOTS set to a folder, a picture of every dialog goes there.
class User {
public:
    User();
    ~User();
    User(const User&) = delete;
    User& operator=(const User&) = delete;

    [[nodiscard]] viewer::app::MainWindow& window() { return *m_window; }

    /// Opens a folder or a file, as if it was dropped, and waits until it is there.
    void open(const std::filesystem::path& place);
    /// Goes to a file or folder and selects it.
    void select(const QString& path, bool openFile = false);
    /// The folder that is shown: its last name.
    [[nodiscard]] QString folder();
    /// What is selected in the list.
    [[nodiscard]] QString selected();

    /// The action of the main window with this text ("Export…"), its underlined letter left out.
    [[nodiscard]] QAction* action(const QString& text);
    /// The button in the header of the folder list for it.
    [[nodiscard]] QToolButton* headerButton(const QString& text);

    /// Waits until `condition` is true, and says whether it became that.
    bool waitFor(const std::function<bool()>& condition, int milliseconds = 20'000);
    /// The window of this kind that is open or comes now (none of them has a parent that it could be asked for).
    template <typename Window>
    [[nodiscard]] Window* windowOf(int milliseconds = 5000)
    {
        Window* window = nullptr;
        waitFor(
            [&window] {
                for (QWidget* one : QApplication::topLevelWidgets())
                    if (auto* found = qobject_cast<Window*>(one); found && found->isVisible())
                        window = found;
                return window != nullptr;
            },
            milliseconds);
        REQUIRE(window);
        return window;
    }
    void pause(int milliseconds);

    /// What to do with the next dialog. It gives true when it has answered; it is asked again and again until then. Several are
    /// for several dialogs, one after the other. A dialog that comes unexpected is closed, and ends up in surprises().
    using Answer = std::function<bool(QWidget* dialog)>;
    void whenAsked(Answer answer);
    /// Presses the button with this text in the next message; `said` gets what it says.
    void whenAskedPress(const QString& button, QString* said = nullptr);
    /// Ticks the box with this text first.
    void whenAskedTickAndPress(const QString& box, const QString& button, QString* said = nullptr);
    /// Chooses this folder or file in the next file dialog.
    void whenAskedPick(const std::filesystem::path& place);
    /// Fills in the Export window: formats by their keys, and the folder.
    /// {"as they are"}: not converted.
    void whenAskedExport(const QStringList& formats, const std::filesystem::path& folder, QString* said = nullptr);
    [[nodiscard]] bool isDone() const { return m_answers.empty(); }
    [[nodiscard]] const QStringList& surprises() const { return m_surprises; }
    /// Waits until all dialogs have come and the work they started is done.
    bool finish(int milliseconds = 60'000);

private:
    void look();

    viewer::app::ThemeManager m_theme;
    viewer::GameRegistry m_games;
    std::unique_ptr<viewer::app::MainWindow> m_window;
    std::vector<Answer> m_answers;
    QStringList m_surprises;
    QTimer m_looking;
    bool m_isLooking = false;
    std::exception_ptr m_problem; ///< A check in an answer failed.
};

/// All the words in a window: its labels, buttons and boxes.
[[nodiscard]] QString wordsIn(const QWidget* widget);
/// Where all the buttons, fields and lists to choose from in a widget are.
[[nodiscard]] QList<QRect> places(const QWidget* widget);
/// The button in `widget` with this text, its underlined letter left out.
[[nodiscard]] QAbstractButton* buttonIn(const QWidget* widget, const QString& text);
/// `text` without the mark of its underlined letter.
[[nodiscard]] QString plain(QString text);

/// A folder with a little of everything that the windows show: a font, a pack of pictures, a texture, a text, a file nobody knows,
/// and an archive with some of them.
struct Things {
    TempDir folder;

    explicit Things(const std::string& name);
    [[nodiscard]] std::filesystem::path operator/(const std::string& file) const { return folder.path / file; }
};

/// A font with the letters H (as high as `height`), o and a space.
[[nodiscard]] viewer::Font smallFont(float height);
/// The bytes of a file; empty when it isn't there.
[[nodiscard]] viewer::ByteBuffer bytesOf(const std::filesystem::path& file);
/// What an archive of Blur's has at a path ("text/notes.txt"); empty when there is nothing.
[[nodiscard]] viewer::ByteBuffer inPak(const std::filesystem::path& file, const std::string& path);
void write(const std::filesystem::path& file, viewer::ByteSpan data);

} // namespace test
