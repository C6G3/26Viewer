// Models as .glb and pictures as .png: read back piece by piece.

#include "TestUtil.hpp"

#include "viewer/core/Compression.hpp"
#include "viewer/core/Gltf.hpp"
#include "viewer/core/Json.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <utility>

using namespace viewer;
using Catch::Approx;

namespace {

/// A .glb file taken apart again.
struct Glb {
    json::Value document;
    ByteSpan binary;

    explicit Glb(ByteSpan file)
    {
        REQUIRE(file.size() > 28);
        CHECK(loadScalar<std::uint32_t>(file, 0) == 0x46546C67);
        CHECK(loadScalar<std::uint32_t>(file, 4) == 2);
        CHECK(loadScalar<std::uint32_t>(file, 8) == file.size());
        const std::size_t text = loadScalar<std::uint32_t>(file, 12);
        CHECK(text % 4 == 0);
        document = json::parse({reinterpret_cast<const char*>(file.data()) + 20, text}).value();
        binary = file.subspan(20 + text + 8);
        CHECK(loadScalar<std::uint32_t>(file, 20 + text) == binary.size());
    }

    const json::Value& at(std::string_view list, double index) const
    {
        return document[list].asArray().at(static_cast<std::size_t>(index));
    }
    ByteSpan block(double view) const
    {
        const json::Value& v = at("bufferViews", view);
        return binary.subspan(static_cast<std::size_t>(v["byteOffset"].asNumber()),
                              static_cast<std::size_t>(v["byteLength"].asNumber()));
    }
    template <typename T>
    std::vector<T> values(double accessor) const
    {
        const ByteSpan data = block(at("accessors", accessor)["bufferView"].asNumber());
        std::vector<T> out(data.size() / sizeof(T));
        std::memcpy(out.data(), data.data(), out.size() * sizeof(T));
        return out;
    }
    const json::Value& node(std::string_view name) const
    {
        for (const json::Value& n : document["nodes"].asArray())
            if (n["name"].asString() == name)
                return n;
        FAIL("no node " << name);
        return document;
    }
};

/// A left-handed model: a body, and a door hinged at (1, 0, 2), turned a quarter around y.
Mesh twoParts()
{
    Mesh mesh;
    mesh.leftHanded = true;
    mesh.nodes.push_back({"body", -1, {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 5, 0}});
    mesh.nodes.push_back({"door", 0, {0, 0, -1, 0, 1, 0, 1, 0, 0, 1, 5, 2}});
    mesh.positions = {0, 0, 0, 1, 0, 0, 0, 1, 0, /* the door's: */ 1, 5, 2, 1, 5, 1, 1, 6, 2};
    mesh.normals = {0, 0, 1, 0, 0, 1, 0, 0, 1, 1, 0, 0, 1, 0, 0, 1, 0, 0};
    mesh.uvs = {0, 0, 1, 0, 0, 1, 0.25f, 0.5f, 1, 0, 0, 1};
    mesh.indices = {0, 1, 2, 3, 4, 5, 2, 1, 0};
    Image red{2, 1, {255, 0, 0, 255, 0, 0, 0, 0}, "", 1, 1};
    mesh.textures.push_back({"paint_1", red, {}});

    Mesh::Part body;
    body.name = "body";
    body.shader = "veh_Paint_a_b_c.fx";
    body.material = "Material 3";
    body.node = 0;
    body.lods = {{0, 3}, {6, 3}};
    body.constants.push_back({"g_MattParams", {0.5f, 2.0f}});
    Mesh::Part door = body;
    door.name = "door";
    door.shader = "veh_Alpha.fx";
    door.material = "Material 4";
    door.node = 1;
    door.lods = {{3, 3}};
    door.textures = {{"g_BumpTexture", -1}, {"g_MeshTexture", 0}};
    Mesh::Part shadow = body;
    shadow.shadow = true;
    shadow.node = -1;
    shadow.name = "shadow";
    mesh.parts = {body, door, shadow};
    return mesh;
}

} // namespace

