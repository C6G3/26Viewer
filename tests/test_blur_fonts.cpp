// Fonts: Blur's outlines (.pf), its letters on sheets (ui_font_eur.dat and .bpr), and those that other programs know (.ttf…), which go into both.
// Small ones are built here; with BLUR_DIR set, the game's own are used too.

#include "FontSheets.hpp"
#include "TestUtil.hpp"

#include "FontFile.hpp"
#include "PakArchive.hpp"
#include "UiFontSheets.hpp"
#include "UiFontTable.hpp"
#include "UiPack.hpp"

#include "viewer/core/FontImport.hpp"
#include "viewer/core/Image.hpp"
#include "viewer/core/RandomAccessFile.hpp"
#include "viewer/core/Vfs.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <map>
#include <sstream>
#include <tuple>

using namespace viewer;
using namespace viewer::games::blur;
using Catch::Approx;
using test::lightAt;
using test::Place;
using test::readFontTable;
using test::sheetIn;
using test::Sheets;
using test::TableFont;

namespace {

struct FontWriter : test::Writer {
    void f(float v) { put(std::bit_cast<std::uint32_t>(v)); }
    void point(float x, float y, std::uint8_t kind)
    {
        f(x);
        f(y);
        put(kind);
    }
};

using Kind = Font::Point::Kind;

std::vector<Font::Point> square(float x, float y, float width, float height)
{
    return {{x, y, Kind::On}, {x + width, y, Kind::On}, {x + width, y + height, Kind::On}, {x, y + height, Kind::On}};
}

} // namespace

TEST_CASE("Blur fonts: outlines with lines and curves, spacing and kerning")
{
    FontWriter w;
    w.put("Tiny", true);
    while (w.bytes.size() < 0x100)
        w.put<std::uint8_t>(0xCD);
    w.put<std::uint32_t>(2); // glyphs
    // 'H': a square from (0, 90) to (100, 190), lines only.
    w.put<std::uint16_t>('H');
    w.f(10);
    w.f(100);
    w.f(12);
    w.put<std::uint32_t>(1);
    w.put<std::uint32_t>(4);
    w.point(0, 90, 0);
    w.point(100, 90, 0);
    w.point(100, 190, 0);
    w.point(0, 190, 0);
    // 'o': a cubic curve and a quadratic one.
    w.put<std::uint16_t>('o');
    w.f(5);
    w.f(80);
    w.f(5);
    w.put<std::uint32_t>(1);
    w.put<std::uint32_t>(6);
    w.point(0, 130, 0);
    w.point(0, 90, 3);
    w.point(80, 90, 0);
    w.point(80, 130, 0);
    w.point(40, 170, 2);
    w.point(0, 130, 0);
    w.put<std::uint32_t>(1); // kerning pairs
    w.put<std::uint16_t>('H');
    w.put<std::uint16_t>('o');
    w.f(-7.5f);

    const PfFontDecoder decoder;
    REQUIRE(decoder.canDecode("pf", w.bytes));
    auto font = decoder.decode(w.bytes);
    REQUIRE(font);
    CHECK(font->name == "Tiny");
    REQUIRE(font->glyphs.size() == 2);
    const Font::Glyph* h = font->find(U'H');
    REQUIRE(h);
    CHECK(h->advance() == Approx(122));
    REQUIRE(h->contours.size() == 1);
    CHECK(h->contours[0].size() == 4);
    const Font::Glyph* o = font->find(U'o');
    REQUIRE(o);
    CHECK(o->contours[0][1].kind == Font::Point::Kind::Cubic);
    CHECK(o->contours[0][4].kind == Font::Point::Kind::Quadratic);
    CHECK(o->contours[0][2].kind == Font::Point::Kind::On);
    CHECK(font->kern(U'H', U'o') == Approx(-7.5f));
    CHECK(font->kern(U'o', U'H') == 0.0f);
    CHECK(font->baseline == Approx(90)); // the bottom of the 'H'
    CHECK(font->notes.empty());

    // Cut short: an error, not a crash.
    w.bytes.resize(0x130);
    CHECK_FALSE(decoder.decode(w.bytes));
}

