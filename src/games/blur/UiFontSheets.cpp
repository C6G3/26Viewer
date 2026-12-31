// Another font on the sheets of letters that Blur draws most of its texts from: ui/data/ui_font_eur.dat (the table, see UiFontTable.cpp)
// and ui_font_eur.bpr beside it (the sheets, white on black). From Blur.exe: the table is read at 0x744BD0, which makes room for as many
// characters and kerning pairs as it says and looks both up in maps made of them, so that there can be more or fewer than before. A
// sheet can have any size: the places on it are parts of its width and height.
//
// In a table: `offset` is the space before a letter, `width` the width of its cell, and the step to the next letter is offset + rest.
// A cell is as high as all others and has the same number of empty pixels at both sides, which is the number called "?" in the table.

#include "UiFontSheets.hpp"

#include "UiFontTable.hpp"
#include "UiPack.hpp"

#include "viewer/core/Image.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <format>
#include <map>
#include <optional>

namespace viewer::games::blur {

namespace {

constexpr std::size_t kHead = 292, kSlot = 28, kPair = 6;

struct Cell {
    char32_t code = 0;
    int x = 0, y = 0, width = 0, height = 0; ///< On the sheet, in pixels.
    std::int16_t offset = 0, cell = 0, rest = 0;
};

/// A font of the table.
struct SheetFont {
    ByteBuffer stored; ///< All of it, while nothing in it is different.
    ByteBuffer head;   ///< The names, and sizes that are written again.
    std::string name, sheet;
    std::uint32_t width = 0, height = 0, margin = 0;
    std::vector<Cell> cells; ///< The first is what is drawn for characters that aren't there.
    std::size_t slots = 0;   ///< With the empty ones at the end.
    ByteBuffer kerning;      ///< As it is stored, with the number of pairs.
};

std::string fixedString(ByteSpan d, std::size_t at, std::size_t size)
{
    const auto* text = reinterpret_cast<const char*>(d.data()) + at;
    return {text, strnlen(text, size)};
}

Result<std::vector<SheetFont>> readTable(ByteSpan d)
{
    std::vector<SheetFont> fonts(loadScalar<std::uint32_t>(d, 4));
    std::size_t p = 8;
    const auto has = [&](std::size_t bytes) { return bytes <= d.size() && p <= d.size() - bytes; };
    const auto tooShort = [&] { return fail(ErrorCode::InvalidFormat, "the font table ends early (byte {})", p); };
    for (SheetFont& font : fonts) {
        const std::size_t begin = p;
        if (!has(kHead))
            return tooShort();
        font.head.assign(d.begin() + static_cast<std::ptrdiff_t>(p), d.begin() + static_cast<std::ptrdiff_t>(p + kHead));
        font.name = fixedString(d, p, 128);
        font.sheet = fixedString(d, p + 132, 128);
        font.width = loadScalar<std::uint32_t>(d, p + 260);
        font.height = loadScalar<std::uint32_t>(d, p + 264);
        font.slots = loadScalar<std::uint32_t>(d, p + 268);
        font.margin = loadScalar<std::uint32_t>(d, p + 280);
        p += kHead;
        if (font.slots == 0 || font.slots > 65536 || !has(font.slots * kSlot + 4))
            return tooShort();
        const SheetUnits units = sheetUnits(d.subspan(p, font.slots * kSlot), font.width, font.height);
        for (std::size_t i = 0; i < font.slots; ++i, p += kSlot) {
            const char32_t code = loadScalar<std::uint32_t>(d, p);
            if (code == 0 && i > 0)
                continue; // an empty one
            const auto at = [&](std::size_t field, float unit) { return static_cast<int>(std::lround(loadScalar<float>(d, p + field) * unit)); };
            Cell cell{code, at(4, units.x), at(8, units.y), 0, 0, loadScalar<std::int16_t>(d, p + 20), loadScalar<std::int16_t>(d, p + 22), loadScalar<std::int16_t>(d, p + 24)};
            cell.width = at(12, units.x) - cell.x;
            cell.height = at(16, units.y) - cell.y;
            font.cells.push_back(cell);
        }
        const std::size_t bytes = 4 + std::size_t{loadScalar<std::uint32_t>(d, p)} * kPair;
        if (!has(bytes))
            return tooShort();
        font.kerning.assign(d.begin() + static_cast<std::ptrdiff_t>(p), d.begin() + static_cast<std::ptrdiff_t>(p + bytes));
        p += bytes;
        font.stored.assign(d.begin() + static_cast<std::ptrdiff_t>(begin), d.begin() + static_cast<std::ptrdiff_t>(p));
    }
    return fonts;
}

template <typename T>
void put(ByteBuffer& out, T value)
{
    out.resize(out.size() + sizeof(T));
    storeScalar(out, out.size() - sizeof(T), value);
}

ByteBuffer writeTable(const std::vector<SheetFont>& fonts)
{
    ByteBuffer out;
    put(out, std::int32_t{-1});
    put(out, static_cast<std::uint32_t>(fonts.size()));
    for (const SheetFont& font : fonts) {
        if (!font.stored.empty()) {
            out.append_range(font.stored);
            continue;
        }
        const std::size_t head = out.size();
        out.append_range(font.head);
        storeScalar(out, head + 260, font.width);
        storeScalar(out, head + 264, font.height);
        storeScalar(out, head + 268, static_cast<std::uint32_t>(font.slots));
        for (const Cell& cell : font.cells) {
            put(out, static_cast<std::uint32_t>(cell.code));
            const auto part = [&](int value, std::uint32_t size) { put(out, static_cast<float>(value) / static_cast<float>(size)); };
            part(cell.x, font.width);
            part(cell.y, font.height);
            part(cell.x + cell.width, font.width);
            part(cell.y + cell.height, font.height);
            for (const std::int16_t value : {cell.offset, cell.cell, cell.rest, std::int16_t{0}})
                put(out, value);
        }
        out.resize(out.size() + (font.slots - font.cells.size()) * kSlot);
        out.append_range(font.kerning);
    }
    return out;
}

/// The place of a cell on a sheet: how bright it is (0 to 255).
struct Sheet {
    int width = 0, height = 0;
    std::vector<std::uint8_t> light;

