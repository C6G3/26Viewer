#include "viewer/core/ContentRegistry.hpp"

#include "viewer/core/Gltf.hpp"
#include "viewer/core/RandomAccessFile.hpp"

#include <algorithm>
#include <ranges>

namespace viewer {

void ContentRegistry::addArchiveFormat(std::shared_ptr<const ArchiveFormat> format)
{
    m_archiveFormats.push_back(std::move(format));
}

void ContentRegistry::addImageDecoder(std::shared_ptr<const ImageDecoder> decoder)
{
    m_imageDecoders.push_back(std::move(decoder));
}

void ContentRegistry::addStructureParser(std::shared_ptr<const StructureParser> parser)
{
    m_structureParsers.push_back(std::move(parser));
}

void ContentRegistry::addMeshDecoder(std::shared_ptr<const MeshDecoder> decoder)
{
    m_meshDecoders.push_back(std::move(decoder));
}

void ContentRegistry::addSkeletonDecoder(std::shared_ptr<const SkeletonDecoder> decoder)
{
    m_skeletonDecoders.push_back(std::move(decoder));
}

void ContentRegistry::addAnimationDecoder(std::shared_ptr<const AnimationDecoder> decoder)
{
    m_animationDecoders.push_back(std::move(decoder));
}

void ContentRegistry::addFontDecoder(std::shared_ptr<const FontDecoder> decoder)
{
    m_fontDecoders.push_back(std::move(decoder));
}

void ContentRegistry::addSheetFontFormat(std::shared_ptr<const SheetFontFormat> format)
{
    m_sheetFontFormats.push_back(std::move(format));
}

void ContentRegistry::addDrawingDecoder(std::shared_ptr<const DrawingDecoder> decoder)
{
    m_drawingDecoders.push_back(std::move(decoder));
}

void ContentRegistry::addHashTool(std::shared_ptr<const HashTool> tool)
{
    m_hashTool = std::move(tool); // one per game: the active game's
}

void ContentRegistry::addListKeeper(std::shared_ptr<const ListKeeper> keeper)
{
    m_listKeepers.push_back(std::move(keeper));
}

void ContentRegistry::addSoundPlayers(std::shared_ptr<const SoundPlayers> players)
{
    m_soundPlayers.push_back(std::move(players));
}

std::vector<std::filesystem::path> ContentRegistry::keepLists(std::span<const std::filesystem::path> files, std::vector<std::string>& warnings) const
{
    std::vector<std::filesystem::path> changed;
    for (const auto& keeper : m_listKeepers) {
        auto lists = keeper->keepUp(files);
        if (lists)
            changed.append_range(std::move(*lists));
        else
            warnings.push_back(lists.error().message);
    }
    return changed;
}

void ContentRegistry::addSoundBankFormat(std::shared_ptr<const SoundBankFormat> format)
{
    m_soundBankFormats.push_back(std::move(format));
}

void ContentRegistry::addDecompiler(std::shared_ptr<const TextDecompiler> decompiler)
{
    m_decompilers.push_back(std::move(decompiler));
}

const TextDecompiler* ContentRegistry::findDecompiler(std::string_view extension, ByteSpan data) const
{
    for (const auto& d : m_decompilers | std::views::reverse)
        if (d->canDecompile(extension, data))
            return d.get();
    return nullptr;
}

void ContentRegistry::addTextureDictionary(std::shared_ptr<const TextureDictionaryFormat> format)
{
    m_textureDictionaries.push_back(std::move(format));
}

const TextureDictionaryFormat* ContentRegistry::findTextureDictionary(std::string_view extension, ByteSpan data) const
{
    for (const auto& f : m_textureDictionaries | std::views::reverse)
        if (f->canRead(extension, data))
            return f.get();
    return nullptr;
}

void ContentRegistry::forgetGameFiles() const
{
    for (const auto& d : m_meshDecoders)
        d->forgetGameFiles();
}

const ArchiveFormat* ContentRegistry::findArchiveFormat(const std::filesystem::path& path) const
{
    const auto ext = extensionOf(path);
    ByteBuffer header;
    bool headerLoaded = false;
    for (const auto& format : m_archiveFormats | std::views::reverse) {
        if (!std::ranges::contains(format->extensions(), ext))
            continue;
        if (!headerLoaded) {
            auto bytes = readFile(path, 4096);
            if (!bytes)
                return nullptr;
            header = std::move(*bytes);
            headerLoaded = true;
        }
        if (format->probe(header, path))
            return format.get();
    }
    return nullptr;
}

const ImageDecoder* ContentRegistry::findImageDecoder(std::string_view extension, ByteSpan data) const
{
    for (const auto& d : m_imageDecoders | std::views::reverse)
        if (d->canDecode(extension, data))
            return d.get();
    return nullptr;
}

const StructureParser* ContentRegistry::findStructureParser(std::string_view extension, ByteSpan data) const
{
    for (const auto& p : m_structureParsers | std::views::reverse)
        if (p->canParse(extension, data))
            return p.get();
    return nullptr;
}

const MeshDecoder* ContentRegistry::findMeshDecoder(std::string_view extension, ByteSpan data) const
{
    for (const auto& d : m_meshDecoders | std::views::reverse)
        if (d->canDecode(extension, data))
            return d.get();
    return nullptr;
}

const SkeletonDecoder* ContentRegistry::findSkeletonDecoder(std::string_view extension, ByteSpan data) const
{
    for (const auto& d : m_skeletonDecoders | std::views::reverse)
        if (d->canDecode(extension, data))
            return d.get();
    return nullptr;
}

const AnimationDecoder* ContentRegistry::findAnimationDecoder(std::string_view extension, ByteSpan data) const
{
    for (const auto& d : m_animationDecoders | std::views::reverse)
        if (d->canDecode(extension, data))
            return d.get();
    return nullptr;
}

const FontDecoder* ContentRegistry::findFontDecoder(std::string_view extension, ByteSpan data) const
{
    for (const auto& d : m_fontDecoders | std::views::reverse)
        if (d->canDecode(extension, data))
            return d.get();
    return nullptr;
}

const SheetFontFormat* ContentRegistry::findSheetFontFormat(std::string_view extension, ByteSpan table) const
{
    for (const auto& f : m_sheetFontFormats | std::views::reverse)
        if (f->canRead(extension, table))
            return f.get();
    return nullptr;
}

const DrawingDecoder* ContentRegistry::findDrawingDecoder(std::string_view extension, ByteSpan data) const
{
    for (const auto& d : m_drawingDecoders | std::views::reverse)
        if (d->canDecode(extension, data))
            return d.get();
    return nullptr;
}

const SoundBankFormat* ContentRegistry::findSoundBankFormat(std::string_view extension, ByteSpan header) const
{
    for (const auto& f : m_soundBankFormats | std::views::reverse)
        if (f->canOpen(extension, header))
            return f.get();
    return nullptr;
}

namespace {

class DdsDecoder final : public ImageDecoder {
public:
    std::string_view name() const noexcept override { return "DirectDraw Surface"; }
    bool canDecode(std::string_view, ByteSpan data) const override
    {
        return data.size() >= 4 && loadScalar<std::uint32_t>(data, 0) == 0x20534444; // "DDS "
    }
    Result<Image> decode(ByteSpan data) const override { return image::decodeDds(data); }
    Result<image::Surfaces> surfaces(ByteSpan data) const override { return image::readDds(data); }
    bool canRebuild() const noexcept override { return true; }
    std::vector<image::PixelFormat> importFormats(ByteSpan data) const override
    {
        using image::PixelFormat;
        std::vector<PixelFormat> formats{PixelFormat::BC1, PixelFormat::BC2, PixelFormat::BC3, PixelFormat::A8R8G8B8};
        if (auto s = image::readDds(data); s && image::canEncode(s->format) && !std::ranges::contains(formats, s->format))
            formats.push_back(s->format);
        return formats;
    }
    Result<ByteBuffer> rebuild(ByteSpan, const image::Surfaces& surfaces) const override
    {
        return image::writeDds(surfaces);
    }
};

class GlbDecoder final : public MeshDecoder {
public:
    std::string_view name() const noexcept override { return "glTF model"; }
    bool canDecode(std::string_view, ByteSpan data) const override
    {
        return data.size() >= 4 && loadScalar<std::uint32_t>(data, 0) == 0x46546C67; // "glTF"
    }
    Result<Mesh> decode(ByteSpan data) const override { return mesh::fromGlb(data); }
};

/// The .png and .jpg pictures in a .glb file. Another one takes the size of the old one.
class GlbPictures final : public TextureDictionaryFormat {
public:
    std::string_view name() const noexcept override { return "glTF model"; }
    bool canRead(std::string_view, ByteSpan data) const override
    {
        return data.size() >= 4 && loadScalar<std::uint32_t>(data, 0) == 0x46546C67;
    }
    Result<std::vector<DictionaryTexture>> list(ByteSpan data) const override
    {
        const auto pictures = readable(data);
        if (!pictures)
            return std::unexpected(pictures.error());
        std::vector<DictionaryTexture> out;
        for (const Picture& p : *pictures)
            out.push_back({p.name, image::PixelFormat::A8B8G8R8, p.size.width, p.size.height, 1});
        return out;
    }
    Result<image::Surfaces> surfaces(ByteSpan data, std::size_t index) const override
    {
        const auto picture = at(data, index);
        return picture ? image::pictureSurfaces(picture->file) : std::unexpected(picture.error());
    }
    std::vector<Result<image::Surfaces>> allSurfaces(ByteSpan data) const override
    {
        std::vector<Result<image::Surfaces>> out;
        if (const auto pictures = readable(data))
            for (const Picture& p : *pictures)
                out.push_back(image::pictureSurfaces(p.file));
        return out;
    }
    Result<ByteBuffer> replace(ByteSpan data, std::size_t index, const image::Surfaces& surfaces) const override
    {
        const auto picture = at(data, index);
        if (!picture)
            return std::unexpected(picture.error());
        const auto image = image::decodeLevel(surfaces, 0, 0);
        const auto file = image ? image::encodePng(*image) : Result<ByteBuffer>(std::unexpected(image.error()));
        return file ? mesh::replaceGlbPicture(data, picture->place, *file) : std::unexpected(file.error());
    }

private:
    struct Picture {
        std::string name;
        ByteBuffer file;
        image::PictureSize size;
        std::size_t place; ///< Among all in the file; other kinds of pictures are left out here.
    };
    static Result<std::vector<Picture>> readable(ByteSpan data)
    {
        auto pictures = mesh::glbPictures(data);
        if (!pictures)
            return std::unexpected(pictures.error());
        std::vector<Picture> out;
        for (std::size_t i = 0; i < pictures->size(); ++i)
            if (const auto size = image::pictureSize((*pictures)[i].file))
                out.push_back({std::move((*pictures)[i].name), std::move((*pictures)[i].file), *size, i});
        return out;
    }
    static Result<Picture> at(ByteSpan data, std::size_t index)
    {
        auto pictures = readable(data);
        if (!pictures)
            return std::unexpected(pictures.error());
        if (index >= pictures->size())
            return fail(ErrorCode::NotFound, "no picture #{} in this model ({} pictures)", index + 1, pictures->size());
        return std::move((*pictures)[index]);
    }
};

} // namespace

void registerBuiltinContent(ContentRegistry& registry)
{
    auto& t = registry.fileTypes();
    t.add({"dds", "DirectDraw Surface texture", FileCategory::Texture});
    t.add({"png", "PNG image", FileCategory::Texture});
    t.add({"jpg", "JPEG image", FileCategory::Texture});
    t.add({"tga", "Targa image", FileCategory::Texture});
    t.add({"bmp", "Bitmap image", FileCategory::Texture});
    for (const char* ext : {"txt", "ini", "cfg", "csv", "tsv", "xml", "json", "lua", "log", "html", "htm", "md",
                            "yaml", "yml", "toml", "bms", "fx", "fxh", "hlsl", "glsl", "bat", "cmd"})
        t.add({ext, "Text document (." + std::string(ext) + ")", FileCategory::Text});
    t.add({"glb", "glTF model", FileCategory::Model});
    t.add({"ttf", "TrueType font", FileCategory::Font});
    t.add({"otf", "OpenType font", FileCategory::Font});
    t.add({"ttc", "Font collection", FileCategory::Font});
    t.add({"otc", "Font collection", FileCategory::Font});
    t.add({"woff", "Web font", FileCategory::Font});
    t.add({"woff2", "Web font", FileCategory::Font});
    t.add({"pfb", "PostScript font", FileCategory::Font});
    t.add({"bik", "Bink video", FileCategory::Video});
    t.add({"bk2", "Bink 2 video", FileCategory::Video});
    t.add({"wav", "Wave audio", FileCategory::Audio});
    t.add({"mp3", "MP3 audio", FileCategory::Audio});
    t.add({"flac", "FLAC audio", FileCategory::Audio});
    t.add({"m4a", "MPEG-4 audio", FileCategory::Audio});
    t.add({"ogg", "Ogg Vorbis audio", FileCategory::Audio});
    t.add({"xwm", "xWMA audio", FileCategory::Audio});
    t.add({"exe", "Application", FileCategory::Executable});
    t.add({"dll", "Dynamic library", FileCategory::Executable});
    t.add({"asi", "ASI plugin", FileCategory::Executable});
    t.add({"zip", "ZIP archive", FileCategory::Archive});

    registry.addImageDecoder(std::make_shared<DdsDecoder>());
    registry.addMeshDecoder(std::make_shared<GlbDecoder>());
    registry.addTextureDictionary(std::make_shared<GlbPictures>());
    registry.addSoundBankFormat(audio::wavFormat());
    registry.addFontDecoder(std::make_shared<fonts::OutlineFontDecoder>());
}

bool looksLikeText(ByteSpan data) noexcept
{
    if (data.empty())
        return false;
    // UTF-16 / UTF-8 byte order marks.
    if (data.size() >= 2) {
        const auto b0 = std::to_integer<unsigned>(data[0]);
        const auto b1 = std::to_integer<unsigned>(data[1]);
        if ((b0 == 0xFF && b1 == 0xFE) || (b0 == 0xFE && b1 == 0xFF))
            return true;
        if (data.size() >= 3 && b0 == 0xEF && b1 == 0xBB && std::to_integer<unsigned>(data[2]) == 0xBF)
            return true;
    }
    const std::size_t n = std::min<std::size_t>(data.size(), 4096);
    std::size_t suspicious = 0;
    for (std::size_t i = 0; i < n; ++i) {
        const auto c = std::to_integer<unsigned>(data[i]);
        if (c == 0)
            return false;
        if (c < 0x20 && c != '\n' && c != '\r' && c != '\t' && c != '\f')
            ++suspicious;
    }
    return suspicious * 100 < n; // allow < 1% stray control bytes
}

} // namespace viewer
