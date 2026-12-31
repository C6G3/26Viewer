// 26Viewer — Qt desktop front-end.

#include "Application.hpp"
#include "MainWindow.hpp"
#include "Media.hpp"
#include "PreviewWindow.hpp"
#include "TextEditorWindow.hpp"
#include "TextureBrowser.hpp"
#include "Theme.hpp"
#include "preview/PreviewPane.hpp"

#include "games/GameModules.hpp"

#include <QApplication>
#include <QCommandLineParser>
#include <QSettings>
#include <QThreadPool>
#include <QTimer>

#include <cstdlib>
#include <memory>

namespace {

struct Options {
    QString path;
    QString open;      ///< --open: another file for the window with `path` in it.
    QString select;
    QString screenshot;
    QString theme;
    QString animation; ///< Virtual path of an animation to pose the model with ("path@frame").
    QString camera;    ///< --camera: "yaw,pitch,zoom[,x,y,z]".
    QString dialog;    ///< --dialog: a window or menu to picture instead (goto, recent, settings).
    QString settings;  ///< --settings: the folder of another settings file.
    int tab = -1;
    int wait = 0; ///< --wait: milliseconds before the screenshot, to change files on the disk meanwhile.
    bool editMode = false;
};

Options parseArguments(const QApplication& app)
{
    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("Modular game archive viewer"));
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addPositionalArgument(QStringLiteral("path"), QStringLiteral("Game folder or archive to open."));
    const QCommandLineOption select(QStringLiteral("select"), QStringLiteral("Virtual path to select after loading."),
                                    QStringLiteral("path"));
    const QCommandLineOption open(QStringLiteral("open"),
                                  QStringLiteral("Open this, too, once the first is loaded: as if dropped on the window "
                                                 "(automation)."),
                                  QStringLiteral("path"));
    const QCommandLineOption tab(QStringLiteral("tab"),
                                 QStringLiteral("Preview tab to show: preview, structure, hex or properties "
                                                "(or edit: open a text file in the editor; textures: a model's "
                                                "Textures window; finished: the car or track a package makes)."),
                                 QStringLiteral("name"));
    const QCommandLineOption theme(QStringLiteral("theme"),
                                   QStringLiteral("Theme for this run only: system, light or dark."),
                                   QStringLiteral("mode"));
    const QCommandLineOption screenshot(
        QStringLiteral("screenshot"),
        QStringLiteral("Render off-screen, save a PNG of the window and exit (docs / UI checks)."),
        QStringLiteral("file"));
    const QCommandLineOption editMode(QStringLiteral("edit-mode"),
                                      QStringLiteral("Start with Edit Mode on, without the confirmation (automation)."));
    const QCommandLineOption camera(QStringLiteral("camera"),
                                    QStringLiteral("3D view for the screenshot: yaw,pitch,zoom[,x,y,z] (degrees; "
                                                   "zoom 1 = the whole model; the point to look at)."),
                                    QStringLiteral("view"));
    const QCommandLineOption animation(QStringLiteral("animation"),
                                       QStringLiteral("Pose the selected model with this animation (virtual path, "
                                                      "optionally @frame)."),
                                       QStringLiteral("path"));
    const QCommandLineOption dialog(QStringLiteral("dialog"),
                                    QStringLiteral("Screenshot of a dialog or menu instead: goto, export, recent, settings, "
                                                   "games, hashes, mcp or addons (addons1 to addons3 are its other pages; addons3=<path>,#1db6ff shows an add-on on the last one)."),
                                    QStringLiteral("name"));
    const QCommandLineOption settings(QStringLiteral("settings"),
                                      QStringLiteral("Keep the settings of this run in another folder (automation)."),
                                      QStringLiteral("folder"));
    const QCommandLineOption wait(QStringLiteral("wait"),
                                  QStringLiteral("Wait this many milliseconds before the screenshot (to see what the window "
                                                 "makes of changes on the disk)."),
                                  QStringLiteral("ms"));
    parser.addOptions({select, open, tab, theme, screenshot, editMode, animation, camera, dialog, settings, wait});
    parser.process(app);

