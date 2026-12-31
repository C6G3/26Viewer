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

/// What viewer/core/Font.hpp reads.
const QStringList& fontExtensions()
{
    static const QStringList known{"ttf", "otf", "ttc", "otc", "woff", "woff2", "pfb"};
    return known;
}

const QStringList& extensionsOf(MediaKind kind)
{
    static const QStringList none;
    switch (kind) {
    case MediaKind::Picture: return pictureExtensions();
    case MediaKind::Sound: return soundExtensions();
    case MediaKind::Font: return fontExtensions();
    case MediaKind::Other: break;
    }
    return none;
}

QString nameOf(MediaKind kind)
{
    switch (kind) {
    case MediaKind::Picture: return QCoreApplication::translate("MediaFiles", "Pictures");
    case MediaKind::Sound: return QCoreApplication::translate("MediaFiles", "Songs and sounds");
    case MediaKind::Font: return QCoreApplication::translate("MediaFiles", "Fonts");
    case MediaKind::Other: break;
    }
    return {};
}

} // namespace

MediaKind mediaKindOf(const QString& file)
{
    const QString extension = QFileInfo(file).suffix().toLower();
    for (const MediaKind kind : {MediaKind::Picture, MediaKind::Sound, MediaKind::Font})
        if (extensionsOf(kind).contains(extension))
            return kind;
    return MediaKind::Other;
}

QString mediaFilter(const QList<MediaKind>& kinds)
{
    QStringList filters, names, extensions;
    for (const MediaKind kind : kinds)
        if (kind != MediaKind::Other) {
            names << nameOf(kind);
            extensions << extensionsOf(kind);
            filters << QStringLiteral("%1 (*.%2)").arg(names.back(), extensionsOf(kind).join(QStringLiteral(" *.")));
        }
    if (filters.size() > 1)
        filters.prepend(QStringLiteral("%1 (*.%2)").arg(names.join(QStringLiteral(" + ")), extensions.join(QStringLiteral(" *."))));
    filters << QCoreApplication::translate("MediaFiles", "All files (*)");
    return filters.join(QStringLiteral(";;"));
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
