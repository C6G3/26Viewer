// Letters as pixels, drawn with FreeType, and what is asked of every font: how high its capitals are, and which characters it has.

#include "viewer/core/Font.hpp"

#include <algorithm>
#include <cmath>
#include <memory>
#include <type_traits>

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_OUTLINE_H

namespace viewer::fonts {

namespace {

/// An outline the way FreeType has it, in 1/64 of a pixel. (Its versions have different kinds of numbers for these.)
struct Outline {
    using Tag = std::remove_pointer_t<decltype(FT_Outline::tags)>;
    using End = std::remove_pointer_t<decltype(FT_Outline::contours)>;

    std::vector<FT_Vector> points;
    std::vector<Tag> tags;
    std::vector<End> ends; ///< The last point of each contour.

    Outline(const Font::Glyph& glyph, float scale, float foot)
    {
        using Kind = Font::Point::Kind;
        for (const auto& contour : glyph.contours) {
            int controls = 0; ///< So many of the next points are control points, too, whatever they are called.
            for (const Font::Point& p : contour) {
                points.push_back({std::lround((p.x + glyph.leftSpace) * scale * 64), std::lround((p.y - foot) * scale * 64)});
                const bool isCubic = p.kind == Kind::Cubic || controls > 0;
                tags.push_back(static_cast<Tag>(isCubic ? FT_CURVE_TAG_CUBIC : p.kind == Kind::Quadratic ? FT_CURVE_TAG_CONIC : FT_CURVE_TAG_ON));
                controls = p.kind == Kind::Cubic ? 1 : 0;
            }
            if (!contour.empty())
                ends.push_back(static_cast<End>(points.size() - 1));
        }
    }
};

} // namespace

std::optional<Capital> capitalOf(const Font& font, const std::function<bool(char32_t)>& isGood)
{
    for (const char32_t c : {U'H', U'E', U'I', U'N', U'1', U'0'}) {
        const Font::Glyph* glyph = font.find(c);
        if (!glyph || glyph->contours.empty() || (isGood && !isGood(c)))
            continue;
        Capital out{c, glyph->contours.front().front().y, glyph->contours.front().front().y};
        for (const auto& contour : glyph->contours)
            for (const Font::Point& p : contour) {
                out.foot = std::min(out.foot, p.y);
                out.top = std::max(out.top, p.y);
            }
        if (out.top > out.foot)
            return out;
    }
    return std::nullopt;
}

std::vector<char32_t> usualCharacters(const Font& font, std::size_t most)
{
    // Western writing, some signs, the rest of Latin, Cyrillic, Greek
    constexpr std::pair<char32_t, char32_t> kRanges[] = {{0x20, 0x7E},     {0xA0, 0xFF},     {0x2010, 0x2044}, {0x20AC, 0x20AC},
                                                         {0x2122, 0x2122}, {0x100, 0x17F},   {0x2C6, 0x2DD},   {0x400, 0x45F},
                                                         {0x490, 0x491},   {0x37E, 0x3CE}};
    std::vector<char32_t> out;
    for (const auto& [first, last] : kRanges)
        for (char32_t c = first; c <= last && out.size() < most; ++c)
            if (font.find(c))
                out.push_back(c);
    std::ranges::sort(out);
    return out;
}

Result<std::vector<Letter>> draw(std::span<const Font::Glyph* const> glyphs, float scale, float foot)
{
    FT_Library made = nullptr;
    if (FT_Init_FreeType(&made) != 0)
        return fail(ErrorCode::Unsupported, "FreeType can't be started");
    const std::unique_ptr<FT_LibraryRec_, void (*)(FT_Library)> library(made, [](FT_Library l) { FT_Done_FreeType(l); });
    std::vector<Letter> out;
    for (const Font::Glyph* glyph : glyphs) {
        Letter& letter = out.emplace_back();
        Outline shape(*glyph, scale, foot);
        if (shape.ends.empty())
            continue;
        FT_Outline outline{};
        outline.n_contours = static_cast<decltype(outline.n_contours)>(shape.ends.size());
        outline.n_points = static_cast<decltype(outline.n_points)>(shape.points.size());
        outline.points = shape.points.data();
        outline.tags = shape.tags.data();
        outline.contours = shape.ends.data();
        FT_BBox box{};
        FT_Outline_Get_CBox(&outline, &box);
        const auto whole = [](FT_Pos value, int up) { return static_cast<int>(std::floor((static_cast<double>(value) + up) / 64)); };
        letter.left = whole(box.xMin, 0);
        letter.top = whole(box.yMax, 63);
        letter.width = whole(box.xMax, 63) - letter.left;
        letter.height = letter.top - whole(box.yMin, 0);
        if (letter.width <= 0 || letter.height <= 0 || letter.width > 4096 || letter.height > 4096) {
            letter.width = letter.height = 0;
            continue;
        }
        letter.coverage.resize(static_cast<std::size_t>(letter.width) * static_cast<std::size_t>(letter.height));
        FT_Outline_Translate(&outline, -letter.left * 64, -(letter.top - letter.height) * 64);
        FT_Bitmap bitmap{};
        bitmap.width = static_cast<unsigned>(letter.width);
        bitmap.rows = static_cast<unsigned>(letter.height);
        bitmap.pitch = letter.width; // from the top down
        bitmap.buffer = letter.coverage.data();
        bitmap.num_grays = 256;
        bitmap.pixel_mode = FT_PIXEL_MODE_GRAY;
        if (const FT_Error error = FT_Outline_Get_Bitmap(library.get(), &outline, &bitmap))
            return fail(ErrorCode::InvalidFormat, "the character U+{:04X} can't be drawn (FreeType error {})", static_cast<unsigned>(glyph->code), error);
    }
    return out;
}

} // namespace viewer::fonts
