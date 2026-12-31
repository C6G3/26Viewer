// Blur's UI files: texture packs (.bpr) and vector layouts (.ipf). Small ones are built here; with BLUR_DIR set, those of the game are read
// too. (Its fonts: test_blur_fonts.cpp.)

#include "TestUtil.hpp"

#include "PakArchive.hpp"
#include "UiLayout.hpp"
#include "UiPack.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <tuple>

using namespace viewer;
using namespace viewer::games::blur;
using Catch::Approx;

namespace {

struct FloatWriter : test::Writer {
    void f(float v) { put(v); }
};

} // namespace

TEST_CASE("Blur UI packs: textures listed, read and replaced in place")
{
    // Two textures: an 8x8 DXT1 with two levels (the second 4x4) and a 4x4 greyscale one.
    ByteBuffer counting;
    for (int i = 0; i < 56; ++i)
        counting.push_back(static_cast<std::byte>(i));
    const ByteBuffer file = test::uiPack({
        {"first", 1, 4, 8, 8, ByteBuffer(counting.begin(), counting.begin() + 32 + 8)}, // says 4 levels; 2 are stored
        {"second", 7, 1, 4, 4, ByteBuffer(counting.begin() + 40, counting.end())},
    });

    const UiPackTextures pack;
    REQUIRE(pack.canRead("bpr", file));
    auto list = pack.list(file);
    REQUIRE(list);
    REQUIRE(list->size() == 2);
    CHECK((*list)[0].name == "first");
    CHECK((*list)[0].format == image::PixelFormat::BC1);
    CHECK((*list)[0].mipCount == 2);
    CHECK((*list)[1].name == "second");
    CHECK((*list)[1].format == image::PixelFormat::L8);
    auto grey = pack.surfaces(file, 1);
    REQUIRE(grey);
    REQUIRE(grey->data.size() == 16);
    CHECK(std::to_integer<int>(grey->data[0]) == 40);

    // Replacing keeps everything else byte for byte.
    image::Surfaces changed = *grey;
    changed.data.assign(16, std::byte{0x7F});
    auto replaced = pack.replace(file, 1, changed);
    REQUIRE(replaced);
    CHECK(replaced->size() == file.size());
    CHECK(pack.surfaces(*replaced, 1)->data == changed.data);
    CHECK(pack.surfaces(*replaced, 0)->data == pack.surfaces(file, 0)->data);
    changed.width = 8; // must stay the same size
    CHECK_FALSE(pack.replace(file, 1, changed));
}

TEST_CASE("Blur UI packs: written anew, with pictures of any size, new ones and other names")
{
    ByteBuffer pixels(8 * 8 / 2, std::byte{0x11});
    const ByteBuffer file = test::uiPack({{"first", 1, 1, 8, 8, pixels}, {"second", 1, 1, 8, 8, pixels}});
    const UiPackTextures pack;
    REQUIRE(pack.canRebuild(file));
    std::vector<NamedTexture> textures;
    for (auto& surfaces : pack.allSurfaces(file))
        textures.push_back({textures.empty() ? "first" : "second", *surfaces});
    CHECK((pack.rebuild(file, textures).value() == file));

    Image picture;
    picture.width = 16;
    picture.height = 4;
    picture.rgba.assign(16 * 4 * 4, 90);
    textures[0].surfaces = image::encodeSurfaces(picture, image::PixelFormat::A8R8G8B8, 1).value();
    textures[1].name = "other";
    textures.push_back({"third", textures[0].surfaces});
    const auto changed = pack.rebuild(file, textures);
    REQUIRE(changed);
    const auto list = pack.list(*changed);
    REQUIRE(list);
    REQUIRE(list->size() == 3);
    CHECK((*list)[0].width == 16);
    CHECK((*list)[0].format == image::PixelFormat::A8R8G8B8);
    CHECK((*list)[1].name == "other");
    CHECK((pack.surfaces(*changed, 1)->data == pixels));
    CHECK((pack.surfaces(*changed, 2)->data == textures[0].surfaces.data));

    // A kind of pixels that the game doesn't know becomes one that it does.
    textures[2].surfaces = image::encodeSurfaces(picture, image::PixelFormat::BC2, 1).value();
    const auto other = pack.rebuild(file, textures);
    REQUIRE(other);
    CHECK((*pack.list(*other))[2].format == image::PixelFormat::BC3);
    textures.clear();
    CHECK_FALSE(pack.rebuild(file, textures));
}