    Sheet(int w, int h) : width(w), height(h), light(static_cast<std::size_t>(w) * static_cast<std::size_t>(h)) {}
    explicit Sheet(const Image& picture) : Sheet(static_cast<int>(picture.width), static_cast<int>(picture.height))
    {
        for (std::size_t i = 0; i < light.size(); ++i)
            light[i] = picture.rgba[i * 4];
    }
    [[nodiscard]] std::uint8_t* at(int x, int y) { return light.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + x; }
    [[nodiscard]] const std::uint8_t* at(int x, int y) const { return const_cast<Sheet*>(this)->at(x, y); }
    [[nodiscard]] Image picture() const
    {
        Image out;
        out.width = static_cast<std::uint32_t>(width);
        out.height = static_cast<std::uint32_t>(height);
        for (const std::uint8_t value : light)
            out.rgba.insert(out.rgba.end(), {value, value, value, std::uint8_t{255}});
        return out;
    }
};

/// Where a capital stands in its cell, in pixels from the top: grey ones count in part.
struct Stem {
    float top = 0, foot = 0;
};
std::optional<Stem> stemOf(const Sheet& sheet, const Cell& cell)
{
    // The highest of its columns; that of an H is one of its two uprights.
    std::optional<Stem> best;
    for (int x = cell.x; x < cell.x + cell.width; ++x) {
        std::optional<Stem> stem;
        for (int y = 0; y < cell.height; ++y) {
            const float part = static_cast<float>(*sheet.at(x, cell.y + y)) / 255;
            if (part < 0.04f)
                continue;
            if (!stem)
                stem = Stem{static_cast<float>(y) + 1 - part, 0};
            stem->foot = static_cast<float>(y) + part;
        }
        if (stem && (!best || stem->foot - stem->top > best->foot - best->top))
            best = stem;
    }
    return best && best->foot > best->top + 2 ? best : std::nullopt;
}

/// A cell, and what is on it.
struct Drawn {
    Cell cell;
    std::vector<std::uint8_t> light; ///< cell.width x cell.height
};

/// Puts the cells side by side, row by row, on the smallest sheet that they fit on, but on none smaller than the old one.
Sheet arrange(std::vector<Drawn>& letters, int width, int height)
{
    for (;;) {
        int x = 0, y = 0;
        const int row = letters.front().cell.height;
        for (Drawn& letter : letters) {
            if (x + letter.cell.width > width) {
                x = 0;
                y += row;
            }
            letter.cell.x = x;
            letter.cell.y = y;
            x += letter.cell.width;
        }
        if (y + row <= height)
            break;
        (width <= height ? width : height) *= 2;
    }
    Sheet sheet(width, height);
    for (const Drawn& letter : letters)
        for (int y = 0; y < letter.cell.height; ++y)
            std::copy_n(letter.light.begin() + static_cast<std::ptrdiff_t>(y) * letter.cell.width, letter.cell.width, sheet.at(letter.cell.x, letter.cell.y + y));
    return sheet;
}

/// A character of the new sheet: a letter of the new font, or none, and then the cell of the old one stays.
struct Character {
    const Font::Glyph* glyph = nullptr;
    Cell old;
};
using Characters = std::map<char32_t, Character>;

/// The kerning between the letters of the new font that are there, in whole pixels.
ByteBuffer kerningOf(const Font& font, float scale, const Characters& characters)
{
    constexpr std::size_t kMost = 2000;
    std::vector<std::pair<std::pair<char32_t, char32_t>, int>> pairs;
    const auto isThere = [&](char32_t code) {
        const auto it = characters.find(code);
        return it != characters.end() && it->second.glyph;
    };
    for (const Font::Kerning& k : font.kerning)
        if (const int pixels = static_cast<int>(std::lround(k.amount * scale)); pixels != 0 && isThere(k.left) && isThere(k.right))
            pairs.push_back({{k.left, k.right}, std::clamp(pixels, -127, 127)});
    if (pairs.size() > kMost) {
        std::ranges::stable_sort(pairs, std::greater{}, [](const auto& pair) { return std::abs(pair.second); });
        pairs.resize(kMost);
    }
    std::ranges::sort(pairs);
    ByteBuffer out;
    put(out, static_cast<std::uint32_t>(pairs.size()));
    for (const auto& [letters, pixels] : pairs) {
        put(out, static_cast<std::uint16_t>(letters.first));
        put(out, static_cast<std::uint16_t>(letters.second));
        put(out, static_cast<std::int8_t>(pixels));
        put(out, std::uint8_t{0});
    }
    return out;
}

} // namespace

bool UiFontSheets::canRead(std::string_view extension, ByteSpan table) const
{
    // (Only the beginning may be there.) A font's name and that of its sheet are words.
    if (extension != "dat" || table.size() < 8 + kHead || loadScalar<std::int32_t>(table, 0) != -1)
        return false;
    const std::uint32_t fonts = loadScalar<std::uint32_t>(table, 4), width = loadScalar<std::uint32_t>(table, 8 + 260);
    return fonts > 0 && fonts < 64 && width > 0 && width <= 8192 && !fixedString(table, 8, 128).empty() && !fixedString(table, 8 + 132, 128).empty();
}

Result<std::vector<SheetFontFormat::Entry>> UiFontSheets::list(ByteSpan table) const
{
    const auto fonts = readTable(table);
    if (!fonts)
        return std::unexpected(fonts.error());
    std::vector<Entry> out;
    for (const SheetFont& font : *fonts) {
        // By the styles in gamedata/xt/ui.bin that name them.
        const std::string name = toLower(font.name);
        out.push_back({font.name, name == "e_swis712heavy"        ? "most of the menus' texts, names and values"
                                  : name == "e_swis712"           ? "plain texts, and what isn't selected"
                                  : name == "e_myersansboldslant" ? "titles"
                                                                  : ""});
    }
    return out;
}

std::string UiFontSheets::sheetsOf(std::string_view table) const
{
    return std::string(table.substr(0, table.rfind('.'))) + ".bpr";
}

Result<SheetFontFormat::Files> UiFontSheets::rebuild(ByteSpan table, ByteSpan sheets, std::size_t index, const Font& font, std::vector<std::string>& notes) const
{
    auto fonts = readTable(table);
    if (!fonts)
        return std::unexpected(fonts.error());
    if (index >= fonts->size())
        return fail(ErrorCode::NotFound, "there is no font #{} in the table", index + 1);
    SheetFont& old = (*fonts)[index];

    // The old sheet
    const UiPackTextures pack;
    const auto inPack = pack.list(sheets);
    if (!inPack)
        return std::unexpected(inPack.error());
    const auto place = std::ranges::find_if(*inPack, [&](const DictionaryTexture& t) { return toLower(t.name) == toLower(old.sheet); });
    if (place == inPack->end())
        return fail(ErrorCode::NotFound, "the sheet '{}' isn't in the pack", old.sheet);
    std::vector<NamedTexture> textures;
    for (auto& surfaces : pack.allSurfaces(sheets)) {
        if (!surfaces)
            return std::unexpected(surfaces.error());
        textures.push_back({(*inPack)[textures.size()].name, std::move(*surfaces)});
    }
    image::Surfaces& stored = textures[static_cast<std::size_t>(place - inPack->begin())].surfaces;
    const auto picture = image::decodeLevel(stored, 0, 0);
    if (!picture)
        return std::unexpected(picture.error());
    const Sheet before(*picture);
    std::erase_if(old.cells, [&](const Cell& c) { return c.width <= 0 || c.height <= 0 || c.x < 0 || c.y < 0 || c.x + c.width > before.width || c.y + c.height > before.height; });
    if (old.cells.empty())
        return fail(ErrorCode::InvalidFormat, "the table doesn't fit the sheet '{}'", old.sheet);

    // How large, and where the line is: as a capital that both have.
    std::optional<Stem> stem;
    const auto capital = fonts::capitalOf(font, [&](char32_t code) {
        const auto cell = std::ranges::find(old.cells, code, &Cell::code);
        stem = cell != old.cells.end() ? stemOf(before, *cell) : std::nullopt;
        return stem.has_value();
    });
    if (!capital || !stem)
        return fail(ErrorCode::Unsupported, "{} has no capital letters, so nothing says how large it has to be", font.name);
    const float scale = (stem->foot - stem->top) / (capital->top - capital->foot);
    const int line = static_cast<int>(std::lround(stem->foot)), row = old.cells.front().height, margin = static_cast<int>(std::min(old.margin, 16u));

    // The characters: those that were there, and what else the font has of those that people write with.
    Characters characters;
    std::size_t missing = 0;
    for (const Cell& cell : old.cells)
        if (cell.code) {
            const Font::Glyph* glyph = font.find(cell.code);
            missing += glyph == nullptr;
            characters[cell.code] = {glyph, cell};
        }
    const std::size_t known = characters.size();
    for (const char32_t code : fonts::usualCharacters(font, 480))
        if (code > 0x20) // (a space is a step on the line, not a cell)
            characters.try_emplace(code, Character{font.find(code), {}});
    std::vector<const Font::Glyph*> glyphs;
    for (const auto& [code, character] : characters)
        if (character.glyph)
            glyphs.push_back(character.glyph);
    const auto letters = fonts::draw(glyphs, scale, capital->foot);
    if (!letters)
        return std::unexpected(letters.error());

    std::vector<Drawn> drawn;
    const auto keep = [&](const Cell& cell) {
        Drawn& kept = drawn.emplace_back(Drawn{cell, {}});
        for (int y = 0; y < cell.height; ++y)
            kept.light.insert(kept.light.end(), before.at(cell.x, cell.y + y), before.at(cell.x, cell.y + y) + cell.width);
    };
    if (old.cells.front().code == 0)
        keep(old.cells.front()); // what stands for a character that isn't there
    std::size_t next = 0, cut = 0;
    for (const auto& [code, character] : characters) {
        if (!character.glyph) {
            keep(character.old);
            continue;
        }
        const fonts::Letter& letter = (*letters)[next++];
        const Font::Glyph& glyph = *character.glyph;
        Cell cell{code, 0, 0, std::max(1, letter.width) + 2 * margin, row, static_cast<std::int16_t>(letter.left), 0, 0};
        cell.cell = static_cast<std::int16_t>(cell.width);
        cell.rest = static_cast<std::int16_t>(std::lround(glyph.advance() * scale) - letter.left);
        Drawn& one = drawn.emplace_back(Drawn{cell, std::vector<std::uint8_t>(static_cast<std::size_t>(cell.width) * static_cast<std::size_t>(row))});
        bool isCut = false;
        for (int y = 0; y < letter.height; ++y) {
            const int to = line - letter.top + y;
            const auto from = letter.coverage.begin() + static_cast<std::ptrdiff_t>(y) * letter.width;
            if (to >= 0 && to < row)
                std::copy_n(from, letter.width, one.light.begin() + static_cast<std::ptrdiff_t>(to) * cell.width + margin);
            else
                isCut = isCut || std::any_of(from, from + letter.width, [](std::uint8_t c) { return c > 40; });
        }
        cut += isCut;
    }

    // The new sheet, with as many smaller copies as the old one has.
    const Sheet sheet = arrange(drawn, before.width, before.height);
    auto pixels = image::encodeSurfaces(sheet.picture(), image::canEncode(stored.format) ? stored.format : image::PixelFormat::BC1,
                                        std::max(1u, std::min(stored.mipCount + (sheet.width > before.width ? 1u : 0u), image::fullMipCount(static_cast<std::uint32_t>(sheet.width), static_cast<std::uint32_t>(sheet.height)))));
    if (!pixels)
        return std::unexpected(pixels.error());
    stored = std::move(*pixels);
    auto packed = pack.rebuild(sheets, textures);
    if (!packed)
        return std::unexpected(packed.error());

    old.stored.clear();
    old.width = static_cast<std::uint32_t>(sheet.width);
    old.height = static_cast<std::uint32_t>(sheet.height);
    old.cells.clear();
    for (const Drawn& one : drawn)
        old.cells.push_back(one.cell);
    old.slots = std::max(old.slots, old.cells.size());
    old.kerning = kerningOf(font, scale, characters);

    if (missing > 0)
        notes.push_back(std::format("Characters that only the old letters have, which stay as they were: {}.", missing));
    if (characters.size() > known)
        notes.push_back(std::format("New characters that come along: {}.", characters.size() - known));
    if (cut)
        notes.push_back(std::format("Characters that are too high or too deep for a line of the game, so that a little is cut off: {}.", cut));
    if (sheet.width != before.width || sheet.height != before.height)
        notes.push_back(std::format("The sheet of letters is {}x{} now, so that all of them have room.", sheet.width, sheet.height));
    return Files{writeTable(*fonts), std::move(*packed)};
}

} // namespace viewer::games::blur