TEST_CASE("A model as .glb keeps its nodes, materials and textures")
{
    const Mesh mesh = twoParts();
    const auto file = mesh::toGlb(mesh);
    REQUIRE(file);
    const Glb glb(*file);
    CHECK(glb.document["asset"]["version"].asString() == "2.0");
    REQUIRE(glb.document["nodes"].asArray().size() == 2); // no shadow, no lower level
    REQUIRE(glb.document["scenes"].asArray()[0]["nodes"].asArray().size() == 1);

    // The tree: the door is a child of the body, placed relative to it, with x mirrored.
    const json::Value& body = glb.node("body");
    REQUIRE(body["children"].asArray().size() == 1);
    CHECK(body["matrix"].asArray()[13].asNumber() == 5);
    const json::Array& place = glb.node("door")["matrix"].asArray();
    REQUIRE(place.size() == 16);
    CHECK(place[12].asNumber() == -1);
    CHECK(place[13].asNumber() == 0);
    CHECK(place[14].asNumber() == 2);

    // The door's corners are relative to its hinge: the first one is the hinge itself.
    const json::Value& door = glb.at("meshes", glb.node("door")["mesh"].asNumber())["primitives"].asArray()[0];
    const auto positions = glb.values<float>(door["attributes"]["POSITION"].asNumber());
    REQUIRE(positions.size() == 9);
    CHECK(positions[0] == Approx(0).margin(1e-6));
    CHECK(positions[1] == Approx(0).margin(1e-6));
    CHECK(positions[2] == Approx(0).margin(1e-6));
    // Placed back into the model they are where they were, but mirrored.
    const auto placed = [&](std::size_t corner, std::size_t axis) {
        double sum = place[12 + axis].asNumber() + (axis == 1 ? 5 : 0);
        for (std::size_t i = 0; i < 3; ++i)
            sum += static_cast<double>(positions[3 * corner + i]) * place[4 * i + axis].asNumber();
        return sum;
    };
    const std::array<std::array<double, 3>, 3> wanted{{{-1, 5, 2}, {-1, 6, 2}, {-1, 5, 1}}}; // (the order changes too)
    for (std::size_t corner = 0; corner < 3; ++corner)
        for (std::size_t axis = 0; axis < 3; ++axis)
            CHECK(placed(corner, axis) == Approx(wanted[corner][axis]).margin(1e-6));
    CHECK(glb.values<std::uint32_t>(door["indices"].asNumber()) == std::vector<std::uint32_t>{0, 1, 2});
    CHECK(glb.values<float>(door["attributes"]["TEXCOORD_0"].asNumber())[1] == 0.5f);
    const json::Value& accessor = glb.at("accessors", door["attributes"]["POSITION"].asNumber());
    CHECK(accessor["min"].asArray()[0].asNumber() == std::min({positions[0], positions[3], positions[6]}));

    // Materials: named after the effect, everything the file says about them as extras.
    const json::Value& paint = glb.at("materials", 0);
    CHECK(paint["name"].asString() == "veh_Paint_a_b_c_3");
    CHECK(paint["extras"]["shader"].asString() == "veh_Paint_a_b_c.fx");
    CHECK(paint["extras"]["constants"]["g_MattParams"].asArray()[1].asNumber() == 2);
    CHECK(paint["alphaMode"].isNull());
    const json::Value& alpha = glb.at("materials", door["material"].asNumber());
    CHECK(alpha["name"].asString() == "veh_Alpha_4");
    CHECK(alpha["alphaMode"].asString() == "MASK"); // half of its picture is see-through
    CHECK(alpha["extras"]["textures"]["g_MeshTexture"].asString() == "paint_1");
    CHECK(alpha["extras"]["textures"]["g_BumpTexture"].asString() == "(not in the file)");
    CHECK(alpha["pbrMetallicRoughness"]["baseColorTexture"]["index"].asNumber(-1) == 0);
    const json::Value& image = glb.at("images", 0);
    CHECK(image["name"].asString() == "paint_1");
    const ByteSpan png = glb.block(image["bufferView"].asNumber());
    CHECK(cstringAt(png, 1).starts_with("PNG"));

    // On request also the rest, under nodes of its own.
    const auto everything = mesh::toGlb(mesh, {.everything = true});
    REQUIRE(everything);
    const Glb all(*everything);
    CHECK(all.document["scenes"].asArray()[0]["nodes"].asArray().size() == 3);
    CHECK(all.node("LOD1")["children"].asArray().size() == 1);
    CHECK(all.node("Shadow")["children"].asArray().size() == 1);

    CHECK_FALSE(mesh::toGlb(Mesh{}));
    Mesh broken = mesh;
    broken.indices[1] = 99;
    CHECK_FALSE(mesh::toGlb(broken));
}

