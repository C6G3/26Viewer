// Export: what files of a game are turned into, and that what comes out can be used. An .obj finds its materials and they their pictures.

#include "TestUtil.hpp"

#include "FontFile.hpp"
#include "Level.hpp"
#include "UiPack.hpp"

#include "viewer/core/Drawing.hpp"
#include "viewer/core/Export.hpp"
#include "viewer/core/Font.hpp"
#include "viewer/core/Image.hpp"
#include "viewer/core/Mesh.hpp"
#include "viewer/core/RandomAccessFile.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <atomic>
#include <set>
#include <sstream>
#include <thread>

using namespace viewer;
using exporting::Kind;
namespace fs = std::filesystem;

namespace {

std::string textOf(const fs::path& file)
{
    const auto data = readFile(file);
    INFO(file.string());
    REQUIRE(data);
    return {reinterpret_cast<const char*>(data->data()), data->size()};
}

/// What comes after `key` in each line that begins with it.
std::vector<std::string> after(const std::string& text, const std::string& key)
{
    std::vector<std::string> out;
    std::istringstream lines(text);
    for (std::string line; std::getline(lines, line);)
        if (line.starts_with(key + ' '))
            out.push_back(line.substr(key.size() + 1));
    return out;
}

Image filled(std::uint32_t width, std::uint32_t height, std::array<std::uint8_t, 4> colour)
{
    Image out;
    out.width = width;
    out.height = height;
    for (std::uint32_t i = 0; i < width * height; ++i)
        out.rgba.insert(out.rgba.end(), colour.begin(), colour.end());
    return out;
}

/// A car of three squares: painted, of glass, and without a picture. And its shadow.
Mesh smallCar()
{
    Mesh car;
    car.leftHanded = true;
    for (const float x : {0.0f, 1.0f, 2.0f, 3.0f}) {
        const auto first = static_cast<std::uint32_t>(car.vertexCount());
        car.positions.insert(car.positions.end(), {x, 0, 0, x + 1, 0, 0, x + 1, 1, 0, x, 1, 0});
        car.uvs.insert(car.uvs.end(), {0, 0, 1, 0, 1, 1, 0, 1});
        for (int i = 0; i < 4; ++i)
            car.normals.insert(car.normals.end(), {0, 0, 1});
        car.indices.insert(car.indices.end(), {first, first + 1, first + 2, first, first + 2, first + 3});
    }
    car.nodes = {{.name = "e_body"}, {.name = "e_wheel left"}};
    const auto part = [](std::string name, std::string shader, int number, int node, int texture) {
        Mesh::Part p;
        p.name = std::move(name);
        p.shader = std::move(shader);
        p.material = "Material " + std::to_string(number);
        p.node = node;
        p.lods = {{static_cast<std::uint32_t>(number) * 6, 6}};
        if (texture >= 0)
            p.textures = {{"g_MeshTexture", texture}};
        return p;
    };
    car.parts = {part("paint", "veh_Paint_a_b_c.fx", 0, 0, 0), part("window", "veh_Alpha_a.fx", 1, 0, 1), part("tyre", "veh_Matt.fx", 2, 1, -1), part("shade", "", 3, 1, -1)};
    car.parts[3].shadow = true;
    car.textures = {{.name = "body #1", .image = filled(4, 4, {200, 10, 10, 255}), .stored = {}}, {.name = "glass", .image = filled(4, 4, {9, 9, 9, 100}), .stored = {}}, {.name = "broken", .image = {}, .stored = {}}};
    return car;
}

} // namespace

