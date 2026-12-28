// Models as .glb and pictures as .png: read back piece by piece.

#include "TestUtil.hpp"

#include "viewer/core/Compression.hpp"
#include "viewer/core/ContentRegistry.hpp"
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

// ---- Reading .glb ----------------------------------------------------------------------------------------

namespace {

/// The corners of a part's triangles, three numbers each, in the order they are drawn.
std::vector<std::array<float, 3>> cornersOf(const Mesh& mesh, const Mesh::Part& part)
{
    std::vector<std::array<float, 3>> out;
    const Mesh::Range& range = part.lods.at(0);
    for (std::size_t i = range.firstIndex; i < range.firstIndex + range.indexCount; ++i) {
        const std::size_t v = 3 * std::size_t{mesh.indices.at(i)};
        out.push_back({mesh.positions.at(v), mesh.positions.at(v + 1), mesh.positions.at(v + 2)});
    }
    return out;
}

using Corners = std::vector<std::array<float, 3>>;

void checkNear(const Corners& found, const Corners& wanted)
{
    REQUIRE(found.size() == wanted.size());
    for (std::size_t i = 0; i < found.size(); ++i)
        for (std::size_t axis = 0; axis < 3; ++axis) {
            INFO("corner " << i << ", axis " << axis);
            CHECK(found[i][axis] == Approx(wanted[i][axis]).margin(1e-5));
        }
}

/// Four corners of a square of 1 m in the x-y plane, then four indices as bytes. Views: 0 the corners, 1 the indices,
/// 2 what follows them.
ByteBuffer square(ByteSpan more = {})
{
    test::Writer w;
    for (const float v : {0.f, 0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 1.f, 0.f, 1.f, 1.f, 0.f})
        w.put(v);
    for (const std::uint8_t i : {0, 1, 2, 3})
        w.put(i);
    w.put(more);
    return w.bytes;
}

/// A .glb with the square; `parts` are the members of the description that differ.
ByteBuffer squareGlb(const std::string& parts, ByteSpan more = {})
{
    return test::glbFile(R"({"asset": {"version": "2.0"}, "buffers": [{"byteLength": 0}], "bufferViews": [
        {"buffer": 0, "byteLength": 48}, {"buffer": 0, "byteOffset": 48, "byteLength": 4},
        {"buffer": 0, "byteOffset": 52, "byteLength": )"
                             + std::to_string(more.size()) + R"(}], "accessors": [
        {"bufferView": 0, "componentType": 5126, "count": 4, "type": "VEC3"},
        {"bufferView": 1, "componentType": 5121, "count": 4, "type": "SCALAR"},
        {"bufferView": 1, "componentType": 5121, "count": 3, "type": "SCALAR"}], )"
                             + parts + "}",
                         square(more));
}

const std::string kOneTriangle =
    R"("meshes": [{"primitives": [{"attributes": {"POSITION": 0}, "indices": 2}]}], )";

} // namespace

TEST_CASE("A .glb that was written here reads back as the same model")
{
    const Mesh mesh = twoParts();
    const auto back = mesh::fromGlb(mesh::toGlb(mesh).value());
    REQUIRE(back);
    CHECK_FALSE(back->leftHanded); // as glTF has it: x is mirrored
    REQUIRE(back->parts.size() == 2);
    REQUIRE(back->nodes.size() == 2);
    CHECK(back->nodes[1].name == "door");
    CHECK(back->nodes[1].parent == 0);
    CHECK(back->nodes[1].transform[9] == Approx(-1));
    CHECK(back->nodes[1].transform[10] == Approx(5));
    CHECK(back->nodes[1].transform[11] == Approx(2));
    checkNear(cornersOf(*back, back->parts[1]), {{-1, 5, 2}, {-1, 6, 2}, {-1, 5, 1}});

    // The door's picture and where it lies; its material says how it takes the light.
    const Mesh::Part& door = back->parts[1];
    CHECK(door.material == "veh_Alpha_4");
    REQUIRE(mesh::colourTexture(door) >= 0);
    const Mesh::Texture& texture = back->textures.at(static_cast<std::size_t>(mesh::colourTexture(door)));
    CHECK(texture.name == "paint_1");
    CHECK(texture.image.rgba == mesh.textures[0].image.rgba);
    CHECK(door.surface.has_value());
    CHECK(back->uvs.size() == 2 * back->vertexCount());
    const auto pictures = mesh::glbPictures(mesh::toGlb(mesh).value());
    REQUIRE(pictures);
    REQUIRE(pictures->size() == 1);
    CHECK((*pictures)[0].name == "paint_1");
}

