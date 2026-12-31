#pragma once

#include <QApplication>

namespace viewer::app {

/// The app. It knows when its windows are at work, for those in the background who would keep them from it.
class Application : public QApplication {
public:
    using QApplication::QApplication;

    bool notify(QObject* receiver, QEvent* event) override;

    /// For other threads, between the steps of what they do: waits until the windows are done with what they are at. A graphics driver has one lock
    /// for everybody, and whoever takes it again and again leaves the others no chance to get it: a window that only wants to turn a ring would
    /// stand still until all is done.
    static void letWindowsGoFirst();
};

} // namespace viewer::app
