// Custom cars, tracks and skins of Blur (.blurcar, .blurmap, .blurskin), built here. The numbers of the road come from
// Blur Map Builder's own code, run on the same track. With BLUR_DIR set, cars also get the game's wheels.

#include "TestUtil.hpp"

#include "CustomCar.hpp"
#include "MapBuilder.hpp"
#include "MeshBuilder.hpp"
#include "PakArchive.hpp"
#include "TrackModel.hpp"
#include "TrackRoad.hpp"

#include "viewer/core/Image.hpp"
#include "viewer/core/RandomAccessFile.hpp"
#include "viewer/core/Vfs.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <format>

using namespace viewer;
using namespace viewer::games::blur;
using Catch::Approx;
using test::ZipPart;

namespace {

ByteBuffer bytesOf(std::string_view text)
{
    const ByteSpan bytes = asBytes(text);
    return {bytes.begin(), bytes.end()};
}

/// A box from (-2, 0, -1) to (2, 1, 1), with an empty node "nose" at its +x end and a picture in the file.
ByteBuffer boxModel()
{
    test::Writer w;
    for (const float x : {-2.f, 2.f})
        for (const float y : {0.f, 1.f})
            for (const float z : {-1.f, 1.f})
                for (const float v : {x, y, z})
                    w.put(v);
    for (const std::uint8_t i : {0, 1, 3, 0, 3, 2, 4, 6, 7, 4, 7, 5, 0, 4, 5, 0, 5, 1, 2, 3, 7, 2, 7, 6, 0, 2, 6, 0, 6, 4, 1, 5, 7, 1, 7, 3})
        w.put(i);
    const std::size_t picture = w.bytes.size();
    w.put(test::jpegPicture());
    return test::glbFile(std::format(R"({{"asset": {{"version": "2.0"}}, "buffers": [{{"byteLength": {}}}],
        "bufferViews": [{{"buffer": 0, "byteLength": 96}}, {{"buffer": 0, "byteOffset": 96, "byteLength": 36}},
                        {{"buffer": 0, "byteOffset": {}, "byteLength": {}}}],
        "accessors": [{{"bufferView": 0, "componentType": 5126, "count": 8, "type": "VEC3"}},
                      {{"bufferView": 1, "componentType": 5121, "count": 36, "type": "SCALAR"}}],
        "images": [{{"name": "livery", "bufferView": 2, "mimeType": "image/jpeg"}}],
        "meshes": [{{"name": "Box", "primitives": [{{"attributes": {{"POSITION": 0}}, "indices": 1}}]}}],
        "nodes": [{{"name": "Box", "mesh": 0, "children": [1]}}, {{"name": "nose", "translation": [2, 0.5, 0]}}],
        "scenes": [{{"nodes": [0]}}], "scene": 0}})",
                                     w.bytes.size(), picture, w.bytes.size() - picture),
                         w.bytes);
}

ByteBuffer smallPng(std::uint8_t red)
{
    return image::encodePng(Image{2, 1, {red, 0, 0, 255, 0, 0, 0, 128}, "", 1, 1}).value();
}

constexpr std::string_view kCar = R"({"name": "Test Car \u00dc", "class": 1, "base": "Opel_AstraExtreme_Stock",
    "replace": "Opel_AstraExtreme_Stock", "wheels": "Hennessey_ViperVenom1000Coupe_Stock",
    "sound": "Nissan_SkylineR34ZTune_Stock", "body_glb": "my car!.glb", "logo": "logo.png",
    "stats": {"speed": 8, "acceleration": 9, "drift": 2, "grip": 5, "strength": 7}, "paint": ["#1e9bff", "#0b1426"],
    "glb_fit": {"turn": 90, "size": 0.5, "up": 0.1, "fwd": 0.2}})";

ByteBuffer carFile(std::string_view car = kCar)
{
    return test::zipFile({{"body/my car_.glb", boxModel()},
                          {"logo/logo.png", smallPng(200)},
                          {"car.json", bytesOf(car)},
                          {"info.json", bytesOf(R"({"format": 1, "kind": "car", "made": "2026-01-02 03:04"})")}});
}

/// A track in the shape of an 8 with a bridge, a tilted bend, a branch, a stretch in three lanes and two hills.
constexpr std::string_view kTrack = R"({"name": "Test circuit", "width": 24, "laps": 3, "auto_bridges": true,
    "points": [{"x": 0, "z": -400}, {"x": 260, "z": -260, "w": 30, "tilt": 9}, {"x": 240, "z": 40},
               {"x": -60, "z": 180, "h": 2}, {"x": -300, "z": 420, "tilt": -6}, {"x": 0, "z": 560, "corner": 70},
               {"x": 280, "z": 380}, {"x": -80, "z": 60, "w": 20}, {"x": -260, "z": -240, "corner": 60}],
    "branches": [{"from_m": 260, "to_m": 620, "width": 14, "points": [{"x": 340, "z": -60, "h": 3}]}],
    "splits": [{"from_m": 1500, "to_m": 1650, "lanes": 3}],
    "land": {"h": {"60,-10": 14, "61,-10": 18, "60,-9": 12, "61,-9": 16, "44,-20": 9, "45,-20": 9},
             "ground": "drygrass", "paint": {"60,-10": "sand"}},
    "objects": [{"id": "import:crate.glb", "x": 480, "z": -70, "h": 5, "turn": 1.5},
                {"id": "ramp:kicker", "x": 0, "z": -400}, {"id": "scenery:011AFD8D", "x": 5, "z": 5},
                {"id": "movable:011AFD8E", "x": 9, "z": 5}, {"id": "import:gone.glb", "x": 1, "z": 1}],
    "edits": {"obj:1": {"scale": 2}, "obj:3": {"hidden": true}},
    "walls": [{"h": 5, "points": [[100, 100], [120, 100], [120, 130]]}],
    "surface": {"paint": {"0,-200": "sand", "1,-200": "sand:0.2"}},
    "picture": "picture_1.jpg", "minimap": {"image": "picture_2.png"}})";