TEST_CASE("Reading .glb: nodes in nodes, mirrored ones, and other ways to store triangles")
{
    // Moved, turned a quarter around y and made twice as big; the inner node moves in the outer one's space.
    const auto placed = mesh::fromGlb(squareGlb(
        kOneTriangle + R"("nodes": [{"name": "outer", "translation": [10, 0, 0], "rotation": [0, 0.70710678, 0, 0.70710678],
        "scale": [2, 2, 2], "children": [1]}, {"mesh": 0, "translation": [0, 0, 1]}], "scenes": [{"nodes": [0]}], "scene": 0)"));
    REQUIRE(placed);
    REQUIRE(placed->parts.size() == 1);
    // (x, y, z) → 2 (x, y, z + 1) → turned: z goes to x, x to -z.
    checkNear(cornersOf(*placed, placed->parts[0]), {{12, 0, 0}, {12, 0, -2}, {12, 2, 0}});
    CHECK(placed->nodes[1].name == "Mesh");
    CHECK(placed->parts[0].node == 1);

    // A mirrored node turns its triangles inside out: they are turned back.
    const auto mirrored = mesh::fromGlb(
        squareGlb(kOneTriangle + R"("nodes": [{"mesh": 0, "scale": [-1, 1, 1]}], "scenes": [{"nodes": [0]}])"));
    REQUIRE(mirrored);
    checkNear(cornersOf(*mirrored, mirrored->parts[0]), {{0, 0, 0}, {0, 1, 0}, {-1, 0, 0}});

    // A strip and a fan of four corners; lines are left out, with a word on it. No scene: every node counts.
    const auto kinds = mesh::fromGlb(squareGlb(R"("meshes": [{"name": "Shape", "primitives": [
        {"attributes": {"POSITION": 0}, "indices": 1, "mode": 5}, {"attributes": {"POSITION": 0}, "mode": 6},
        {"attributes": {"POSITION": 0}, "mode": 1}]}], "nodes": [{"mesh": 0}])"));
    REQUIRE(kinds);
    REQUIRE(kinds->parts.size() == 2);
    checkNear(cornersOf(*kinds, kinds->parts[0]), {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}});
    checkNear(cornersOf(*kinds, kinds->parts[1]), {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 0}, {0, 1, 0}, {1, 1, 0}});
    CHECK(kinds->parts[0].name == "Shape");
    REQUIRE(kinds->notes.size() == 1);
    CHECK(kinds->notes[0].contains("lines"));

    // What bones move: the place of its node doesn't count, but for programs that know nothing of bones.
    const ByteBuffer moved = squareGlb(kOneTriangle + R"("nodes": [{"mesh": 0, "skin": 0, "translation": [0, 5, 0]}], "scenes": [{"nodes": [0]}])");
    checkNear(cornersOf(mesh::fromGlb(moved).value(), mesh::fromGlb(moved).value().parts[0]), {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}});
    const auto stiff = mesh::fromGlb(moved, /*ignoresBones=*/true);
    REQUIRE(stiff);
    checkNear(cornersOf(*stiff, stiff->parts[0]), {{0, 5, 0}, {1, 5, 0}, {0, 6, 0}});

    // Around in a circle, or in two places: each node once.
    const auto circle = mesh::fromGlb(squareGlb(
        kOneTriangle + R"("nodes": [{"mesh": 0, "children": [1]}, {"children": [0]}], "scenes": [{"nodes": [0, 0, 1]}])"));
    REQUIRE(circle);
    CHECK(circle->parts.size() == 1);
}