TEST_CASE("Blur fonts: another font takes the place of one, or becomes a new one")
{
    Font theirs;
    theirs.name = "Theirs";
    theirs.glyphs = {{U'H', 10, 100, 12, {square(0, 90, 100, 200)}}, {U'Q', 5, 80, 5, {square(0, 60, 80, 230)}}};
    std::vector<std::string> notes;
    const PfFontDecoder format;
    const auto old = format.rebuild({}, theirs, "Swis721", notes);
    REQUIRE(old);
    const Font before = format.decode(*old).value();
    CHECK(before.name == "Swis721");

    // Ten times as large, on another line, with a curve at the end of a contour, and without a Q.
    Font mine;
    mine.name = "Mine";
    mine.glyphs = {{U'H', 100, 1500, 100, {square(0, 0, 1500, 2000)}}, {U'z', 0, 500, 0, {square(0, 0, 500, 1000)}}};
    mine.glyphs[0].contours.push_back({{100, 100, Font::Point::Kind::On}, {900, 100, Font::Point::Kind::On}, {500, 900, Font::Point::Kind::Quadratic}});
    mine.kerning = {{U'H', U'H', -200}, {U'z', U'z', 50}};
    notes.clear();
    const auto file = format.rebuild(*old, mine, "ignored", notes);
    REQUIRE(file);
    const auto now = format.decode(*file);
    REQUIRE(now);
    CHECK(now->notes.empty()); // read to the last byte
    CHECK(now->name == "Swis721"); // the game asks for it by its name
    REQUIRE(now->glyphs.size() == 3); // the characters that were there, and a new one
    CHECK(now->find(U'z')->contours[0][2].y - now->find(U'z')->contours[0][0].y == Approx(1000 * (before.find(U'H')->contours[0][2].y - before.find(U'H')->contours[0][0].y) / 2000));
    const Font::Glyph* h = now->find(U'H');
    REQUIRE(h);
    const float scale = before.find(U'H')->contours[0][2].y - before.find(U'H')->contours[0][0].y;
    CHECK(h->contours[0][0].y == Approx(before.find(U'H')->contours[0][0].y)); // on the same line
    CHECK(h->contours[0][2].y == Approx(before.find(U'H')->contours[0][2].y)); // as high
    CHECK(h->width == Approx(1500 * scale / 2000));
    CHECK(h->contours[1].size() == 4); // the curve leads back to where it began
    CHECK(now->kern(U'H', U'H') == Approx(-200 * scale / 2000));
    CHECK(now->find(U'Q')->contours[0][2].y == Approx(before.find(U'Q')->contours[0][2].y)); // stays as it was
    REQUIRE(notes.size() == 2);
    CHECK(notes[0].contains("U+0051"));
    CHECK(notes[1] == "New characters that come along: 1.");

    Font empty;
    empty.name = "Empty";
    CHECK_FALSE(format.rebuild(*old, empty, "", notes));
}