TEST_CASE("Real Blur UI packs (set BLUR_DIR to enable)")
{
    const char* dir = std::getenv("BLUR_DIR");
    if (!dir) {
        SUCCEED("BLUR_DIR not set; skipping");
        return;
    }
    auto pak = PakArchive::open(std::filesystem::path(dir) / "cache" / "root.pak");
    REQUIRE(pak);
    const auto entries = (*pak)->entries();
    const UiPackTextures format;
    std::size_t packs = 0, textures = 0;
    for (std::size_t i = 0; i < entries.size(); ++i) {
        if (!entries[i].path.ends_with(".bpr"))
            continue;
        INFO(entries[i].path);
        ++packs;
        const ByteBuffer data = (*pak)->read(i).value();
        auto list = format.list(data);
        REQUIRE(list);
        textures += list->size();
        // Each texture's pixels decode, and putting them back changes nothing.
        for (std::size_t t = 0; t < list->size(); ++t) {
            auto s = format.surfaces(data, t);
            REQUIRE(s);
            CHECK(image::decodeSurface(s->data, s->format, s->width, s->height));
            if (t == 0)
                CHECK(format.replace(data, t, *s).value() == data);
        }
        // Written anew with the same textures, it is the same file.
        std::vector<NamedTexture> same;
        for (auto& surfaces : format.allSurfaces(data)) {
            REQUIRE(surfaces);
            same.push_back({(*list)[same.size()].name, std::move(*surfaces)});
        }
        REQUIRE(format.canRebuild(data));
        const auto again = format.rebuild(data, same);
        REQUIRE(again);
        CHECK((*again == data));
        if (entries[i].path.ends_with("ui_common.bpr")) {
            CHECK(list->size() == 63);
            CHECK((*list)[1].name == "biz_tile");
            // One of another size and format, a new one, and one less: the others stay as they are.
            Image picture;
            picture.width = 64;
            picture.height = 32;
            picture.rgba.assign(64 * 32 * 4, 200);
            const auto large = image::encodeSurfaces(picture, image::PixelFormat::BC3, image::fullMipCount(64, 32));
            REQUIRE(large);
            same[1].surfaces = *large;
            same.push_back({"brand_new", *large});
            same.erase(same.begin() + 5);
            const auto changed = format.rebuild(data, same);
            REQUIRE(changed);
            const auto now = format.list(*changed);
            REQUIRE(now);
            REQUIRE(now->size() == 63);
            CHECK((*now)[1].width == 64);
            CHECK((*now)[1].format == image::PixelFormat::BC3);
            CHECK(now->back().name == "brand_new");
            for (std::size_t t = 0; t < now->size(); ++t) { // (with as many levels as the one before had)
                INFO((*now)[t].name);
                const ByteBuffer stored = format.surfaces(*changed, t)->data;
                CHECK(std::ranges::equal(stored, ByteSpan(same[t].surfaces.data).first(std::min(stored.size(), same[t].surfaces.data.size()))));
            }
            CHECK((*now)[1].mipCount == 1);
            CHECK(now->back().mipCount == 2);
        }
    }
    CHECK(packs == 4);
    CHECK(textures > 290);
}