TEST_CASE("Reading .glb: materials")
{
    const ByteBuffer picture = test::jpegPicture();
    const auto mesh = mesh::fromGlb(squareGlb(R"("meshes": [{"primitives": [
        {"attributes": {"POSITION": 0}, "indices": 2, "material": 0}, {"attributes": {"POSITION": 0}, "indices": 2, "material": 1},
        {"attributes": {"POSITION": 0}, "indices": 2, "material": 2}, {"attributes": {"POSITION": 0}, "indices": 2},
        {"attributes": {"POSITION": 0}, "indices": 2, "material": 3}]}],
        "materials": [
            {"name": "Chrome", "pbrMetallicRoughness": {"baseColorFactor": [1, 0.5, 0, 1], "metallicFactor": 1, "roughnessFactor": 0.1}},
            {"name": "Glass", "alphaMode": "BLEND", "pbrMetallicRoughness": {"baseColorFactor": [0, 0, 0, 0.25]}},
            {"name": "Badge", "alphaMode": "MASK", "emissiveFactor": [1, 1, 1], "pbrMetallicRoughness": {"baseColorTexture": {"index": 0}}},
            {"name": "Window", "extensions": {"KHR_materials_transmission": {"transmissionFactor": 1}}}],
        "textures": [{"source": 0}], "images": [{"name": "logo", "bufferView": 2, "mimeType": "image/jpeg"}],
        "nodes": [{"mesh": 0}], "scenes": [{"nodes": [0]}])",
                                              picture));
    REQUIRE(mesh);
    REQUIRE(mesh->parts.size() == 5);
    const Mesh::Part &chrome = mesh->parts[0], &glass = mesh->parts[1], &badge = mesh->parts[2];
    CHECK(chrome.material == "Chrome");
    CHECK(chrome.color == 0xFFBC00); // half the light is a value of 188 on the screen
    REQUIRE(chrome.surface);
    CHECK(chrome.surface->metallic == 1);
    CHECK(chrome.surface->roughness == Approx(0.1));
    CHECK(chrome.surface->opacity == 1);
    CHECK(glass.color == 0x010101); // 0 would mean that it has no colour
    CHECK(glass.surface->opacity == Approx(0.25)); // all over: there is no picture whose alpha would say where
    CHECK(glass.alpha == Mesh::Part::Alpha::Opaque);
    CHECK(badge.alpha == Mesh::Part::Alpha::CutOut);
    CHECK(badge.surface->glow > 0.5f);
    CHECK(mesh->parts[4].surface->opacity == Approx(0.2)); // light goes through it
    REQUIRE(mesh->textures.size() == 1);
    CHECK(mesh->textures[0].name == "logo");
    CHECK(mesh->textures[0].image.width == 16);
    CHECK(mesh::colourTexture(badge) == 0);
    CHECK(mesh::colourTexture(chrome) == -1);
    const auto files = mesh::glbPictures(squareGlb(R"("images": [{"bufferView": 2}, {"uri": "beside.png"}])", picture));
    REQUIRE(files);
    REQUIRE(files->size() == 1); // the other one isn't in the file
    CHECK((*files)[0].name == "picture 1");
    CHECK((*files)[0].file == picture);
}

