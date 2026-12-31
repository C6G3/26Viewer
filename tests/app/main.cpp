// The windows of the app, used by a program. They are drawn off-screen, their settings are their own, and dialogs are Qt's, which
// can be answered from here.

#include "Application.hpp"
#include "Media.hpp"

#include <catch2/catch_session.hpp>

#include <QApplication>
#include <QSettings>
#include <QTemporaryDir>

int main(int argc, char* argv[])
{
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "offscreen");
    viewer::app::media::setUp();
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    viewer::app::Application app(argc, argv);
    QApplication::setOrganizationName(QStringLiteral("26Viewer"));
    QApplication::setApplicationName(QStringLiteral("26Viewer tests"));
    QApplication::setApplicationDisplayName(QStringLiteral("26Viewer"));
    QApplication::setQuitOnLastWindowClosed(false);
    const QTemporaryDir settings;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
    return Catch::Session().run(argc, argv);
}