TEST_CASE("Fonts as TrueType files: written and read again")
{
    Font font;
    font.name = "Round";
    font.lineHeight = 480;
    font.baseline = 90;
    font.glyphs = {{U'O', 20, 200, 20, {{{0, 190, Kind::Cubic}, {0, 135, Kind::On}, {45, 90, Kind::On}, {155, 90, Kind::Cubic}, {200, 90, Kind::On}, {200, 190, Kind::On}}}},
                   {U'L', 10, 100, 10, {{{0, 90, Kind::On}, {100, 90, Kind::On}, {100, 130, Kind::On}, {30, 130, Kind::On}, {30, 380, Kind::On}, {0, 380, Kind::On}}}},
                   {U'\u00E9', 5, 90, 5, {{{0, 90, Kind::On}, {90, 90, Kind::Quadratic}, {90, 200, Kind::On}, {0, 200, Kind::On}}}}};
    font.kerning = {{U'L', U'O', -35}, {U'O', U'L', 12}};
    const auto file = fonts::toTrueType(font);
    REQUIRE(file);
    REQUIRE(fonts::isFontFile(*file));
    const auto again = fonts::read(*file);
    REQUIRE(again);
    CHECK(again->name == "Round");
    const float unit = again->find(U'L')->width / 100; // of one in the other
    CHECK(again->find(U'O')->width == Approx(200 * unit).margin(2));
    CHECK(again->find(U'O')->advance() == Approx(240 * unit).margin(2));
    CHECK(again->find(U'\u00E9'));
    CHECK(again->find(U' ')); // every font needs one
    CHECK(again->kern(U'L', U'O') == Approx(-35 * unit).margin(1));
    CHECK(again->kern(U'O', U'L') == Approx(12 * unit).margin(1));
    CHECK_FALSE(fonts::read(asBytes(std::string_view("OTTO, but not a font at all"))));
}

TEST_CASE("Real Blur fonts (set BLUR_DIR to enable)")
{
    const char* dir = std::getenv("BLUR_DIR");
    if (!dir) {
        SUCCEED("BLUR_DIR not set; skipping");
        return;
    }
    auto pak = PakArchive::open(std::filesystem::path(dir) / "cache" / "root.pak");
    REQUIRE(pak);
    const auto entries = (*pak)->entries();
    std::size_t fonts = 0;
    for (std::size_t i = 0; i < entries.size(); ++i) {
        if (!entries[i].path.ends_with(".pf"))
            continue;
        INFO(entries[i].path);
        ++fonts;
        auto font = PfFontDecoder().decode((*pak)->read(i).value());
        REQUIRE(font);
        CHECK(font->notes.empty()); // read to the last byte
        CHECK(font->glyphs.size() >= 75);
        CHECK(font->baseline > 40);
        CHECK(font->lineHeight > 400);
        // As a file for other programs, and back in its own place: nothing to be seen of it.
        const auto ttf = fonts::toTrueType(*font);
        REQUIRE(ttf);
        const auto read = fonts::read(*ttf);
        REQUIRE(read);
        std::vector<std::string> notes;
        const ByteBuffer original = (*pak)->read(i).value();
        const auto back = PfFontDecoder().rebuild(original, *read, "", notes);
        REQUIRE(back);
        const Font again = PfFontDecoder().decode(*back).value();
        CHECK(again.glyphs.size() - font->glyphs.size() <= 1); // (every .ttf has a space, one of these fonts hasn't)
        for (const Font::Glyph& glyph : font->glyphs) {
            INFO(static_cast<unsigned>(glyph.code));
            const Font::Glyph* same = again.find(glyph.code);
            REQUIRE(same);
            CHECK(same->width == Approx(glyph.width).margin(1.5));
            CHECK(same->advance() == Approx(glyph.advance()).margin(1.5));
            CHECK(same->contours.size() == glyph.contours.size());
        }
        // (Some pairs are for characters that the font doesn't have.)
        const auto isUsed = [&](const Font::Kerning& k) { return font->find(k.left) && font->find(k.right) && std::abs(k.amount) >= 1; };
        CHECK(again.kerning.size() >= static_cast<std::size_t>(std::ranges::count_if(font->kerning, isUsed)));
        for (const Font::Kerning& k : again.kerning)
            CHECK(k.amount == Approx(font->kern(k.left, k.right)).margin(1.5));
        if (entries[i].path.ends_with("myerssansboldslant.pf")) {
            CHECK(font->name == "MyersSansBoldSlant");
            CHECK(font->glyphs.size() == 291);
            CHECK(font->kerning.size() == 282);
            REQUIRE(font->find(U'g'));
            CHECK(font->find(U'g')->contours.size() == 2);
        }
    }
    CHECK(fonts == 5);
}