    Options o;
    o.path = parser.positionalArguments().value(0);
    o.select = parser.value(select);
    o.open = parser.value(open);
    o.screenshot = parser.value(screenshot);
    o.theme = parser.value(theme).toLower();
    o.editMode = parser.isSet(editMode);
    o.animation = parser.value(animation);
    o.camera = parser.value(camera);
    const QString name = parser.value(dialog);
    o.dialog = name.section(QLatin1Char('='), 0, 0).toLower() + name.mid(name.indexOf(QLatin1Char('=')) < 0 ? name.size() : name.indexOf(QLatin1Char('=')));
    o.settings = parser.value(settings);
    o.wait = parser.value(wait).toInt();
    const QStringList tabs{"preview", "structure", "hex",      "properties",
                           "edit",    "textures",  "animations", "finished"};
    o.tab = tabs.indexOf(parser.value(tab).toLower());
    return o;
}

/// Saves a picture of `target` and quits, a moment after nothing is being read for it any more.
void capture(QWidget* target, const QString& file, int wait = 0)
{
    QTimer::singleShot(400 + wait, target, [target, file] {
        const auto* pane = target->findChild<viewer::app::PreviewPane*>();
        if (pane && pane->isReading())
            return capture(target, file);
        target->grab().save(file);
        QApplication::quit();
    });
}

/// --screenshot: once loaded, grab the main window — or, when --select names
/// a file, its preview window once the file has loaded — and quit. With --open:
/// the preview of that file, or what the window asks about it.
void scheduleScreenshot(viewer::app::MainWindow& window, const Options& o)
{
    constexpr int kEditTab = 4, kTexturesTab = 5, kAnimationsTab = 6, kFinishedTab = 7;
    QObject::connect(&window, &viewer::app::MainWindow::sessionChanged, &window, [&window, o] {
        if (!o.dialog.isEmpty()) { // the dialog (or menu) itself, once it is up
            if (!o.select.isEmpty())
                window.selectPath(o.select, /*openFile=*/false);
            // The MCP window first runs its connection test (the server opens the game).
            QTimer::singleShot((o.dialog == "mcp" ? 8000 : 1200) + o.wait, &window, [&window, file = o.screenshot] {
                QWidget* shown = QApplication::activeModalWidget();
                if (!shown)
                    shown = QApplication::activePopupWidget();
                if (!shown) // one of the windows with tools
                    for (QWidget* one : QApplication::topLevelWidgets())
                        if (one->isVisible() && one != &window)
                            shown = one;
                if (shown) {
                    shown->grab().save(file);
                    shown->close();
                }
                QApplication::quit();
            });
            QTimer::singleShot(0, &window, [&window, name = o.dialog] { window.showForScreenshot(name); });
            return;
        }
        auto opened = std::make_shared<bool>(false);
        QObject::connect(&window, &viewer::app::MainWindow::previewOpened, &window,
                         [&window, o, opened](viewer::app::PreviewWindow* preview) {
                             *opened = true;
                             preview->resize(1100, 800);
                             auto* pane = preview->pane();
                             QObject::connect(pane, &viewer::app::PreviewPane::previewReady, preview,
                                              [&window, pane, preview, o] {
                                                  if (o.tab == kEditTab) { // the text editor's picture instead
                                                      QObject::connect(&window, &viewer::app::MainWindow::editorOpened,
                                                                       &window,
                                                                       [o](QWidget* editor) {
                                                                           editor->resize(1100, 800);
                                                                           capture(editor, o.screenshot, o.wait);
                                                                       },
                                                                       Qt::SingleShotConnection);
                                                      emit pane->editRequested();
                                                      return;
                                                  }
                                                  if (o.tab == kTexturesTab) { // the Textures window instead
                                                      preview->showTextures();
                                                      if (viewer::app::TextureBrowser* b = preview->textureBrowser()) {
                                                          b->resize(1100, 720);
                                                          QObject::connect(b, &viewer::app::TextureBrowser::loaded, b,
                                                                           [b, o] { capture(b, o.screenshot); });
                                                      }
                                                      return;
                                                  }
                                                  if (o.tab == kAnimationsTab) { // the animation picker instead
                                                      QTimer::singleShot(3000, preview, [] {
                                                          if (QWidget* picker = QApplication::activeModalWidget())
                                                              picker->grab().save(qApp->property("shotFile").toString());
                                                          QApplication::quit();
                                                      });
                                                      QTimer::singleShot(0, pane, [pane] { pane->chooseAnimation(); });
                                                      return;
                                                  }
                                                  if (o.tab >= 0 && o.tab < kEditTab)
                                                      pane->setCurrentTab(o.tab);
                                                  if (!o.camera.isEmpty())
                                                      pane->setCamera(o.camera);
                                                  if (!o.animation.isEmpty()) {
                                                      const qsizetype at = o.animation.lastIndexOf(QLatin1Char('@'));
                                                      pane->showAnimation(at > 0 ? o.animation.left(at) : o.animation,
                                                                          at > 0 ? o.animation.mid(at + 1).toFloat() : 0.0f);
                                                  }
                                                  capture(preview, o.screenshot, o.wait);
                                              },
                                              Qt::SingleShotConnection);
                         },
                         Qt::SingleShotConnection);
        if (!o.open.isEmpty()) {
            QTimer::singleShot(0, &window, [&window, file = o.open] { window.openPath(file); });
            QTimer::singleShot(8000, &window, [&window, file = o.screenshot, opened] {
                QWidget* question = QApplication::activeModalWidget();
                if (!question && *opened)
                    return; // its preview is on its way into the picture
                (question ? question : &window)->grab().save(file);
                std::exit(0); // (a question holds up everything else)
            });
            return;
        }
        if (o.tab == kFinishedTab) { // (loads the game first, if it is known, and so comes here twice)
            QTimer::singleShot(0, &window, [&window] { window.showForScreenshot(QStringLiteral("finished")); });
            return;
        }
        // Nothing selected, or a folder: the main window is the picture. (A single file is shown as soon as it is open.)
        if (!o.select.isEmpty())
            window.selectPath(o.select);
        QTimer::singleShot(0, &window, [&window, o, opened] {
            if (!*opened)
                capture(&window, o.screenshot, o.wait);
        });
    });
}

} // namespace

