// Fonts as TrueType files. https://learn.microsoft.com/typography/opentype/spec/
//
// All numbers are big-endian. The file is a list of tables; the ones here are those that Windows wants.

#include "viewer/core/Font.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <map>
#include <span>

namespace viewer::fonts {

namespace {

constexpr int kEm = 2048; ///< Units that the height of a line has.

struct Spot {
    int x = 0, y = 0;
    bool isOn = true;
    bool operator==(const Spot&) const = default;
};
using Contour = std::vector<Spot>;

struct Shape {
    char32_t code = 0;
    std::vector<Contour> contours;
    int advance = 0;
    int xMin = 0, yMin = 0, xMax = 0, yMax = 0;
};

class Table {
public:
    void u8(unsigned v) { m_bytes.push_back(static_cast<std::byte>(v & 255u)); }
    void u16(unsigned v)
    {
        u8(v >> 8);
        u8(v);
    }
    void i16(int v) { u16(static_cast<std::uint16_t>(static_cast<std::int16_t>(std::clamp(v, -32768, 32767)))); }
    void u32(std::uint32_t v)
    {
        u16(v >> 16);
        u16(v & 0xFFFFu);
    }
    void text(std::string_view t)
    {
        for (const char c : t)
            u8(static_cast<unsigned char>(c));
    }
    void set16(std::size_t at, unsigned v)
    {
        m_bytes[at] = static_cast<std::byte>(v >> 8 & 255u);
        m_bytes[at + 1] = static_cast<std::byte>(v & 255u);
    }
    void add(const Table& other) { m_bytes.append_range(other.m_bytes); }
    void pad()
    {
        while (m_bytes.size() % 4)
            u8(0);
    }
    [[nodiscard]] std::size_t size() const noexcept { return m_bytes.size(); }
    [[nodiscard]] const ByteBuffer& bytes() const noexcept { return m_bytes; }
    [[nodiscard]] std::uint32_t sum() const noexcept
    {
        std::uint32_t total = 0;
        for (std::size_t i = 0; i < m_bytes.size(); ++i)
            total += std::to_integer<std::uint32_t>(m_bytes[i]) << (24 - 8 * (i % 4));
        return total;
    }

private:
    ByteBuffer m_bytes;
};

struct Exact {
    double x = 0, y = 0;
};
Exact between(Exact a, Exact b, double t) { return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t}; }

/// A curve of the third degree as some of the second, each a piece of it with the control point where the ends' directions
/// meet on average.
void addCubic(std::vector<std::pair<Exact, bool>>& out, Exact a, Exact b, Exact c, Exact d, int depth = 0)
{
    // How far the best single one is off.
    const double dx = d.x - 3 * c.x + 3 * b.x - a.x, dy = d.y - 3 * c.y + 3 * b.y - a.y;
    if (std::hypot(dx, dy) * 0.04811 < 0.4 || depth > 6) {
        out.push_back({{(3 * (b.x + c.x) - a.x - d.x) / 4, (3 * (b.y + c.y) - a.y - d.y) / 4}, false});
        out.push_back({d, true});
        return;
    }
    const Exact ab = between(a, b, 0.5), bc = between(b, c, 0.5), cd = between(c, d, 0.5);
    const Exact abc = between(ab, bc, 0.5), bcd = between(bc, cd, 0.5), middle = between(abc, bcd, 0.5);
    addCubic(out, a, ab, abc, middle, depth + 1);
    addCubic(out, middle, bcd, cd, d, depth + 1);
}

Contour contourOf(const std::vector<Font::Point>& points, double left, double baseline, double scale)
{
    using Kind = Font::Point::Kind;
    const std::size_t n = points.size();
    const auto first = std::ranges::find(points, Kind::On, &Font::Point::kind);
    if (n < 2 || first == points.end())
        return {};
    const auto start = static_cast<std::size_t>(first - points.begin());
    const auto at = [&](std::size_t i) {
        const Font::Point& p = points[(start + i) % n];
        return Exact{(p.x + left) * scale, (p.y - baseline) * scale};
    };
    std::vector<std::pair<Exact, bool>> path{{at(0), true}};
    for (std::size_t i = 1; i <= n;) {
        const Kind kind = points[(start + i) % n].kind;
        if (kind == Kind::Cubic && i + 2 <= n) {
            addCubic(path, path.back().first, at(i), at(i + 1), at(i + 2));
            i += 3;
        } else if (kind == Kind::Quadratic && i + 1 <= n) {
            path.push_back({at(i), false});
            path.push_back({at(i + 1), true});
            i += 2;
        } else {
            path.push_back({at(i), true});
            ++i;
        }
    }
    Contour out;
    for (const auto& [p, isOn] : path) {
        const Spot spot{static_cast<int>(std::lround(p.x)), static_cast<int>(std::lround(p.y)), isOn};
        if (out.empty() || !(out.back() == spot))
            out.push_back(spot);
    }
    while (out.size() > 1 && out.back() == out.front()) // (a contour closes by itself)
        out.pop_back();
    return out.size() < 3 ? Contour{} : out;
}

Table glyphTable(const Shape& shape)
{
    Table t;
    if (shape.contours.empty())
        return t; // a space
    t.i16(static_cast<int>(shape.contours.size()));
    t.i16(shape.xMin);
    t.i16(shape.yMin);
    t.i16(shape.xMax);
    t.i16(shape.yMax);
    unsigned last = 0;
    for (const Contour& c : shape.contours) {
        last += static_cast<unsigned>(c.size());
        t.u16(last - 1);
    }
    t.u16(0); // no instructions
    constexpr unsigned kOn = 1, kShortX = 2, kShortY = 4, kSameX = 16, kSameY = 32;
    Table xs, ys;
    int px = 0, py = 0;
    for (const Contour& c : shape.contours)
        for (const Spot& s : c) {
            unsigned flags = s.isOn ? kOn : 0;
            const auto put = [&flags](Table& to, int by, unsigned isShort, unsigned isSame) {
                if (by == 0) {
                    flags |= isSame;
                } else if (std::abs(by) < 256) {
                    flags |= isShort | (by > 0 ? isSame : 0u);
                    to.u8(static_cast<unsigned>(std::abs(by)));
                } else {
                    to.i16(by);
                }
            };
            put(xs, s.x - px, kShortX, kSameX);
            put(ys, s.y - py, kShortY, kSameY);
            px = s.x;
            py = s.y;
            t.u8(flags);
        }
    t.add(xs);
    t.add(ys);
    t.pad();
    return t;
}

/// Which glyph a character has: runs of characters that follow each other, as do their glyphs.
Table characterMap(const std::vector<Shape>& shapes)
{
    struct Run {
        std::uint32_t first, last, glyph;
    };
    std::vector<Run> runs, all;
    for (std::size_t g = 1; g < shapes.size(); ++g) {
        const std::uint32_t code = shapes[g].code;
        for (auto* list : {&runs, &all}) {
            if (list == &runs && code >= 0xFFFF)
                continue;
            if (!list->empty() && list->back().last + 1 == code && list->back().glyph + (code - list->back().first) == g)
                list->back().last = code;
            else
                list->push_back({code, code, static_cast<std::uint32_t>(g)});
        }
    }
    const bool isWide = !all.empty() && all.back().last > 0xFFFF;
    runs.push_back({0xFFFF, 0xFFFF, 0});
    Table narrow;
    const auto count = static_cast<unsigned>(runs.size());
    unsigned power = 1, exponent = 0;
    for (; power * 2 <= count; power *= 2)
        ++exponent;
    narrow.u16(4);
    narrow.u16(16 + 8 * count);
    narrow.u16(0);
    narrow.u16(2 * count);
    narrow.u16(2 * power);
    narrow.u16(exponent);
    narrow.u16(2 * (count - power));
    for (const Run& r : runs)
        narrow.u16(r.last);
    narrow.u16(0);
    for (const Run& r : runs)
        narrow.u16(r.first);
    for (const Run& r : runs)
        narrow.u16(r.first == 0xFFFF ? 1u : (r.glyph - r.first) & 0xFFFFu);
    for (std::size_t i = 0; i < runs.size(); ++i)
        narrow.u16(0);

    Table t;
    t.u16(0);
    t.u16(isWide ? 3 : 2);
    const std::uint32_t begin = isWide ? 28 : 20;
    for (const unsigned platform : {0u, 3u}) {
        t.u16(platform);
        t.u16(platform == 0 ? 3 : 1);
        t.u32(begin);
    }
    if (isWide) {
        t.u16(3);
        t.u16(10);
        t.u32(begin + static_cast<std::uint32_t>(narrow.size()));
    }
    t.add(narrow);
    if (isWide) {
        t.u16(12);
        t.u16(0);
        t.u32(16 + 12 * static_cast<std::uint32_t>(all.size()));
        t.u32(0);
        t.u32(static_cast<std::uint32_t>(all.size()));
        for (const Run& r : all) {
            t.u32(r.first);
            t.u32(r.last);
            t.u32(r.glyph);
        }
    }
    return t;
}

Table nameTable(const std::string& name)
{
    std::string family;
    for (const char c : name) // names are plain letters here: what a .pf says
        family += static_cast<unsigned char>(c) >= 0x20 && static_cast<unsigned char>(c) < 0x7F ? c : ' ';
    if (family.empty())
        family = "Font";
    std::string post;
    for (const char c : family)
        if (!std::string_view(" ()[]{}<>/%").contains(c) && post.size() < 63)
            post += c;
    const std::pair<unsigned, std::string> texts[] = {{1, family},           {2, "Regular"},      {3, family + " (26Viewer)"},
                                                      {4, family},           {5, "Version 1.000"}, {6, post}};
    Table t, strings;
    t.u16(0);
    t.u16(static_cast<unsigned>(std::size(texts)));
    t.u16(6 + 12 * static_cast<unsigned>(std::size(texts)));
    for (const auto& [id, text] : texts) {
        for (const unsigned value : {3u, 1u, 0x409u, id, static_cast<unsigned>(text.size() * 2), static_cast<unsigned>(strings.size())})
            t.u16(value);
        for (const char c : text)
            strings.u16(static_cast<unsigned char>(c));
    }
    t.add(strings);
    return t;
}

Table kerningTable(const Font& font, const std::map<char32_t, unsigned>& glyphs, double scale)
{
    std::map<std::uint32_t, int> pairs;
    for (const Font::Kerning& k : font.kerning) {
        const auto left = glyphs.find(k.left), right = glyphs.find(k.right);
        const int by = static_cast<int>(std::lround(k.amount * scale));
        if (left != glyphs.end() && right != glyphs.end() && by != 0)
            pairs.try_emplace(left->second << 16 | right->second, by);
    }
    Table t;
    if (pairs.empty())
        return t;
    constexpr std::size_t kMost = 10920; // more don't fit into one list
    const auto count = static_cast<unsigned>(std::min(pairs.size(), kMost));
    unsigned power = 1, exponent = 0;
    for (; power * 2 <= count; power *= 2)
        ++exponent;
    for (const unsigned value : {0u, 1u, 0u, 14 + 6 * count, 1u, count, 6 * power, exponent, 6 * (count - power)})
        t.u16(value);
    unsigned written = 0;
    for (const auto& [pair, by] : pairs) {
        if (written++ == count)
            break;
        t.u32(pair);
        t.i16(by);
    }
    return t;
}

} // namespace