TEST_CASE("A model as .obj comes with its materials and textures, and they find each other")
{
    const test::TempDir dir("export_model");
    const Mesh car = smallCar();
    const fs::path target = dir.path / "cars" / "My Car.obj";
    const auto files = exporting::writeModel(car, target, "obj");
    REQUIRE(files);
    CHECK(files->size() == 4); // the shape, the materials and two pictures
    CHECK(std::ranges::all_of(*files, [](const fs::path& file) { return fs::file_size(file) > 0; }));

    const std::string obj = textOf(target);
    const auto libraries = after(obj, "mtllib");
    REQUIRE(libraries.size() == 1);
    CHECK_FALSE(libraries[0].contains(' ')); // many programs read names only up to one
    const std::string mtl = textOf(target.parent_path() / libraries[0]);
    const auto known = after(mtl, "newmtl"), used = after(obj, "usemtl");
    CHECK(known.size() == 3);
    CHECK(used.size() == 3);
    for (const std::string& name : used)
        CHECK(std::ranges::contains(known, name));
    CHECK(after(obj, "o") == std::vector<std::string>{"e_body", "e_wheel_left"});

    const auto pictures = after(mtl, "map_Kd");
    REQUIRE(pictures.size() == 2);
    for (const std::string& picture : pictures) {
        INFO(picture);
        CHECK_FALSE(picture.contains(' '));
        CHECK(fs::exists(target.parent_path() / picture));
    }
    CHECK(image::decodePng(readFile(target.parent_path() / pictures[0]).value())->rgba == car.textures[0].image.rgba);
    CHECK(after(mtl, "map_d") == std::vector{pictures[1]}); // only the glass is see-through

    // Every corner of every triangle is there, with where it is on the picture and where it looks.
    const std::size_t points = after(obj, "v").size();
    CHECK(points == 12);
    CHECK(after(obj, "vt").size() == points);
    CHECK(after(obj, "f").size() == 6);
    for (const std::string& face : after(obj, "f")) {
        std::istringstream corners(face);
        int count = 0;
        for (std::string corner; corners >> corner; ++count) {
            const int at = std::stoi(corner);
            CHECK(at >= 1);
            CHECK(at <= static_cast<int>(points));
        }
        CHECK(count == 3);
    }

    const auto glb = exporting::writeModel(car, dir.path / "car.glb", "glb");
    REQUIRE(glb);
    CHECK(glb->size() == 1);
    CHECK(textOf(glb->front()).starts_with("glTF"));
    CHECK_FALSE(exporting::writeModel(car, dir.path / "car.fbx", "fbx"));
    CHECK_FALSE(exporting::writeModel(Mesh{}, dir.path / "nothing.obj", "obj"));
    CHECK_FALSE(fs::exists(dir.path / "nothing.obj"));
}

TEST_CASE("Exported files don't take each other's names")
{
    const auto item = [](std::string path, Kind kind) { return exporting::Item{nullptr, std::move(path), {kind}, {}}; };
    std::vector<exporting::Item> items{item("a/car.texture", Kind::Picture), item("a/Car.dds", Kind::Picture),  item("a/car.model", Kind::Model),
                                       item("a/other.texture", Kind::Picture), item("b/car.texture", Kind::Picture), item("a/set.baf", Kind::Sounds),
                                       item("a/set.bpr", Kind::Pictures),     item("c/set.bpr", Kind::Pictures),   item("a/x.raw", Kind::Plain),
                                       item("a/x.RAW", Kind::Plain),          item("a/Track.level", Kind::Model),  item("a/logo.ipf", Kind::Drawing),
                                       item("a/letters.pf", Kind::Font)};
    exporting::Formats formats;
    formats.pictures = "jpg";
    exporting::setTargets(items, formats);
    const auto targetOf = [&](std::string_view path) { return std::ranges::find(items, path, &exporting::Item::relativePath)->target.generic_string(); };
    CHECK(targetOf("a/car.texture") == "a/car.texture.jpg");
    CHECK(targetOf("a/Car.dds") == "a/Car.dds.jpg");
    CHECK(targetOf("a/car.model") == "a/car.glb");
    CHECK(targetOf("a/other.texture") == "a/other.jpg");
    CHECK(targetOf("b/car.texture") == "b/car.jpg");
    CHECK(targetOf("a/set.baf") == "a/set.baf_sounds");
    CHECK(targetOf("a/set.bpr") == "a/set.bpr_textures");
    CHECK(targetOf("c/set.bpr") == "c/set");
    CHECK(targetOf("a/Track.level") == "a/Track.level.glb"); // the files of a level share a name
    CHECK(targetOf("a/logo.ipf") == "a/logo.svg");
    CHECK(targetOf("a/letters.pf") == "a/letters.ttf");
    std::set<std::string> all;
    for (const exporting::Item& one : items)
        CHECK(all.insert(toLower(one.target.generic_string())).second);

    const auto names = exporting::fileNames(std::vector<DictionaryTexture>{{.name = "logo"}, {.name = "Logo"}, {.name = "what?"}, {.name = ""}});
    CHECK(names == std::vector<std::string>{"logo", "Logo_2", "what_", "texture_4"});
}

TEST_CASE("The formats are remembered by kind, for as many threads as want to know")
{
    exporting::Formats formats;
    for (const Kind kind : exporting::kKinds)
        formats.set(kind, "new"); // (nothing to choose for sounds, text and the rest)
    for (const Kind kind : exporting::kKinds)
        CHECK(formats.of(kind) == (exporting::formatsOf(kind).size() > 1 || kind == Kind::Font ? "new" : ""));
    std::atomic<int> right = 0;
    for (int round = 0; round < 50; ++round) {
        std::vector<std::jthread> threads;
        for (int i = 0; i < 4; ++i)
            threads.emplace_back([&] {
                for (const Kind kind : exporting::kKinds)
                    right += formats.of(kind).size() == (kind == Kind::Sounds || kind == Kind::Text || kind == Kind::Plain ? 0u : 3u);
            });
    }
    CHECK(right == 50 * 4 * static_cast<int>(std::size(exporting::kKinds)));
}