TEST_CASE("Real Blur font table (set BLUR_DIR to enable)")
{
    const char* dir = std::getenv("BLUR_DIR");
    if (!dir) {
        SUCCEED("BLUR_DIR not set; skipping");
        return;
    }
    auto pak = PakArchive::open(std::filesystem::path(dir) / "cache" / "root.pak");
    REQUIRE(pak);
    const auto entries = (*pak)->entries();
    // For the sheets in ui_font_eur.bpr: three fonts, read to the end.
    const auto table = std::ranges::find_if(entries, [](const auto& e) { return e.path.ends_with("ui_font_eur.dat"); });
    REQUIRE(table != entries.end());
    const ByteBuffer bytes = (*pak)->read(static_cast<std::size_t>(table - entries.begin())).value();
    const UiFontTableDecompiler decompiler;
    REQUIRE(decompiler.canDecompile("dat", bytes));
    auto text = decompiler.decompile(bytes);
    REQUIRE(text);
    CHECK(text->contains("font \"E_Swis712\""));
    CHECK(text->contains("font \"E_myerSansBoldSlant\""));
    CHECK(text->contains("char 'A'"));
    CHECK_FALSE(text->contains("not read"));

    // Edited and written back: the line height, a character's spacing and its atlas place.
    REQUIRE(decompiler.canRecompile());
    auto same = decompiler.recompile(bytes, *text, {});
    REQUIRE(same);
    CHECK(*same == bytes);
    std::string edited = *text;
    const std::size_t a = edited.find("char 'A'");
    const std::size_t lineEnd = edited.find('\n', a);
    std::string line = edited.substr(a, lineEnd - a);
    // "char 'A'     at    x    y    w   h     x_offset  width  advance"
    std::istringstream fields(line.substr(line.find(" at ") + 4));
    long x = 0, y = 0, w = 0, h = 0, offset = 0, width = 0, advance = 0;
    fields >> x >> y >> w >> h >> offset >> width >> advance;
    const std::string changed = std::format("char 'A'     at {} {} {} {}   {}      {}   {}", x + 2, y, w + 1, h, offset,
                                            width, advance + 3);
    edited.replace(a, lineEnd - a, changed);
    auto rebuilt = decompiler.recompile(bytes, edited, {});
    REQUIRE(rebuilt);
    CHECK(rebuilt->size() == bytes.size());
    auto again = decompiler.decompile(*rebuilt);
    REQUIRE(again);
    const std::size_t a2 = again->find("char 'A'");
    std::istringstream after(again->substr(a2 + line.find(" at ") + 4, again->find('\n', a2) - a2));
    long x2 = 0, y2 = 0, w2 = 0, h2 = 0, offset2 = 0, width2 = 0, advance2 = 0;
    after >> x2 >> y2 >> w2 >> h2 >> offset2 >> width2 >> advance2;
    CHECK(x2 == x + 2);
    CHECK(y2 == y);
    CHECK(w2 == w + 1);
    CHECK(h2 == h);
    CHECK(advance2 == advance + 3);
}