ByteBuffer trackFile(std::string_view track = kTrack)
{
    return test::zipFile({{"map.json", bytesOf(track)},
                          {"info.json", bytesOf(R"({"name": "Test circuit", "location": "Los Angeles", "made": "2026-01-02 03:04",
                              "settings": {"lighting": {"preset": "usa_amboy"}}})")},
                          {"picture_1.jpg", test::jpegPicture()},
                          {"picture_2.png", smallPng(9)},
                          {"imports/crate.glb", boxModel()}});
}

ByteBuffer skinFile()
{
    return test::zipFile({{"skins.json", bytesOf(R"({"format": 1, "kind": "skin", "car": "Ford_MustangGTR_Stock", "made": "2026-01-02",
                              "pictures": {"body: main": {"on": true}, "glass": {"on": false}}})")},
                          {"pictures/body_ main.png", smallPng(1)},
                          {"pictures/glass.png", smallPng(2)}});
}

/// "Class: B", "Top speed: 8 of 10"…
std::vector<std::string> linesOf(const PropertyList& properties)
{
    std::vector<std::string> lines;
    for (const Property& p : properties)
        lines.push_back(p.name + ": " + p.value);
    return lines;
}

std::vector<std::string> describe(const ByteBuffer& file, std::string_view extension)
{
    return linesOf(viewer::games::blur::describe(MapBuilderFile::open(ByteSpan(file), extension).value()));
}

CustomTrack track(std::string_view json)
{
    return CustomTrack::from(json::parse(json).value()).value();
}

/// The box around everything on the node `name` and the nodes on it.
Box boxOf(const Mesh& mesh, std::string_view name)
{
    Box box;
    for (const Mesh::Part& part : mesh.parts)
        for (int node = part.node; node >= 0; node = mesh.nodes[static_cast<std::size_t>(node)].parent)
            if (mesh.nodes[static_cast<std::size_t>(node)].name == name) {
                box.include(mesh, part);
                break;
            }
    return box;
}

} // namespace

TEST_CASE("Blur Map Builder: names of cars and files, colours, grid cells")
{
    CHECK(carName("Opel_AstraExtreme_Stock") == "Opel Astra Extreme");
    CHECK(carName("Hennessey_ViperVenom1000Coupe_Stock") == "Hennessey Viper Venom 1000 Coupe");
    CHECK(carName("Nissan_SkylineR34ZTune_Stock") == "Nissan Skyline R34 Z Tune");
    CHECK(carName("Audi_R8V10_Stock") == "Audi R8 V10");
    CHECK(carName("Nissan_350Z_Stock") == "Nissan 350Z");
    CHECK(carName("Ford_MustangGTR_Modified") == "Ford Mustang GTR Modified");
    CHECK(carName("Stock") == "Stock");
    CHECK(carName("").empty());

    CHECK(packedName("my car!.glb") == "my car_.glb");
    CHECK(packedName("C:\\models\\a b.glb") == "a b.glb");
    CHECK(packedName("  Auto \xC3\xBC #1.png ") == "Auto \xC3\xBC _1.png");
    CHECK(packedName(std::string(90, 'x') + ".glb") == std::string(60, 'x') + ".glb");

    CHECK(colorFrom("#1e9bff") == 0x1E9BFF);
    CHECK_FALSE(colorFrom("1e9bff"));
    CHECK_FALSE(colorFrom("#1e9bf"));
    CHECK_FALSE(colorFrom("#1e9bfg"));

    CHECK(gridCell("12,-7") == GridCell{12, -7});
    for (const char* bad : {"", "12", "12,", ",7", "1,2,3", "1.5,2", " 1,2"})
        CHECK_FALSE(gridCell(bad));
}

