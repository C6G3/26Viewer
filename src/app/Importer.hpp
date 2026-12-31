#pragma once

#include "Background.hpp"
#include "MediaFiles.hpp"
#include "Session.hpp"

#include "viewer/core/ContentRegistry.hpp"
#include "viewer/core/Image.hpp"

#include <QStringList>

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace viewer::app {

// Putting files into a game. (The way out: Extractor.hpp.)
//
//   Replace  puts a raw file back (same type as the original).
//   Import   turns whatever the user has (see MediaFiles) into what the game needs: songs and sounds go into a bank
//            (SoundBanks.hpp), a picture becomes a texture in the game's pixel format, a font one in the game's own format.
//   Add      puts files into a folder or an archive as they are.

/// What Import does for a file of the game.
enum class ImportKind {
    None,
    SoundBank,
    Texture,
    TextureDictionary,
    Font,       ///< One of its own format.
    SheetFonts, ///< Letters on sheets, for what fonts::importTarget() says.
};
/// Whether `node` can be rebuilt from the user's files (Import), and how. `files` are the ones it is about, if that is known: a pack
/// of textures with the letters of fonts on them can take pictures and fonts.
[[nodiscard]] ImportKind importKind(const Session& session, const VfsNode& node, const QStringList& files = {});
/// What Import takes for `node`.
[[nodiscard]] QList<MediaKind> importMedia(const Session& session, const VfsNode& node);
/// What it takes for one of these.
[[nodiscard]] MediaKind mediaFor(ImportKind kind);

// ---- Textures ---- (sounds: SoundBanks.hpp, fonts: viewer/core/FontImport.hpp)

/// What a texture holds now and the pixel formats the game accepts for it.
struct TextureTarget {
    image::PixelFormat format = image::PixelFormat::BC1;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t mipCount = 1;
    std::vector<image::PixelFormat> formats; ///< Choices for the imported picture.
};
Result<TextureTarget> textureTarget(const Session& session, const VfsNode& node);

/// A picture to import, of any kind that MediaFiles knows.
struct Picture {
    Image image;                          ///< Its pixels (top mip of a .dds).
    std::optional<image::Surfaces> dds;   ///< A .dds file's own stored pixels.
    bool translucent = false;             ///< Some pixels aren't fully opaque.
};
Result<Picture> loadPicture(const std::filesystem::path& file);

/// The texture file `node` with its pixels replaced by `picture`, stored as
/// `format` (mip-maps made the way the original has them). Notes for the user
/// (size changes, lost transparency...) go into `notes`. DXT compression of
/// big pictures takes a moment: run it on a worker thread.
Result<ByteBuffer> buildTextureImport(const Session& session, const VfsNode& node, const Picture& picture,
                                      image::PixelFormat format, QStringList& notes);

// ---- Texture dictionaries (files holding several textures, e.g. a Blur model) ----

/// The dictionary format for `node` if it holds at least one texture.
[[nodiscard]] const TextureDictionaryFormat* textureDictionary(const Session& session, const VfsNode& node);

/// A texture dictionary with changes in it.
struct DictionaryImport {
    ByteBuffer data;        ///< The changed file.
    int replaced = 0;
    int added = 0;
    int removed = 0;
    int kept = 0;           ///< Textures that stay as they are.
    QStringList unmatched;  ///< Pictures that match no texture.
    QStringList failed;     ///< "name: reason".
    QStringList notes;      ///< Scaling and conversion remarks.
};

/// The dictionary `node` with texture `index` replaced by `picture`. In a file that
/// can be written anew (TextureDictionaryFormat::canRebuild) the texture gets the
/// picture's size, and a .dds goes in as it is. In others the texture keeps its size,
/// pixel format and mip levels (it is written where it is), so the picture is scaled
/// to fit and converted. Compressing takes a moment: run it on a worker thread.
Result<DictionaryImport> planDictionaryReplace(const Session& session, const VfsNode& node, std::size_t index,
                                               const Picture& picture);

/// The dictionary `node` with every texture that one of `pictures` is named
/// after replaced. The others become new textures if the file can be written
/// anew, and are listed as unmatched if not.
Result<DictionaryImport> planDictionaryImport(const Session& session, const VfsNode& node, const QStringList& pictures);

/// The dictionary `node` with texture `index` called `name`, or without the textures
/// `indices`. Only for files that can be written anew.
Result<DictionaryImport> planDictionaryRename(const Session& session, const VfsNode& node, std::size_t index,
                                              const std::string& name);
Result<DictionaryImport> planDictionaryRemove(const Session& session, const VfsNode& node,
                                              const std::vector<int>& indices);

// ---- Folders ----

/// Pictures and fonts that become textures and fonts of the game in a folder.
struct FolderImport {
    std::vector<ArchiveChange> changes; ///< Their paths start at the folder.
    QStringList replaced;   ///< "logo.png → logo.texture"
    QStringList added;      ///< The same, for files that weren't there.
    QStringList asTheyAre;  ///< Files the user picked that nothing here can be made of.
    int leftOut = 0;        ///< Files in the folders the user picked that have no counterpart here.
    QStringList failed;     ///< "name: reason"
    QStringList notes;
};

/// What `paths` (files, or folders laid out like this one) can be turned into in `folder`, which is one of an archive or on the
/// disk: a picture takes the place of the texture of its name, and a font that of the font. One that has none becomes a new file
/// where others of its kind are, if the user picked it (and not a whole folder). Run it on a worker thread.
FolderImport planFolderImport(const Session& session, const VfsNode& folder, const QStringList& paths, Progress& progress);

} // namespace viewer::app
