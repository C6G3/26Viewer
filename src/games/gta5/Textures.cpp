#include "Textures.hpp"

#include "Names.hpp"
#include "ResourceBuilder.hpp"

#include "viewer/core/FileTypes.hpp"

#include <algorithm>
#include <map>

namespace viewer::games::gta5 {

namespace {

constexpr std::uint32_t kLegacyVersion = 13; // of a .ytd
constexpr std::size_t kDictionary = 0x40;
constexpr std::size_t kTexture = 0x90;

namespace dictionary {
constexpr std::size_t kHashes = 0x20;
constexpr std::size_t kTextures = 0x30;
} // namespace dictionary

namespace texture {
constexpr std::size_t kName = 0x28;
constexpr std::size_t kWidth = 0x50;
constexpr std::size_t kHeight = 0x52;
constexpr std::size_t kDepth = 0x54;
constexpr std::size_t kStride = 0x56;
constexpr std::size_t kFormat = 0x58;
constexpr std::size_t kLevels = 0x5D;
constexpr std::size_t kPixels = 0x70;
} // namespace texture

/// Bytes of one row (compressed formats: a quarter of a row of blocks), as the game counts them.
std::uint32_t strideOf(image::PixelFormat format, std::uint32_t width) noexcept
{
    switch (format) {
    case image::PixelFormat::BC1:
    case image::PixelFormat::BC4: return width / 2;
    case image::PixelFormat::BC2:
    case image::PixelFormat::BC3:
    case image::PixelFormat::BC5:
    case image::PixelFormat::BC7:
    case image::PixelFormat::L8:
    case image::PixelFormat::A8: return width;
    case image::PixelFormat::A1R5G5B5: return width * 2;
    default: return width * 4;
    }
}

/// How many bytes `levels` take: the game quarters the size from level to level, whatever the format.
std::size_t storedSize(std::uint32_t stride, std::uint32_t height, std::uint32_t levels) noexcept
{
    std::size_t total = 0;
    std::size_t level = std::size_t{stride} * height;
    for (std::uint32_t i = 0; i < levels; ++i, level /= 4)
        total += level;
    return total;
}

/// The first levels, as long as they have the size their format needs.
std::uint32_t wholeLevels(image::PixelFormat format, std::uint32_t width, std::uint32_t height, std::uint32_t levels)
{
    const std::uint32_t stride = strideOf(format, width);
    std::uint32_t count = 0;
    while (count < levels && image::chainSize(format, width, height, count + 1) == storedSize(stride, height, count + 1))
        ++count;
    return std::max(count, 1u);
}

bool canStore(image::PixelFormat format) noexcept
{
    using enum image::PixelFormat;
    return format == BC1 || format == BC2 || format == BC3 || format == BC4 || format == BC5 || format == BC7
           || format == A8R8G8B8 || format == X8R8G8B8 || format == A8B8G8R8 || format == A1R5G5B5 || format == L8
           || format == A8;
}

/// What the game keeps of a texture: whole levels only, the smallest at least 4 pixels wide and high.
Result<image::Surfaces> forGame(image::Surfaces surfaces, const std::string& name)
{
    if (!canStore(surfaces.format))
        return fail(ErrorCode::Unsupported, "'{}': the game has no textures of the format {}", name,
                    image::pixelFormatName(surfaces.format));
    if (surfaces.layers != 1)
        return fail(ErrorCode::Unsupported, "'{}' has {} layers; only plain pictures can be stored", name,
                    surfaces.layers);
    if (image::isCompressed(surfaces.format) && (surfaces.width % 4 != 0 || surfaces.height % 4 != 0))
        return fail(ErrorCode::Unsupported, "'{}' is {}x{}: compressed pictures need sides that are multiples of 4",
                    name, surfaces.width, surfaces.height);
    std::uint32_t levels = std::min(surfaces.mipCount, wholeLevels(surfaces.format, surfaces.width, surfaces.height, 14));
    while (levels > 1 && std::min(surfaces.width, surfaces.height) >> (levels - 1) < 4)
        --levels;
    const std::size_t size = image::chainSize(surfaces.format, surfaces.width, surfaces.height, levels);
    if (surfaces.data.size() < size)
        return fail(ErrorCode::OutOfBounds, "'{}' has {} bytes of pixels, {} needed", name, surfaces.data.size(), size);
    surfaces.mipCount = levels;
    surfaces.data.resize(size);
    return surfaces;
}

void describeTexture(std::span<std::byte> record, const image::Surfaces& s)
{
    storeScalar(record, texture::kWidth, static_cast<std::uint16_t>(s.width));
    storeScalar(record, texture::kHeight, static_cast<std::uint16_t>(s.height));
    storeScalar(record, texture::kDepth, std::uint16_t{1});
    storeScalar(record, texture::kStride, static_cast<std::uint16_t>(strideOf(s.format, s.width)));
    storeScalar(record, texture::kFormat, image::toD3DFormat(s.format));
    record[texture::kLevels] = static_cast<std::byte>(s.mipCount);
}

/// `templates`: the records of the original's textures, by name; a new texture takes over its namesake's
/// settings we don't know the meaning of.
Result<ByteBuffer> build(std::span<const NamedTexture> textures, ByteSpan root,
                         const std::map<std::string, ByteBuffer>& templates)
{
    // The game looks textures up by their hash, so they are sorted by it.
    std::map<std::uint32_t, const NamedTexture*> byHash;
    for (const NamedTexture& t : textures) {
        if (t.name.empty())
            return fail(ErrorCode::InvalidFormat, "a texture needs a name");
        if (!byHash.emplace(joaat(t.name), &t).second)
            return fail(ErrorCode::InvalidFormat, "'{}' is there twice", t.name);
    }
    if (byHash.size() > 0xFFFF)
        return fail(ErrorCode::Unsupported, "too many textures for one file");
    const auto count = static_cast<std::uint16_t>(byHash.size());

    ResourceBuilder builder;
    ByteBuffer head(kDictionary);
    std::ranges::copy(root.first(std::min(root.size(), kDictionary)), head.begin());
    storeScalar(std::span(head), 0x04, std::uint32_t{1});
    storeScalar(std::span(head), 0x18, std::uint32_t{1});
    for (const std::size_t list : {dictionary::kHashes, dictionary::kTextures}) {
        storeScalar(std::span(head), list, std::uint64_t{0});
        storeScalar(std::span(head), list + 8, count);
        storeScalar(std::span(head), list + 10, count);
    }
    const auto dictionaryBlock = builder.addSystem(std::move(head));
    if (count != 0) {
        const auto hashes = builder.addSystem(ByteBuffer(4 * std::size_t{count}));
        const auto pointers = builder.addSystem(ByteBuffer(8 * std::size_t{count}));
        builder.point(dictionaryBlock, dictionary::kHashes, hashes);
        builder.point(dictionaryBlock, dictionary::kTextures, pointers);
        std::size_t i = 0;
        for (const auto& [hash, named] : byHash) {
            auto surfaces = forGame(named->surfaces, named->name);
            if (!surfaces)
                return std::unexpected(surfaces.error());
            const auto known = templates.find(toLower(named->name));
            ByteBuffer record(kTexture);
            if (known != templates.end()) {
                record = known->second;
            } else {
                storeScalar(std::span(record), 0x04, std::uint32_t{1});
                storeScalar(std::span(record), 0x30, std::uint16_t{1});
                storeScalar(std::span(record), 0x32, std::uint16_t{0x80});
            }
            describeTexture(record, *surfaces);
            const auto block = builder.addSystem(std::move(record));
            builder.point(block, texture::kName, builder.addText(named->name));
            builder.point(block, texture::kPixels, builder.addGraphics(std::move(surfaces->data)));
            builder.point(pointers, 8 * i, block);
            storeScalar(std::span(builder.data(hashes)), 4 * i, hash);
            ++i;
        }
    }
    return builder.build(kLegacyVersion);
}

/// The file's textures in one list.
Result<std::pair<Resource, std::vector<TextureRecord>>> openTextures(ByteSpan data)
{
    auto resource = Resource::open(data);
    if (!resource)
        return std::unexpected(resource.error());
    std::vector<TextureRecord> textures;
    for (const std::size_t at : textureDictionaries(*resource, {}))
        textures.append_range(readTextures(*resource, at));
    return std::pair(std::move(*resource), std::move(textures));
}

} // namespace

std::vector<TextureRecord> readTextures(const Resource& resource, std::size_t at)
{
    std::vector<TextureRecord> out;
    for (const std::size_t record : resource.pointerList(at + dictionary::kTextures)) {
        if (!resource.inside(record, kTexture))
            continue;
        TextureRecord t;
        t.at = record;
        t.name = resource.text(resource.follow(record + texture::kName));
        t.width = resource.get<std::uint16_t>(record + texture::kWidth);
        t.height = resource.get<std::uint16_t>(record + texture::kHeight);
        t.formatCode = resource.get<std::uint32_t>(record + texture::kFormat);
        t.format = image::fromD3DFormat(t.formatCode);
        t.levels = std::max<std::uint32_t>(1, resource.get<std::uint8_t>(record + texture::kLevels));
        t.pixels = resource.follow(record + texture::kPixels);
        t.size = storedSize(resource.get<std::uint16_t>(record + texture::kStride), t.height, t.levels);
        t.usable = t.format ? wholeLevels(*t.format, t.width, t.height, t.levels) : 1;
        out.push_back(std::move(t));
    }
    return out;
}

std::vector<std::size_t> textureDictionaries(const Resource& resource, std::string_view)
{
    // The version tells the kinds of files apart.
    const auto ofModel = [&](std::size_t drawable, std::vector<std::size_t>& out) {
        const std::size_t shaders = resource.follow(drawable + 0x10);
        if (const std::size_t at = resource.follow(shaders + 8); resource.inside(at, kDictionary)
                                                                 && std::ranges::find(out, at) == out.end())
            out.push_back(at);
    };
    std::vector<std::size_t> out;
    switch (resource.version()) {
    case 13: // .ytd
        out.push_back(0);
        break;
    case 162: // .yft: the model, and those it can have beside it
        ofModel(resource.follow(0x30), out);
        if (const std::size_t list = resource.follow(0x38); list != Resource::kNowhere)
            for (std::size_t i = 0; i < std::min<std::size_t>(resource.get<std::uint32_t>(0x48), 64); ++i)
                ofModel(resource.follow(list + 8 * i), out);
        break;
    case 165: // .ydr, .ydd: a dictionary has a list of models at +0x30, a model its shaders at +0x10
        if (resource.follow(0x10) != Resource::kNowhere || resource.follow(0x30) == Resource::kNowhere) {
            ofModel(0, out);
        } else {
            for (const std::size_t drawable : resource.pointerList(0x30))
                ofModel(drawable, out);
        }
        break;
    case 68: // .ypt
        if (const std::size_t at = resource.follow(0x20); resource.inside(at, kDictionary))
            out.push_back(at);
        break;
    default: break;
    }
    return out;
}

Result<image::Surfaces> textureSurfaces(const Resource& resource, const TextureRecord& t)
{
    if (!t.format)
        return fail(ErrorCode::Unsupported, "'{}' has the unknown pixel format 0x{:X}", t.name, t.formatCode);
    const std::size_t size = image::chainSize(*t.format, t.width, t.height, t.usable);
    const ByteSpan pixels = resource.bytes(t.pixels, size);
    if (pixels.empty())
        return fail(ErrorCode::OutOfBounds, "the pixels of '{}' aren't in the file", t.name);
    return image::Surfaces{*t.format, t.width, t.height, t.usable, 1, ByteBuffer(pixels.begin(), pixels.end())};
}

bool TextureFile::canRead(std::string_view extension, ByteSpan data) const
{
    if (!ResourceHeader::startsLikeOne(data))
        return false;
    return extension == "ytd" || extension == "ydr" || extension == "ydd" || extension == "yft" || extension == "ypt";
}

Result<std::vector<DictionaryTexture>> TextureFile::list(ByteSpan data) const
{
    const auto file = openTextures(data);
    if (!file)
        return std::unexpected(file.error());
    std::vector<DictionaryTexture> out;
    for (const TextureRecord& t : file->second)
        out.push_back({t.name, t.format.value_or(image::PixelFormat::A8R8G8B8), t.width, t.height, t.usable});
    return out;
}

Result<image::Surfaces> TextureFile::surfaces(ByteSpan data, std::size_t index) const
{
    const auto file = openTextures(data);
    if (!file)
        return std::unexpected(file.error());
    if (index >= file->second.size())
        return fail(ErrorCode::NotFound, "no texture #{} in this file ({} textures)", index + 1, file->second.size());
    return textureSurfaces(file->first, file->second[index]);
}

std::vector<Result<image::Surfaces>> TextureFile::allSurfaces(ByteSpan data) const
{
    std::vector<Result<image::Surfaces>> out;
    if (const auto file = openTextures(data))
        for (const TextureRecord& texture : file->second)
            out.push_back(textureSurfaces(file->first, texture));
    return out;
}

Result<ByteBuffer> TextureFile::replace(ByteSpan data, std::size_t index, const image::Surfaces& s) const
{
    auto file = openTextures(data);
    if (!file)
        return std::unexpected(file.error());
    auto& [resource, textures] = *file;
    if (index >= textures.size())
        return fail(ErrorCode::NotFound, "no texture #{} in this file ({} textures)", index + 1, textures.size());
    const TextureRecord& t = textures[index];
    if (s.format != t.format || s.width != t.width || s.height != t.height || s.mipCount != t.usable) {
        if (canRebuild(data)) {
            std::vector<NamedTexture> all;
            for (std::size_t i = 0; i < textures.size(); ++i) {
                auto surfaces = i == index ? Result<image::Surfaces>(s) : textureSurfaces(resource, textures[i]);
                if (!surfaces)
                    return std::unexpected(surfaces.error());
                all.push_back({textures[i].name, std::move(*surfaces)});
            }
            return rebuild(data, all);
        }
        return fail(ErrorCode::InvalidFormat, "'{}' must stay {}x{} {} with {} level(s): it is inside a model", t.name,
                    t.width, t.height, t.format ? image::pixelFormatName(*t.format) : "?", t.usable);
    }
    std::ranges::copy(s.data, resource.edit().begin() + static_cast<std::ptrdiff_t>(t.pixels));
    return resource.pack();
}

bool TextureFile::canRebuild(ByteSpan data) const
{
    const auto header = ResourceHeader::read(data);
    return header && header->version == kLegacyVersion;
}

Result<ByteBuffer> TextureFile::rebuild(ByteSpan original, std::span<const NamedTexture> textures) const
{
    if (original.empty())
        return makeTextureDictionary(textures);
    if (!canRebuild(original))
        return fail(ErrorCode::Unsupported, "only .ytd files can be written anew");
    const auto file = openTextures(original);
    if (!file)
        return std::unexpected(file.error());
    std::map<std::string, ByteBuffer> templates;
    for (const TextureRecord& t : file->second) {
        const ByteSpan record = file->first.bytes(t.at, kTexture);
        templates.emplace(toLower(t.name), ByteBuffer(record.begin(), record.end()));
    }
    return build(textures, file->first.bytes(0, kDictionary), templates);
}

Result<ByteBuffer> makeTextureDictionary(std::span<const NamedTexture> textures)
{
    return build(textures, {}, {});
}

} // namespace viewer::games::gta5