TEST_CASE("Pictures are written as PNG")
{
    // A gradient, so that several of the filters get used; with and without alpha.
    Image image{13, 9, {}, "", 1, 1};
    for (std::uint32_t y = 0; y < image.height; ++y)
        for (std::uint32_t x = 0; x < image.width; ++x)
            for (const std::uint32_t value : {x * 17, y * 23 + x, x * y * 3, 255u})
                image.rgba.push_back(static_cast<std::uint8_t>(value));
    for (const bool solid : {true, false}) {
        if (!solid)
            image.rgba[4 * 20 + 3] = 7;
        const auto png = image::encodePng(image);
        REQUIRE(png);
        const std::size_t channels = solid ? 3 : 4;
        CHECK(loadScalar<std::uint32_t>(*png, 16, std::endian::big) == image.width);
        CHECK(loadScalar<std::uint32_t>(*png, 20, std::endian::big) == image.height);
        CHECK(std::to_integer<int>((*png)[25]) == (solid ? 2 : 6));
        const std::size_t size = loadScalar<std::uint32_t>(*png, 33, std::endian::big);
        CHECK(loadScalar<std::uint32_t>(*png, 41 + size, std::endian::big)
              == compression::crc32(ByteSpan(*png).subspan(37, size + 4)));
        const auto rows = compression::inflateZlib(ByteSpan(*png).subspan(41, size),
                                                   image.height * (1 + image.width * channels));
        REQUIRE(rows);

        // Undo the filters: the picture must come out again.
        std::vector<int> above(image.width * channels, 0), row = above;
        std::size_t at = 0;
        for (std::size_t y = 0; y < image.height; ++y) {
            const int filter = std::to_integer<int>((*rows)[at++]);
            for (std::size_t i = 0; i < row.size(); ++i) {
                const int left = i >= channels ? row[i - channels] : 0;
                const int corner = i >= channels ? above[i - channels] : 0;
                const int guess = left + above[i] - corner;
                const int d[3] = {std::abs(guess - left), std::abs(guess - above[i]), std::abs(guess - corner)};
                const int nearest = d[0] <= d[1] && d[0] <= d[2] ? left : d[1] <= d[2] ? above[i] : corner;
                const int expected[5] = {0, left, above[i], (left + above[i]) / 2, nearest};
                row[i] = (std::to_integer<int>((*rows)[at++]) + expected[filter]) & 255;
                CHECK(row[i] == image.rgba[(y * image.width + i / channels) * 4 + i % channels]);
            }
            above = row;
        }
        const auto again = image::decodePng(*png);
        REQUIRE(again);
        CHECK(again->width == image.width);
        CHECK(again->height == image.height);
        CHECK(again->rgba == image.rgba);
    }
    CHECK_FALSE(image::encodePng(Image{}));
}

