#include "Media.hpp"

#include <QCoreApplication>
#include <QLibrary>

#include <mutex>

namespace viewer::app::media {

void setUp()
{
    for (const char* name : {"QT_FFMPEG_DECODING_HW_DEVICE_TYPES", "QT_FFMPEG_ENCODING_HW_DEVICE_TYPES"})
        if (!qEnvironmentVariableIsSet(name))
            qputenv(name, ","); // a list with nothing in it
}

void load()
{
    static std::once_flag once;
    std::call_once(once, [] {
        for (const QString& folder : QCoreApplication::libraryPaths())
            if (QLibrary(folder + QStringLiteral("/multimedia/ffmpegmediaplugin")).load()) // (it stays loaded)
                return;
    });
}

} // namespace viewer::app::media