TEST_CASE("The two files of a track are exported as one model")
{
    const test::TempDir dir("export_track");
    for (const char* name : {"one/Level.levelrender", "one/Level.LevelStream", "two/level.levelstream", "three/level.levelrender"})
        REQUIRE(writeFile(dir.path / name, asBytes("track")));
    ContentRegistry content;
    content.addMeshDecoder(std::make_shared<games::blur::LevelDecoder>());
    Vfs vfs;
    vfs.mountDirectory(dir.path, content);
    std::vector<exporting::Item> items;
    for (const VfsNode* node : Vfs::collectReadable(vfs.root()))
        items.push_back({node, node->virtualPath(), exporting::look(vfs, content, *node), {}});
    REQUIRE(items.size() == 4);
    exporting::leaveOutDoubles(items);
    std::set<std::string> left;
    for (const exporting::Item& item : items)
        left.insert(item.relativePath);
    CHECK(left == std::set<std::string>{"one/Level.levelrender", "three/level.levelrender", "two/level.levelstream"}); // alone, it is exported itself
}

TEST_CASE("Pictures in every format that can be chosen")
{
    Image picture = filled(16, 8, {250, 20, 20, 255});
    for (std::size_t y = 0; y < 8; ++y)
        for (std::size_t x = 8; x < 16; ++x)
            picture.rgba[(y * 16 + x) * 4 + 3] = 0; // the right half is see-through
    for (const exporting::Format& format : exporting::formatsOf(Kind::Picture)) {
        if (format.key == "dds")
            continue; // made of the stored pixels
        INFO(format.key);
        CHECK(exporting::encode(picture, format.key));
    }
    CHECK(image::decodePng(exporting::encode(picture, "png").value())->rgba == picture.rgba);
    const auto jpg = image::decodeJpeg(exporting::encode(picture, "jpg").value());
    REQUIRE(jpg);
    REQUIRE(jpg->width == 16);
    CHECK(int{jpg->rgba[0]} == Catch::Approx(250).margin(12));
    CHECK(int{jpg->rgba[15 * 4 + 1]} > 240); // white instead of nothing
    const ByteBuffer bmp = exporting::encode(picture, "bmp").value();
    CHECK(loadScalar<std::uint16_t>(bmp, 0) == 0x4D42); // "BM"
    CHECK(loadScalar<std::uint32_t>(bmp, 2) == bmp.size());
    CHECK(loadScalar<std::int32_t>(bmp, 18) == 16);
    CHECK_FALSE(exporting::encode(picture, "tga"));

    const test::TempDir dir("export_pictures");
    const image::Surfaces stored = image::encodeSurfaces(filled(8, 8, {0, 0, 255, 255}), image::PixelFormat::BC1, 4).value();
    const auto dds = exporting::writeTexture(stored, dir.path / "blue.dds", "dds");
    REQUIRE(dds);
    CHECK(image::readDds(readFile(dds->front()).value())->data == stored.data); // the very same pixels, with the smaller copies
    image::Surfaces sky = stored;
    sky.layers = 6;
    for (int side = 1; side < 6; ++side)
        sky.data.append_range(stored.data);
    const auto sides = exporting::writeTexture(sky, dir.path / "sky.png", "png");
    REQUIRE(sides);
    REQUIRE(sides->size() == 6);
    CHECK((*sides)[5].filename() == "sky_6.png");
}

TEST_CASE("Drawings as still shapes and as pictures")
{
    Drawing drawing;
    drawing.width = 200;
    drawing.height = 100;
    const auto square = [](float x, float y, float size) { return std::vector<std::array<float, 2>>{{x, y}, {x + size, y}, {x + size, y + size}, {x, y}, {x + size, y + size}, {x, y + size}}; };
    drawing.shapes = {{"red & round", {1, 0, 0, 1}, false, square(10, 10, 80)}, {"line", {0, 0, 1, 0.5f}, true, square(120, 10, 50)}};
    drawing.shapes[0].triangles.append_range(square(40, 40, 20)); // a hole
    const std::string svg = drawing::toSvg(drawing);
    CHECK(svg.contains("viewBox=\"0 0 200 100\""));
    CHECK(svg.contains("fill=\"#ff0000\""));
    CHECK(svg.contains("fill-rule=\"evenodd\""));
    CHECK(svg.contains("fill-opacity=\"0.5\""));
    CHECK(svg.contains("<title>red &amp; round</title>"));
    CHECK(svg.ends_with("</svg>\n"));

    const Image picture = drawing::toImage(drawing, 200);
    REQUIRE(picture.width == 200);
    REQUIRE(picture.height == 100);
    const auto pixel = [&](std::size_t x, std::size_t y) { return std::array{picture.rgba[(y * 200 + x) * 4], picture.rgba[(y * 200 + x) * 4 + 1], picture.rgba[(y * 200 + x) * 4 + 2], picture.rgba[(y * 200 + x) * 4 + 3]}; };
    CHECK(pixel(20, 20) == std::array<std::uint8_t, 4>{255, 0, 0, 255});
    CHECK(pixel(50, 50)[3] == 0); // the hole
    CHECK(pixel(5, 5)[3] == 0);
    CHECK(pixel(140, 30)[2] == 255);
    CHECK(int{pixel(140, 30)[3]} == Catch::Approx(128).margin(2));
}