namespace {

void putBig(ByteBuffer& out, std::uint32_t value)
{
    for (const int shift : {24, 16, 8, 0})
        out.push_back(static_cast<std::byte>(value >> shift));
}

ByteBuffer bytesOf(std::initializer_list<int> values)
{
    ByteBuffer out;
    for (const int value : values)
        out.push_back(static_cast<std::byte>(value));
    return out;
}

/// A .png file: its header, the pieces given, and `rows` packed.
ByteBuffer pngFile(std::uint32_t width, std::uint32_t height, int depth, int kind, bool interlaced, ByteSpan rows,
                   std::initializer_list<std::pair<std::string_view, ByteBuffer>> more = {})
{
    ByteBuffer out = bytesOf({0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'});
    const auto chunk = [&](std::string_view type, ByteSpan data) {
        putBig(out, static_cast<std::uint32_t>(data.size()));
        const std::size_t start = out.size();
        out.append_range(asBytes(type));
        out.append_range(data);
        putBig(out, compression::crc32(ByteSpan(out).subspan(start)));
    };
    ByteBuffer header;
    putBig(header, width);
    putBig(header, height);
    header.append_range(bytesOf({depth, kind, 0, 0, interlaced ? 1 : 0}));
    chunk("IHDR", header);
    for (const auto& [type, data] : more)
        chunk(type, data);
    // In two pieces: together they are the packed rows.
    const ByteBuffer packed = compression::deflateZlib(rows).value();
    chunk("IDAT", ByteSpan(packed).first(3));
    chunk("IDAT", ByteSpan(packed).subspan(3));
    chunk("IEND", {});
    return out;
}

/// The picture's pixels as 0xRRGGBBAA.
std::vector<std::uint32_t> pixelsOf(ByteSpan file)
{
    const auto image = image::decodePng(file);
    INFO((image ? "" : image.error().message));
    REQUIRE(image);
    REQUIRE(image->rgba.size() == std::size_t{image->width} * image->height * 4);
    std::vector<std::uint32_t> out;
    for (std::size_t at = 0; at < image->rgba.size(); at += 4)
        out.push_back(loadScalar<std::uint32_t>(std::as_bytes(std::span(image->rgba)), at, std::endian::big));
    return out;
}

} // namespace

TEST_CASE("PNG pictures of every kind are read")
{
    using Pixels = std::vector<std::uint32_t>;
    // Grey: 1 bit (white is see-through), 2 bits, 16 bits; grey with alpha.
    CHECK(pixelsOf(pngFile(3, 2, 1, 0, false, bytesOf({0, 0b10100000, 0, 0b01000000}), {{"tRNS", bytesOf({0, 1})}}))
          == Pixels{0xFFFFFF00, 0x000000FF, 0xFFFFFF00, 0x000000FF, 0xFFFFFF00, 0x000000FF});
    CHECK(pixelsOf(pngFile(4, 1, 2, 0, false, bytesOf({0, 0b00011011})))
          == Pixels{0x000000FF, 0x555555FF, 0xAAAAAAFF, 0xFFFFFFFF});
    CHECK(pixelsOf(pngFile(2, 1, 16, 0, false, bytesOf({0, 0x80, 0x00, 0xFF, 0xFF}))) == Pixels{0x808080FF, 0xFFFFFFFF});
    CHECK(pixelsOf(pngFile(2, 1, 8, 4, false, bytesOf({1, 10, 200, 5, 1}))) == Pixels{0x0A0A0AC8, 0x0F0F0FC9});
    // Colour with one colour that is see-through, and colour with alpha in 16 bits.
    CHECK(pixelsOf(pngFile(2, 1, 8, 2, false, bytesOf({0, 1, 2, 3, 1, 2, 4}), {{"tRNS", bytesOf({0, 1, 0, 2, 0, 3})}}))
          == Pixels{0x01020300, 0x010204FF});
    CHECK(pixelsOf(pngFile(1, 2, 16, 6, false, bytesOf({0, 1, 0, 2, 0, 3, 0, 4, 0, 2, 1, 0, 1, 0, 1, 0, 1, 0})))
          == Pixels{0x01020304, 0x02030405});
    // A palette of three colours, the second half see-through, four bits each.
    const auto colours = bytesOf({1, 2, 3, 4, 5, 6, 7, 8, 9});
    CHECK(pixelsOf(pngFile(3, 1, 4, 3, false, bytesOf({0, 0x21, 0x00}), {{"PLTE", colours}, {"tRNS", bytesOf({255, 128})}}))
          == Pixels{0x070809FF, 0x04050680, 0x010203FF});
    const auto missing = image::decodePng(pngFile(3, 1, 4, 3, false, bytesOf({0, 0x23, 0x00}), {{"PLTE", colours}}));
    REQUIRE_FALSE(missing);
    CHECK(missing.error().message.find("palette") != std::string::npos);

    // Interlaced: the pixels of a 5x5 picture in the order the seven runs hold them.
    const auto interlaced = bytesOf({
        0, 0,                         // from (0, 0), every 8th
        0, 4,                         // from (4, 0), every 8th
        0, 20, 24,                    // row 4, every 4th
        0, 2,  0, 22,                 // from (2, 0), every 4th
        0, 10, 12, 14,                // row 2, every 2nd
        0, 1,  3,  0, 11, 13, 0, 21, 23, // the odd ones of rows 0, 2 and 4
        0, 5,  6,  7, 8,  9,  0, 15, 16, 17, 18, 19, // rows 1 and 3
    });
    const Pixels inOrder = pixelsOf(pngFile(5, 5, 8, 0, true, interlaced));
    for (std::uint32_t i = 0; i < inOrder.size(); ++i)
        CHECK(inOrder[i] == i * 0x01010100 + 0xFF);
}

TEST_CASE("Broken PNG files are refused, not read past their end")
{
    const ByteBuffer fine = pngFile(4, 3, 8, 6, false, ByteBuffer(3 * 17, std::byte{1}));
    REQUIRE(image::decodePng(fine));
    for (std::size_t size = 0; size < fine.size(); ++size)
        CHECK_FALSE(image::decodePng(ByteSpan(fine).first(size)));
    for (std::size_t at = 0; at < fine.size(); ++at) {
        ByteBuffer damaged = fine;
        damaged[at] ^= std::byte{0x41};
        CHECK_FALSE(image::decodePng(damaged)); // every part of the file is covered by a checksum
    }
    const auto refused = [](const ByteBuffer& file) { return image::decodePng(file).error().message; };
    CHECK(refused(bytesOf({'G', 'I', 'F', '8', '9', 'a', 0, 0, 0})) == "this isn't a .png file");
    CHECK(refused(pngFile(4, 3, 8, 6, false, ByteBuffer(50, std::byte{0}))).find("damaged") != std::string::npos);
    CHECK(refused(pngFile(1, 1, 8, 0, false, bytesOf({9, 0}))).find("filter") != std::string::npos);
    CHECK(refused(pngFile(0, 1, 8, 0, false, bytesOf({0}))).find("header") != std::string::npos);
    CHECK(refused(pngFile(1, 1, 4, 2, false, bytesOf({0, 0, 0}))).find("header") != std::string::npos);
    CHECK(refused(pngFile(70'000, 1, 8, 0, false, bytesOf({0}))).find("at most") != std::string::npos);
}
