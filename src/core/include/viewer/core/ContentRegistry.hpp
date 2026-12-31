#pragma once

#include "viewer/core/Animation.hpp"
#include "viewer/core/Drawing.hpp"
#include "viewer/core/Font.hpp"
#include "viewer/core/Archive.hpp"
#include "viewer/core/Audio.hpp"
#include "viewer/core/FileTypes.hpp"
#include "viewer/core/Image.hpp"
#include "viewer/core/Mesh.hpp"
#include "viewer/core/SoundPlayers.hpp"
#include "viewer/core/Text.hpp"

#include <filesystem>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace viewer {

/// A node in a parsed file layout, shown in the "Structure" tab.
struct StructureNode {
    std::string label;          ///< "Texture", "Header", "MdlDat"...
    std::string detail;         ///< Free text summary.
    std::uint64_t offset = 0;   ///< Byte offset of the node within the file.
    std::uint64_t size = 0;
    std::vector<StructureNode> children;
};

/// Converts a file's bytes into an Image (textures, DDS, game-specific images).
class ImageDecoder {
public:
    virtual ~ImageDecoder() = default;
    [[nodiscard]] virtual std::string_view name() const noexcept = 0;
    [[nodiscard]] virtual bool canDecode(std::string_view extension, ByteSpan data) const = 0;
    [[nodiscard]] virtual Result<Image> decode(ByteSpan data) const = 0;

    /// The stored pixels, unconverted (used to export a lossless .dds).
    [[nodiscard]] virtual Result<image::Surfaces> surfaces(ByteSpan data) const
    {
        (void)data;
        return std::unexpected(Error{ErrorCode::Unsupported, "this texture's pixels can't be read directly"});
    }
    /// Whether rebuild() is supported (pictures can be imported into this type).
    [[nodiscard]] virtual bool canRebuild() const noexcept { return false; }
    /// Pixel formats a picture imported into this texture can be stored in
    /// (the game's choices). Empty: importing isn't supported.
    [[nodiscard]] virtual std::vector<image::PixelFormat> importFormats(ByteSpan data) const
    {
        (void)data;
        return {};
    }
    /// A copy of the texture file `original` holding `surfaces` instead of its
    /// pixels; everything else in the file stays as it was.
    [[nodiscard]] virtual Result<ByteBuffer> rebuild(ByteSpan original, const image::Surfaces& surfaces) const
    {
        (void)original;
        (void)surfaces;
        return std::unexpected(Error{ErrorCode::Unsupported, "this texture format can't be written yet"});
    }
};

/// One texture inside a texture dictionary.
struct DictionaryTexture {
    std::string name;
    image::PixelFormat format = image::PixelFormat::BC1;
    std::uint32_t width = 0;   ///< Most detailed level.
    std::uint32_t height = 0;
    std::uint32_t mipCount = 1;
};

/// A texture with its name, to be put into a dictionary.
struct NamedTexture {
    std::string name;
    image::Surfaces surfaces;
};

/// A file holding several textures — a "texture dictionary" (Blur keeps a
/// model's textures inside the model). Handled like a sound bank: list them,
/// read one's pixels, and write a copy of the file with some replaced.
class TextureDictionaryFormat {
public:
    virtual ~TextureDictionaryFormat() = default;
    [[nodiscard]] virtual std::string_view name() const noexcept = 0;
    [[nodiscard]] virtual bool canRead(std::string_view extension, ByteSpan data) const = 0;
    [[nodiscard]] virtual Result<std::vector<DictionaryTexture>> list(ByteSpan data) const = 0;
    /// Texture `index`'s stored pixels, unconverted (every mip level kept).
    [[nodiscard]] virtual Result<image::Surfaces> surfaces(ByteSpan data, std::size_t index) const = 0;
    /// The pixels of all textures of list(), for when all are needed: files that are compressed as a whole
    /// are then unpacked only once.
    [[nodiscard]] virtual std::vector<Result<image::Surfaces>> allSurfaces(ByteSpan data) const
    {
        std::vector<Result<image::Surfaces>> out;
        if (const auto textures = list(data))
            for (std::size_t i = 0; i < textures->size(); ++i)
                out.push_back(surfaces(data, i));
        return out;
    }
    /// A copy of `data` with texture `index` holding `surfaces`, which must have
    /// the texture's own size, pixel format and mip count (everything else in
    /// the file stays byte for byte as it was).
    [[nodiscard]] virtual Result<ByteBuffer> replace(ByteSpan data, std::size_t index,
                                                     const image::Surfaces& surfaces) const = 0;

    /// True if this file can be written anew: textures may then change their size and
    /// format, and be added, renamed or removed.
    [[nodiscard]] virtual bool canRebuild(ByteSpan data) const
    {
        (void)data;
        return false;
    }
    /// A file like `original` that holds `textures` instead of its own; without an original, a new one.
    [[nodiscard]] virtual Result<ByteBuffer> rebuild(ByteSpan original, std::span<const NamedTexture> textures) const
    {
        (void)original;
        (void)textures;
        return std::unexpected(Error{ErrorCode::Unsupported, "this texture file can't be written anew"});
    }
};

