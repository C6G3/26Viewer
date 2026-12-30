#pragma once

#include <QString>
#include <QStringList>

class QMimeData;

namespace viewer::app {

/// What a file from the disk is, as far as games are concerned: what an import can turn it into.
enum class MediaKind {
    Other,   ///< Goes into an archive as it is.
    Picture, ///< Becomes a texture.
    Sound,   ///< A song or an effect: becomes a sound of a bank.
};

/// Told from the extension.
[[nodiscard]] MediaKind mediaKindOf(const QString& file);
/// For file dialogs: "Pictures (*.png *.jpg …);;All files (*)".
[[nodiscard]] QString mediaFilter(MediaKind kind);
/// The files of this kind among `paths`; of folders, all that are in them, however deep.
[[nodiscard]] QStringList mediaFiles(const QStringList& paths, MediaKind kind);
/// Whether `path` is a file of this kind, or a folder with one. (It only looks at the beginning of a very large folder.)
[[nodiscard]] bool hasMedia(const QString& path, MediaKind kind);
/// The files and folders of the disk that are being dragged; empty if anything else is among them.
[[nodiscard]] QStringList droppedFiles(const QMimeData* mime);

} // namespace viewer::app
