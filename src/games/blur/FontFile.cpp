// Blur's .pf fonts (little-endian).
//
//   0x000  the font's name (NUL-terminated); the rest of the 256-byte header is
//          the exporter's memory (a source folder, "FONT - <name>", fill bytes)
//   0x100  u32 glyphs, then per glyph:
//            u16 character (Unicode), f32 left space, f32 width, f32 right space,
//            u32 contours, per contour u32 points and per point
//            f32 x, f32 y, u8 kind: 0 on the outline (a line leads to it),
//            2 control point of a quadratic curve to the next point,
//            3 first of two control points of a cubic curve.
//            A contour ends with a point on the outline: the first one again when a curve
//            leads back to it, else the last corner before it
//          x runs from 0 at the glyph's left edge; y points up (the baseline is
//          the bottom of the capitals, ~90 of a 480-high box)
//   then   u32 pairs, per pair u16 left, u16 right, f32 kerning
// Every .pf in the game reads to its last byte.

#include "FontFile.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <functional>
#include <optional>
#include <utility>

namespace viewer::games::blur {

namespace {

constexpr std::size_t kGlyphTable = 0x100;

/// Blur.exe makes room for as many as the file says, so these only keep a font with everything (Arial has 2,800 characters) from taking
/// the menus long to load.
constexpr std::size_t kMostGlyphs = 480, kMostPairs = 1000;

template <typename T>
void put(ByteBuffer& out, T value)
{
    out.resize(out.size() + sizeof(T));
    storeScalar(out, out.size() - sizeof(T), value);
}

/// "A, B, C and 12 more"
std::string listed(const std::vector<char32_t>& characters)
{
    std::string out;
    for (std::size_t i = 0; i < characters.size() && i < 12; ++i)
        out += std::format("{}U+{:04X}", i ? ", " : "", static_cast<unsigned>(characters[i]));
    return characters.size() > 12 ? out + std::format(" and {} more", characters.size() - 12) : out;
}

} // namespace

Result<ByteBuffer> PfFontDecoder::rebuild(ByteSpan original, const Font& font, std::string_view name, std::vector<std::string>& notes) const
{
    Font old;
    if (!original.empty()) {
        auto read = decode(original);
        if (!read)
            return std::unexpected(read.error());
        old = std::move(*read);
    }
    const auto mine = fonts::capitalOf(font);
    if (!mine)
        return fail(ErrorCode::Unsupported, "{} has no capital letters, so nothing says how large it has to be", font.name);
    // As large as the font that is there, and on the same line; a new one as Swiss 721, the game's most used.
    const auto theirs = fonts::capitalOf(old, [&font](char32_t c) { return font.find(c) != nullptr; }).value_or(fonts::Capital{mine->code, 94.5f, 382.4f});
    const auto same = fonts::capitalOf(font, [&theirs](char32_t c) { return c == theirs.code; }).value_or(*mine);
    const float scale = (theirs.top - theirs.foot) / (same.top - same.foot);
    const auto y = [&](float value) { return theirs.foot + (value - same.foot) * scale; };

    // The characters that were there, and what else the new font has of those that people write with.
    std::vector<char32_t> characters = fonts::usualCharacters(font, kMostGlyphs - std::min(kMostGlyphs, old.glyphs.size()));
    for (const Font::Glyph& glyph : old.glyphs)
        characters.push_back(glyph.code);
    std::ranges::sort(characters);
    const auto twice = std::ranges::unique(characters);
    characters.erase(twice.begin(), twice.end());
    std::vector<char32_t> kept;
    ByteBuffer out;
    if (original.empty()) {
        out.resize(kGlyphTable);
        for (std::size_t i = 0; i < std::min<std::size_t>(name.size(), 63); ++i)
            out[i] = static_cast<std::byte>(name[i]);
    } else {
        out.append_range(original.first(kGlyphTable)); // with the old name, by which the game may ask for it
    }
    put(out, static_cast<std::uint32_t>(characters.size()));
    for (const char32_t code : characters) {
        const Font::Glyph* glyph = font.find(code);
        const bool isNew = glyph != nullptr;
        if (!isNew) {
            glyph = old.find(code);
            kept.push_back(code);
        }
        const float s = isNew ? scale : 1.0f;
        put(out, static_cast<std::uint16_t>(code));
        put(out, glyph->leftSpace * s);
        put(out, glyph->width * s);
        put(out, glyph->rightSpace * s);
        put(out, static_cast<std::uint32_t>(glyph->contours.size()));
        for (const auto& contour : glyph->contours) {
            // It ends on the outline: when a curve leads back to the beginning, with that point once more.
            const bool isOpen = contour.back().kind != Font::Point::Kind::On
                                || (contour.size() > 1 && contour[contour.size() - 2].kind == Font::Point::Kind::Cubic);
            put(out, static_cast<std::uint32_t>(contour.size() + (isOpen ? 1 : 0)));
            const auto point = [&](const Font::Point& p) {
                put(out, p.x * s);
                put(out, isNew ? y(p.y) : p.y);
                put(out, static_cast<std::uint8_t>(p.kind == Font::Point::Kind::Quadratic ? 2 : p.kind == Font::Point::Kind::Cubic ? 3 : 0));
            };
            for (const Font::Point& p : contour)
                point(p);
            if (isOpen)
                point(contour.front());
        }
    }
    // The pairs that change the most, in the order of their first letters.
    std::vector<Font::Kerning> pairs;
    for (const Font::Kerning& k : font.kerning)
        if (std::ranges::contains(characters, k.left) && std::ranges::contains(characters, k.right) && k.left < 0x10000 && k.right < 0x10000)
            pairs.push_back({k.left, k.right, k.amount * scale});
    if (pairs.size() > kMostPairs) {
        notes.push_back(std::format("The font has {} kerning pairs; the {} that matter most are used.", pairs.size(), kMostPairs));
        const auto weight = [](const Font::Kerning& k) { return std::abs(k.amount) * (k.left < 0x7F && k.right < 0x7F ? 4.0f : 1.0f); };
        std::ranges::stable_sort(pairs, std::greater{}, weight);
        pairs.resize(kMostPairs);
    }
    std::ranges::sort(pairs, {}, [](const Font::Kerning& k) { return std::pair(k.left, k.right); });
    put(out, static_cast<std::uint32_t>(pairs.size()));
    for (const Font::Kerning& k : pairs) {
        put(out, static_cast<std::uint16_t>(k.left));
        put(out, static_cast<std::uint16_t>(k.right));
        put(out, k.amount);
    }
    if (!kept.empty())
        notes.push_back(std::format("Characters that only the old font has, which stay as they were: {}.", listed(kept)));
    if (!original.empty() && characters.size() > old.glyphs.size())
        notes.push_back(std::format("New characters that come along: {}.", characters.size() - old.glyphs.size()));
    if (original.empty() && characters.size() < 95)
        notes.push_back(std::format("Usual characters that it has: only {}.", characters.size()));
    return out;
}

bool PfFontDecoder::canDecode(std::string_view extension, ByteSpan data) const
{
    return extension == "pf" && data.size() >= kGlyphTable + 4;
}

Result<Font> PfFontDecoder::decode(ByteSpan d) const
{
    if (d.size() < kGlyphTable + 4)
        return fail(ErrorCode::InvalidFormat, "too small for a font ({} bytes)", d.size());
    Font font;
    const auto nameEnd = std::find(d.begin(), d.begin() + 64, std::byte{0});
    font.name.assign(reinterpret_cast<const char*>(d.data()), static_cast<std::size_t>(nameEnd - d.begin()));

    std::size_t p = kGlyphTable;
    const auto has = [&](std::size_t n) { return n <= d.size() && p <= d.size() - n; };
    const auto damaged = [&] { return fail(ErrorCode::InvalidFormat, "font data ends early (byte {})", p); };
    const std::uint32_t count = loadScalar<std::uint32_t>(d, p);
    p += 4;
    if (count > 65536)
        return fail(ErrorCode::InvalidFormat, "{} glyphs is too many for a font", count);
    font.glyphs.reserve(count);
    for (std::uint32_t g = 0; g < count; ++g) {
        if (!has(18))
            return damaged();
        Font::Glyph glyph;
        glyph.code = loadScalar<std::uint16_t>(d, p);
        glyph.leftSpace = loadScalar<float>(d, p + 2);
        glyph.width = loadScalar<float>(d, p + 6);
        glyph.rightSpace = loadScalar<float>(d, p + 10);
        const std::uint32_t contours = loadScalar<std::uint32_t>(d, p + 14);
        p += 18;
        if (contours > 1024)
            return fail(ErrorCode::InvalidFormat, "glyph U+{:04X} has {} contours", static_cast<unsigned>(glyph.code),
                        contours);
        for (std::uint32_t c = 0; c < contours; ++c) {
            if (!has(4))
                return damaged();
            const std::uint32_t points = loadScalar<std::uint32_t>(d, p);
            p += 4;
            if (!has(std::size_t{points} * 9))
                return damaged();
            auto& contour = glyph.contours.emplace_back();
            contour.reserve(points);
            for (std::uint32_t i = 0; i < points; ++i, p += 9) {
                Font::Point point{loadScalar<float>(d, p), loadScalar<float>(d, p + 4), Font::Point::Kind::On};
                switch (std::to_integer<std::uint8_t>(d[p + 8])) {
                case 2: point.kind = Font::Point::Kind::Quadratic; break;
                case 3: point.kind = Font::Point::Kind::Cubic; break;
                default: break;
                }
                if (!std::isfinite(point.x) || !std::isfinite(point.y))
                    return fail(ErrorCode::InvalidFormat, "glyph U+{:04X} has a broken point",
                                static_cast<unsigned>(glyph.code));
                contour.push_back(point);
            }
        }
        font.glyphs.push_back(std::move(glyph));
    }

    // Kerning pairs.
    if (has(4)) {
        const std::uint32_t pairs = loadScalar<std::uint32_t>(d, p);
        p += 4;
        if (!has(std::size_t{pairs} * 8))
            return damaged();
        for (std::uint32_t i = 0; i < pairs; ++i, p += 8)
            font.kerning.push_back({loadScalar<std::uint16_t>(d, p), loadScalar<std::uint16_t>(d, p + 2),
                                    loadScalar<float>(d, p + 4)});
    }
    if (p != d.size())
        font.notes.push_back(std::format("{} byte(s) after the kerning table not read", d.size() - p));

    // The baseline is the bottom of the capitals; the line is as high as the tallest shapes reach.
    float low = 0, high = 0;
    bool any = false;
    for (const Font::Glyph& g : font.glyphs)
        for (const auto& contour : g.contours)
            for (const Font::Point& pt : contour) {
                low = any ? std::min(low, pt.y) : pt.y;
                high = any ? std::max(high, pt.y) : pt.y;
                any = true;
            }
    font.lineHeight = any ? std::max(high, 0.0f) - std::min(low, 0.0f) : 0.0f;
    for (const char32_t capital : {U'H', U'E', U'I', U'0', U'1'})
        if (const Font::Glyph* g = font.find(capital); g && !g->contours.empty()) {
            float bottom = g->contours.front().front().y;
            for (const auto& contour : g->contours)
                for (const Font::Point& pt : contour)
                    bottom = std::min(bottom, pt.y);
            font.baseline = bottom;
            break;
        }
    return font;
}

} // namespace viewer::games::blur
