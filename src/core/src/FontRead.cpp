// Fonts that other programs know (.ttf, .otf, .ttc, .woff, .woff2, .pfb), read with FreeType. Their kerning stands either in a
// plain table, which FreeType reads, or among rules for setting text (GPOS), which HarfBuzz follows.

#include "viewer/core/Font.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <format>
#include <memory>

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_BBOX_H
#include FT_OUTLINE_H
#include FT_TRUETYPE_TABLES_H
#include FT_TRUETYPE_TAGS_H

#include <hb.h>

namespace viewer::fonts {

namespace {

template <auto Close>
struct Closer {
    void operator()(auto* thing) const { Close(thing); }
};
using Library = std::unique_ptr<FT_LibraryRec_, Closer<FT_Done_FreeType>>;
using Face = std::unique_ptr<FT_FaceRec_, Closer<FT_Done_Face>>;

/// Characters whose kerning is worth looking up: what is written with Latin, Greek and Cyrillic letters.
bool isKerned(char32_t c) noexcept
{
    return (c > 0x20 && c < 0x250) || (c >= 0x370 && c < 0x530) || (c >= 0x2010 && c < 0x2040);
}

/// Collects an outline as FreeType goes along it.
struct Pen {
    std::vector<std::vector<Font::Point>>& contours;
    float left; ///< Taken off every x.