/// Breaks a file into a tree of labelled regions (chunk formats, headers...).
class StructureParser {
public:
    virtual ~StructureParser() = default;
    [[nodiscard]] virtual std::string_view name() const noexcept = 0;
    [[nodiscard]] virtual bool canParse(std::string_view extension, ByteSpan data) const = 0;
    [[nodiscard]] virtual Result<StructureNode> parse(ByteSpan data) const = 0;
};

/// Turns a binary file into readable text ("decompiles" it): shown read-only
/// in the text view and written as .txt by Export.
class TextDecompiler {
public:
    virtual ~TextDecompiler() = default;
    [[nodiscard]] virtual std::string_view name() const noexcept = 0;
    [[nodiscard]] virtual bool canDecompile(std::string_view extension, ByteSpan data) const = 0;
    [[nodiscard]] virtual Result<std::string> decompile(ByteSpan data) const = 0;
    /// The same, looking up names in the files around it where it can.
    [[nodiscard]] virtual Result<std::string> decompileWith(ByteSpan data, const DecompileContext& context) const
    {
        (void)context;
        return decompile(data);
    }
    /// True if an edited copy of the text can be written back (recompile()).
    [[nodiscard]] virtual bool canRecompile() const noexcept { return false; }
    /// `original` with the values changed in `text` — an edited copy of what
    /// decompileWith(original, context) gave — written in. Errors name the
    /// line ("line 12: …").
    [[nodiscard]] virtual Result<ByteBuffer> recompile(ByteSpan original, std::string_view text,
                                                       const DecompileContext& context) const
    {
        (void)original;
        (void)text;
        (void)context;
        return fail(ErrorCode::Unsupported, "{} can't be edited", name());
    }
    /// What may be changed in the text, shown above it while editing.
    [[nodiscard]] virtual std::string_view editHint() const noexcept
    {
        return "Change the values only. Field names, brackets and list lengths must stay the same.";
    }
    /// Colour coding for the text.
    [[nodiscard]] virtual TextSyntax syntax() const noexcept { return TextSyntax::Plain; }
};

/// One answer of a hash tool: what a name hashes to, or what a number stands for.
struct HashMatch {
    std::string kind;  ///< "Text", "Archive path"
    std::string value; ///< "0x020ba8de", or a name
    std::string note;  ///< More about it ("\"Silent Running\" in multiplayer.loc")
};

/// A game's names <-> numbers tool (the app's Hashes window): the hashes and
/// ids the game uses for names, and the names behind a number where they can
/// be found (hashes can't be undone, so that's a lookup in the game's files).
class HashTool {
public:
    virtual ~HashTool() = default;
    [[nodiscard]] virtual std::string_view name() const noexcept = 0;
    /// A line or two on what it knows, shown above the answers.
    [[nodiscard]] virtual std::string_view description() const noexcept = 0;
    /// The answers for `query`: a name or text, or a number (0x… or decimal).
    [[nodiscard]] virtual std::vector<HashMatch> lookup(std::string_view query,
                                                        const HashToolContext& context) const = 0;
};

/// Keeps the lists right that a game has of what is in other files: Blur has one of the sound banks that each of its sound
/// graphs needs. In an archive the archive does that itself; this is for files on the disk, those of an unpacked add-on, say.
class ListKeeper {
public:
    virtual ~ListKeeper() = default;
    /// `files` were written, or are gone. Brings the lists that go by them up to date, and says which ones it changed.
    [[nodiscard]] virtual Result<std::vector<std::filesystem::path>> keepUp(std::span<const std::filesystem::path> files) const = 0;
};

/// Everything a session knows how to open, decode and describe.
///
/// Built-in (game-agnostic) handlers are registered first by
/// registerBuiltinContent(); the active game then adds its own. Lookups search
/// newest-first, so a game can override a global handler for its own files.
class ContentRegistry {
public:
    FileTypeRegistry& fileTypes() noexcept { return m_fileTypes; }
    [[nodiscard]] const FileTypeRegistry& fileTypes() const noexcept { return m_fileTypes; }

    void addArchiveFormat(std::shared_ptr<const ArchiveFormat> format);
    void addImageDecoder(std::shared_ptr<const ImageDecoder> decoder);
    void addStructureParser(std::shared_ptr<const StructureParser> parser);
    void addMeshDecoder(std::shared_ptr<const MeshDecoder> decoder);
    void addSoundBankFormat(std::shared_ptr<const SoundBankFormat> format);
    void addDecompiler(std::shared_ptr<const TextDecompiler> decompiler);
    void addTextureDictionary(std::shared_ptr<const TextureDictionaryFormat> format);
    void addSkeletonDecoder(std::shared_ptr<const SkeletonDecoder> decoder);
    void addAnimationDecoder(std::shared_ptr<const AnimationDecoder> decoder);
    void addFontDecoder(std::shared_ptr<const FontDecoder> decoder);
    void addSheetFontFormat(std::shared_ptr<const SheetFontFormat> format);
    void addDrawingDecoder(std::shared_ptr<const DrawingDecoder> decoder);
    void addHashTool(std::shared_ptr<const HashTool> tool);
    void addListKeeper(std::shared_ptr<const ListKeeper> keeper);
    void addSoundPlayers(std::shared_ptr<const SoundPlayers> players);