TEST_CASE("Letters as pixels, and what is asked of every font")
{
    Font font;
    std::vector<Font::Point> hole = square(200, 200, 600, 600);
    std::ranges::reverse(hole);
    font.glyphs = {{U' ', 0, 0, 300, {}},
                   {U'A', 0, 650, 0, {square(0, 0, 650, 1000)}},
                   {U'I', 100, 600, 100, {square(0, 0, 600, 1000)}},
                   {U'O', 0, 1000, 0, {square(0, 0, 1000, 1000), hole}},
                   {U'\u00E9', 0, 100, 0, {square(0, 0, 100, 700)}},
                   {U'\u0416', 0, 100, 0, {square(0, 0, 100, 900)}},
                   {U'\u4F60', 0, 100, 0, {square(0, 0, 100, 900)}}};
    std::vector<const Font::Glyph*> glyphs;
    for (const char32_t code : {U'I', U'O', U'A', U' '})
        glyphs.push_back(font.find(code));
    const auto letters = fonts::draw(glyphs, 0.01f, -200); // the line is two pixels under them
    REQUIRE(letters);
    REQUIRE(letters->size() == 4);
    const fonts::Letter& i = (*letters)[0];
    CHECK(i.left == 1);
    CHECK(i.top == 12);
    CHECK(i.width == 6);
    CHECK(i.height == 10);
    CHECK(std::ranges::all_of(i.coverage, [](std::uint8_t c) { return c == 255; }));
    const fonts::Letter& o = (*letters)[1];
    REQUIRE(o.coverage.size() == 100);
    CHECK(o.coverage[0] == 255);
    CHECK(o.coverage[5 * 10 + 5] == 0); // the hole
    const fonts::Letter& a = (*letters)[2];
    CHECK(a.width == 7);
    CHECK(int{a.coverage[6]} == Approx(128).margin(2)); // half a pixel
    CHECK((*letters)[3].coverage.empty());

    CHECK(fonts::usualCharacters(font, 480) == std::vector<char32_t>{U' ', U'A', U'I', U'O', U'\u00E9', U'\u0416'});
    CHECK(fonts::usualCharacters(font, 3) == std::vector<char32_t>{U' ', U'A', U'I'});
    const auto capital = fonts::capitalOf(font);
    REQUIRE(capital);
    CHECK(capital->code == U'I');
    CHECK(capital->top == 1000);
    CHECK_FALSE(fonts::capitalOf(font, [](char32_t code) { return code != U'I'; }));
}