TEST_CASE("A file is turned into what other programs open, or it says why not")
{
    const test::TempDir dir("export_files");
    const auto put = [&](const std::string& name, ByteSpan data) { REQUIRE(writeFile(dir.path / "game" / name, data)); };
    Font letters;
    letters.name = "Letters";
    letters.lineHeight = 700;
    letters.glyphs = {{U'H', 10, 300, 10, {{{0, 0, Font::Point::Kind::On}, {300, 0, Font::Point::Kind::On}, {300, 500, Font::Point::Kind::On}, {0, 500, Font::Point::Kind::On}}}}};
    std::vector<std::string> notes;
    const ByteBuffer font = games::blur::PfFontDecoder().rebuild({}, letters, "Letters", notes).value();
    const ByteBuffer pixels = image::encodeSurfaces(filled(8, 8, {1, 200, 3, 255}), image::PixelFormat::BC1, 1).value().data;
    put("letters.pf", font);
    ByteBuffer broken(font.begin(), font.begin() + 0x110);
    put("broken.pf", broken); // is called like a font, and ends in the middle of a letter
    put("menu.bpr", test::uiPack({{"logo", 1, 1, 8, 8, pixels}, {"arrow", 1, 1, 8, 8, pixels}}));
    put("notes.txt", asBytes("hello"));
    ByteBuffer large((16u << 20) + 12345); // more than is copied at once
    for (std::size_t i = 0; i < large.size(); i += 7)
        large[i] = static_cast<std::byte>(i >> 8);
    put("strange.xyz", large);

    ContentRegistry content;
    registerBuiltinContent(content);
    content.addTextureDictionary(std::make_shared<games::blur::UiPackTextures>());
    content.addFontDecoder(std::make_shared<games::blur::PfFontDecoder>());
    Vfs vfs;
    vfs.mountDirectory(dir.path / "game", content);
    std::vector<exporting::Item> items;
    for (const auto& node : vfs.root().children())
        items.push_back({node.get(), node->name(), exporting::look(vfs, content, *node), {}});
    const auto itemOf = [&](std::string_view name) -> const exporting::Item& { return *std::ranges::find(items, name, &exporting::Item::relativePath); };
    exporting::setTargets(items, {});
    const auto written = [&](std::string_view name) { return exporting::write(vfs, content, itemOf(name), dir.path / "out", {}); };

    CHECK(itemOf("letters.pf").found.kind == Kind::Font);
    const auto ttf = written("letters.pf");
    REQUIRE(ttf);
    CHECK(ttf->isConverted);
    REQUIRE(ttf->files == std::vector{dir.path / "out" / "letters.ttf"});
    CHECK(fonts::read(readFile(ttf->files[0]).value())->find(U'H'));

    CHECK(itemOf("menu.bpr").found.kind == Kind::Pictures);
    const auto pictures = written("menu.bpr");
    REQUIRE(pictures);
    CHECK(pictures->files.size() == 2);
    CHECK(fs::exists(dir.path / "out" / "menu" / "logo.png"));

    // What can't be read is an error, and not a copy that is called as if it was read.
    CHECK(itemOf("broken.pf").found.kind == Kind::Font);
    const auto failed = written("broken.pf");
    REQUIRE_FALSE(failed);
    CHECK_FALSE(failed.error().message.empty());
    CHECK_FALSE(fs::exists(dir.path / "out" / "broken.ttf"));
    CHECK_FALSE(fs::exists(dir.path / "out" / "broken.pf"));

    // What nothing can be made of is copied, and that is said.
    CHECK(itemOf("strange.xyz").found.kind == Kind::Plain);
    CHECK_FALSE(itemOf("strange.xyz").found.isOrdinary);
    CHECK(itemOf("notes.txt").found.isOrdinary);
    const auto copy = written("strange.xyz");
    REQUIRE(copy);
    CHECK_FALSE(copy->isConverted);
    CHECK((readFile(copy->files[0]).value() == large));
    REQUIRE(written("notes.txt"));
    CHECK(textOf(dir.path / "out" / "notes.txt") == "hello");
}