    /// Finds a format able to open `path` (extension filter, then header probe).
    [[nodiscard]] const ArchiveFormat* findArchiveFormat(const std::filesystem::path& path) const;
    [[nodiscard]] const ImageDecoder* findImageDecoder(std::string_view extension, ByteSpan data) const;
    [[nodiscard]] const StructureParser* findStructureParser(std::string_view extension, ByteSpan data) const;
    [[nodiscard]] const MeshDecoder* findMeshDecoder(std::string_view extension, ByteSpan data) const;
    /// `header`: the first bytes of the file (up to 4 KiB).
    [[nodiscard]] const SoundBankFormat* findSoundBankFormat(std::string_view extension, ByteSpan header) const;
    [[nodiscard]] const TextDecompiler* findDecompiler(std::string_view extension, ByteSpan data) const;
    [[nodiscard]] const TextureDictionaryFormat* findTextureDictionary(std::string_view extension, ByteSpan data) const;
    [[nodiscard]] const SkeletonDecoder* findSkeletonDecoder(std::string_view extension, ByteSpan data) const;
    [[nodiscard]] const AnimationDecoder* findAnimationDecoder(std::string_view extension, ByteSpan data) const;
    [[nodiscard]] const FontDecoder* findFontDecoder(std::string_view extension, ByteSpan data) const;
    [[nodiscard]] const SheetFontFormat* findSheetFontFormat(std::string_view extension, ByteSpan table) const;
    [[nodiscard]] const DrawingDecoder* findDrawingDecoder(std::string_view extension, ByteSpan data) const;

    [[nodiscard]] const auto& archiveFormats() const noexcept { return m_archiveFormats; }
    [[nodiscard]] const auto& textureDictionaries() const noexcept { return m_textureDictionaries; }
    [[nodiscard]] const auto& skeletonDecoders() const noexcept { return m_skeletonDecoders; }
    [[nodiscard]] const auto& animationDecoders() const noexcept { return m_animationDecoders; }
    /// Files of the game have changed: decoders forget what they kept from them.
    void forgetGameFiles() const;

    /// The game's hash tool, or null if it has none.
    [[nodiscard]] const HashTool* hashTool() const noexcept { return m_hashTool.get(); }

    /// `files` on the disk were written, or are gone: the games' lists follow (see ListKeeper). Gives back those that are
    /// different now; what didn't work goes into `warnings`.
    std::vector<std::filesystem::path> keepLists(std::span<const std::filesystem::path> files, std::vector<std::string>& warnings) const;

    /// All that know something about who plays sounds. (With an archive on its own, those of all games are here.)
    [[nodiscard]] const auto& soundPlayers() const noexcept { return m_soundPlayers; }

private:
    FileTypeRegistry m_fileTypes;
    std::vector<std::shared_ptr<const ArchiveFormat>> m_archiveFormats;
    std::vector<std::shared_ptr<const ImageDecoder>> m_imageDecoders;
    std::vector<std::shared_ptr<const StructureParser>> m_structureParsers;
    std::vector<std::shared_ptr<const MeshDecoder>> m_meshDecoders;
    std::vector<std::shared_ptr<const SoundBankFormat>> m_soundBankFormats;
    std::vector<std::shared_ptr<const TextDecompiler>> m_decompilers;
    std::vector<std::shared_ptr<const TextureDictionaryFormat>> m_textureDictionaries;
    std::vector<std::shared_ptr<const SkeletonDecoder>> m_skeletonDecoders;
    std::vector<std::shared_ptr<const AnimationDecoder>> m_animationDecoders;
    std::vector<std::shared_ptr<const FontDecoder>> m_fontDecoders;
    std::vector<std::shared_ptr<const SheetFontFormat>> m_sheetFontFormats;
    std::shared_ptr<const HashTool> m_hashTool;
    std::vector<std::shared_ptr<const DrawingDecoder>> m_drawingDecoders;
    std::vector<std::shared_ptr<const ListKeeper>> m_listKeepers;
    std::vector<std::shared_ptr<const SoundPlayers>> m_soundPlayers;
};

/// Registers handlers shared by all games: common file types, DDS decoding.
void registerBuiltinContent(ContentRegistry& registry);

/// Heuristic: does this look like human-readable text (UTF-8/ASCII/UTF-16 with BOM)?
[[nodiscard]] bool looksLikeText(ByteSpan data) noexcept;

} // namespace viewer