TEST_CASE("Blur's letters on sheets: another font takes the place of one")
{
    const Sheets game;
    const UiFontSheets format;
    REQUIRE(format.canRead("dat", game.table));
    CHECK_FALSE(format.canRead("dat", ByteSpan(game.table).first(100)));
    CHECK_FALSE(format.canRead("dat", game.pack));
    CHECK(format.sheetsOf("UI_Font_eur.dat") == "UI_Font_eur.bpr");
    const auto list = format.list(game.table);
    REQUIRE(list);
    REQUIRE(list->size() == 2);
    CHECK((*list)[1].name == "Other");

    // A hundred times as large, without an A, with a Q that reaches under the line, and with one that reaches too far.
    Font mine;
    mine.name = "Mine";
    mine.glyphs = {{U'H', 100, 600, 100, {square(0, 0, 600, 1000)}},
                   {U'Q', 50, 700, 50, {square(0, -200, 700, 1200)}},
                   {U'j', 0, 100, 0, {square(0, -400, 100, 1100)}}};
    mine.kerning = {{U'H', U'Q', -200}, {U'Q', U'Q', -20}, {U'H', U'A', -300}};
    std::vector<std::string> notes;
    const auto files = format.rebuild(game.table, game.pack, 0, mine, notes);
    REQUIRE(files);
    const auto now = readFontTable(files->table);
    REQUIRE(now.size() == 2);
    const TableFont& font = now[0];
    CHECK(font.name == "Main");
    CHECK(font.width == 64); // all have room
    CHECK(font.height == 64);
    REQUIRE(font.places.size() == 4);
    const Image sheet = sheetIn(files->sheets, "main_sheet");
    REQUIRE(sheet.width == 64);

    const Place* h = font.find(U'H');
    REQUIRE(h);
    CHECK(h->width == 10); // six pixels and the edges
    CHECK(h->cell == 10);
    CHECK(h->height == 16);
    CHECK(h->offset == 1);
    CHECK(h->rest == 7);
    int wrong = 0;
    for (int y = 0; y < 16; ++y)
        for (int x = 0; x < 10; ++x)
            wrong += (lightAt(sheet, *h, x, y) > 127) != (x >= 2 && x < 8 && y >= 3 && y < 13); // as high as the old one, and on its line
    CHECK(wrong == 0);
    const Place* q = font.find(U'Q');
    REQUIRE(q);
    CHECK(q->width == 12);
    CHECK(q->offset == 0);
    CHECK(q->rest == 8);
    CHECK(lightAt(sheet, *q, 5, 14) > 250); // two pixels under the line
    CHECK(lightAt(sheet, *q, 5, 15) < 40);
    CHECK(lightAt(sheet, *q, 2, 8) == Approx(128).margin(24)); // begins in the middle of a pixel
    CHECK(font.kerning == std::map<std::pair<char, char>, int>{{{'H', 'Q'}, -2}});

    // The A stays, pixel for pixel, and so does everything that isn't this font's.
    const Place *a = font.find(U'A'), *before = game.fonts[0].find(U'A');
    REQUIRE(a);
    CHECK(std::tuple(a->width, a->height, a->offset, a->rest) == std::tuple(before->width, before->height, before->offset, before->rest));
    const Image old = sheetIn(game.pack, "main_sheet");
    for (int y = 0; y < 16; ++y)
        for (int x = 0; x < 12; ++x)
            wrong += std::abs(lightAt(sheet, *a, x, y) - lightAt(old, *before, x, y)) > 8;
    CHECK(wrong == 0);
    const std::size_t other = readFontTable(game.table)[1].begin;
    CHECK(std::ranges::equal(ByteSpan(files->table).subspan(now[1].begin), ByteSpan(game.table).subspan(other)));
    for (const std::size_t index : {1u, 2u})
        CHECK(UiPackTextures().surfaces(files->sheets, index)->data == UiPackTextures().surfaces(game.pack, index)->data);
    REQUIRE(notes.size() == 3);
    CHECK(notes[0].ends_with("which stay as they were: 1."));
    CHECK(notes[1] == "New characters that come along: 2.");
    CHECK(notes[2].ends_with("cut off: 1."));

    // More letters than there is room for: a larger sheet, on which they don't touch.
    for (char32_t code = 0x100; code < 0x100 + 100; ++code)
        mine.glyphs.push_back({code, 0, 1500, 0, {square(0, 0, 1500, 1000)}});
    notes.clear();
    const auto large = format.rebuild(game.table, game.pack, 0, mine, notes);
    REQUIRE(large);
    const TableFont full = readFontTable(large->table)[0];
    CHECK(full.places.size() == 104);
    CHECK(full.width * full.height > 64 * 64);
    CHECK(std::has_single_bit(static_cast<unsigned>(full.width)));
    CHECK(std::has_single_bit(static_cast<unsigned>(full.height)));
    CHECK(sheetIn(large->sheets, "main_sheet").width == static_cast<std::uint32_t>(full.width));
    for (const Place& one : full.places) {
        wrong += one.x < 0 || one.y < 0 || one.x + one.width > full.width || one.y + one.height > full.height;
        for (const Place& two : full.places)
            wrong += &one != &two && one.x < two.x + two.width && two.x < one.x + one.width && one.y < two.y + two.height && two.y < one.y + one.height;
    }
    CHECK(wrong == 0);
    CHECK(notes.back().starts_with("The sheet of letters is "));

    CHECK_FALSE(format.rebuild(game.table, game.pack, 0, Font{}, notes)); // nothing says how large it is
    CHECK_FALSE(format.rebuild(game.table, game.pack, 2, mine, notes));
    CHECK_FALSE(format.rebuild(ByteSpan(game.table).first(400), game.pack, 0, mine, notes));
    CHECK_FALSE(format.rebuild(game.table, ByteSpan(game.pack).first(40), 0, mine, notes));
}