    void add(const FT_Vector& at, Font::Point::Kind kind)
    {
        contours.back().push_back({static_cast<float>(at.x) - left, static_cast<float>(at.y), kind});
    }
};

int moveTo(const FT_Vector* to, void* pen)
{
    static_cast<Pen*>(pen)->contours.emplace_back();
    static_cast<Pen*>(pen)->add(*to, Font::Point::Kind::On);
    return 0;
}
int lineTo(const FT_Vector* to, void* pen)
{
    static_cast<Pen*>(pen)->add(*to, Font::Point::Kind::On);
    return 0;
}
int conicTo(const FT_Vector* control, const FT_Vector* to, void* pen)
{
    static_cast<Pen*>(pen)->add(*control, Font::Point::Kind::Quadratic);
    static_cast<Pen*>(pen)->add(*to, Font::Point::Kind::On);
    return 0;
}
int cubicTo(const FT_Vector* first, const FT_Vector* second, const FT_Vector* to, void* pen)
{
    static_cast<Pen*>(pen)->add(*first, Font::Point::Kind::Cubic);
    static_cast<Pen*>(pen)->add(*second, Font::Point::Kind::On);
    static_cast<Pen*>(pen)->add(*to, Font::Point::Kind::On);
    return 0;
}

/// A contour that goes back to its beginning in a straight line doesn't need that point twice.
void tidy(std::vector<std::vector<Font::Point>>& contours)
{
    for (auto& contour : contours) {
        const std::size_t n = contour.size();
        const auto same = [&](std::size_t i) { return contour[i].x == contour.front().x && contour[i].y == contour.front().y; };
        const bool byCurve = (n >= 2 && contour[n - 2].kind == Font::Point::Kind::Quadratic)
                             || (n >= 3 && contour[n - 3].kind == Font::Point::Kind::Cubic);
        if (n > 3 && !byCurve && same(n - 1))
            contour.pop_back();
    }
    std::erase_if(contours, [](const auto& contour) { return contour.size() < 3; });
}

void addPlainKerning(Font& font, FT_Face face, const std::vector<std::pair<char32_t, FT_UInt>>& letters)
{
    for (const auto& [left, leftGlyph] : letters)
        for (const auto& [right, rightGlyph] : letters) {
            FT_Vector by{};
            if (FT_Get_Kerning(face, leftGlyph, rightGlyph, FT_KERNING_UNSCALED, &by) == 0 && by.x != 0)
                font.kerning.push_back({left, right, static_cast<float>(by.x)});
        }
}

/// By setting every pair as text and seeing whether the first letter takes another place than alone.
void addSetKerning(Font& font, ByteSpan data, const std::vector<std::pair<char32_t, FT_UInt>>& letters)
{
    hb_blob_t* blob = hb_blob_create(reinterpret_cast<const char*>(data.data()), static_cast<unsigned>(data.size()),
                                     HB_MEMORY_MODE_READONLY, nullptr, nullptr);
    hb_face_t* face = hb_face_create(blob, 0);
    hb_font_t* set = hb_font_create(face);
    hb_buffer_t* buffer = hb_buffer_create();
    const hb_feature_t only[] = {{HB_TAG('k', 'e', 'r', 'n'), 1, 0, HB_FEATURE_GLOBAL_END},
                                 {HB_TAG('l', 'i', 'g', 'a'), 0, 0, HB_FEATURE_GLOBAL_END},
                                 {HB_TAG('c', 'l', 'i', 'g'), 0, 0, HB_FEATURE_GLOBAL_END},
                                 {HB_TAG('c', 'a', 'l', 't'), 0, 0, HB_FEATURE_GLOBAL_END}};
    for (const auto& [left, leftGlyph] : letters)
        for (const auto& [right, rightGlyph] : letters) {
            const std::uint32_t pair[2] = {left, right};
            hb_buffer_clear_contents(buffer);
            hb_buffer_add_utf32(buffer, pair, 2, 0, 2);
            hb_buffer_guess_segment_properties(buffer);
            hb_buffer_set_direction(buffer, HB_DIRECTION_LTR);
            hb_shape(set, buffer, only, static_cast<unsigned>(std::size(only)));
            unsigned count = 0;
            const hb_glyph_info_t* infos = hb_buffer_get_glyph_infos(buffer, &count);
            const hb_glyph_position_t* places = hb_buffer_get_glyph_positions(buffer, &count);
            if (count != 2 || infos[0].codepoint != leftGlyph || infos[1].codepoint != rightGlyph)
                continue;
            if (const hb_position_t by = places[0].x_advance - hb_font_get_glyph_h_advance(set, leftGlyph); by != 0)
                font.kerning.push_back({left, right, static_cast<float>(by)});
        }
    hb_buffer_destroy(buffer);
    hb_font_destroy(set);
    hb_face_destroy(face);
    hb_blob_destroy(blob);
}

bool hasTable(FT_Face face, FT_ULong tag)
{
    FT_ULong size = 0;
    return FT_Load_Sfnt_Table(face, tag, 0, nullptr, &size) == 0 && size > 0;
}

} // namespace

bool isFontFile(ByteSpan data) noexcept
{
    if (data.size() < 12)
        return false;
    const auto starts = [&](std::string_view what) { return std::memcmp(data.data(), what.data(), what.size()) == 0; };
    using namespace std::string_view_literals;
    return starts("\0\1\0\0"sv) || starts("OTTO") || starts("true") || starts("ttcf") || starts("wOFF") || starts("wOF2")
           || starts("%!PS-AdobeFont") || starts("%!FontType1") || starts("\x80\1"sv);
}

Result<Font> read(ByteSpan data)
{
    if (!isFontFile(data))
        return fail(ErrorCode::InvalidFormat, "this isn't a font file");
    FT_Library made = nullptr;
    if (FT_Init_FreeType(&made) != 0)
        return fail(ErrorCode::Unsupported, "FreeType can't be started");
    const Library library(made);
    FT_Face opened = nullptr;
    if (const FT_Error error = FT_New_Memory_Face(library.get(), reinterpret_cast<const FT_Byte*>(data.data()), static_cast<FT_Long>(data.size()), 0, &opened))
        return fail(ErrorCode::InvalidFormat, "the font can't be read (FreeType error {})", error);
    const Face face(opened);
    if (!FT_IS_SCALABLE(face))
        return fail(ErrorCode::Unsupported, "this font has no outlines, only pictures of its characters");
    if (!face->charmap)
        FT_Select_Charmap(face.get(), FT_ENCODING_UNICODE);
    if (!face->charmap && face->num_charmaps > 0)
        FT_Set_Charmap(face.get(), face->charmaps[0]);

    Font font;
    font.name = face->family_name ? face->family_name : "Font";
    if (face->style_name && std::string_view(face->style_name) != "Regular")
        font.name += std::string(" ") + face->style_name;
    font.lineHeight = static_cast<float>(face->ascender - face->descender);
    if (font.lineHeight <= 0)
        font.lineHeight = face->units_per_EM;
    if (face->num_faces > 1)
        font.notes.push_back(std::format("The file holds {} fonts; this is the first.", face->num_faces));

    std::vector<std::pair<char32_t, FT_UInt>> letters;
    FT_UInt index = 0;
    std::size_t withoutShape = 0;
    for (FT_ULong code = FT_Get_First_Char(face.get(), &index); index != 0; code = FT_Get_Next_Char(face.get(), code, &index)) {
        if (FT_Load_Glyph(face.get(), index, FT_LOAD_NO_SCALE | FT_LOAD_NO_BITMAP) != 0)
            continue;
        FT_GlyphSlot slot = face->glyph;
        Font::Glyph glyph;
        glyph.code = static_cast<char32_t>(code);
        const float advance = static_cast<float>(slot->metrics.horiAdvance);
        if (slot->format == FT_GLYPH_FORMAT_OUTLINE && slot->outline.n_points > 0) {
            // The outside runs clockwise in TrueType and the other way in PostScript: here always as in TrueType.
            if (FT_Outline_Get_Orientation(&slot->outline) == FT_ORIENTATION_POSTSCRIPT)
                FT_Outline_Reverse(&slot->outline);
            FT_BBox box{};
            FT_Outline_Get_BBox(&slot->outline, &box);
            glyph.leftSpace = static_cast<float>(box.xMin);
            glyph.width = static_cast<float>(box.xMax - box.xMin);
            Pen pen{glyph.contours, glyph.leftSpace};
            const FT_Outline_Funcs along{moveTo, lineTo, conicTo, cubicTo, 0, 0};
            FT_Outline_Decompose(&slot->outline, &along, &pen);
            tidy(glyph.contours);
        } else if (slot->format != FT_GLYPH_FORMAT_OUTLINE) {
            ++withoutShape;
        }
        glyph.rightSpace = advance - glyph.leftSpace - glyph.width;
        if (isKerned(glyph.code))
            letters.emplace_back(glyph.code, index);
        font.glyphs.push_back(std::move(glyph));
    }
    if (font.glyphs.empty())
        return fail(ErrorCode::NotFound, "the font has no characters");
    if (withoutShape)
        font.notes.push_back(std::format("{} character(s) are pictures, which aren't shown.", withoutShape));
    if (letters.size() > 700) // (a font with everything: pairs of the first letters are what counts)
        letters.resize(700);
    if (FT_HAS_KERNING(face.get()) && hasTable(face.get(), FT_MAKE_TAG('k', 'e', 'r', 'n')))
        addPlainKerning(font, face.get(), letters);
    if (font.kerning.empty() && hasTable(face.get(), FT_MAKE_TAG('G', 'P', 'O', 'S')))
        addSetKerning(font, data, letters);
    return font;
}

} // namespace viewer::fonts