int main(int argc, char* argv[])
{
    viewer::app::media::setUp();
    viewer::app::Application app(argc, argv);
    QApplication::setOrganizationName(QStringLiteral("26Viewer"));
    QApplication::setApplicationName(QStringLiteral("26Viewer"));
    QApplication::setApplicationDisplayName(QStringLiteral("26Viewer"));
    QApplication::setApplicationVersion(QStringLiteral(VIEWER_VERSION));
    // Settings live in a readable INI file (%APPDATA%/26Viewer/26Viewer.ini)
    // instead of the registry.
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QApplication::setWindowIcon(QIcon(QStringLiteral(":/icons/app.svg"))); // all windows and dialogs

    const Options options = parseArguments(app);
    if (!options.settings.isEmpty()) {
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, options.settings);
        app.setProperty("settingsFolder", options.settings);
    }

    viewer::GameRegistry games;
    viewer::registerBuiltinGames(games);

    viewer::app::ThemeManager theme;
    if (options.theme == "light")
        theme.setMode(viewer::app::ThemeManager::Mode::Light, false);
    else if (options.theme == "dark")
        theme.setMode(viewer::app::ThemeManager::Mode::Dark, false);
    else if (options.theme == "system")
        theme.setMode(viewer::app::ThemeManager::Mode::System, false);

    viewer::app::MainWindow window(games, theme);
    if (options.editMode)
        window.setEditMode(true, /*confirm=*/false);

    app.setProperty("shotFile", options.screenshot);
    if (!options.screenshot.isEmpty()) {
        window.setRememberSession(false);
        window.setOffscreen(true);
        window.setAttribute(Qt::WA_DontShowOnScreen);
        window.resize(1400, 860);
        scheduleScreenshot(window, options);
    } else if (!options.select.isEmpty()) {
        QObject::connect(&window, &viewer::app::MainWindow::sessionChanged, &window,
                         [&window, sel = options.select] { window.selectPath(sel); });
    }
    window.show();

    // `26Viewer <folder|archive>` opens directly (also used by "Open with").
    // Otherwise reopen last time's game, falling back to the game picker.
    if (!options.path.isEmpty())
        window.openPath(options.path);
    else if (options.screenshot.isEmpty())
        QTimer::singleShot(0, &window, [&window] {
            if (!window.reopenLastSession())
                window.chooseGame();
        });
    else // screenshot of what start-up shows: the reopened game, or the empty start screen
        QTimer::singleShot(0, &window, [&window] {
            if (!window.reopenLastSession())
                emit window.sessionChanged();
        });

    if (options.screenshot.isEmpty())
        QTimer::singleShot(3000, &window, &viewer::app::MainWindow::lookForUpdates); // (first what he came for)
    const int result = QApplication::exec();
    QThreadPool::globalInstance()->waitForDone(); // what closed windows were still reading needs the games until it is done
    return result;
}