TEST_CASE("Blur UI layouts: filled and outlined shapes as triangles, items side by side")
{
    FloatWriter w;
    const auto text = [&](std::string_view s) {
        w.put<std::uint32_t>(static_cast<std::uint32_t>(s.size()));
        w.put(s);
    };
    const auto shape = [&](std::string_view name, bool filled) {
        w.put<std::uint32_t>(1); // a shape
        w.put<std::uint32_t>(7); // id
        text(name);
        w.put<std::uint32_t>(filled ? 1 : 0);
        if (filled) {
            w.f(1);
            w.f(0);
            w.f(0); // red
        }
        w.f(0);
        w.f(0);
        w.f(1); // blue outline
        w.f(filled ? 0 : 4);
        w.put<std::uint8_t>(255);
        w.put<std::uint8_t>(0);
        for (int i = 0; i < 10; ++i)
            w.f(0);
        // A unit square as one fill list (two triangles), or an outline strip of 4 points.
        w.put<std::uint32_t>(filled ? 1 : 0);
        if (filled) {
            w.put<std::uint32_t>(4);
            for (auto [x, y] : {std::pair{0.f, 0.f}, {1.f, 0.f}, {1.f, 1.f}, {0.f, 1.f}}) {
                w.f(x);
                w.f(y);
                for (int i = 0; i < 4; ++i)
                    w.f(0);
            }
        }
        w.put<std::uint32_t>(filled ? 1 : 0);
        if (filled) {
            w.put<std::uint32_t>(6);
            for (std::uint16_t i : {0, 1, 2, 0, 2, 3})
                w.put(i);
        }
        w.put<std::uint32_t>(filled ? 0 : 1);
        if (!filled) {
            w.put<std::uint32_t>(4);
            for (auto [x, y, dx] : {std::tuple{0.f, 0.5f, -2.f}, {0.f, 0.5f, 2.f}, {1.f, 0.5f, -2.f}, {1.f, 0.5f, 2.f}}) {
                w.f(x);
                w.f(y);
                w.f(0);
                w.f(dx);
                for (int i = 0; i < 4; ++i)
                    w.f(0);
            }
        }
    };
    w.put<std::uint32_t>(0x00100000);
    w.put<std::uint32_t>(1); // one layer
    w.put<std::uint32_t>(3);
    w.put<std::uint32_t>(0);
    text("layer 1");
    w.put<std::uint32_t>(2); // two items
    shape("box", true);
    shape("line", false);

    const IpfDecoder decoder;
    REQUIRE(decoder.canDecode("ipf", w.bytes));
    auto drawing = decoder.decode(w.bytes);
    REQUIRE(drawing);
    CHECK(drawing->notes.empty());
    REQUIRE(drawing->shapes.size() == 2);
    CHECK(drawing->shapes[0].triangles.size() == 6);
    CHECK(drawing->shapes[0].color[0] == Approx(1));
    CHECK_FALSE(drawing->shapes[0].outline);
    CHECK(drawing->shapes[1].outline);
    CHECK(drawing->shapes[1].triangles.size() == 6); // a strip of 4 points: 2 triangles
    REQUIRE(drawing->labels.size() == 2);
    CHECK(drawing->labels[0].text == "box");
    CHECK(drawing->labels[1].text == "line");
    CHECK(drawing->labels[1].x > drawing->labels[0].x); // side by side
    CHECK(drawing->width > drawing->height);

    w.bytes.resize(w.bytes.size() - 10);
    CHECK_FALSE(decoder.decode(w.bytes));
}

TEST_CASE("Real Blur UI layouts (set BLUR_DIR to enable)")
{
    const char* dir = std::getenv("BLUR_DIR");
    if (!dir) {
        SUCCEED("BLUR_DIR not set; skipping");
        return;
    }
    auto pak = PakArchive::open(std::filesystem::path(dir) / "cache" / "root.pak");
    REQUIRE(pak);
    const auto entries = (*pak)->entries();
    const IpfDecoder decoder;
    std::size_t read = 0, other = 0, drawn = 0;
    for (std::size_t i = 0; i < entries.size(); ++i) {
        if (!entries[i].path.ends_with(".ipf"))
            continue;
        INFO(entries[i].path);
        auto drawing = decoder.decode((*pak)->read(i).value());
        if (!drawing) {
            CHECK(drawing.error().code == ErrorCode::Unsupported); // console / older versions
            ++other;
            continue;
        }
        ++read;
        CHECK(drawing->notes.empty()); // read to the last byte
        drawn += !drawing->shapes.empty();
    }
    CHECK(read == 71);
    CHECK(drawn == 70); // one minimap holds only its "<bounds>"
    CHECK(other == 4);
}