TEST_CASE("A font that people have goes into the files of a game")
{
    const test::TempDir dir("font_import");
    const auto put = [&](const std::string& name, ByteSpan data) { REQUIRE(writeFile(dir.path / name, data)); };
    const Sheets game;
    Font theirs;
    theirs.name = "Theirs";
    theirs.glyphs = {{U'H', 10, 100, 12, {square(0, 90, 100, 200)}}};
    Font mine;
    mine.name = "Mine";
    mine.lineHeight = 1000;
    mine.glyphs = {{U'H', 100, 600, 100, {square(0, 0, 600, 1000)}}, {U'Q', 50, 700, 50, {square(0, -200, 700, 1200)}}};
    std::vector<std::string> notes;
    put("ui/letters.dat", game.table);
    put("ui/letters.bpr", game.pack);
    put("ui/pictures.bpr", game.pack); // has no table
    put("ui/swiss.pf", PfFontDecoder().rebuild({}, theirs, "Swiss", notes).value());
    put("ui/notes.txt", asBytes("H and Q"));
    const std::filesystem::path file = dir.path / "My Letters.ttf";
    put("My Letters.ttf", fonts::toTrueType(mine).value());

    ContentRegistry content;
    registerBuiltinContent(content);
    content.addTextureDictionary(std::make_shared<UiPackTextures>());
    content.addFontDecoder(std::make_shared<PfFontDecoder>());
    content.addSheetFontFormat(std::make_shared<UiFontSheets>());
    Vfs vfs;
    vfs.mountDirectory(dir.path, content);
    const auto node = [&](std::string_view name) -> const VfsNode& { return *vfs.root().child("ui")->child(name); };

    const auto own = fonts::importTarget(vfs, content, node("swiss.pf"));
    REQUIRE(own);
    CHECK(own->file == &node("swiss.pf"));
    CHECK(own->sheets == nullptr);
    for (const char* name : {"letters.dat", "letters.bpr"}) { // the table and the sheets go together, whichever it is
        INFO(name);
        const auto target = fonts::importTarget(vfs, content, node(name));
        REQUIRE(target);
        CHECK(target->file == &node("letters.dat"));
        CHECK(target->sheets == &node("letters.bpr"));
        CHECK(target->fonts.size() == 2);
    }
    CHECK_FALSE(fonts::importTarget(vfs, content, node("pictures.bpr")));
    CHECK_FALSE(fonts::importTarget(vfs, content, node("notes.txt")));
    CHECK_FALSE(fonts::importTarget(vfs, content, vfs.root()));

    const auto one = fonts::importFont(vfs, content, *own, file);
    REQUIRE(one);
    REQUIRE(one->files.size() == 1);
    CHECK(PfFontDecoder().decode(one->files[0].second)->find(U'Q'));
    CHECK_FALSE(fonts::importFont(vfs, content, *own, dir.path / "ui" / "notes.txt")); // not a font
    CHECK_FALSE(fonts::importFont(vfs, content, *own, dir.path / "nothing.ttf"));

    const auto sheets = fonts::importTarget(vfs, content, node("letters.bpr"));
    const std::vector<std::size_t> all{0, 1}, second{1};
    const auto both = fonts::importFont(vfs, content, *sheets, file, all);
    REQUIRE(both);
    REQUIRE(both->files.size() == 2);
    CHECK(both->files[0].first == &node("letters.dat"));
    CHECK(both->files[1].first == &node("letters.bpr"));
    for (const TableFont& font : readFontTable(both->files[0].second))
        CHECK(font.find(U'Q'));
    CHECK(std::ranges::any_of(both->notes, [](const std::string& note) { return note == "Other: New characters that come along: 1."; }));
    const auto last = readFontTable(fonts::importFont(vfs, content, *sheets, file, second)->files[0].second);
    CHECK_FALSE(last[0].find(U'Q'));
    CHECK(last[1].find(U'Q'));
    CHECK_FALSE(fonts::importFont(vfs, content, *sheets, file)); // for none of them

    const auto fresh = fonts::newFont(vfs, content, node("swiss.pf"), file, notes);
    REQUIRE(fresh);
    CHECK(PfFontDecoder().decode(*fresh)->name == "My Letters");
    CHECK_FALSE(fonts::newFont(vfs, content, node("letters.dat"), file, notes));
}

