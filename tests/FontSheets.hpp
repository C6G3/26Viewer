#pragma once

#include "TestUtil.hpp"

#include "UiFontTable.hpp"
#include "UiPack.hpp"

#include "viewer/core/FileTypes.hpp"
#include "viewer/core/Image.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <map>
#include <string>
#include <vector>

/// Blur's letters on sheets, made and read by the tests: a table such as ui_font_eur.dat and a pack with the sheets.
namespace test {

/// Where a letter is on a sheet, and its spacing.
struct Place {
    std::uint32_t code = 0;
    int x = 0, y = 0, width = 0, height = 0;
    int offset = 0, cell = 0, rest = 0;
};
/// A font of a table such as ui_font_eur.dat.
struct TableFont {
    std::string name, sheet;
    int width = 64, height = 64, margin = 2;
    std::vector<Place> places;
    std::map<std::pair<char, char>, int> kerning;
    std::size_t begin = 0, end = 0; ///< Its bytes in the file.

    [[nodiscard]] const Place* find(char32_t code) const
    {
        const auto it = std::ranges::find(places, static_cast<std::uint32_t>(code), &Place::code);
        return it == places.end() ? nullptr : &*it;
    }
};

inline viewer::ByteBuffer writeFontTable(const std::vector<TableFont>& fonts)
{
    Writer w;
    w.put<std::int32_t>(-1);
    w.put(static_cast<std::uint32_t>(fonts.size()));
    for (const TableFont& font : fonts) {
        const std::size_t head = w.bytes.size();
        w.put(font.name);
        w.bytes.resize(head + 132);
        w.put(font.sheet);
        w.bytes.resize(head + 292);
        w.patch(head + 260, font.width);
        w.patch(head + 264, font.height);
        w.patch(head + 268, static_cast<std::uint32_t>(font.places.size()));
        w.patch(head + 280, font.margin);
        for (const Place& p : font.places) {
            w.put(p.code);
            const auto part = [&](int value, int size) { w.put(static_cast<float>(value) / static_cast<float>(size - 1)); }; // as in the game's own, see sheetUnits()
            part(p.x, font.width);
            part(p.y, font.height);
            part(p.x + p.width, font.width);
            part(p.y + p.height, font.height);
            for (const int value : {p.offset, p.width, p.rest, 0})
                w.put(static_cast<std::int16_t>(value));
        }
        w.put(static_cast<std::uint32_t>(font.kerning.size()));
        for (const auto& [letters, amount] : font.kerning) {
            w.put(static_cast<std::uint16_t>(letters.first));
            w.put(static_cast<std::uint16_t>(letters.second));
            w.put(static_cast<std::int8_t>(amount));
            w.put<std::uint8_t>(0);
        }
    }
    return w.bytes;
}

inline std::vector<TableFont> readFontTable(viewer::ByteSpan d)
{
    std::vector<TableFont> fonts(viewer::loadScalar<std::uint32_t>(d, 4));
    std::size_t at = 8;
    for (TableFont& font : fonts) {
        font.begin = at;
        font.name = reinterpret_cast<const char*>(d.data()) + at;
        font.sheet = reinterpret_cast<const char*>(d.data()) + at + 132;
        font.width = viewer::loadScalar<std::int32_t>(d, at + 260);
        font.height = viewer::loadScalar<std::int32_t>(d, at + 264);
        const std::uint32_t slots = viewer::loadScalar<std::uint32_t>(d, at + 268);
        font.margin = viewer::loadScalar<std::int32_t>(d, at + 280);
        at += 292;
        const auto units = viewer::games::blur::sheetUnits(d.subspan(at, slots * std::size_t{28}), static_cast<std::uint32_t>(font.width), static_cast<std::uint32_t>(font.height));
        for (std::uint32_t i = 0; i < slots; ++i, at += 28) {
            const auto corner = [&](std::size_t field, float unit) { return static_cast<int>(std::lround(viewer::loadScalar<float>(d, at + field) * unit)); };
            const int x = corner(4, units.x), y = corner(8, units.y);
            const auto number = [&](std::size_t field) { return int{viewer::loadScalar<std::int16_t>(d, at + field)}; };
            font.places.push_back({viewer::loadScalar<std::uint32_t>(d, at), x, y, corner(12, units.x) - x, corner(16, units.y) - y, number(20), number(22), number(24)});
        }
        const std::uint32_t pairs = viewer::loadScalar<std::uint32_t>(d, at);
        at += 4;
        for (std::uint32_t i = 0; i < pairs; ++i, at += 6)
            font.kerning[{static_cast<char>(viewer::loadScalar<std::uint16_t>(d, at)), static_cast<char>(viewer::loadScalar<std::uint16_t>(d, at + 2))}] = viewer::loadScalar<std::int8_t>(d, at + 4);
        font.end = at;
    }
    REQUIRE(at == d.size());
    return fonts;
}

/// The sheet called `name` in a pack.
inline viewer::Image sheetIn(viewer::ByteSpan pack, std::string_view name)
{
    const viewer::games::blur::UiPackTextures format;
    const auto list = format.list(pack);
    REQUIRE(list);
    for (std::size_t i = 0; i < list->size(); ++i)
        if (viewer::toLower((*list)[i].name) == viewer::toLower(name))
            return viewer::image::decodeLevel(format.surfaces(pack, i).value(), 0, 0).value();
    FAIL("no sheet " << name);
    return {};
}

/// How bright a pixel of a letter is, from the corner of its cell.
inline int lightAt(const viewer::Image& sheet, const Place& place, int x, int y)
{
    if (x < 0 || y < 0 || x >= place.width || y >= place.height)
        return 0;
    return sheet.rgba[(static_cast<std::size_t>(place.y + y) * sheet.width + static_cast<std::size_t>(place.x + x)) * 4];
}

/// Two fonts on a sheet each: H and A, ten pixels high, on cells of sixteen with an empty edge of two.
struct Sheets {
    std::vector<TableFont> fonts;
    viewer::ByteBuffer table, pack;

    Sheets()
    {
        for (const char* name : {"Main", "Other"})
            fonts.push_back({.name = name, .sheet = std::string(name) + "_sheet", .places = {{'A', 16, 0, 12, 16, 0, 12, 9}, {'H', 0, 0, 10, 16, 1, 10, 7}}, .kerning = {{{'A', 'H'}, -1}}});
        table = writeFontTable(fonts);
        viewer::Image sheet;
        sheet.width = sheet.height = 64;
        sheet.rgba.assign(64 * 64 * 4, 0);
        for (std::size_t i = 3; i < sheet.rgba.size(); i += 4)
            sheet.rgba[i] = 255;
        const auto fill = [&](int left, int top, int right, int bottom) {
            for (int y = top; y < bottom; ++y)
                for (int x = left; x < right; ++x)
                    std::fill_n(sheet.rgba.begin() + (y * 64 + x) * 4, 3, std::uint8_t{255});
        };
        fill(2, 3, 4, 13); // H
        fill(4, 7, 6, 9);
        fill(6, 3, 8, 13);
        fill(20, 3, 24, 13); // A
        const viewer::ByteBuffer pixels = viewer::image::encodeSurfaces(sheet, viewer::image::PixelFormat::BC1, 1).value().data;
        pack = uiPack({{"main_sheet", 1, 1, 64, 64, pixels}, {"picture", 1, 1, 64, 64, pixels}, {"other_sheet", 1, 1, 64, 64, pixels}});
    }
};

} // namespace test