TEST_CASE("Blur Map Builder: what a file says about itself")
{
    CHECK(describe(carFile(), "blurcar")
          == std::vector<std::string>{"Class: B", "Top speed: 8 of 10", "Acceleration: 9 of 10", "Drift: 2 of 5",
                                      "Grip: 5 of 5", "Strength: 7 of 5", "Takes the place of: Opel Astra Extreme",
                                      "Body: Its own (my car!.glb)", "Wheels: Hennessey Viper Venom 1000 Coupe",
                                      "Engine sound: Nissan Skyline R34 Z Tune", "Made: 2026-01-02 03:04"});
    const auto car = MapBuilderFile::open(ByteSpan(carFile()), "blurcar").value();
    CHECK(car.name() == "Test Car \xC3\x9C");
    const PropertyList properties = viewer::games::blur::describe(car);
    CHECK(properties.at(1).level == Approx(0.8f));
    CHECK(properties.at(5).level == 1.0f); // no more than all of it
    // A car of the game in other colours.
    const auto painted = viewer::games::blur::describe(
        MapBuilderFile::open(ByteSpan(carFile(R"({"base": "Dodge_ViperACR_Stock", "paint": ["#1e6bff"]})")), "blurcar").value());
    CHECK(linesOf(painted)
          == std::vector<std::string>{"Body: Dodge Viper ACR", "Wheels: Dodge Viper ACR", "Engine sound: Dodge Viper ACR",
                                      "Paint: #1e6bff", "Made: 2026-01-02 03:04"});
    CHECK(painted.at(3).color == 0x1E6BFF);

    CHECK(describe(trackFile(), "blurmap")
          == std::vector<std::string>{"Location: Los Angeles", "Race: 3 laps of 3.10 km", "Road width: 20 to 30 m", "Branches: 1",
                                      "Lane splits: 1", "Hills: up to 18 m", "Objects: 5 (2 of its own)",
                                      "Power-ups: rows along the road", "Lighting: usa_amboy", "Made: 2026-01-02 03:04"});
    CHECK(describe(skinFile(), "blurskin")
          == std::vector<std::string>{"Pictures: 2 (1 switched on)", "Made: 2026-01-02"});
    CHECK(MapBuilderFile::open(ByteSpan(skinFile()), "blurskin")->name() == "Ford Mustang GTR");
}

TEST_CASE("Blur Map Builder: files that aren't what they are called")
{
    const auto problem = [](const ByteBuffer& file, std::string_view extension) {
        const auto opened = MapBuilderFile::open(ByteSpan(file), extension);
        return opened ? std::string() : opened.error().message;
    };
    CHECK(problem(trackFile(), "blurcar").contains("car.json is missing"));
    CHECK(problem(test::zipFile({{"car.json", bytesOf("[1, 2]")}}), "blurcar").contains("doesn't describe"));
    CHECK(problem(test::zipFile({{"car.json", bytesOf("{oops")}}), "blurcar").contains("car.json"));
    CHECK(problem(bytesOf("not a zip at all"), "blurcar").contains(".zip"));
    CHECK(problem(carFile(), "pak").contains(".pak"));
    CHECK(MapBuilderFile::open(ByteSpan(test::zipFile({{"car.json", bytesOf("\xEF\xBB\xBF{\"name\": \"x\"}")}})), "blurcar")
              .value()
              .name()
          == "x");
    CHECK(isMapBuilderFile("blurmap", trackFile()));
    CHECK_FALSE(isMapBuilderFile("zip", trackFile()));
    CHECK_FALSE(isMapBuilderFile("blurmap", bytesOf("not a zip")));
}

TEST_CASE("Custom cars: a body of its own is fitted as in the game")
{
    const auto mesh = CustomCarDecoder().decode(carFile());
    REQUIRE(mesh);
    // Its longest side is x. It is turned to face z, made half as long as the car it is written into (4.44141 m),
    // stands 0.1 m above where that stands, and is moved 0.2 m to the front.
    const Box box = boxOf(*mesh, "Body");
    const float scale = 4.44141f / 4 * 0.5f;
    CHECK(box.size(0) == Approx(2 * scale).margin(1e-4));
    CHECK(box.size(1) == Approx(scale).margin(1e-4));
    CHECK(box.size(2) == Approx(4 * scale).margin(1e-4));
    CHECK(box.middle(0) == Approx(0).margin(1e-4));
    CHECK(box.low[1] == Approx(-0.29858 + 0.1).margin(1e-4));
    CHECK(box.middle(2) == Approx((-2.29102 + 2.15039) / 2 + 0.2).margin(1e-4));
    const auto nose = std::ranges::find(mesh->nodes, "nose", &Mesh::Node::name);
    REQUIRE(nose != mesh->nodes.end());
    CHECK(nose->transform[11] == Approx(box.high[2]).margin(1e-4)); // in front
    // The wheels are in the game, which isn't open.
    CHECK(std::ranges::any_of(mesh->notes, [](const std::string& n) { return n.contains("Hennessey Viper Venom 1000 Coupe"); }));

    const auto gameBody = CustomCarDecoder().decode(carFile(R"({"base": "Dodge_ViperACR_Stock"})"));
    REQUIRE_FALSE(gameBody);
    CHECK(gameBody.error().message.contains("Dodge Viper ACR"));
    const auto noBody = CustomCarDecoder().decode(test::zipFile({{"car.json", bytesOf(R"({"body_glb": "a.glb"})")}}));
    REQUIRE_FALSE(noBody);
    CHECK(noBody.error().message.contains("a.glb"));
}

TEST_CASE("Custom tracks: the road runs as Blur Map Builder makes it")
{
    const CustomTrack circuit = track(kTrack);
    const TrackRoad& road = circuit.road();
    CHECK(road.closed());
    CHECK(road.length() == Approx(3097.11242).margin(1e-4));
    REQUIRE(road.samples().size() == 774);
    CHECK((circuit.start() == 42 && circuit.finish() == 42 && circuit.laps() == 3));
    CHECK(circuit.raceLength() == Approx(3 * road.length()));

    struct Expected {
        std::size_t sample;
        double x, z, width, height, heading, slope, leftX, leftZ;
    };
    for (const Expected& e : {Expected{0, 0.0, -400.0, 24.0, 0.0, 1.60735, 0.0, 0.43854, -388.00802},
                              Expected{60, 217.66303, -309.6363, 29.16948, 0.0, 0.85504, 0.0, 208.09265, -298.63074},
                              Expected{200, 80.60699, 122.22078, 24.0, 1.20085, -1.27912, 0.0, 77.15629, 110.72762},
                              Expected{333, -283.59172, 445.68828, 24.0, 0.2965, 0.84895, -0.00249, -291.52102, 454.69529},
                              Expected{420, 40.27124, 534.35449, 24.0, 0.0, 2.10573, 0.0, 46.38864, 544.67812},
                              Expected{640, -136.13996, -19.17498, 20.95787, 0.61814, -2.59318, 0.0, -127.19771, -24.63798},
                              Expected{773, -5.10446, -399.72444, 24.0, 0.0, 1.64371, 0.0, -4.23028, -387.75633}}) {
        INFO("sample " << e.sample);
        const TrackRoad::Sample& s = road.samples()[e.sample];
        CHECK(s.at.x == Approx(e.x).margin(2e-5));
        CHECK(s.at.z == Approx(e.z).margin(2e-5));
        CHECK(s.width == Approx(e.width).margin(2e-5));
        CHECK(s.height == Approx(e.height).margin(2e-5));
        CHECK(s.heading == Approx(e.heading).margin(2e-5));
        CHECK(s.slope == Approx(e.slope).margin(2e-5));
        const GroundPoint left = road.edge(1)[e.sample];
        CHECK(left.x == Approx(e.leftX).margin(2e-5));
        CHECK(left.z == Approx(e.leftZ).margin(2e-5));
    }
    REQUIRE(road.crossings().size() == 2);
    CHECK((road.crossings()[0].over == 576 && road.crossings()[0].under == 212));
    CHECK(road.crossings()[0].flat == Approx(32.27691).margin(2e-5));
    CHECK(road.samples()[576].height == Approx(9)); // the bridge

    REQUIRE(circuit.branches().size() == 1);
    const TrackRoad& branch = circuit.branches()[0];
    CHECK(branch.length() == Approx(413.9512).margin(1e-4));
    REQUIRE(branch.samples().size() == 104);
    CHECK(branch.samples()[45].at.x == Approx(323.25301).margin(2e-5));
    CHECK(branch.samples()[45].at.z == Approx(-143.54353).margin(2e-5));
    CHECK(branch.samples()[45].height == Approx(1.27756).margin(2e-5));
    REQUIRE(circuit.dividers().size() == 2);
    CHECK(circuit.dividers()[0].samples()[10].at.x == Approx(-90.08397).margin(2e-5));
    CHECK(circuit.dividers()[1].samples()[10].at.z == Approx(525.97045).margin(2e-5));

    const CustomHills hills(json::parse(kTrack).value(), circuit);
    for (const auto& [x, z, height] : {std::array{480.46773, -70.56485, 8.27051}, {351.71898, -159.00312, 4.3499},
                                       {353.82129, -171.60327, 0.2294}, {489.1237, -79.77208, 10.86816}, {0.0, 0.0, 0.0}})
        CHECK(hills.at({x, z}) == Approx(height).margin(2e-5));
    CHECK(hills.ground({484, -76}, 1) == "sand");
    CHECK(hills.ground({500, -60}, 1) == "drygrass");
    CHECK(hills.ground({500, -60}, 0.8) == "dirt");
    CHECK(hills.ground({500, -60}, 0.5) == "rock");

    // Beside a narrow road there are no loops to be taken out: its sides are where they are.
    const TrackRoad narrow =
        TrackRoad::through({{.x = 0, .z = 0, .width = 1}, {.x = 40, .z = 30, .width = 1}, {.x = 90, .z = 0, .width = 1}}, false, false)
            .value();
    const auto side = narrow.edge(1);
    for (std::size_t i = 0; i < side.size(); ++i)
        CHECK(std::hypot(side[i].x - narrow.samples()[i].at.x, side[i].z - narrow.samples()[i].at.z) == Approx(0.5));
}

TEST_CASE("Custom tracks: roads that can't be, and numbers that make no sense")
{
    const auto problem = [](std::string_view json) {
        const auto made = CustomTrack::from(json::parse(json).value());
        return made ? std::string() : made.error().message;
    };
    CHECK(problem("{}").contains("0 point"));
    CHECK(problem(R"({"points": [[5, 5]]})").contains("1 point"));
    CHECK(problem(R"({"laps": 1, "points": [[0, 0], [9, 9]]})").contains("2 point"));
    CHECK(problem(R"({"points": [[0, 0], [1, 0]]})").contains("long"));
    CHECK(problem(R"({"points": [[0, 0], [99999, 0], [0, 99999], [99999, 99999]]})").contains("km long"));
    CHECK(problem(R"({"points": [[0, 0], [1e300, 5]]})").empty()); // as far away as places can be
    const CustomTrack straight = track(R"({"points": [[0, 0], [0, 900]], "branches": [5, {}], "splits": [null, {}], "start_m": -1e9})");
    CHECK_FALSE(straight.road().closed());
    CHECK(straight.laps() == 0);
    CHECK(straight.start() < straight.finish());
    CHECK(straight.raceLength() < 900);
}

TEST_CASE("Custom tracks in 3D: roads, hills and what is placed on them")
{
    const auto mesh = CustomTrackDecoder().decode(trackFile());
    REQUIRE(mesh);
    const auto partsOn = [&](std::string_view name) {
        return std::ranges::count_if(mesh->parts, [&](const Mesh::Part& part) {
            return part.node >= 0 && mesh->nodes[static_cast<std::size_t>(part.node)].name == name;
        });
    };
    for (const char* name : {"Road", "Branch 1", "Hills", "Painted ground", "Power-ups"}) {
        INFO(name);
        CHECK(partsOn(name) > 0);
    }
    // The road is flat on the ground at the start, 24 m wide with its edges beside that, and 9 m up on the bridge.
    const Box road = boxOf(*mesh, "Road");
    CHECK(road.low[1] == Approx(0).margin(0.01));
    CHECK(road.high[1] > 10);
    CHECK(boxOf(*mesh, "Hills").high[1] == Approx(60.0 * 23 * 23 / (48 * 48)).margin(1e-3)); // amid its four heights

    // The crate from the file stands on its spot, its middle there; a ramp twice as big as usual (6 x 7 m).
    const Box crate = boxOf(*mesh, "crate.glb");
    CHECK(crate.middle(0) == Approx(480).margin(1e-3));
    CHECK(crate.middle(2) == Approx(-70).margin(1e-3));
    CHECK(crate.low[1] == Approx(5).margin(1e-4));
    const Box ramp = boxOf(*mesh, "Kicker");
    CHECK(ramp.size(0) == Approx(12).margin(1e-3));
    CHECK(ramp.size(2) == Approx(14).margin(1e-3));
    CHECK(ramp.high[1] == Approx(3.2 + 0.02).margin(1e-3));
    // One of the game's objects and one that isn't in the file are missing; what its maker hid doesn't count.
    CHECK(mesh->notes == std::vector<std::string>{"2 object(s) have a model of the game. Open Blur to see them, too"});
    CHECK(std::ranges::count_if(mesh->parts, &Mesh::Part::collision) == 1); // the drawn wall
    for (const std::uint32_t index : mesh->indices)
        REQUIRE(index < mesh->vertexCount());
    CHECK_FALSE(CustomTrackDecoder().decode(trackFile(R"({"points": []})")));
}

TEST_CASE("Models put together: every part keeps the pictures of its own model")
{
    // A car's body and then its wheels, one after the other in the same place: they once got each other's pictures.
    MeshBuilder builder;
    const int node = builder.addNode("all");
    const auto onNode = [&](const Mesh::Part&) { return std::optional(node); };
    std::optional<Mesh> model;
    for (const char* name : {"headlight", "tyre"}) {
        model.emplace();
        model->positions = {0, 0, 0, 1, 0, 0, 0, 1, 0};
        model->indices = {0, 1, 2};
        model->textures.push_back({name, Image{1, 1, {1, 2, 3, 255}, "", 1, 1}, {}});
        Mesh::Part part;
        part.textures = {{"color", 0}};
        part.lods = {{0, 3}};
        model->parts = {part};
        builder.add(*model, {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0}, onNode);
        builder.add(*model, {1, 0, 0, 0, 1, 0, 0, 0, 1, 5, 0, 0}, onNode); // (the same again: no second picture)
    }
    const Mesh& mesh = builder.mesh();
    REQUIRE(mesh.parts.size() == 4);
    REQUIRE(mesh.textures.size() == 2);
    const auto pictureOf = [&](std::size_t part) {
        return mesh.textures[static_cast<std::size_t>(mesh.parts[part].textures.front().texture)].name;
    };
    CHECK((pictureOf(0) == "headlight" && pictureOf(1) == "headlight"));
    CHECK((pictureOf(2) == "tyre" && pictureOf(3) == "tyre"));
}

TEST_CASE("Blur Map Builder: the pictures in a file")
{
    const MapBuilderPictures format;
    const auto namesOf = [&](const ByteBuffer& file) {
        std::vector<std::string> names;
        for (const DictionaryTexture& t : format.list(file).value())
            names.push_back(t.name);
        return names;
    };
    CHECK(format.canRead("blurcar", carFile()));
    CHECK(namesOf(carFile()) == std::vector<std::string>{"livery", "logo"});
    CHECK(namesOf(trackFile()) == std::vector<std::string>{"Menu picture", "Minimap", "livery"});
    CHECK(namesOf(skinFile()) == std::vector<std::string>{"body: main", "glass (off)"});
    const auto livery = format.surfaces(carFile(), 0);
    REQUIRE(livery);
    CHECK((livery->width == 16 && livery->height == 8 && livery->data.size() == 16 * 8 * 4));
    CHECK(livery->data[0] > std::byte{250});
    CHECK_FALSE(format.surfaces(carFile(), 2));
    CHECK(format.allSurfaces(skinFile()).size() == 2);
    CHECK_FALSE(format.list(test::zipFile({{"a.txt", {}}})));
}

TEST_CASE("Blur Map Builder: a file in the tree is one thing, and an archive")
{
    const test::TempDir dir("mapbuilder");
    const ByteBuffer car = carFile();
    REQUIRE(writeFile(dir.path / "My Car.blurcar", car));
    REQUIRE(writeFile(dir.path / "sub" / "Broken.blurmap", car));
    ContentRegistry content;
    registerBuiltinContent(content);
    content.addArchiveFormat(std::make_shared<MapBuilderFormat>());
    content.addMeshDecoder(std::make_shared<CustomCarDecoder>());
    content.addStructureParser(std::make_shared<MapBuilderStructure>());
    CHECK(content.findArchiveFormat(dir.path / "My Car.blurcar")->usesGameFiles());
    Vfs vfs;
    const auto report = vfs.mountDirectory(dir.path, content);
    CHECK(report.archives == 1);
    CHECK(report.files == 5);
    REQUIRE(report.warnings.size() == 1); // a track without a map
    CHECK(vfs.root().child("sub")->child("Broken.blurmap")->isFile());

    const VfsNode* node = vfs.root().child("my car.blurcar");
    REQUIRE(node);
    CHECK((node->isBundle() && node->isReadable() && node->isContainer() && !node->isFile()));
    CHECK(vfs.read(*node) == car);
    CHECK(vfs.read(*node, 100)->size() == 100);
    CHECK(Vfs::source(*node).value()->size() == car.size());
    CHECK_FALSE(Vfs::canReplace(*node)); // (as a whole; what is in it can be)
    CHECK(Vfs::canChange(*node));
    CHECK(node->archive()->formatName() == "Custom car");
    CHECK(linesOf(node->archive()->describe()).front() == "Kind: Custom car");
    CHECK(node->archive()->emblem() == smallPng(200));
    const VfsNode* body = node->child("body")->child("my car_.glb");
    REQUIRE(body);
    CHECK((body->isFile() && body->isReadable() && !body->isBundle()));
    CHECK(vfs.read(*body) == boxModel());
    CHECK(Vfs::source(*body).value()->size() == boxModel().size());
    CHECK_FALSE(vfs.root().child("sub")->isReadable());

    const auto readable = Vfs::collectReadable(vfs.root());
    CHECK(readable.size() == 6);
    CHECK(Vfs::collectFiles(vfs.root()).size() == 5);
    CHECK(std::ranges::find(readable, node) < std::ranges::find(readable, body));

    const MeshDecoder* decoder = content.findMeshDecoder("blurcar", car);
    REQUIRE(decoder);
    CHECK(decoder->decodeWith(vfs.read(*node).value(), vfs.decompileContext(*node)));
    const auto structure = content.findStructureParser("blurcar", car)->parse(car);
    REQUIRE(structure);
    CHECK(test::descend(*structure, {"car.json", "stats", "speed"}).detail == "8");
}

TEST_CASE("Blur Map Builder: editing what is in a file")
{
    const test::TempDir dir("mapbuilder-edit");
    const auto path = dir.path / "My Car.blurcar";
    REQUIRE(writeFile(path, carFile()));
    ContentRegistry content;
    registerBuiltinContent(content);
    content.addArchiveFormat(std::make_shared<MapBuilderFormat>());
    const auto open = [&] {
        auto vfs = std::make_unique<Vfs>();
        REQUIRE(vfs->mountDirectory(dir.path, content).archives == 1);
        return vfs;
    };
    const auto fileIn = [](const Vfs& vfs, std::string_view folder, std::string_view name) {
        const VfsNode* node = vfs.root().child("my car.blurcar");
        REQUIRE(node);
        if (!folder.empty())
            node = node->child(folder);
        return node ? node->child(name) : nullptr;
    };
    const auto vfs = open();
    const VfsNode* json = fileIn(*vfs, "", "car.json");
    REQUIRE(json);
    REQUIRE(Vfs::canReplace(*json));

    // The description, edited as text. Whoever has the file open keeps the old one until it is opened again.
    const ByteBuffer text = bytesOf(R"({"name": "Faster", "body_glb": "my car!.glb", "stats": {"speed": 10}})");
    const auto report = vfs->replace(*json, text);
    REQUIRE(report);
    CHECK(vfs->read(*json) == bytesOf(kCar));
    const auto after = open();
    CHECK(after->read(*fileIn(*after, "", "car.json")) == text);
    CHECK(after->read(*fileIn(*after, "body", "my car_.glb")) == boxModel());
    CHECK(linesOf(after->root().child("my car.blurcar")->archive()->describe())[1] == "Name: Faster");
    CHECK_FALSE(std::filesystem::exists(dir.path / "My Car.blurcar.new"));

    // A slip in the text is told of with its line, and nothing is written.
    const ByteBuffer slip = bytesOf("{\n  \"name\": \"Faster\"\n  \"class\": 1\n}");
    const VfsNode* now = fileIn(*after, "", "car.json");
    CHECK(now->archive()->refusal(now->entryIndex(), slip).contains("car.json: line 3"));
    CHECK(now->archive()->refusal(now->entryIndex(), text).empty());
    CHECK(now->archive()->refusal(now->entryIndex(), bytesOf("[1]")).contains("doesn't describe"));
    CHECK_FALSE(after->replace(*now, slip));
    CHECK(readFile(path).value() == after->read(*after->root().child("my car.blurcar")).value());
    // Other files can hold anything.
    const VfsNode* info = fileIn(*after, "", "info.json");
    CHECK(info->archive()->refusal(info->entryIndex(), slip).empty());

    // Without its description it isn't a car any more.
    const VfsNode& car = *after->root().child("my car.blurcar");
    CHECK_FALSE(after->change(car, {Vfs::removing(*now)}));
    CHECK_FALSE(after->change(car, {Vfs::renaming(*now, "mine.json")}));
    // New files, new names.
    REQUIRE(after->change(*car.child("logo"), {{.kind = ArchiveChange::Kind::Write, .path = "second.png", .name = {},
                                                 .data = smallPng(9)},
                                                Vfs::renaming(*car.child("logo")->child("logo.png"), "first.png")}));
    const auto last = open();
    CHECK(last->read(*fileIn(*last, "logo", "second.png")) == smallPng(9));
    CHECK(last->read(*fileIn(*last, "logo", "first.png")) == smallPng(200));
    CHECK_FALSE(fileIn(*last, "logo", "logo.png"));
}

TEST_CASE("Power-up icons: the list of them follows the pictures")
{
    const test::TempDir dir("powerups");
    const auto path = dir.path / "Neon.blurpowerups";
    REQUIRE(writeFile(path, test::zipFile({{"icons/nitro.png", smallPng(1)},
                                           {"icons/shunt.whole.png", smallPng(2)},
                                           {"icons.json", bytesOf(R"({"nitro": {"file": "nitro.png", "warning": "too wide"}, "shunt": {"file": "shunt.whole.png", "warning": null}})")},
                                           {"info.json", bytesOf(R"({"format": 1, "kind": "powerups", "made": "2026-01-02 03:04"})")}})));
    CHECK(describe(readFile(path).value(), "blurpowerups") == std::vector<std::string>{"Icons for: Shunt (with its card), Nitro", "Made: 2026-01-02 03:04"});
    const auto pictures = MapBuilderPictures().list(readFile(path).value());
    REQUIRE(pictures);
    REQUIRE(pictures->size() == 2);
    CHECK((*pictures)[0].name == "Nitro");
    CHECK((*pictures)[1].name == "Shunt, with its card");

    const PictureAndMusicFormat format;
    CHECK(format.probe(readFile(path).value(), path));
    const auto archive = format.open(path);
    REQUIRE(archive);
    CHECK((*archive)->isBundle());
    CHECK((*archive)->emblem() == smallPng(1));
    using Kind = ArchiveChange::Kind;
    REQUIRE((*archive)->change(std::array<ArchiveChange, 3>{{{Kind::Write, "icons/mine.png", {}, smallPng(3)},
                                                             {Kind::Remove, "icons/shunt.whole.png", {}, {}},
                                                             {Kind::Write, "icons/nitro.png", {}, smallPng(4)}}}));
    const auto after = MapBuilderFile::open(ByteSpan(readFile(path).value()), "blurpowerups");
    REQUIRE(after);
    CHECK(after->content["mine"]["file"].asString() == "mine.png");
    CHECK(after->content["nitro"]["warning"].asString() == "too wide"); // what it says about others stays
    CHECK(after->content["shunt"].isNull());
    CHECK(after->read("icons/nitro.png") == smallPng(4));
}

TEST_CASE("Music packs: the list of songs is always right")
{
    const test::TempDir dir("music");
    const auto path = dir.path / "Night.blurmusic";
    const auto song = [](std::string_view text) { return bytesOf("ID3" + std::string(text)); };
    REQUIRE(writeFile(path, test::zipFile({{"playlists/00/One.mp3", song("1")}, {"playlists/00/Two.ogg", song("22")}, {"menu/Menu.mp3", song("menu")}, {"start/opening.wav", song("o")},
                                           {"manifest.json", bytesOf(R"({"format": "blurmusic", "format_version": 1, "created": "2026-01-02", "name": "Night", "author": "Me",
        "options": {"effects": true, "high_quality": false},
        "playlists": [{"name": "Drive", "game_tracks": false, "loose": false, "tracks": [{"name": "One.mp3", "entry": "playlists/00/One.mp3", "size": 4},
                                                                                        {"name": "Two.ogg", "entry": "playlists/00/Two.ogg", "size": 5}]},
                      {"name": "Original", "game_tracks": true, "loose": false, "tracks": []}],
        "menu": {"mode": "replace", "tracks": [{"name": "Menu.mp3", "entry": "menu/Menu.mp3", "size": 7}]},
        "start_screen": {"opening": {"name": "opening.wav", "entry": "start/opening.wav", "size": 4}, "press_start": null, "press_start_fill": null, "loading": null}})")}})));
    CHECK(describe(readFile(path).value(), "blurmusic")
          == std::vector<std::string>{"By: Me", "Drive: 2 songs", "Original: the game's own songs", "Menu music: 1 song instead of the game's", "Other music: for the opening",
                                      "Made: 2026-01-02"});
    CHECK_FALSE(MapBuilderPictures().canRead("blurmusic", readFile(path).value()));
    const auto archive = PictureAndMusicFormat().open(path);
    REQUIRE(archive);
    CHECK((*archive)->describe()[1].value == "Night");
    using Kind = ArchiveChange::Kind;
    REQUIRE((*archive)->change(std::array<ArchiveChange, 7>{{{Kind::Rename, "playlists/00/One.mp3", "First.mp3", {}},
                                                             {Kind::Write, "playlists/00/Two.ogg", {}, song("longer than before")},
                                                             {Kind::Write, "playlists/00/Three.flac", {}, song("3")},
                                                             {Kind::Write, "playlists/00/cover.png", {}, smallPng(1)}, // no song
                                                             {Kind::Write, "playlists/More/Four.m4a", {}, song("4")},
                                                             {Kind::Remove, "menu/Menu.mp3", {}, {}},
                                                             {Kind::Write, "start/loading.mp3", {}, song("wait")}}}));
    auto after = MapBuilderFile::open(ByteSpan(readFile(path).value()), "blurmusic");
    REQUIRE(after);
    const auto namesOf = [](const json::Value& list) {
        std::string names;
        for (const json::Value& track : list["tracks"].asArray())
            names += track["name"].asString() + " ";
        return names;
    };
    const auto& playlists = after->content["playlists"].asArray();
    REQUIRE(playlists.size() == 3);
    CHECK(namesOf(playlists[0]) == "First.mp3 Two.ogg Three.flac "); // in their places
    CHECK(playlists[1]["game_tracks"].asBool());
    CHECK(playlists[2]["name"].asString() == "More");
    CHECK(namesOf(playlists[2]) == "Four.m4a ");
    CHECK(after->content["menu"]["mode"].asString() == "keep"); // there is nothing to replace it with
    CHECK(after->content["start_screen"]["loading"]["entry"].asString() == "start/loading.mp3");
    CHECK(after->content["options"]["effects"].asBool());
    for (const json::Value& list : playlists)
        for (const json::Value& track : list["tracks"].asArray()) {
            const ZipFile::Entry* entry = after->zip.find(track["entry"].asString());
            REQUIRE(entry);
            CHECK(entry->path == track["entry"].asString());
            CHECK(track["size"].asNumber() == static_cast<double>(entry->size));
        }

    // Its description can be edited as text, as long as it is one.
    const auto again = PictureAndMusicFormat().open(path);
    REQUIRE(again);
    CHECK_FALSE((*again)->change(std::array<ArchiveChange, 1>{{{Kind::Write, "manifest.json", {}, bytesOf("{\"name\": ")}}}));
    CHECK_FALSE((*again)->change(std::array<ArchiveChange, 1>{{{Kind::Remove, "manifest.json", {}, {}}}}));
    CHECK_FALSE(MapBuilderFile::open(ByteSpan(test::zipFile({{"manifest.json", bytesOf("{}")}})), "blurmusic"));
}

TEST_CASE("Custom cars on the game's own wheels (set BLUR_DIR to enable)")
{
    const char* dir = std::getenv("BLUR_DIR");
    if (!dir) {
        SUCCEED("BLUR_DIR not set; skipping");
        return;
    }
    ContentRegistry content;
    content.addArchiveFormat(std::make_shared<PakFormat>());
    Vfs vfs;
    for (const char* archive : {"root.pak", "gamedata.pak"})
        REQUIRE(vfs.mountArchive(std::filesystem::path(dir) / "cache" / archive, content));
    const DecompileContext context = vfs.decompileContext(vfs.root());

    const auto own = CustomCarDecoder().decodeWith(
        carFile(R"({"base": "Opel_AstraExtreme_Stock", "wheels": "Hennessey_ViperVenom1000Coupe_Stock", "body_glb": "my car!.glb",
                    "glb_fit": {"track": 0.2, "track_r": -0.1, "wb": 0.4}})"),
        context);
    REQUIRE(own);
    CHECK(own->notes.empty());
    struct Wheel {
        std::string_view name;
        double x, z;
    };
    // Where the game puts those of the Bowler Nemesis (1.743 and 1.821 m apart, 2.729 m long), 0.1 m further out in front,
    // 0.05 m further in at the back, 0.2 m longer.
    for (const Wheel& wheel : {Wheel{"Front left", -0.9715, 1.5645}, Wheel{"Front right", 0.9715, 1.5645},
                               Wheel{"Back left", -0.8605, -1.5645}, Wheel{"Back right", 0.8605, -1.5645}}) {
        INFO(wheel.name);
        const auto node = std::ranges::find(own->nodes, wheel.name, &Mesh::Node::name);
        REQUIRE(node != own->nodes.end());
        CHECK(node->transform[9] == Approx(wheel.x).margin(1e-3));
        CHECK(node->transform[11] == Approx(wheel.z).margin(1e-3));
        CHECK(boxOf(*own, wheel.name).middle(1) == Approx(0).margin(0.02));
        // The rim with its spokes, which is a file of its own: at the outside of the wheel, on both sides of the car.
        const Box rim = boxOf(*own, std::string(wheel.name) + " rim");
        CHECK(rim.size(1) == Approx(0.522).margin(0.01));
        CHECK(rim.middle(2) == Approx(wheel.z).margin(0.01));
        CHECK((wheel.x < 0 ? -rim.low[0] : rim.high[0]) - std::abs(wheel.x) == Approx(0.192).margin(0.01));
    }

    // One of the game's cars on the wheels of another: painted, and with four wheels where its own were.
    const auto mixed = CustomCarDecoder().decodeWith(
        carFile(R"({"base": "Dodge_ViperACR_Stock", "wheels": "Ford_MustangGTR_Stock", "paint": ["#1e6bff"]})"), context);
    REQUIRE(mixed);
    CHECK(mixed->notes.empty());
    CHECK(std::ranges::any_of(mixed->parts, [](const Mesh::Part& part) { return part.color == 0x1E6BFF; }));
    const auto plain = CustomCarDecoder().decodeWith(carFile(R"({"base": "Dodge_ViperACR_Stock"})"), context);
    REQUIRE(plain);
    CHECK(plain->nodes.front().name == "Dodge Viper ACR");
    CHECK(boxOf(*plain, "Back right rim").size(1) > 0.45f);
    // The Bowler's own wheels stand further out than its model has them.
    const auto bowler = CustomCarDecoder().decodeWith(carFile(R"({"base": "Bowler_Nemesis_Stock"})"), context);
    REQUIRE(bowler);
    CHECK(boxOf(*bowler, "Front left").middle(0) == Approx(-0.8735).margin(0.004));
    CHECK(boxOf(*bowler, "Back right").middle(0) == Approx(0.9125).margin(0.004));
    CHECK(std::ranges::count_if(bowler->parts, [&](const Mesh::Part& part) { return part.name.contains("yre_"); }) == 8); // no wheel is there twice
    CHECK(boxOf(*mixed, "Back right rim").size(1) > 0.45f);
    CHECK(boxOf(*mixed, "Front left").middle(2) > 0.5f);
    CHECK(boxOf(*mixed, "Back left").middle(2) < -0.5f);
    CHECK(boxOf(*plain, "Dodge Viper ACR").size(2) == Approx(boxOf(*mixed, "Dodge Viper ACR").size(2)).margin(0.05));
}