TEST_CASE("Real Blur letters on sheets (set BLUR_DIR to enable)")
{
    const char* dir = std::getenv("BLUR_DIR");
    if (!dir) {
        SUCCEED("BLUR_DIR not set; skipping");
        return;
    }
    auto pak = PakArchive::open(std::filesystem::path(dir) / "cache" / "root.pak");
    REQUIRE(pak);
    const auto entries = (*pak)->entries();
    const auto read = [&](std::string_view path) {
        const auto it = std::ranges::find(entries, path, [](const auto& entry) { return std::string_view(entry.path); });
        REQUIRE(it != entries.end());
        return (*pak)->read(static_cast<std::size_t>(it - entries.begin())).value();
    };
    const ByteBuffer table = read("ui/data/ui_font_eur.dat"), sheets = read("ui/data/ui_font_eur.bpr");
    const UiFontSheets format;
    REQUIRE(format.canRead("dat", table));
    const auto list = format.list(table);
    REQUIRE(list);
    REQUIRE(list->size() == 3);

    // Swiss 721 Heavy is in the game twice: as outlines, and as letters on a sheet. One in the place of the other changes nearly nothing.
    const auto heavy = std::ranges::find(*list, "e_swis712heavy", [](const auto& entry) { return toLower(entry.name); });
    REQUIRE(heavy != list->end());
    CHECK(heavy->about.contains("most of the menus"));
    const std::size_t index = static_cast<std::size_t>(heavy - list->begin());
    const Font outlines = PfFontDecoder().decode(read("ui/data/pf/swis721_hv_bt.pf")).value();
    std::vector<std::string> notes;
    const auto files = format.rebuild(table, sheets, index, outlines, notes);
    REQUIRE(files);
    const auto before = readFontTable(table), after = readFontTable(files->table);
    REQUIRE(after.size() == 3);
    const TableFont &old = before[index], &now = after[index];
    const Image oldSheet = sheetIn(sheets, old.sheet), newSheet = sheetIn(files->sheets, now.sheet);
    CHECK(now.places.size() >= old.places.size());
    CHECK(now.places.front().code == 0); // what is drawn for characters that aren't there
    double difference = 0, light = 0;
    for (const char c : std::string_view("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789")) {
        INFO(c);
        const Place *one = old.find(static_cast<char32_t>(c)), *two = now.find(static_cast<char32_t>(c));
        REQUIRE(one);
        REQUIRE(two);
        CHECK(two->height == one->height);
        CHECK(two->offset + two->rest == Approx(one->offset + one->rest).margin(1.5));
        CHECK(two->width == Approx(one->width).margin(3)); // (theirs are fitted to whole pixels)
        // Laid over each other, from where the pen is.
        for (int y = 0; y < one->height; ++y)
            for (int x = -4; x < one->width + 4; ++x) {
                const int was = lightAt(oldSheet, *one, x, y), is = lightAt(newSheet, *two, x + one->offset - two->offset, y);
                difference += std::abs(was - is);
                light += was;
            }
    }
    CHECK(difference < 0.25 * light);

    // The other two fonts, and their sheets, are what they were.
    for (std::size_t i = 0; i < 3; ++i) {
        if (i == index)
            continue;
        INFO(before[i].name);
        CHECK(std::ranges::equal(ByteSpan(table).subspan(before[i].begin, before[i].end - before[i].begin),
                                 ByteSpan(files->table).subspan(after[i].begin, after[i].end - after[i].begin)));
        CHECK(sheetIn(sheets, before[i].sheet).rgba == sheetIn(files->sheets, after[i].sheet).rgba);
    }
}
