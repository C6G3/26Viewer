// Blur's UI resource packs (.bpr; little-endian). From Blur.exe's loader
// (0xD531E0: "2RZB" then a version byte; version 3 at 0xD53660):
//
//   "2RZB", u8 version (3), u8 flags (low 4 bits 1: the data is compressed —
//   no pack in the game is), u16 table size, u32 records size, u32 data size,
//   u32 0
//   20     records, chained: each starts with u16 size (to the next; 0 on the
//          last), u16 name (offset into the names), and has its type at +8.
//          Type 1, a texture (28 bytes): u32 data offset, u16 1, u16 ?,
//          u32 data size, u32 0, u16 format, u16 mip levels, u16 width, u16 height
//   20 + records size   names (NUL-terminated)
//   20 + table size     the textures' pixels, at their offsets
//
// Formats: 1 DXT1, 5 DXT5, 6 A8R8G8B8, 7 L8. Compressed (DXT) mip chains stop
// at the last level 4 pixels across, so a texture may hold fewer levels than
// it says. Every pack in the game reads (3 menus/HUD packs and the font atlas).

#include "UiPack.hpp"

#include <algorithm>
#include <cstring>
#include <format>
#include <optional>

namespace viewer::games::blur {

namespace {

constexpr std::size_t kHeader = 20;

struct Texture {
    std::string name;
    std::size_t offset = 0; ///< In the file.
    std::size_t size = 0;
    std::size_t record = 0; ///< Where its record is in the file.
    image::PixelFormat format = image::PixelFormat::BC1;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t mips = 1; ///< Levels actually stored.
    std::uint16_t said = 1; ///< Levels that the record speaks of.
};

std::optional<image::PixelFormat> pixelFormat(std::uint16_t code)
{
    switch (code) {
    case 1: return image::PixelFormat::BC1;
    case 5: return image::PixelFormat::BC3;
    case 6: return image::PixelFormat::A8R8G8B8;
    case 7: return image::PixelFormat::L8;
    default: return std::nullopt;
    }
}

Result<std::vector<Texture>> readPack(ByteSpan d)
{
    if (d.size() < kHeader || std::memcmp(d.data(), "2RZB", 4) != 0)
        return fail(ErrorCode::InvalidFormat, "not a Blur UI pack (no \"2RZB\")");
    const auto version = std::to_integer<std::uint8_t>(d[4]);
    const auto flags = std::to_integer<std::uint8_t>(d[5]);
    if (version != 3)
        return fail(ErrorCode::Unsupported, "UI pack version {} (only 3 is known)", version);
    if ((flags & 0xF) == 1)
        return fail(ErrorCode::Unsupported, "compressed UI packs aren't supported yet");
    const std::size_t table = loadScalar<std::uint16_t>(d, 6);
    const std::size_t records = loadScalar<std::uint32_t>(d, 8);
    const std::size_t names = kHeader + records, data = kHeader + table;
    if (records > table || data > d.size())
        return fail(ErrorCode::InvalidFormat, "UI pack table runs past the end of the file");

    std::vector<Texture> out;
    for (std::size_t p = kHeader;;) {
        if (p + 28 > names)
            return fail(ErrorCode::InvalidFormat, "UI pack record at byte {} runs past the table", p);
        const std::size_t size = loadScalar<std::uint16_t>(d, p);
        if (loadScalar<std::uint16_t>(d, p + 8) == 1) { // a texture
            Texture t;
            t.record = p;
            const std::size_t nameAt = names + loadScalar<std::uint16_t>(d, p + 2);
            for (std::size_t i = nameAt; i < data && d[i] != std::byte{0}; ++i)
                t.name.push_back(static_cast<char>(d[i]));
            t.offset = data + loadScalar<std::uint32_t>(d, p + 4);
            t.size = loadScalar<std::uint32_t>(d, p + 12);
            const auto format = pixelFormat(loadScalar<std::uint16_t>(d, p + 20));
            if (!format)
                return fail(ErrorCode::Unsupported, "texture '{}' has an unknown pixel format {}", t.name,
                            loadScalar<std::uint16_t>(d, p + 20));
            t.format = *format;
            t.said = loadScalar<std::uint16_t>(d, p + 22);
            const std::uint32_t mips = std::max<std::uint16_t>(1, t.said);
            t.width = loadScalar<std::uint16_t>(d, p + 24);
            t.height = loadScalar<std::uint16_t>(d, p + 26);
            if (t.offset > d.size() || t.size > d.size() - t.offset)
                return fail(ErrorCode::InvalidFormat, "texture '{}' runs past the end of the file", t.name);
            // As many levels as the stored bytes hold (compressed chains end at 4 pixels).
            t.mips = 0;
            for (std::uint32_t n = mips; n >= 1 && !t.mips; --n)
                if (image::chainSize(t.format, t.width, t.height, n) == t.size)
                    t.mips = n;
            if (!t.mips)
                return fail(ErrorCode::InvalidFormat, "texture '{}' ({}x{}, {} levels) doesn't fill its {} bytes",
                            t.name, t.width, t.height, mips, t.size);
            out.push_back(std::move(t));
        }
        if (size == 0)
            break;
        p += size;
    }
    return out;
}

} // namespace

bool UiPackTextures::canRead(std::string_view extension, ByteSpan data) const
{
    return extension == "bpr" && data.size() >= 4 && std::memcmp(data.data(), "2RZB", 4) == 0;
}

Result<std::vector<DictionaryTexture>> UiPackTextures::list(ByteSpan data) const
{
    auto pack = readPack(data);
    if (!pack)
        return std::unexpected(pack.error());
    std::vector<DictionaryTexture> out;
    for (const Texture& t : *pack)
        out.push_back({t.name, t.format, t.width, t.height, t.mips});
    return out;
}

Result<image::Surfaces> UiPackTextures::surfaces(ByteSpan data, std::size_t index) const
{
    auto pack = readPack(data);
    if (!pack)
        return std::unexpected(pack.error());
    if (index >= pack->size())
        return fail(ErrorCode::NotFound, "no texture #{} in this pack ({} textures)", index + 1, pack->size());
    const Texture& t = (*pack)[index];
    const auto bytes = data.subspan(t.offset, t.size);
    return image::Surfaces{t.format, t.width, t.height, t.mips, 1, ByteBuffer(bytes.begin(), bytes.end())};
}

Result<ByteBuffer> UiPackTextures::replace(ByteSpan data, std::size_t index, const image::Surfaces& s) const
{
    auto pack = readPack(data);
    if (!pack)
        return std::unexpected(pack.error());
    if (index >= pack->size())
        return fail(ErrorCode::NotFound, "no texture #{} in this pack ({} textures)", index + 1, pack->size());
    const Texture& t = (*pack)[index];
    if (s.format != t.format || s.width != t.width || s.height != t.height || s.mipCount != t.mips
        || s.data.size() != t.size)
        return fail(ErrorCode::InvalidFormat, "'{}' must stay {}x{} {} with {} level(s)", t.name, t.width, t.height,
                    image::pixelFormatName(t.format), t.mips);
    ByteBuffer out(data.begin(), data.end());
    std::copy(s.data.begin(), s.data.end(), out.begin() + static_cast<std::ptrdiff_t>(t.offset));
    return out;
}

bool UiPackTextures::canRebuild(ByteSpan data) const
{
    // (Perhaps only the beginning of the file is there, which is enough to see what kinds of records it has.)
    if (data.size() < kHeader || std::memcmp(data.data(), "2RZB", 4) != 0 || data[4] != std::byte{3} || (std::to_integer<unsigned>(data[5]) & 0xF) == 1)
        return false;
    const std::size_t names = kHeader + loadScalar<std::uint32_t>(data, 8);
    for (std::size_t p = kHeader; p + 28 <= names && p + 28 <= data.size();) {
        if (loadScalar<std::uint16_t>(data, p + 8) != 1)
            return false; // something that isn't a texture: it would get lost
        const std::size_t size = loadScalar<std::uint16_t>(data, p);
        if (size == 0)
            break;
        p += size;
    }
    return true;
}

Result<ByteBuffer> UiPackTextures::rebuild(ByteSpan original, std::span<const NamedTexture> textures) const
{
    constexpr std::uint16_t kRecord = 28;
    std::vector<Texture> old;
    if (!original.empty()) {
        auto pack = readPack(original);
        if (!pack)
            return std::unexpected(pack.error());
        if (!canRebuild(original))
            return fail(ErrorCode::Unsupported, "this pack holds more than textures, so it can't be written anew");
        old = std::move(*pack);
    }
    if (textures.empty())
        return fail(ErrorCode::Unsupported, "a pack can't be without pictures");
    // The texture of the old pack that one comes from: at its place, or with its name. (A few names are there twice.)
    const auto before = [&](std::size_t i) -> const Texture* {
        if (i < old.size() && old[i].name == textures[i].name)
            return &old[i];
        const auto it = std::ranges::find(old, textures[i].name, &Texture::name);
        return it == old.end() ? nullptr : &*it;
    };
    const auto put = [](ByteBuffer& out, auto value) {
        out.resize(out.size() + sizeof(value));
        storeScalar(out, out.size() - sizeof(value), value);
    };
    ByteBuffer records, names, pixels;
    for (std::size_t i = 0; i < textures.size(); ++i) {
        const std::string& name = textures[i].name;
        image::Surfaces s = textures[i].surfaces;
        const Texture* const was = before(i);
        std::uint16_t code = 0;
        for (const std::uint16_t known : {1, 5, 6, 7})
            if (pixelFormat(known) == s.format)
                code = known;
        if (!code) { // a .dds of another kind
            const auto picture = image::decodeLevel(s, 0, 0);
            if (!picture)
                return std::unexpected(picture.error());
            const bool fits = picture->width % 4 == 0 && picture->height % 4 == 0;
            auto made = image::encodeSurfaces(*picture, fits ? image::PixelFormat::BC3 : image::PixelFormat::A8R8G8B8, 1);
            if (!made)
                return std::unexpected(made.error());
            s = std::move(*made);
            code = fits ? 5 : 6;
        }
        if (s.layers != 1 || s.width == 0 || s.height == 0 || s.width > 4096 || s.height > 4096)
            return fail(ErrorCode::Unsupported, "the picture '{}' can't be {}x{}", name, s.width, s.height);
        const bool isSame = was && was->format == s.format && was->width == s.width && was->height == s.height && was->mips == s.mipCount;
        // As many levels as the picture had that was there; a new one gets two, as most have. DXT ones end at 4 pixels.
        std::uint32_t levels = std::min(s.mipCount, was ? std::max<std::uint32_t>(was->said, 1) : 2u);
        const auto smallest = [&](std::uint32_t level) { return std::min(s.width, s.height) >> (level - 1); };
        while (!isSame && levels > 1 && smallest(levels) < (image::isCompressed(s.format) ? 4u : 1u))
            --levels;
        const std::size_t size = image::chainSize(s.format, s.width, s.height, levels);
        if (s.data.size() < size)
            return fail(ErrorCode::InvalidFormat, "the picture '{}' is shorter than it should be", name);
        const bool isLast = i + 1 == textures.size();
        put(records, isLast ? std::uint16_t{0} : kRecord);
        put(records, static_cast<std::uint16_t>(names.size()));
        put(records, static_cast<std::uint32_t>(pixels.size()));
        put(records, std::uint16_t{1});
        put(records, was ? loadScalar<std::uint16_t>(original, was->record + 10)
                         : old.empty() ? std::uint16_t{0} : loadScalar<std::uint16_t>(original, old.front().record + 10));
        put(records, static_cast<std::uint32_t>(size));
        put(records, was ? loadScalar<std::uint32_t>(original, was->record + 16) : std::uint32_t{0});
        put(records, code);
        put(records, isSame ? was->said : static_cast<std::uint16_t>(levels));
        put(records, static_cast<std::uint16_t>(s.width));
        put(records, static_cast<std::uint16_t>(s.height));
        names.append_range(asBytes(name));
        names.push_back(std::byte{0});
        pixels.append_range(ByteSpan(s.data).first(size));
        if (names.size() > 0xFFFF)
            break;
    }
    if (records.size() + names.size() > 0xFFFF)
        return fail(ErrorCode::Unsupported, "{} pictures with these names are too many for one pack", textures.size());
    ByteBuffer out;
    if (original.empty()) {
        out.append_range(asBytes("2RZB"));
        put(out, std::uint8_t{3});
        put(out, std::uint8_t{2});
        out.resize(kHeader);
    } else {
        out.append_range(original.first(kHeader));
    }
    storeScalar(out, 6, static_cast<std::uint16_t>(records.size() + names.size()));
    storeScalar(out, 8, static_cast<std::uint32_t>(records.size()));
    storeScalar(out, 12, static_cast<std::uint32_t>(pixels.size()));
    out.append_range(records);
    out.append_range(names);
    out.append_range(pixels);
    if (!original.empty()) { // most have a few bytes behind the pixels
        const std::size_t end = kHeader + std::size_t{loadScalar<std::uint16_t>(original, 6)} + loadScalar<std::uint32_t>(original, 12);
        if (end < original.size())
            out.append_range(original.subspan(end));
    }
    return out;
}

Result<ByteBuffer> writeUiPack(std::span<const UiPicture> pictures)
{
    constexpr std::uint16_t kRecord = 28, kTexture = 1, kArgb = 6, kLevels = 2;
    const auto put = [](ByteBuffer& out, auto value) {
        out.resize(out.size() + sizeof(value));
        storeScalar(out, out.size() - sizeof(value), value);
    };
    ByteBuffer records, names, pixels;
    for (const UiPicture& picture : pictures) {
        Image image = picture.image;
        if (image.width < 2 || image.height < 2 || image.width > 4096 || image.height > 4096)
            return fail(ErrorCode::Unsupported, "the picture '{}' can't be {}x{}", picture.name, image.width, image.height);
        const std::size_t nameAt = names.size(), pixelsAt = pixels.size();
        for (std::uint16_t level = 0; level < kLevels; ++level) {
            if (level)
                image = image::resized(image, image.width / 2, image.height / 2);
            Image stored = image;
            if (picture.premultiplied)
                for (std::size_t i = 0; i + 3 < stored.rgba.size(); i += 4)
                    for (std::size_t c = 0; c < 3; ++c)
                        stored.rgba[i + c] = static_cast<std::uint8_t>((stored.rgba[i + c] * stored.rgba[i + 3] + 127) / 255);
            const auto bytes = image::encodeSurface(stored, image::PixelFormat::A8R8G8B8);
            if (!bytes)
                return std::unexpected(bytes.error());
            pixels.append_range(*bytes);
        }
        put(records, &picture == &pictures.back() ? std::uint16_t{0} : kRecord);
        put(records, static_cast<std::uint16_t>(nameAt));
        put(records, static_cast<std::uint32_t>(pixelsAt));
        put(records, kTexture);
        put(records, std::uint16_t{0});
        put(records, static_cast<std::uint32_t>(pixels.size() - pixelsAt));
        put(records, std::uint32_t{0});
        for (const std::uint32_t value : {std::uint32_t{kArgb}, std::uint32_t{kLevels}, picture.image.width, picture.image.height})
            put(records, static_cast<std::uint16_t>(value));
        names.append_range(asBytes(picture.name));
        names.push_back(std::byte{0});
    }
    names.resize((names.size() + 3) / 4 * 4);
    if (records.empty() || records.size() + names.size() > 0xFFFF)
        return fail(ErrorCode::Unsupported, "a pack can't have {} pictures", pictures.size());
    ByteBuffer out;
    out.append_range(asBytes("2RZB"));
    put(out, std::uint8_t{3});
    put(out, std::uint8_t{2});
    put(out, static_cast<std::uint16_t>(records.size() + names.size()));
    put(out, static_cast<std::uint32_t>(records.size()));
    put(out, static_cast<std::uint32_t>(pixels.size()));
    put(out, std::uint32_t{0});
    out.append_range(records);
    out.append_range(names);
    out.append_range(pixels);
    return out;
}

} // namespace viewer::games::blur
