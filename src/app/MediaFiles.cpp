#include "MediaFiles.hpp"

#include <QCoreApplication>
#include <QDirIterator>
#include <QFileInfo>
#include <QImageReader>
#include <QMimeData>
#include <QUrl>

namespace viewer::app {

namespace {

/// .dds is read by the app itself, the others by Qt, as far as it came with what they need.
const QStringList& pictureExtensions()
{
    static const QStringList known = [] {
        QStringList out{QStringLiteral("dds")};
        const QList<QByteArray> readable = QImageReader::supportedImageFormats();
        for (const char* extension : {"png", "jpg", "jpeg", "bmp", "tga", "webp", "tif", "tiff", "gif"})
            if (readable.contains(extension))
                out << QString::fromLatin1(extension);
        return out;
    }();
    return known;
}

/// What the FFmpeg that comes with Qt reads.
const QStringList& soundExtensions()
{
    static const QStringList known{"mp3", "wav", "flac", "ogg", "oga", "opus", "m4a", "aac", "wma", "aif", "aiff"};
    return known;
}

const QStringList& extensionsOf(MediaKind kind)
{
    static const QStringList none;
    return kind == MediaKind::Picture ? pictureExtensions() : kind == MediaKind::Sound ? soundExtensions() : none;
}

} // namespace

MediaKind mediaKindOf(const QString& file)
{
    const QString extension = QFileInfo(file).suffix().toLower();
    for (const MediaKind kind : {MediaKind::Picture, MediaKind::Sound})
        if (extensionsOf(kind).contains(extension))
            return kind;
    return MediaKind::Other;
}

QString mediaFilter(MediaKind kind)
{
    const QString all = QCoreApplication::translate("MediaFiles", "All files (*)");
    if (kind == MediaKind::Other)
        return all;
    const QString name = kind == MediaKind::Picture ? QCoreApplication::translate("MediaFiles", "Pictures")
                                                    : QCoreApplication::translate("MediaFiles", "Songs and sounds");
    return QStringLiteral("%1 (*.%2);;%3").arg(name, extensionsOf(kind).join(QStringLiteral(" *.")), all);
}

QStringList mediaFiles(const QStringList& paths, MediaKind kind)
{
    QStringList files;
    for (const QString& path : paths) {
        if (!QFileInfo(path).isDir()) {
            if (mediaKindOf(path) == kind)
                files << path;
            continue;
        }
        QStringList inside;
        for (QDirIterator it(path, QDir::Files, QDirIterator::Subdirectories); it.hasNext();)
            if (const QString file = it.next(); mediaKindOf(file) == kind)
                inside << file;
        inside.sort(Qt::CaseInsensitive);
        files << inside;
    }
    files.removeDuplicates();
    return files;
}

bool hasMedia(const QString& path, MediaKind kind)
{
    if (!QFileInfo(path).isDir())
        return mediaKindOf(path) == kind;
    constexpr int kMost = 5000;
    int count = 0;
    for (QDirIterator it(path, QDir::Files, QDirIterator::Subdirectories); it.hasNext() && count < kMost; ++count)
        if (mediaKindOf(it.next()) == kind)
            return true;
    return false;
}

QStringList droppedFiles(const QMimeData* mime)
{
    QStringList files;
    if (!mime || !mime->hasUrls())
        return files;
    for (const QUrl& url : mime->urls()) {
        if (!url.isLocalFile())
            return {};
        files << url.toLocalFile();
    }
    return files;
}

} // namespace viewer::app