TEST_CASE("Another picture in a .glb")
{
    const ByteBuffer jpeg = test::jpegPicture(), png = image::encodePng(Image{2, 1, {9, 8, 7, 255, 1, 2, 3, 4}, "", 1, 1}).value();
    const std::string model = kOneTriangle + R"("nodes": [{"mesh": 0}], "scenes": [{"nodes": [0]}], )";
    const auto contentsOf = [](const ByteBuffer& file) {
        std::vector<ByteBuffer> files;
        for (const mesh::GlbPicture& p : mesh::glbPictures(file).value())
            files.push_back(p.file);
        return files;
    };
    const ByteBuffer before = squareGlb(model + R"("images": [{"uri": "beside.png"}, {"name": "logo", "bufferView": 2, "mimeType": "image/jpeg"}])", jpeg);
    const auto after = mesh::replaceGlbPicture(before, 0, png);
    REQUIRE(after);
    CHECK(contentsOf(*after) == std::vector<ByteBuffer>{png});
    CHECK(after->size() < before.size()); // the old one is gone
    const Glb glb(*after);
    CHECK(glb.at("images", 1)["mimeType"].asString() == "image/png");
    CHECK(glb.at("images", 1)["name"].asString() == "logo");
    CHECK(glb.at("buffers", 0)["byteLength"].asNumber() <= static_cast<double>(glb.binary.size()));
    const auto first = mesh::fromGlb(before), second = mesh::fromGlb(*after);
    REQUIRE((first && second));
    CHECK(first->positions == second->positions);
    CHECK(first->indices == second->indices);
    CHECK(contentsOf(mesh::replaceGlbPicture(*after, 0, jpeg).value()) == std::vector<ByteBuffer>{jpeg});

    // Two pictures that share their data: only the one that was meant changes.
    const ByteBuffer shared = squareGlb(model + R"("images": [{"bufferView": 2}, {"bufferView": 2}])", jpeg);
    CHECK(contentsOf(mesh::replaceGlbPicture(shared, 1, png).value()) == std::vector<ByteBuffer>{jpeg, png});

    CHECK_FALSE(mesh::replaceGlbPicture(before, 1, png)); // (that one is beside the file)
    CHECK_FALSE(mesh::replaceGlbPicture(before, 0, test::sampleData(50)));
    CHECK_FALSE(mesh::replaceGlbPicture(jpeg, 0, png));

    // The same as a file of textures: browse, export and replace them in the program.
    ContentRegistry content;
    registerBuiltinContent(content);
    const TextureDictionaryFormat* format = content.findTextureDictionary("glb", ByteSpan(before).first(100));
    REQUIRE(format);
    const auto textures = format->list(before);
    REQUIRE(textures);
    REQUIRE(textures->size() == 1);
    CHECK((*textures)[0].name == "logo");
    auto surfaces = format->surfaces(before, 0);
    REQUIRE(surfaces);
    CHECK((surfaces->width == 16 && surfaces->height == (*textures)[0].height));
    CHECK(format->allSurfaces(before).size() == 1);
    surfaces->data[0] ^= std::byte{0x55};
    const auto changed = format->replace(before, 0, *surfaces);
    REQUIRE(changed);
    CHECK(format->surfaces(*changed, 0)->data == surfaces->data);
    CHECK_FALSE(format->replace(before, 1, *surfaces));
}

TEST_CASE("Broken .glb files are refused, not read past their end")
{
    const std::string scene = R"("nodes": [{"mesh": 0}], "scenes": [{"nodes": [0]}])";
    const ByteBuffer fine = squareGlb(kOneTriangle + scene);
    REQUIRE(mesh::fromGlb(fine));
    for (std::size_t size = 0; size < fine.size(); ++size)
        CHECK_FALSE(mesh::fromGlb(ByteSpan(fine).first(size)));

    const auto refused = [&](const std::string& parts) {
        const auto mesh = mesh::fromGlb(squareGlb(parts));
        return mesh ? std::string("(it was read)") : mesh.error().message;
    };
    CHECK(refused(R"("meshes": [], "nodes": [], "scenes": [])").contains("no triangles"));
    CHECK(refused(kOneTriangle + scene + R"(, "extensionsRequired": ["KHR_draco_mesh_compression"])").contains("compressed"));
    // Corners that aren't there, more numbers than the file has, a list of another kind, one that is missing.
    const auto withPrimitive = [&](std::string_view primitive) {
        return refused(R"("meshes": [{"primitives": [{)" + std::string(primitive) + "}]}], " + scene);
    };
    CHECK(withPrimitive(R"("attributes": {"POSITION": 0}, "indices": 0)").contains("unexpected") == false);
    CHECK(withPrimitive(R"("attributes": {"POSITION": 1})").contains("unexpected kind"));
    CHECK(withPrimitive(R"("attributes": {"POSITION": 9})").contains("isn't there"));
    CHECK(mesh::fromGlb(test::glbFile(R"({"buffers": [{}], "bufferViews": [{"buffer": 0, "byteLength": 48}],
        "accessors": [{"bufferView": 0, "componentType": 5126, "count": 400000000, "type": "VEC3"}],
        "meshes": [{"primitives": [{"attributes": {"POSITION": 0}}]}], "nodes": [{"mesh": 0}]})",
                                      square()))
              .error()
              .message.contains("too big"));
    CHECK(mesh::fromGlb(test::glbFile(R"({"buffers": [{}], "bufferViews": [{"buffer": 0, "byteLength": 4800}],
        "accessors": [{"bufferView": 0, "componentType": 5126, "count": 4, "type": "VEC3"}],
        "meshes": [{"primitives": [{"attributes": {"POSITION": 0}}]}], "nodes": [{"mesh": 0}]})",
                                      square()))
              .error()
              .message.contains("past its end"));
    CHECK(mesh::fromGlb(asBytes("glTF")).error().message == "this isn't a .glb file");
}