Result<ByteBuffer> toTrueType(const Font& font)
{
    if (font.glyphs.empty())
        return fail(ErrorCode::NotFound, "the font has no characters");
    if (font.glyphs.size() > 65000)
        return fail(ErrorCode::Unsupported, "{} characters are too many for one .ttf file", font.glyphs.size());
    const double scale = font.lineHeight > 0 ? kEm / static_cast<double>(font.lineHeight) : 1.0;

    // The first one is shown for characters that the font hasn't got: an empty box.
    std::vector<Shape> shapes(1);
    shapes[0].contours = {{{100, 0}, {100, 1400}, {900, 1400}, {900, 0}}, {{200, 100}, {800, 100}, {800, 1300}, {200, 1300}}};
    shapes[0].advance = 1000;
    std::vector<const Font::Glyph*> order;
    for (const Font::Glyph& glyph : font.glyphs)
        order.push_back(&glyph);
    std::ranges::stable_sort(order, {}, [](const Font::Glyph* g) { return g->code; });
    for (const Font::Glyph* glyph : order) {
        if (shapes.back().code == glyph->code && shapes.size() > 1)
            continue; // the same character twice
        Shape& shape = shapes.emplace_back();
        shape.code = glyph->code;
        shape.advance = std::clamp(static_cast<int>(std::lround(glyph->advance() * scale)), 0, 65535);
        for (const auto& points : glyph->contours)
            if (Contour contour = contourOf(points, glyph->leftSpace, font.baseline, scale); !contour.empty())
                shape.contours.push_back(std::move(contour));
    }
    if (!font.find(U' ')) { // the game has none for a few fonts: without one, programs show a box between words
        Shape space;
        space.code = U' ';
        space.advance = kEm * 3 / 10;
        shapes.insert(std::ranges::find_if(shapes.begin() + 1, shapes.end(), [](const Shape& s) { return s.code > U' '; }), space);
    }
    int xMin = 0, yMin = 0, xMax = 0, yMax = 0, widest = 0, farRight = 0, smallestRight = std::numeric_limits<int>::max();
    std::size_t mostPoints = 0, mostContours = 0;
    std::map<char32_t, unsigned> glyphs;
    for (std::size_t g = 0; g < shapes.size(); ++g) {
        Shape& shape = shapes[g];
        if (g)
            glyphs.emplace(shape.code, static_cast<unsigned>(g));
        std::size_t points = 0;
        for (bool isFirst = true; const Contour& contour : shape.contours)
            for (const Spot& s : contour) {
                shape.xMin = isFirst ? s.x : std::min(shape.xMin, s.x);
                shape.yMin = isFirst ? s.y : std::min(shape.yMin, s.y);
                shape.xMax = isFirst ? s.x : std::max(shape.xMax, s.x);
                shape.yMax = isFirst ? s.y : std::max(shape.yMax, s.y);
                isFirst = false;
                ++points;
            }
        xMin = std::min(xMin, shape.xMin);
        yMin = std::min(yMin, shape.yMin);
        xMax = std::max(xMax, shape.xMax);
        yMax = std::max(yMax, shape.yMax);
        widest = std::max(widest, shape.advance);
        farRight = std::max(farRight, shape.xMax);
        smallestRight = std::min(smallestRight, shape.advance - shape.xMax);
        mostPoints = std::max(mostPoints, points);
        mostContours = std::max(mostContours, shape.contours.size());
    }
    if (std::min(xMin, yMin) < -32768 || std::max(xMax, yMax) > 32767)
        return fail(ErrorCode::Unsupported, "a character is too large for a .ttf file");

    const int ascent = std::max(yMax, static_cast<int>(std::lround((font.lineHeight - font.baseline) * scale))), descent = std::min(yMin, 0);
    Table glyf, loca, hmtx;
    for (const Shape& shape : shapes) {
        loca.u32(static_cast<std::uint32_t>(glyf.size()));
        glyf.add(glyphTable(shape));
        hmtx.u16(static_cast<unsigned>(shape.advance));
        hmtx.i16(shape.xMin);
    }
    loca.u32(static_cast<std::uint32_t>(glyf.size()));
    const auto count = static_cast<unsigned>(shapes.size());

    Table head;
    head.u32(0x00010000);
    head.u32(0x00010000);
    head.u32(0); // the sum of the whole file goes here
    head.u32(0x5F0F3CF5);
    head.u16(0x000B);
    head.u16(kEm);
    for (int i = 0; i < 2; ++i) { // made and changed: a fixed day, so that the same font gives the same file
        head.u32(0);
        head.u32(0xE4000000);
    }
    for (const int v : {xMin, yMin, xMax, yMax})
        head.i16(v);
    head.u16(0);
    head.u16(8);
    head.i16(2);
    head.i16(1); // long offsets
    head.i16(0);

    Table hhea;
    hhea.u32(0x00010000);
    hhea.i16(ascent);
    hhea.i16(descent);
    hhea.i16(0);
    hhea.u16(static_cast<unsigned>(widest));
    hhea.i16(xMin);
    hhea.i16(smallestRight);
    hhea.i16(farRight);
    hhea.i16(1);
    for (int i = 0; i < 7; ++i)
        hhea.i16(0);
    hhea.u16(count);

    Table maxp;
    maxp.u32(0x00010000);
    maxp.u16(count);
    maxp.u16(static_cast<unsigned>(mostPoints));
    maxp.u16(static_cast<unsigned>(mostContours));
    for (const unsigned v : {0u, 0u, 2u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u})
        maxp.u16(v);

    const auto heightOf = [&](char32_t c, int usual) {
        const auto it = glyphs.find(c);
        return it == glyphs.end() ? usual : shapes[it->second].yMax;
    };
    long long advances = 0;
    for (const Shape& shape : shapes)
        advances += shape.advance;
    Table os2;
    os2.u16(4);
    os2.i16(static_cast<int>(advances / static_cast<long long>(shapes.size())));
    os2.u16(400);
    os2.u16(5);
    os2.u16(0);
    for (const int v : {1331, 1433, 0, 287, 1331, 1433, 0, 983, 102, 530, 0}) // small letters above and below, and the line through
        os2.i16(v);
    for (int i = 0; i < 10; ++i)
        os2.u8(0);
    for (const std::uint32_t v : {1u, 0u, 0u, 0u})
        os2.u32(v);
    os2.text("26VW");
    os2.u16(0x40);
    os2.u16(std::min<std::uint32_t>(glyphs.begin()->first, 0xFFFF));
    os2.u16(std::min<std::uint32_t>(glyphs.rbegin()->first, 0xFFFF));
    os2.i16(ascent);
    os2.i16(descent);
    os2.i16(0);
    os2.u16(static_cast<unsigned>(std::max(ascent, 0)));
    os2.u16(static_cast<unsigned>(-descent));
    os2.u32(1);
    os2.u32(0);
    os2.i16(heightOf(U'x', kEm / 2));
    os2.i16(heightOf(U'H', kEm * 7 / 10));
    os2.u16(0);
    os2.u16(0x20);
    os2.u16(1);

    Table post;
    post.u32(0x00030000);
    post.u32(0);
    post.i16(-150);
    post.i16(100);
    for (int i = 0; i < 5; ++i)
        post.u32(0);

    std::map<std::string_view, Table> tables; // sorted, as they have to be
    tables.emplace("OS/2", std::move(os2));
    tables.emplace("cmap", characterMap(shapes));
    tables.emplace("glyf", std::move(glyf));
    tables.emplace("head", std::move(head));
    tables.emplace("hhea", std::move(hhea));
    tables.emplace("hmtx", std::move(hmtx));
    if (Table kern = kerningTable(font, glyphs, scale); kern.size())
        tables.emplace("kern", std::move(kern));
    tables.emplace("loca", std::move(loca));
    tables.emplace("maxp", std::move(maxp));
    tables.emplace("name", nameTable(font.name));
    tables.emplace("post", std::move(post));

    const auto number = static_cast<unsigned>(tables.size());
    unsigned power = 1, exponent = 0;
    for (; power * 2 <= number; power *= 2)
        ++exponent;
    Table file, body;
    file.u32(0x00010000);
    for (const unsigned v : {number, 16 * power, exponent, 16 * (number - power)})
        file.u16(v);
    std::size_t headAt = 0;
    for (auto& [tag, table] : tables) {
        const std::size_t at = 12 + 16 * tables.size() + body.size();
        if (tag == "head")
            headAt = at;
        file.text(tag);
        file.u32(table.sum());
        file.u32(static_cast<std::uint32_t>(at));
        file.u32(static_cast<std::uint32_t>(table.size()));
        body.add(table);
        body.pad();
    }
    file.add(body);
    ByteBuffer out = file.bytes();
    storeScalar(out, headAt + 8, std::byteswap(std::uint32_t{0xB1B0AFBA} - file.sum()));
    return out;
}

} // namespace viewer::fonts
