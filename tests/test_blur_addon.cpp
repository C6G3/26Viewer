// What add-ons for Blur are made of: archives, data tables, pictures and 3D models, each written and read back. With
// BLUR_DIR set, the game's own files are what is written.

#include "TestUtil.hpp"

#include "AddOnSettings.hpp"
#include "AddOns.hpp"
#include "CarModel.hpp"
#include "CarPicture.hpp"
#include "ChunkFile.hpp"
#include "FlaskValues.hpp"
#include "BafBank.hpp"
#include "GameFiles.hpp"
#include "Localisation.hpp"
#include "ModelDecoder.hpp"
#include "OwnSounds.hpp"
#include "PakArchive.hpp"
#include "PakWriter.hpp"
#include "SceneStream.hpp"
#include "UiPack.hpp"

#include "viewer/core/Audio.hpp"
#include "viewer/core/FileTypes.hpp"
#include "viewer/core/RandomAccessFile.hpp"
#include "viewer/core/Vfs.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <map>
#include <numbers>
#include <random>
#include <ranges>
#include <set>
#include <sstream>

using namespace viewer;
using namespace viewer::games::blur;
using Catch::Approx;

namespace {

ByteBuffer bytesOf(std::string_view text)
{
    const ByteSpan bytes = asBytes(text);
    return {bytes.begin(), bytes.end()};
}

PakSource source(std::string path, ByteBuffer data)
{
    return {std::move(path), [data = std::move(data)]() -> Result<ByteBuffer> { return data; },
            std::chrono::system_clock::time_point(std::chrono::seconds(1'700'000'000))};
}

/// A folder for one test, gone afterwards.
struct Folder {
    std::filesystem::path path = test::tempPath(std::format("addon_{}", std::rand()));
    Folder() { std::filesystem::create_directories(path); }
    ~Folder()
    {
        std::error_code ignored;
        std::filesystem::remove_all(path, ignored);
    }
};

/// An archive of the game that BLUR_DIR names, or null.
std::unique_ptr<PakArchive> gameArchive(const char* name)
{
    const char* folder = std::getenv("BLUR_DIR");
    if (!folder)
        return nullptr;
    auto archive = PakArchive::open(std::filesystem::path(folder) / "cache" / name);
    REQUIRE(archive);
    return std::move(*archive);
}

ByteBuffer fileIn(const PakArchive& archive, std::string_view path)
{
    const auto entries = archive.entries();
    const auto entry = std::ranges::find(entries, path, &ArchiveEntry::path);
    REQUIRE(entry != entries.end());
    auto data = archive.read(static_cast<std::size_t>(entry - entries.begin()));
    REQUIRE(data);
    return std::move(*data);
}

Image plain(std::uint32_t width, std::uint32_t height, std::array<std::uint8_t, 4> colour)
{
    Image image;
    image.width = width;
    image.height = height;
    for (std::uint32_t i = 0; i < width * height; ++i)
        image.rgba.append_range(colour);
    return image;
}

} // namespace

TEST_CASE("A new Blur archive holds what was put into it")
{
    const Folder folder;
    const auto target = folder.path / "car.pak";
    ByteBuffer big(200'000);
    for (std::size_t i = 0; i < big.size(); ++i) // some blocks get smaller, others don't
        big[i] = static_cast<std::byte>(i < 70'000 ? i * i * 2654435761u >> 13 : i >> 8);
    const std::vector<PakSource> files{source("BlurAddOns.json", bytesOf("{ \"horn\": {} }")),
                                       source("Models/Vehicles/a.model", big), source("models/vehicles/wheels/a.model", {}),
                                       source("audio\\dat\\a_engine.dat", bytesOf("JBOA"))};
    int packed = 0;
    REQUIRE(writePak(target, files, [&](const PakSource&) { ++packed; }));
    CHECK(packed == 4);

    const auto archive = PakArchive::open(target);
    REQUIRE(archive);
    REQUIRE((*archive)->entries().size() == 4);
    CHECK(fileIn(**archive, "bluraddons.json") == bytesOf("{ \"horn\": {} }"));
    CHECK(fileIn(**archive, "models/vehicles/a.model") == big);
    CHECK(fileIn(**archive, "models/vehicles/wheels/a.model").empty());
    CHECK(fileIn(**archive, "audio/dat/a_engine.dat") == bytesOf("JBOA"));
    CHECK((*archive)->entries()[0].modified == files[0].modified);
    // The game searches the files by the hashes of their paths.
    std::vector<std::uint32_t> hashes;
    for (const ArchiveEntry& entry : (*archive)->entries())
        hashes.push_back(PakArchive::nameHash("\\" + entry.path));
    CHECK(std::ranges::is_sorted(hashes));
    CHECK(std::distance(std::filesystem::directory_iterator(folder.path), {}) == 1); // nothing unfinished is left

    // What can't be in one is refused, and then there is no archive.
    const auto other = folder.path / "other.pak";
    CHECK_FALSE(writePak(other, std::vector{source("a.txt", {}), source("A.TXT", {})}));
    CHECK_FALSE(writePak(other, std::vector{source("caf\xC3\xA9.txt", {})}));
    CHECK_FALSE(writePak(other, std::vector{PakSource{"a.txt", [] { return fail(ErrorCode::Io, "gone"); }, {}}}));
    CHECK_FALSE(std::filesystem::exists(other));
}

TEST_CASE("Archives that Blur doesn't take back changed stay as they are")
{
    const Folder folder;
    const auto cache = folder.path / "Blur" / "cache", elsewhere = folder.path / "Blur" / "copies";
    std::filesystem::create_directories(cache);
    std::filesystem::create_directories(elsewhere);
    std::ofstream(folder.path / "Blur" / "Blur.exe") << "MZ";
    const std::vector<PakSource> files{source("models/a.model", bytesOf("one")), source("models/b.model", bytesOf("two"))};
    const auto openAt = [&](const std::filesystem::path& place) {
        if (!std::filesystem::exists(place))
            REQUIRE(writePak(place, files, {}));
        auto archive = PakArchive::open(place);
        REQUIRE(archive);
        return std::move(*archive);
    };
    const ByteBuffer change = bytesOf("three");
    for (const char* name : {"gamedata.pak", "gamedata_boot.pak"}) {
        INFO(name);
        const auto locked = openAt(cache / name);
        CHECK(locked->lockReason().contains(name));
        CHECK_FALSE(locked->canReplace());
        CHECK_FALSE(locked->replace(0, change));
        const auto copy = openAt(elsewhere / name); // for whoever has a use for it
        CHECK(copy->lockReason().empty());
        CHECK(copy->canReplace());
        CHECK(copy->replace(0, change));
        CHECK(fileIn(*openAt(elsewhere / name), copy->entries()[0].path) == change);
    }

    // What boot.pak has, too, the game takes from there.
    REQUIRE(writePak(cache / "boot.pak", std::vector{source("models/b.model", bytesOf("two"))}, {}));
    const auto root = openAt(cache / "root.pak");
    CHECK(root->canReplace());
    for (std::size_t i = 0; i < root->entries().size(); ++i) {
        const bool isInBoth = root->entries()[i].path == "models/b.model";
        CHECK(root->refusal(i, change).contains("boot.pak") == isInBoth);
        CHECK(root->replace(i, change).has_value() != isInBoth);
    }
    CHECK(openAt(cache / "boot.pak")->replace(0, change));
}

TEST_CASE("Two names of one archive: a change goes only into the one that is meant")
{
    // Blur Map Builder fills its folder "rebrn" with hard links to the game's own archives.
    const Folder folder;
    const auto cache = folder.path / "cache", rebrn = folder.path / "rebrn";
    std::filesystem::create_directories(cache);
    std::filesystem::create_directories(rebrn);
    std::ofstream(folder.path / "Blur.exe") << "MZ";
    REQUIRE(writePak(cache / "gamedata.pak", std::vector{source("gamedata/a.txt", bytesOf("one"))}, {}));
    std::error_code ec;
    std::filesystem::create_hard_link(cache / "gamedata.pak", rebrn / "gamedata.pak", ec);
    if (ec)
        SKIP("this disk has no hard links");
    const auto bytesAt = [](const std::filesystem::path& path) { return readFile(path).value(); };
    const ByteBuffer original = bytesAt(cache / "gamedata.pak");

    ContentRegistry content;
    content.addArchiveFormat(std::make_shared<PakFormat>());
    for (const bool isReadOnly : {false, true}) {
        INFO(isReadOnly);
        std::filesystem::remove(rebrn / "gamedata.pak");
        std::filesystem::create_hard_link(cache / "gamedata.pak", rebrn / "gamedata.pak");
        if (isReadOnly)
            std::filesystem::permissions(cache / "gamedata.pak", std::filesystem::perms::owner_write, std::filesystem::perm_options::remove);
        Vfs vfs;
        vfs.mountDirectory(folder.path, content);
        const auto fileIn = [&](const char* place) {
            for (const VfsNode* file : Vfs::collectFiles(vfs.root()))
                if (file->virtualPath().starts_with(place) && file->name() == "a.txt")
                    return file;
            return static_cast<const VfsNode*>(nullptr);
        };
        REQUIRE(fileIn("cache"));
        REQUIRE(fileIn("rebrn"));
        CHECK_FALSE(vfs.replace(*fileIn("cache"), bytesOf("two"))); // (that one stays as it is)
        const auto done = vfs.replace(*fileIn("rebrn"), bytesOf("two"));
        if (!done)
            FAIL(done.error().message);
        CHECK(bytesAt(cache / "gamedata.pak") == original);
        CHECK(bytesAt(rebrn / "gamedata.pak") != original);
        CHECK(::fileIn(*PakArchive::open(rebrn / "gamedata.pak").value(), "gamedata/a.txt") == bytesOf("two"));
        CHECK(std::filesystem::hard_link_count(rebrn / "gamedata.pak") == 1);
        const auto mayWrite = std::filesystem::status(rebrn / "gamedata.pak").permissions() & std::filesystem::perms::owner_write;
        CHECK((mayWrite == std::filesystem::perms::none) == isReadOnly);
        for (const auto& place : {cache, rebrn}) // (or they couldn't be deleted)
            std::filesystem::permissions(place / "gamedata.pak", std::filesystem::perms::owner_write, std::filesystem::perm_options::add);
        CHECK(std::distance(std::filesystem::directory_iterator(rebrn), {}) == 1); // nothing is left over
    }
}

TEST_CASE("Pictures change their size without a dark edge")
{
    Image image = plain(8, 8, {200, 100, 50, 255});
    for (std::size_t i = 0; i < 8 * 4 * 4; i += 4) // the upper half is see-through, and black
        image.rgba[i] = image.rgba[i + 1] = image.rgba[i + 2] = image.rgba[i + 3] = 0;
    const Image small = image::resized(image, 4, 4);
    REQUIRE(small.width == 4);
    CHECK(small.rgba[3] < 40);
    CHECK(int(small.rgba[3 * 4 * 4]) == Approx(200).margin(2));
    CHECK(int(small.rgba[2 * 4 * 4]) == Approx(200).margin(2)); // next to the black
    const Image large = image::resized(plain(2, 2, {10, 20, 30, 255}), 64, 32);
    CHECK((large.rgba[0] == 10 && large.rgba[4 * 2047 + 2] == 30));
    const Image wide = image::fitted(plain(20, 10, {9, 9, 9, 255}), 64, 64);
    CHECK((wide.width == 64 && wide.height == 64));
    CHECK(wide.rgba[3] == 0);
    CHECK(wide.rgba[4 * (32 * 64 + 32) + 3] == 255);
}

TEST_CASE("A new pack of pictures for Blur's menus")
{
    const std::vector<UiPicture> pictures{{"chiron", plain(16, 16, {100, 200, 40, 128}), true}, {"man_chiron", plain(16, 8, {1, 2, 3, 255})}};
    const auto pack = writeUiPack(pictures);
    REQUIRE(pack);
    const auto listed = UiPackTextures().list(*pack);
    REQUIRE(listed);
    REQUIRE(listed->size() == 2);
    CHECK((*listed)[0].name == "chiron");
    CHECK((*listed)[1].name == "man_chiron");
    CHECK((*listed)[1].width == 16);
    CHECK((*listed)[1].height == 8);
    CHECK((*listed)[0].mipCount == 2);
    const auto pixels = UiPackTextures().surfaces(*pack, 0);
    REQUIRE(pixels);
    CHECK(std::to_integer<int>(pixels->data[0]) == 20); // blue, half of it
    CHECK(std::to_integer<int>(pixels->data[2]) == 50);
    CHECK(std::to_integer<int>(pixels->data[3]) == 128);
    CHECK_FALSE(writeUiPack({}));
}

TEST_CASE("Values of a record are found and changed by their path")
{
    json::Value car;
    setValueAt(car, "baseVehicle.paintJobs", json::Array{flaskLink(0x3dc98afc)});
    setValueAt(car, "UiSpeed", 7);
    setValueAt(car, "baseVehicle.mass", 1200.5);
    CHECK(valueAt(car, "baseVehicle.mass").asNumber() == 1200.5);
    CHECK(flaskLinked(valueAt(car, "baseVehicle.paintJobs").asArray().front()) == 0x3dc98afcu);
    CHECK(valueAt(car, "baseVehicle.nothing.here").isNull());
    CHECK_FALSE(flaskLinked(json::Value("0x3dc98afc")));
    CHECK(newRecordId("Chiron", std::set<std::uint32_t>{}) == newRecordId("chiron", std::set<std::uint32_t>{}));
    const std::uint32_t id = newRecordId("chiron", std::set<std::uint32_t>{});
    CHECK(id < 0x80000000u);
    CHECK(newRecordId("chiron", std::set{id}) == id + 1);
}

TEST_CASE("Every record of the game's tables is written as it was")
{
    const auto archive = gameArchive("gamedata.pak");
    if (!archive)
        SKIP("BLUR_DIR isn't set");
    std::size_t records = 0;
    for (std::size_t i = 0; i < archive->entries().size(); ++i) {
        const std::string& path = archive->entries()[i].path;
        if (!path.starts_with("gamedata/xt/") || !path.ends_with(".bin") || path.contains("audio") || path.contains("animation"))
            continue; // (in these several fields point at one thing, which values can't say)
        INFO(path);
        const auto file = archive->read(i);
        REQUIRE(file);
        const auto pack = readFlask(*file);
        REQUIRE(pack);
        std::vector<FlaskRecord> all;
        for (const FlaskPack::Record& record : pack->records) {
            if (record.block == 0xFFFF)
                continue;
            auto values = flaskValues(*pack, record);
            if (!values)
                FAIL(values.error().message);
            all.push_back({record.id, pack->types[record.type].name, std::move(*values)});
        }
        const auto made = makeFlask(*file, all);
        if (!made)
            FAIL(made.error().message);
        const auto again = readFlask(*made);
        REQUIRE(again);
        REQUIRE(again->blocks.size() == all.size());
        for (std::size_t r = 0; r < all.size(); ++r) {
            const FlaskPack::Record& record = again->records[again->blocks[r].record];
            CHECK(record.id == all[r].id);
            CHECK(again->types[record.type].name == all[r].type);
            const auto values = flaskValues(*again, record);
            REQUIRE(values);
            CHECK(json::write(*values) == json::write(all[r].values));
        }
        records += all.size();
    }
    CHECK(records > 1000);
}

TEST_CASE("The game's tables get other names")
{
    const auto archive = gameArchive("gamedata.pak");
    if (!archive)
        SKIP("BLUR_DIR isn't set");
    std::size_t tables = 0;
    for (std::size_t i = 0; i < archive->entries().size(); ++i) {
        const std::string& path = archive->entries()[i].path;
        if (!path.starts_with("gamedata/xt/") || !path.ends_with(".bin"))
            continue;
        INFO(path);
        const auto file = archive->read(i);
        REQUIRE(file);
        const auto pack = readFlask(*file);
        REQUIRE(pack);
        const auto everything = [](const FlaskPack& from, std::uint32_t flipped) {
            std::map<std::uint32_t, std::string> out;
            for (const FlaskPack::Record& record : from.records)
                if (record.block != 0xFFFF)
                    out.emplace(record.id ^ flipped, json::write(flaskValues(from, record).value_or("in circles"))); // (animations)
            return out;
        };
        // Without other names it stays what it is, and other numbers can be taken back.
        const auto same = renamedFlask(*file, {});
        if (!same)
            FAIL(same.error().message);
        CHECK(everything(readFlask(*same).value(), 0) == everything(*pack, 0));
        FlaskNames there, back;
        for (const FlaskPack::Record& record : pack->records) {
            there.records.emplace(record.id, record.id ^ 0x5A5A5A5A); // (in another order, too)
            back.records.emplace(record.id ^ 0x5A5A5A5A, record.id);
        }
        const auto other = renamedFlask(*file, there);
        REQUIRE(other);
        for (const FlaskPack::Record& record : readFlask(*other)->records)
            CHECK(back.records.contains(record.id));
        const auto again = renamedFlask(*other, back);
        REQUIRE(again);
        CHECK(*again == *same);
        ++tables;
    }
    CHECK(tables > 20);
}

TEST_CASE("The scene of every model of the game is written byte for byte as it was")
{
    const auto archive = gameArchive("root.pak");
    if (!archive)
        SKIP("BLUR_DIR isn't set");
    std::size_t models = 0;
    for (std::size_t i = 0; i < archive->entries().size(); ++i) {
        const std::string& path = archive->entries()[i].path;
        if (!path.ends_with(".model"))
            continue;
        const auto file = archive->read(i);
        REQUIRE(file);
        const auto root = parseChunkFile(*file);
        REQUIRE(root);
        const Chunk* chunk = &*root;
        for (const char* name : {"Render", "Render", "Scene"})
            chunk = chunk ? chunk->child(name) : nullptr;
        if (!chunk)
            continue;
        const ByteSpan stream = ByteSpan(*file).subspan(chunk->payloadOffset(), chunk->payloadSize());
        std::size_t end = 0;
        const auto scene = scene::read(stream, &end);
        INFO(path << (scene ? "" : ": " + scene.error().message));
        REQUIRE(scene);
        CHECK(std::ranges::equal(scene::write(*scene), stream.first(end)));
        ++models;
    }
    CHECK(models > 500);
}

TEST_CASE("Names of a car's parts as the game reads them")
{
    CHECK(PartName::of("e_HeadLight_TopLeft").kind == "headlight");
    CHECK(PartName::of("e_HeadLight_TopLeft").place == "topleft");
    CHECK(PartName::of("e_bonnet").kind == "bonnet");
    CHECK(PartName::of("E_AlloyRim_BackRight").isAtWheel());
    CHECK(PartName::of("e_HeadLightCover_FrontLeft").isGlass());
    CHECK(PartName::of("e_window_front").isGlass());
    CHECK_FALSE(PartName::of("e_steeringwheel").isAtWheel());
    CHECK(PartName::of("e_exterior").kind.empty());
    CHECK(PartName::of("e_door_leftish").kind.empty());
    CHECK(PartName::of("bodyshell").kind.empty());
}

TEST_CASE("Another car is made of the model of one of the game's")
{
    const auto archive = gameArchive("root.pak");
    if (!archive)
        SKIP("BLUR_DIR isn't set");
    for (const std::string name : {"hennessey_vipervenom1000coupe_stock", "opel_astraextreme_stock", "bowler_nemesis_stock", "bmw_1seriestii_stock"}) {
        INFO(name);
        const ByteBuffer file = fileIn(*archive, "models/vehicles/" + name + ".model");
        auto car = CarModel::open(file);
        if (!car)
            FAIL(car.error().message);
        const auto isWheel = [](const CarModel::Element& e) { return e.meaning.isAtWheel(); };
        const Box wheels = car->boxOf(isWheel), before = car->boxOf([&](const CarModel::Element& e) { return !isWheel(e); });
        CHECK(before.size(2) > 3.5f);

        // Nothing but its wheels stays; the new body is a box, half of it glass, with more corners than one part has room for.
        car->stopDrawing([&](const CarModel::Element& e) { return !isWheel(e); });
        CHECK(car->boxOf([&](const CarModel::Element& e) { return !isWheel(e); }).empty());
        const auto body = car->find("e_exterior"), door = car->find("E_DOOR_LEFT");
        REQUIRE(body);
        std::vector<CarModel::Corner> corners;
        std::vector<std::uint32_t> triangles;
        for (int side = 0; side < 25'000; ++side) {
            const float z = -2 + 4 * static_cast<float>(side) / 25'000;
            for (const Point& p : {Point{-0.8f, 0, z}, Point{0.8f, 0, z}, Point{0, 1, z}}) {
                corners.push_back({p, {0, 0, 1}, {0.5f, 0.25f}, CarModel::lightAt({0, 1, 0}, 1)});
                triangles.push_back(static_cast<std::uint32_t>(triangles.size()));
            }
        }
        const auto picture = image::encodeSurfaces(plain(8, 8, {255, 0, 0, 255}), image::PixelFormat::BC1, 4);
        REQUIRE(picture);
        CarModel::Look look{.picture = car->addPicture("red", *picture)};
        REQUIRE(car->draw(*body, look, corners, triangles));
        const std::vector<CarModel::Corner> few(corners.begin(), corners.begin() + 3);
        const std::vector<std::uint32_t> one{0, 1, 2};
        look.kind = CarModel::Look::Kind::CutOut;
        REQUIRE(car->draw(*body, look, few, one));
        look.kind = CarModel::Look::Kind::Glass;
        const auto window = std::ranges::find_if(car->elements(), [](const CarModel::Element& e) { return e.meaning.isWindow(); });
        REQUIRE(window != car->elements().end());
        const auto windowName = window->name;
        REQUIRE(car->draw(static_cast<std::size_t>(window - car->elements().begin()), look, few, one));
        look = {.colour = {0.1f, 0.2f, 0.3f}};
        if (door)
            REQUIRE(car->draw(*door, look, few, one));
        look.kind = CarModel::Look::Kind::Paint;
        REQUIRE(car->draw(*body, look, few, one));
        CHECK_FALSE(car->draw(car->elements().size(), look, few, one));
        CHECK(car->retireEmpty() > 5);
        CHECK_FALSE(car->find("e_bonnet"));
        CHECK(car->find("e_exterior"));

        car->moveWheels({Point{0.9f, 0, 1.5f}, Point{0.95f, 0, -1.4f}});
        const Box now{{-0.8f, 0, -2}, {0.8f, 1, 2}};
        REQUIRE(car->stretchShapes(before, now));
        const auto saved = car->save();
        REQUIRE(saved);
        CHECK(saved->size() < file.size() + 4'000'000);

        // It opens again, the same way the game's own do.
        const auto again = CarModel::open(*saved);
        REQUIRE(again);
        const Box moved = again->boxOf(isWheel);
        CHECK(moved.size(2) == Approx(wheels.size(2)).margin(1.0));
        const auto hub = std::ranges::find_if(again->elements(), [](const auto& e) { return e.meaning.kind == "wheel" && e.meaning.place == "backleft"; });
        REQUIRE(hub != again->elements().end());
        CHECK(hub->position[0] == Approx(-0.95f));
        CHECK(hub->position[2] == Approx(-1.4f));
        const auto mesh = ModelDecoder().decode(*saved);
        REQUIRE(mesh);
        CHECK(mesh->emptyBuffers == 0);
        std::size_t bodyTriangles = 0, collisions = 0;
        std::set<std::string> effects;
        Box shapes;
        for (const Mesh::Part& part : mesh->parts) {
            const std::string element = part.node >= 0 ? mesh->nodes[static_cast<std::size_t>(part.node)].name : "";
            if (element == again->elements()[*again->find("e_exterior")].name && !part.shadow && !part.collision) {
                bodyTriangles += part.lods.front().indexCount / 3;
                effects.insert(part.shader);
                if (part.shader.starts_with("veh_Default") && mesh::colourTexture(part) >= 0)
                    CHECK(mesh->textures[static_cast<std::size_t>(mesh::colourTexture(part))].name == "red");
            }
            if (part.collision) {
                ++collisions;
                if (element == "E_CarCollider")
                    shapes.include(*mesh, part);
            }
        }
        CHECK(bodyTriangles == 25'002);
        CHECK(std::ranges::any_of(effects, [](const std::string& e) { return e.starts_with("veh_Alpha"); }));
        CHECK(collisions > 3);
        CHECK(shapes.size(2) == Approx(4).margin(0.6));
        CHECK(again->find(windowName));
    }
}

TEST_CASE("One of the game's cars gets the wheels of another one")
{
    const auto archive = gameArchive("root.pak");
    if (!archive)
        SKIP("BLUR_DIR isn't set");
    const auto wheelsIn = [](const Mesh& mesh, std::string_view kind) {
        std::map<std::string, std::pair<Box, std::size_t>> out; // by element: its box, and its triangles
        for (const Mesh::Part& part : mesh.parts) {
            const PartName name = part.node >= 0 ? PartName::of(mesh.nodes[static_cast<std::size_t>(part.node)].name) : PartName{};
            if (part.shadow || part.collision || !name.isAtWheel() || (!kind.empty() && name.kind != kind) || part.lods.front().indexCount == 0)
                continue;
            auto& [box, triangles] = out[name.kind + " " + name.place];
            box.include(mesh, part);
            triangles += part.lods.front().indexCount / 3;
        }
        return out;
    };
    std::vector<std::string> names;
    for (const ArchiveEntry& entry : archive->entries())
        if (entry.path.starts_with("models/vehicles/") && entry.path.ends_with(".model") && !entry.path.contains("/wheels/"))
            names.push_back(entry.path);
    REQUIRE(names.size() > 60);
    for (std::size_t i = 0; i < names.size(); i += 5) {
        const std::string &body = names[i], &lender = names[(i * 7 + 3) % names.size()];
        INFO(body << " with the wheels of " << lender);
        const ByteBuffer bodyFile = fileIn(*archive, body), lenderFile = fileIn(*archive, lender);
        auto car = CarModel::open(bodyFile);
        const auto other = CarModel::open(lenderFile);
        REQUIRE(car);
        REQUIRE(other);
        const auto homeless = car->takeWheels(*other);
        if (!homeless)
            FAIL(homeless.error().message);
        CHECK(homeless->size() <= 4);
        const auto saved = car->save();
        REQUIRE(saved);
        const auto mesh = ModelDecoder().decode(*saved), was = ModelDecoder().decode(bodyFile), theirs = ModelDecoder().decode(lenderFile);
        REQUIRE(mesh);
        CHECK(mesh->emptyBuffers == 0);
        const auto now = wheelsIn(*mesh, ""), before = wheelsIn(*theirs, "");
        for (const auto& [name, wheel] : now) {
            INFO(name);
            REQUIRE(before.contains(name));
            CHECK(wheel.second == before.at(name).second);
            CHECK(wheel.first.size(1) == Approx(before.at(name).first.size(1)).margin(0.002));
        }
        CHECK(now.size() + homeless->size() >= before.size());
        // They are where its own were.
        const auto tyres = wheelsIn(*mesh, "tyre"), own = wheelsIn(*was, "tyre");
        for (const auto& [name, tyre] : tyres)
            if (own.contains(name)) {
                CHECK(tyre.first.middle(1) == Approx(own.at(name).first.middle(1)).margin(0.03));
                CHECK(tyre.first.middle(2) == Approx(own.at(name).first.middle(2)).margin(0.05));
            }
        for (const Mesh::Part& part : mesh->parts)
            if (part.node >= 0 && PartName::of(mesh->nodes[static_cast<std::size_t>(part.node)].name).isAtWheel() && part.lods.front().indexCount)
                for (const Mesh::TextureSlot& slot : part.textures)
                    CHECK(slot.texture >= 0);
    }
}

// ---- whole add-ons -------------------------------------------------------------------------------------------------

namespace {

void writeText(const std::filesystem::path& path, std::string_view text)
{
    std::filesystem::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary) << text;
}

std::string readText(const std::filesystem::path& path)
{
    std::ostringstream text;
    text << std::ifstream(path, std::ios::binary).rdbuf();
    return text.str();
}

/// Settings of an add-on, the way the plugins read them: with comments, and with a comma behind the last thing. Null: nobody can read them.
json::Value settingsIn(const std::filesystem::path& path)
{
    std::string plain;
    for (const auto line : std::views::split(readText(path), '\n'))
        if (const std::string one(std::string_view(line).substr(0, std::min(std::string_view(line).find("//"), line.size()))); one.find_first_not_of(" \t\r") != std::string::npos)
            plain += one; // (no value in them has a // in it)
    for (std::size_t at = 0; (at = plain.find(',', at)) != std::string::npos; ++at)
        if (const std::size_t next = plain.find_first_not_of(" \t\r", at + 1); next != std::string::npos && plain[next] == '}')
            plain[at] = ' ';
    return json::parse(plain).value_or(json::Value());
}

/// A folder that looks like an installed game, with an add-on in it.
struct FakeGame : Folder {
    std::filesystem::path addOns = path / "addons", car = addOns / "Test car";
    FakeGame()
    {
        writeText(path / "Blur.exe", "");
        writeText(car / "BlurAddOns.json", "{ \"addon\": { \"stand_in\": \"Dodge_Challenger_Stock\" } }");
        writeText(car / "BlurCef/dash.html", "<b>km/h</b>");
        writeText(car / "lua/horn.lua", "function horn() end");
        writeText(car / "models/vehicles/test_car.model", std::string(100'000, 'm'));
    }
};

std::vector<std::string> gone; ///< What a tool gave to the Recycle Bin.
std::string throwAway(const std::filesystem::path& path)
{
    gone.push_back(path.filename().string());
    std::filesystem::remove_all(path);
    return "";
}

} // namespace

TEST_CASE("An add-on becomes a file and a folder again")
{
    const FakeGame game;
    const BlurAddOnTools tools;
    gone.clear();
    writeText(game.addOns / "notes/readme.txt", "no add-on");
    writeText(game.addOns / "_off/BlurAddOns.json", "");
    writeText(game.addOns / "_cache/other/BlurAddOns.json", "");
    const auto list = tools.list(game.path);
    REQUIRE(list.size() == 2);
    CHECK((list[0].name == "_off" && list[0].isOff));
    CHECK((list[1].name == "Test car" && !list[1].isPacked && list[1].files == 4));
    CHECK_FALSE(tools.look(game.path));

    std::string last;
    auto made = changeForm(tools, game.path, game.car, false, throwAway, [&](const std::string& step) { last = step; });
    REQUIRE(made);
    CHECK(made->path.filename() == "Test car.pak");
    CHECK(made->notes.empty());
    CHECK(last == "checking");
    CHECK(gone == std::vector<std::string>{"Test car"}); // one of them is left
    CHECK_FALSE(std::filesystem::exists(game.car));
    auto packed = tools.look(made->path);
    REQUIRE(packed);
    CHECK((packed->isPacked && packed->files == 4 && packed->name == "Test car"));

    made = changeForm(tools, game.path, made->path, false, throwAway);
    REQUIRE(made);
    CHECK(made->path == game.car);
    CHECK(gone.back() == "Test car.pak");
    CHECK(readText(game.car / "BlurCef/dash.html") == "<b>km/h</b>");
    CHECK(std::filesystem::exists(game.car / "lua/horn.lua"));
    for (const auto& entry : std::filesystem::directory_iterator(game.car)) // the names have their capitals again
        CHECK(entry.path().filename() != "bluraddons.json");
    CHECK(std::distance(std::filesystem::directory_iterator(game.addOns), {}) == 4); // nothing unfinished
}

TEST_CASE("Add-ons from elsewhere stay where they are")
{
    const FakeGame game;
    const BlurAddOnTools tools;
    const Folder downloads;
    gone.clear();
    writeText(downloads.path / "Other/BlurAddOns.json", R"({ "addon": { "share": false } })");
    writeText(downloads.path / "Other/_spare.txt", "not for the file");
    auto made = changeForm(tools, game.path, downloads.path / "Other", false, throwAway);
    REQUIRE(made);
    CHECK(made->path == game.addOns / "Other.pak");
    CHECK_FALSE(made->isComplete); // the one with the _
    REQUIRE(made->notes.size() == 1);
    CHECK(made->notes[0].contains("_spare.txt"));
    CHECK(gone.empty());
    CHECK(std::filesystem::exists(downloads.path / "Other/BlurAddOns.json"));

    // There is one of that name already, whichever form it has.
    CHECK_FALSE(changeForm(tools, game.path, downloads.path / "Other", false, throwAway));
    REQUIRE(changeForm(tools, game.path, downloads.path / "Other", true, throwAway));
    CHECK(gone == std::vector<std::string>{"Other.pak"});
    writeText(downloads.path / "Test car/BlurAddOns.json", R"({ "addon": { "share": false } })");
    CHECK_FALSE(changeForm(tools, game.path, downloads.path / "Test car", false, throwAway));
    REQUIRE(changeForm(tools, game.path, downloads.path / "Test car", true, throwAway));
    CHECK(gone.back() == "Test car");
    CHECK_FALSE(std::filesystem::exists(game.car));

    // Without a game, the new one goes next to the old one.
    made = changeForm(tools, {}, game.addOns / "Other.pak", false, throwAway);
    REQUIRE(made);
    CHECK(made->path == game.addOns / "Other");
    CHECK(std::filesystem::exists(game.addOns / "Other.pak"));
    CHECK_FALSE(changeForm(tools, {}, downloads.path, false, throwAway));

    // When the original can't be taken away, there are two, and that is said.
    std::filesystem::remove_all(game.addOns / "Other");
    made = changeForm(tools, game.path, game.addOns / "Other.pak", false, [](const std::filesystem::path&) { return std::string("the game is running"); });
    REQUIRE(made);
    REQUIRE(made->notes.size() == 1);
    CHECK(made->notes[0].contains("the game is running"));
}

TEST_CASE("The settings of an add-on are changed in their place")
{
    const auto called = [](const std::string& name) { return "new_" + name; };
    const std::string settings = R"(// About this car: "id": "wrong", "texture": "wrong"
{
    /* the name */ "addon": { "ID": "gtr", "share": true },
    // "mirrors": { "Left": { "texture": "old_mirror" } },
    "mirrors": { "Left": { "texture": "glass", "look": [-15, 0] }, "Right": { "Texture" : "other glass" } },
    "lights": { "indicators": { "rear": { "left": ["BrakeLight Left", "texture"] } }, "cabin": { "Arc": { "texture": "", "off": "texture" } } },
})";
    CHECK(idIn(settings) == "gtr");
    CHECK(withTextures(settings, called) == std::string(settings).replace(settings.find("\"glass\""), 7, "\"new_glass\"").replace(settings.find("\"other glass\"") + 4, 13, "\"new_other glass\""));
    const std::string copy = settingsForCopy(settings, "old", "my_car");
    CHECK(copy.contains("{ \"ID\": \"\", \"share\": true }"));
    CHECK(copy.contains("// \"mirrors\": { \"Left\": { \"texture\": \"my_car_mirror\" } },"));
    CHECK(copy.size() == settings.size() - 3 + 3);
    CHECK(idIn(copy).empty());

    CHECK(idIn("").empty());
    CHECK(idIn("{ \"addon\": { \"id\"").empty());
    CHECK(isAddOnSettings("BlurAddOns.json"));
    CHECK_FALSE(isAddOnSettings("BlurCef.json"));
}

TEST_CASE("Names of files in an add-on")
{
    CHECK(usualName("bluraddons.json") == "BlurAddOns.json");
    CHECK(usualName("blurcef.json") == "BlurCef.json");
    CHECK(usualName("blurcef/js/dash.js") == "BlurCef/js/dash.js");
    CHECK(usualName("audio/readme.txt") == "audio/README.txt");
    CHECK(plainAddOnName("Nissan GT-R (R35)") == "Nissan GT-R (R35)");
    CHECK(plainAddOnName("_a:b/c?") == "a_b_c_");
    CHECK(plainAddOnName("Citro\xC3\xABn") == "Citro_n");
    CHECK(plainAddOnName(" .. ").empty());
}

namespace {

const std::filesystem::path& installed()
{
    static const std::filesystem::path path = std::getenv("BLUR_DIR") ? std::getenv("BLUR_DIR") : "";
    return path;
}

/// The values of the car in an add-on, and of one of its other tables.
json::Value valuesIn(const std::filesystem::path& table, std::string_view type)
{
    const auto file = RandomAccessFile::open(table);
    REQUIRE(file);
    static std::vector<ByteBuffer> kept; // (the pack points into it)
    kept.push_back((*file)->read(0, static_cast<std::size_t>((*file)->size())).value());
    const auto pack = readFlask(kept.back());
    REQUIRE(pack);
    for (const FlaskPack::Record& record : pack->records)
        if (record.block != 0xFFFF && pack->types[record.type].name == type)
            return flaskValues(*pack, record).value();
    return {};
}

} // namespace

TEST_CASE("A new add-on car starts as one of the game's")
{
    if (installed().empty())
        SKIP("BLUR_DIR isn't set");
    const Folder folder;
    const BlurAddOnTools tools;
    const auto starts = tools.starts(installed());
    REQUIRE(starts);
    CHECK(starts->size() > 70);
    const auto viper = std::ranges::find(*starts, "Dodge_ViperACR_Stock", &AddOnStart::id);
    REQUIRE(viper != starts->end());
    CHECK(viper->name == "Dodge Viper ACR");
    CHECK(viper->group == "Class B");
    CHECK(std::set<std::string>(std::from_range, *starts | std::views::transform(&AddOnStart::name)).size() == starts->size());

    const auto made = tools.create(installed(), viper->id, "My Car!", {folder.path, false, {}}, {}, {});
    if (!made)
        FAIL(made.error().message);
    CHECK(made->path == folder.path / "My Car!");
    for (const char* file : {"my_car.bin", "my_car handling.bin", "my_car look.bin", "my_car flares.bin", "loc/my_car.loc", "ui/data/my_car.bpr", "models/vehicles/my_car.model",
                             "models/vehicles/wheels/my_car.model", "audio/showroom.wav", "audio/README.txt", "animations/README.txt", "lua/README.txt", "BlurCef/README.txt",
                             "BlurAddOns.json", "BlurAdvancedCamera.json", "BlurTriggers.json", "BlurCef.json", "README.txt"}) {
        INFO(file);
        CHECK(std::filesystem::file_size(made->path / file) > 50);
    }
    const json::Value settings = settingsIn(made->path / "BlurAddOns.json");
    CHECK(settings["addon"]["stand_in"].asString() == "Dodge_ViperACR_Stock");
    CHECK(settings["addon"]["id"].asString("missing").empty()); // (then its name is that of its folder)
    CHECK(settings["lights"]["indicators"]["per_minute"].asNumber() == 90);
    CHECK(settings["horn"]["sound"].asString() == "horn.wav");
    CHECK(settings.asObject().size() == 3);
    // One comment at the top says what the names are for and where the guide is. Below it there is only data.
    for (const char* file : {"BlurAddOns.json", "BlurTriggers.json", "BlurCef.json", "BlurAdvancedCamera.json"}) {
        INFO(file);
        const std::string text = readText(made->path / file);
        CHECK(text.starts_with("// "));
        CHECK(text.contains(": https://github.com/C6G3/"));
        CHECK(text.find("//", text.find("\n{")) == std::string::npos);
    }
    const std::string about = readText(made->path / "README.txt");
    CHECK(about.contains("26Viewer made it from the game's Dodge Viper ACR."));
    CHECK(about.contains("my_car handling.bin:"));
    CHECK_FALSE(about.contains('{')); // every place in the text has got what belongs there
    for (const char* text : {"audio/README.txt", "lua/README.txt", "animations/README.txt", "BlurAddOns.json", "BlurCef.json"})
        CHECK_FALSE(readText(made->path / text).contains("{key}"));
    CHECK(settingsIn(made->path / "BlurTriggers.json")["triggers"].isObject());
    CHECK(settingsIn(made->path / "BlurTriggers.json")["triggers"].asObject().empty());
    CHECK(settingsIn(made->path / "BlurTriggers.json")["groups"].isObject());
    CHECK(settingsIn(made->path / "BlurCef.json")["screens"].isObject());
    CHECK(settingsIn(made->path / "BlurCef.json")["screens"].asObject().empty());
    CHECK(settingsIn(made->path / "BlurAdvancedCamera.json")["interior"]["eyes"].asArray().size() == 3);
    const json::Value car = valuesIn(made->path / "my_car.bin", "AmaxVehicle"), handling = valuesIn(made->path / "my_car handling.bin", "RP_CarDynamics");
    CHECK(car["Name"].asString() == "my_car");
    CHECK(car["class"].asString() == "B");
    CHECK(car["UiMaxSpeed"].asNumber() == 193);
    CHECK_FALSE(car["DoNotShowInGame"].asBool(true));
    CHECK(handling["name"].asString() == "my_car");
    CHECK(valueAt(handling, "gears.topGear").asNumber() == 6);

    const auto seen = tools.look(made->path);
    REQUIRE(seen);
    CHECK(seen->about == "My Car!");
    CHECK_FALSE(tools.create(installed(), viper->id, "My Car!", {folder.path, true, {}}, {}, {})); // it is there as a folder
    REQUIRE(tools.create(installed(), viper->id, "Other", {folder.path, true, {}}, {}, {}));
    CHECK(tools.look(folder.path / "Other.pak")->about == "Other");
    CHECK_FALSE(tools.create(installed(), viper->id, "???", {folder.path, false, {}}, {}, {}));
    CHECK_FALSE(tools.create(installed(), "Trabant", "Other car", {folder.path, false, {}}, {}, {}));
}

namespace {

std::string letters(const std::filesystem::path& path)
{
    const auto text = path.generic_u8string();
    return {text.begin(), text.end()};
}

/// The files of an add-on by their paths, and the numbers of the records and texts in it.
struct Seen {
    std::map<std::string, ByteBuffer> files;
    std::set<std::uint32_t> records, texts;

    explicit Seen(const std::filesystem::path& place)
    {
        const auto all = readAddOn(place);
        REQUIRE(all);
        for (const auto& [path, data] : all->files) {
            files.emplace(path, data);
            if (path.ends_with(".bin")) {
                const auto pack = readFlask(data);
                REQUIRE(pack);
                for (const FlaskPack::Record& record : pack->records)
                    if (record.block != 0xFFFF)
                        records.insert(record.id);
            }
            if (path.ends_with(".loc"))
                for (const LocString& text : readLocTable(data).value().strings)
                    texts.insert(text.id);
        }
    }
};

template <typename T>
bool haveNothingInCommon(const std::set<T>& a, const std::set<T>& b)
{
    return std::ranges::none_of(a, [&](const T& one) { return b.contains(one); });
}

} // namespace

TEST_CASE("A new add-on car starts as another add-on")
{
    if (installed().empty())
        SKIP("BLUR_DIR isn't set");
    const Folder folder;
    const BlurAddOnTools tools;
    const auto first = tools.create(installed(), "Dodge_ViperACR_Stock", "My Car", {folder.path, false, {}}, {}, {});
    REQUIRE(first);
    // What its maker does with it: a display, a mirror, a script, a file of his own, and one more table.
    const auto model = RandomAccessFile::open(first->path / "models/vehicles/my_car.model");
    REQUIRE(model);
    const auto pictures = ModelDecoder().decode((*model)->read(0, (*model)->size()).value())->textures;
    const std::string glow = pictures.at(0).name, mirror = pictures.at(1).name;
    REQUIRE_FALSE((glow.empty() || mirror.empty() || mirror == glow));
    std::string named = readText(first->path / "BlurAddOns.json");
    REQUIRE(named.contains("{ \"id\": \"\","));
    named.replace(named.find("\"id\": \"\""), 8, "\"id\": \"first\"");
    named.replace(named.rfind('}'), 1, ", \"mirrors\": { \"Left\": { \"texture\": \"" + mirror + "\", \"look\": [-15, 0] } }\r\n}");
    writeText(first->path / "BlurAddOns.json", named);
    writeText(first->path / "BlurCef.json", "{ \"screens\": { \"Dash\": {\r\n// \"texture\": \"nothing\"\r\n \"Texture\" : \"" + glow + "\", \"page\": \"dash.html\" } } }\r\n");
    writeText(first->path / "lua/horn.lua", "-- my_car\r\n");
    std::filesystem::rename(first->path / "my_car look.bin", first->path / "colours.bin");

    const auto start = tools.asStart(first->path);
    REQUIRE(start);
    CHECK(start->name == "My Car");
    CHECK(std::filesystem::path(start->id) == first->path);
    const auto made = tools.create(installed(), start->id, "Second Car", {folder.path, false, {}}, {}, {});
    if (!made)
        FAIL(made.error().message);
    CHECK(made->path == folder.path / "Second Car");
    CHECK(made->notes.empty());
    const Seen before(first->path), now(made->path);
    CHECK(now.files.size() == before.files.size());
    for (const char* file : {"second_car.bin", "second_car handling.bin", "second_car_colours.bin", "second_car flares.bin", "loc/second_car.loc", "ui/data/second_car.bpr",
                             "models/vehicles/second_car.model", "models/vehicles/wheels/second_car.model"}) {
        INFO(file);
        CHECK(now.files.contains(file));
    }
    for (const auto& [path, data] : now.files) {
        INFO(path);
        const std::string text = toLower(std::string_view(reinterpret_cast<const char*>(data.data()), data.size()));
        CHECK((path == "lua/horn.lua" || path == "README.txt" || !text.contains("my_car")));
        if (path == "lua/horn.lua" || path == "BlurTriggers.json" || path == "audio/showroom.wav") // these are its own business
            CHECK(data == before.files.at(path));
    }
    // The game can have both at once.
    CHECK(now.records.size() == before.records.size());
    CHECK(haveNothingInCommon(now.records, before.records));
    CHECK(now.texts.size() == before.texts.size());
    CHECK(haveNothingInCommon(now.texts, before.texts));
    const json::Value car = valuesIn(made->path / "second_car.bin", "AmaxVehicle"), had = valuesIn(first->path / "my_car.bin", "AmaxVehicle");
    CHECK(car["Name"].asString() == "second_car");
    CHECK(car["UiIconName"].asString() == "second_car");
    CHECK(car["dynamics"].asString() != had["dynamics"].asString());
    CHECK(now.records.contains(flaskLinked(car["dynamics"]).value()));
    CHECK(car["UiMaxSpeed"].asNumber() == had["UiMaxSpeed"].asNumber());
    CHECK(car["vehicleAudioEntity"].asString() == had["vehicleAudioEntity"].asString()); // the game's
    CHECK(valuesIn(made->path / "second_car.bin", "AmaxWheelModel")["fileName"].asString() == "second_car");
    CHECK(json::write(valuesIn(made->path / "second_car handling.bin", "RP_CarDynamics")["engine"])
          == json::write(valuesIn(first->path / "my_car handling.bin", "RP_CarDynamics")["engine"]));
    CHECK(tools.look(made->path)->about == "Second Car");
    // Its display is live by the name of the picture, so that has another one, too.
    const std::string screens = readText(made->path / "BlurCef.json");
    CHECK(screens == "{ \"screens\": { \"Dash\": {\r\n// \"texture\": \"nothing\"\r\n \"Texture\" : \"second_car_" + glow + "\", \"page\": \"dash.html\" } } }\r\n");
    const json::Value settings = settingsIn(made->path / "BlurAddOns.json");
    CHECK(settings["mirrors"]["Left"]["texture"].asString() == "second_car_" + mirror);
    CHECK(settings["addon"]["id"].asString("missing").empty()); // the name in the shared files is the first one's
    const auto pictured = ModelDecoder().decode(now.files.at("models/vehicles/second_car.model"))->textures;
    CHECK(pictured.at(0).name == "second_car_" + glow);
    CHECK(pictured.at(1).name == "second_car_" + mirror);
    // The list of files explains the new names, in the same columns.
    const std::string readme = readText(made->path / "README.txt");
    CHECK(readme.starts_with("Second Car\r\n"));
    CHECK(readme.contains("  second_car handling.bin  "));
    CHECK(readme.contains("\\second_car.model"));
    CHECK_FALSE(readme.contains("my_car.bin"));

    // A file does as well as a folder, and gives the same.
    REQUIRE(tools.pack(first->path, {folder.path / "packed", true, {}}, {}));
    const auto fromFile = tools.create(installed(), letters(folder.path / "packed/My Car.pak"), "Second Car", {folder.path / "packed", false, {}}, {}, {});
    if (!fromFile)
        FAIL(fromFile.error().message);
    const Seen other(fromFile->path);
    CHECK(other.records == now.records);
    for (const auto& [path, data] : now.files) {
        INFO(path);
        CHECK((other.files.contains(path) && other.files.at(path) == data));
    }
}

namespace {

/// The largest difference of two pictures where both are solid.
int apart(const Image& a, const Image& b)
{
    REQUIRE(a.width == b.width);
    REQUIRE(a.height == b.height);
    int most = 0;
    for (std::size_t i = 0; i + 3 < a.rgba.size(); i += 4)
        for (std::size_t c = 0; c < 3 && a.rgba[i + 3] == 255 && b.rgba[i + 3] == 255; ++c)
            most = std::max(most, std::abs(a.rgba[i + c] - b.rgba[i + c]));
    return most;
}

/// A block as large as a car: its roof and its sides are drawn with the first material, its front with the second.
Mesh block(const Mesh::Part& first, const Mesh::Part& second)
{
    Mesh mesh;
    mesh.leftHanded = true;
    for (int i = 0; i < 8; ++i)
        for (const float value : {i & 1 ? 1.0f : -1.0f, i & 2 ? 1.0f : 0.0f, i & 4 ? 2.2f : -2.2f})
            mesh.positions.push_back(value);
    const std::vector<std::uint32_t> body{2, 6, 7, 2, 7, 3, 0, 4, 6, 0, 6, 2, 1, 3, 7, 1, 7, 5}, front{4, 5, 7, 4, 7, 6};
    mesh.nodes.push_back({"e_exterior"});
    for (const auto& [part, triangles] : {std::pair(&first, &body), std::pair(&second, &front)}) {
        mesh.parts.push_back(*part);
        mesh.parts.back().node = 0;
        mesh.parts.back().lods = {{static_cast<std::uint32_t>(mesh.indices.size()), static_cast<std::uint32_t>(triangles->size())}};
        mesh.indices.append_range(*triangles);
    }
    return mesh;
}

Mesh::Part drawnWith(const char* shader, std::uint32_t colour)
{
    Mesh::Part part;
    part.shader = shader;
    part.color = colour;
    return part;
}

} // namespace

TEST_CASE("The paint in the picture of a car")
{
    constexpr std::uint32_t kGrey = 0x808080, kRed = 0xC00000, kGreen = 0x00A000;
    using Pixel = std::array<int, 4>;
    const auto at = [](const Image& image, std::size_t x, std::size_t y) {
        Pixel out{};
        for (std::size_t c = 0; c < 4; ++c)
            out[c] = image.rgba[(y * image.width + x) * 4 + c];
        return out;
    };
    // One sees the front of the block, and its left side.
    const auto front = [&](const Image& image) { return at(image, 200, 230); };
    const auto side = [&](const Image& image) { return at(image, 420, 230); };
    const auto isRed = [](const Pixel& p) { return p[3] == 255 && p[0] > 1.5 * p[1] && p[0] > 1.5 * p[2]; };

    // The game's cars have parts that are painted.
    const Mesh car = block(drawnWith("veh_Paint_a_b_c.fx", kGrey), drawnWith("veh_Default_a_b_c_f.fx", kGrey));
    CHECK(isPaintable(car));
    const Image own = pictureOfCar(car), painted = pictureOfCar(car, kRed);
    CHECK(own.width == kCarPictureSize);
    CHECK(at(own, 5, 5)[3] == 0); // nothing around it
    CHECK_FALSE(isRed(side(own)));
    CHECK(isRed(side(painted)));
    CHECK(front(own)[3] == 255);
    CHECK(front(own) == front(painted));
    CHECK(apart(pictureOfCar(car, kGrey), own) == 0);

    // A body of somebody else says it with the name of its material, however little there is of it.
    auto body = drawnWith("", kGrey), trim = drawnWith("", kGrey);
    body.surface = trim.surface = Mesh::Part::Surface{.metallic = 0, .roughness = 0.5f};
    body.material = "CARSKIN_0x12";
    trim.material = "Trim";
    const Mesh named = block(body, trim);
    CHECK_FALSE(isPaintable(named));
    CHECK(isRed(side(pictureOfCar(named, kRed))));
    CHECK(front(pictureOfCar(named, kRed)) == front(pictureOfCar(named)));
    // Without such a name it is what one sees most of: the front.
    body.material = "Material.004";
    trim.color = kGreen;
    const Mesh nameless = block(body, trim);
    CHECK_FALSE(isRed(front(pictureOfCar(nameless))));
    CHECK(isRed(front(pictureOfCar(nameless, kRed))));
    CHECK(side(pictureOfCar(nameless, kRed)) == side(pictureOfCar(nameless)));

    CHECK(pictureOfCar({}, kRed).width == kCarPictureSize); // (an empty picture, and no crash)

    // It mirrors what is around it: the street, if nobody says anything else.
    CHECK(apart(pictureOfCar(car, kRed, &Environment::street()), painted) == 0);
    CHECK(apart(pictureOfCar(car, kRed, &Environment::studio()), painted) > 2);
    const Environment sunset([](const Environment::Direction&) { return Environment::Light{3, 0.2f, 0.1f}; });
    CHECK(isRed(front(pictureOfCar(car, {}, &sunset))));
    // Or nothing: it has its own colour then, and lamps light it.
    const Image matt = pictureOfCar(car, {.paint = kRed, .isMatt = true});
    CHECK(isRed(side(matt)));
    CHECK(front(matt) == front(pictureOfCar(car, {.isMatt = true})));
    CHECK(apart(matt, painted) > 2);
    CHECK(at(matt, 5, 5)[3] == 0);
}

TEST_CASE("The outline of a car")
{
    // Low in front, with a cabin behind, a window, a wheel, and an opening in its left side.
    Mesh car;
    car.leftHanded = true;
    const auto box = [&car](const char* element, std::array<float, 3> low, std::array<float, 3> high) {
        const auto first = static_cast<std::uint32_t>(car.vertexCount());
        for (int i = 0; i < 8; ++i)
            for (const float value : {i & 1 ? high[0] : low[0], i & 2 ? high[1] : low[1], i & 4 ? high[2] : low[2]})
                car.positions.push_back(value);
        Mesh::Part part = drawnWith("veh_Default_a_b_c_f.fx", 0x808080);
        part.node = static_cast<int>(car.nodes.size());
        car.nodes.push_back({element});
        const auto start = static_cast<std::uint32_t>(car.indices.size());
        for (const std::uint32_t corner : {0, 1, 3, 0, 3, 2, 4, 5, 7, 4, 7, 6, 0, 1, 5, 0, 5, 4, 2, 3, 7, 2, 7, 6, 0, 2, 6, 0, 6, 4, 1, 3, 7, 1, 7, 5})
            car.indices.push_back(first + corner);
        part.lods = {{start, static_cast<std::uint32_t>(car.indices.size()) - start}};
        car.parts.push_back(part);
    };
    box("e_exterior", {-0.7f, 0.2f, -2.2f}, {1, 0.8f, 2.2f});
    box("e_exterior", {-1, 0.2f, -2.2f}, {-0.7f, 0.8f, -0.9f});
    box("e_exterior", {-1, 0.2f, -0.6f}, {-0.7f, 0.8f, 2.2f});
    box("e_exterior", {-1, 0.2f, -0.9f}, {-0.7f, 0.4f, -0.6f});
    box("e_exterior", {-1, 0.65f, -0.9f}, {-0.7f, 0.8f, -0.6f});
    box("e_exterior", {-0.9f, 0.8f, -1.6f}, {0.9f, 1.4f, 0.5f});
    box("e_window_left", {-0.92f, 0.9f, -1.3f}, {-0.91f, 1.25f, 0.2f});
    box("e_tyre_frontleft", {-1.02f, 0, 1.2f}, {-0.8f, 0.6f, 1.8f});
    const Image image = pictureOfCar(car, {.kind = PortraitKind::Silhouette});
    REQUIRE(image.width == kCarPictureSize);

    // How solid it is at a place that is so many metres in front of the middle, and so high.
    const auto solid = [&](float ahead, float high) {
        const float scale = 0.97f * 512 / 4.4f;
        const auto x = static_cast<std::size_t>(256 - ahead * scale), y = static_cast<std::size_t>(256 - (high - 0.7f) * scale);
        return static_cast<int>(image.rgba[(y * image.width + x) * 4 + 3]);
    };
    CHECK(solid(2, 0.5f) == 255);     // it looks to the left
    CHECK(solid(1.6f, 1.2f) == 0);    // and has nothing above the front,
    CHECK(solid(-1.5f, 1.3f) == 255); // but a cabin behind
    CHECK(solid(-0.5f, 1.08f) == 0);  // one sees through its window,
    CHECK(solid(-0.75f, 0.52f) == 0); // into the opening,
    CHECK(solid(-1.5f, 0.5f) == 255);
    CHECK(solid(1.5f, 0.3f) == 255);  // and around the wheel
    CHECK(solid(1.5f, 0.625f) == 0);
    CHECK(solid(1.5f, 0.72f) == 255);
    for (std::size_t i = 0; i + 3 < image.rgba.size(); i += 4) // all in one colour, so that no edge gets dark
        if (image.rgba[i] != image.rgba[0] || image.rgba[i + 2] != image.rgba[2])
            FAIL("another colour at " << i / 4);
    CHECK(pictureOfCar(Mesh(), {.kind = PortraitKind::Silhouette}).width == kCarPictureSize);
}

TEST_CASE("The picture of an add-on is taken again")
{
    if (installed().empty())
        SKIP("BLUR_DIR isn't set");
    const Folder folder;
    const BlurAddOnTools tools;
    REQUIRE(tools.hasPortraits());
    REQUIRE(tools.create(installed(), "Dodge_ViperACR_Stock", "My Car", {folder.path / "addons", false, {}}, {}, {}));
    const std::filesystem::path place = folder.path / "addons/My Car";
    const Seen before(place);

    const auto check = [&](const std::filesystem::path& addOn, std::uint32_t colour, const Seen& was) {
        auto portrait = tools.portrait(installed(), addOn);
        if (!portrait)
            FAIL(portrait.error().message);
        CHECK((*portrait)->now().width == kCarPictureSize);
        REQUIRE((*portrait)->ownPaint());
        const Image own = (*portrait)->take({}), taken = (*portrait)->take({.paint = colour});
        CHECK(apart(own, (*portrait)->take({.paint = (*portrait)->ownPaint()})) == 0);
        CHECK(apart(own, taken) > 25);
        CHECK(apart(own, (*portrait)->take({.around = Environment::named("studio").value()})) > 2);
        CHECK(apart(own, (*portrait)->take({.isMatt = true})) > 25);
        const Image outline = (*portrait)->take({.paint = colour, .kind = PortraitKind::Silhouette});
        CHECK(std::ranges::equal(std::span(outline.rgba).first(3), std::span(outline.rgba).last(4).first(3)));
        CHECK(outline.rgba[(std::size_t{256} * outline.width + 256) * 4 + 3] == 255);
        if (const auto done = (*portrait)->save(taken); !done)
            FAIL(done.error().message);
        CHECK(apart((*portrait)->now(), taken) <= 1);

        const auto again = tools.portrait(installed(), addOn);
        REQUIRE(again);
        CHECK(apart((*again)->now(), taken) <= 1); // (they are stored by how solid they are, and rounded)
        const Seen now(addOn);
        REQUIRE(now.files.size() == was.files.size());
        for (const auto& [path, data] : was.files) {
            INFO(path);
            CHECK((data == now.files.at(path)) != path.ends_with(".bpr"));
        }
        // The other picture in there, the maker's badge, is the same.
        const auto badge = [](const Seen& seen) { return UiPackTextures().surfaces(seen.files.at("ui/data/my_car.bpr"), 1).value().data; };
        CHECK(badge(now) == badge(was));
    };
    check(place, 0x1F5FD0, before);
    check(place, 0xD01F1F, Seen(place));
    CHECK_FALSE(std::filesystem::exists(folder.path / "addons/backup")); // a backup is only made when somebody asks for it

    // The same in a single file.
    REQUIRE(tools.pack(place, {folder.path / "packed", true, {}}, {}));
    const std::filesystem::path file = folder.path / "packed/My Car.pak";
    check(file, 0x1FD05F, Seen(file));

    // One that shows the picture of the game's car gets one of its own.
    std::filesystem::remove(place / "ui/data/my_car.bpr");
    FlaskNames names;
    names.change = [](const std::string& field, const std::string& text) { return field == "UiIconName" ? std::string("Dodge_ViperACR_Stock") : text; };
    const auto table = renamedFlask(readFile(place / "my_car.bin").value(), names);
    REQUIRE(table);
    REQUIRE(writeFile(place / "my_car.bin", *table));
    auto borrowed = tools.portrait(installed(), place);
    REQUIRE(borrowed);
    CHECK((*borrowed)->now().width > 0);
    const Image own = (*borrowed)->take({.paint = 0x8020C0});
    REQUIRE((*borrowed)->save(own));
    REQUIRE((*borrowed)->save(own)); // once more, now that it has one
    CHECK(valuesIn(place / "my_car.bin", "AmaxVehicle")["UiIconName"].asString() == "my_car");
    CHECK(apart((*tools.portrait(installed(), place))->now(), own) <= 1);

    CHECK_FALSE(tools.portrait(installed(), folder.path));
    CHECK_FALSE(tools.portrait(folder.path, place));

    // A new one has its first picture in the style that somebody chooses.
    const PortraitStyle style{.paint = 0xD01F1F, .isMatt = true};
    const auto red = tools.create(installed(), "Dodge_ViperACR_Stock", "Red Car", {folder.path / "addons", false, {}}, style, {});
    REQUIRE(red);
    const auto first = tools.portrait(installed(), red->path);
    REQUIRE(first);
    CHECK(apart((*first)->now(), (*first)->take(style)) <= 1);
}

TEST_CASE("An add-on gets another sound for the showroom")
{
    if (installed().empty())
        SKIP("BLUR_DIR isn't set");
    const Folder folder;
    const BlurAddOnTools tools;
    REQUIRE(tools.hasRevs());
    REQUIRE(tools.create(installed(), "Dodge_ViperACR_Stock", "My Car", {folder.path / "addons", false, {}}, {}, {}));
    const std::filesystem::path place = folder.path / "addons/My Car";
    AudioClip recording{44'100, 1, {}};
    for (int i = 0; i < 200'000; ++i)
        recording.samples.push_back(static_cast<std::int16_t>(3'000 * std::sin(2 * std::numbers::pi * 100 * i / 44'100)));
    REQUIRE(writeFile(place / "audio/My Engine.wav", audio::encodeWav(recording)));
    const Seen before(place);

    // What a sound can be made of: a car of the game, the add-on's own engine, a recording in it, and one from anywhere.
    const auto made = [&](const std::string& from, RevStyle style) {
        auto clip = tools.revOf(installed(), from, style);
        if (!clip)
            FAIL(from << ": " << clip.error().message);
        CHECK(clip->sampleRate == 48'000);
        CHECK(clip->channels == 2);
        return std::move(*clip);
    };
    const AudioClip game = made("Dodge_ViperACR_Stock", RevStyle::AsIs), once = made("Dodge_ViperACR_Stock", RevStyle::Once);
    CHECK(made("Dodge_ViperACR_Stock", RevStyle::Recorded).samples == game.samples);
    CHECK(once.seconds() < made("Dodge_ViperACR_Stock", RevStyle::Twice).seconds());
    CHECK(made("Dodge_ViperACR_Stock", RevStyle::Twice).seconds() < made("Dodge_ViperACR_Stock", RevStyle::Full).seconds());
    CHECK(once.samples != made("Koenigsegg_CCXR_Stock", RevStyle::Once).samples);

    auto rev = tools.rev(installed(), place);
    if (!rev)
        FAIL(rev.error().message);
    CHECK((*rev)->now().samples == game.samples); // it starts as this car
    REQUIRE((*rev)->own().size() == 2);
    CHECK(made((*rev)->own()[0].id, RevStyle::Once).samples == once.samples);
    CHECK((*rev)->own()[1].name == "My Engine.wav");
    const AudioClip own = made((*rev)->own()[1].id, RevStyle::AsIs);
    CHECK(own.seconds() < 3.5);
    CHECK(std::ranges::max(own.samples) > 1.5 * 3'000); // as loud as the others
    CHECK(made((folder.path / "addons/My Car/audio/My Engine.wav").string(), RevStyle::AsIs).samples == own.samples);
    CHECK_FALSE(tools.revOf(installed(), "Trabant", RevStyle::Once));
    CHECK_FALSE(tools.revOf(installed(), (folder.path / "nothing.wav").string(), RevStyle::AsIs));

    if (const auto saved = (*rev)->save(once); !saved)
        FAIL(saved.error().message);
    CHECK_FALSE(std::filesystem::exists(folder.path / "addons/backup"));
    CHECK((*rev)->now().samples == once.samples);
    CHECK((*tools.rev(installed(), place))->now().samples == once.samples);
    CHECK(made((*rev)->own()[0].id, RevStyle::AsIs).samples == once.samples);
    CHECK(made((*rev)->own()[0].id, RevStyle::Recorded).samples == game.samples); // the first one can come back
    const Seen now(place);
    REQUIRE(now.files.size() == before.files.size());
    for (const auto& [path, data] : before.files) {
        INFO(path);
        CHECK((data == now.files.at(path)) == (path != "audio/showroom.wav" && path != "audio/README.txt"));
    }
    CHECK(readText(place / "audio/README.txt").contains("The engine in the showroom."));
    CHECK_FALSE(readText(place / "audio/README.txt").contains("was made from")); // (not what the old one was made of)

    // The same in a single file, which can't get new files.
    REQUIRE(tools.pack(place, {folder.path / "packed", true, {}}, {}));
    auto packed = tools.rev(installed(), folder.path / "packed/My Car.pak");
    REQUIRE(packed);
    CHECK((*packed)->now().samples == once.samples);
    REQUIRE((*packed)->save(game));
    CHECK((*tools.rev(installed(), folder.path / "packed/My Car.pak"))->now().samples == game.samples);
    CHECK_FALSE(tools.rev(installed(), folder.path));
}

TEST_CASE("A recording becomes the sound of an engine")
{
    // A tone at 100 Hz for 3000 revs, in a loop that ends where it begins.
    AudioClip recording{44'100, 1, {}};
    for (int i = 0; i < 80'000; ++i)
        recording.samples.push_back(static_cast<std::int16_t>(20'000 * std::sin(2 * std::numbers::pi * 100 * i / 44'100)));
    const std::vector<float> loop = loopOf(recording, 44'100.0 / 48'000, 50'000);
    CHECK(loop.size() <= 50'000);
    CHECK(loop.size() > 45'000);
    CHECK(loop.size() % 64 == 0);
    float inside = 0;
    for (std::size_t i = 1; i < loop.size(); ++i)
        inside = std::max(inside, std::abs(loop[i] - loop[i - 1]));
    CHECK(std::abs(loop.front() - loop.back()) < 1.5f * inside);

    if (installed().empty())
        SKIP("BLUR_DIR isn't set");
    const auto game = GameFiles::open(installed());
    REQUIRE(game);
    const json::Value car = game->values(*game->find("AmaxVehicle", "Nissan_SkylineR34ZTune_Stock")).value();
    const auto own = ownSounds(*game, car, {{{"engine", recording}, {"supercharger", recording}, {"tyre_skid", recording}}, 3000}, "my_car");
    if (!own)
        FAIL(own.error().message);
    CHECK(own->used == std::set<std::string>{"engine", "tyre_skid"}); // it has no supercharger
    CHECK(own->fields["vehicleAudioEntity"].asString() != own->fields["aiVehicleAudioEntity"].asString());
    CHECK(own->fields["dryWheelAudioEntity"].isString());
    std::map<std::string, ByteBuffer> files(own->files.begin(), own->files.end());
    std::size_t engines = 0;
    for (const auto& [path, data] : files) {
        INFO(path);
        CHECK_FALSE(game->has(path)); // nothing of the game is replaced
        if (!path.ends_with(".baf"))
            continue;
        const auto bank = BafFormat().open(memorySource(data));
        REQUIRE(bank);
        for (std::size_t i = 0; i < (*bank)->sounds().size(); ++i)
            if ((*bank)->sounds()[i].name == "GTR_Engine_2695") { // read a little slower than it was recorded
                const auto clip = (*bank)->decode(i);
                REQUIRE(clip);
                std::size_t rises = 0;
                for (std::size_t k = 1; k < clip->samples.size(); ++k)
                    rises += clip->samples[k - 1] < 0 && clip->samples[k] >= 0;
                CHECK(static_cast<double>(rises) / clip->seconds() == Approx(100 * 2695 / 3000.0).margin(1));
                ++engines;
            }
    }
    CHECK(engines == 2); // one's own, and the one that others hear
    // Every graph names files that are there, and the list says which.
    const ByteBuffer& list = files.at("audio/my_car.wbl");
    const std::string lines(reinterpret_cast<const char*>(list.data()), list.size());
    for (const auto line : std::views::split(lines, '\n')) {
        const std::string text(std::string_view(line).substr(0, std::string_view(line).find(',')));
        INFO(text);
        CHECK((text.empty() || files.contains("audio/dat/" + text)));
    }
    // The records refer to each other and to the game's.
    const auto wiring = readFlask(files.at("my_car sound wiring.bin"));
    REQUIRE(wiring);
    for (const FlaskPack::Record& record : wiring->records)
        CHECK((own->records.contains(record.id) || game->find(record.id)));
}

TEST_CASE("An add-on that can't be a base model says why")
{
    if (installed().empty())
        SKIP("BLUR_DIR isn't set");
    const Folder folder;
    const BlurAddOnTools tools;
    const auto good = tools.create(installed(), "Dodge_ViperACR_Stock", "Good", {folder.path, false, {}}, {}, {});
    REQUIRE(good);
    const auto whyNot = [&](const std::string& name, const std::function<void(const std::filesystem::path&)>& damage) {
        const auto place = folder.path / name;
        std::filesystem::copy(good->path, place, std::filesystem::copy_options::recursive);
        damage(place);
        const auto made = tools.create(installed(), letters(place), "New", {folder.path / "made", false, {}}, {}, {});
        CHECK_FALSE(made);
        CHECK_FALSE(std::filesystem::exists(folder.path / "made/New"));
        return made ? std::string() : made.error().message;
    };
    using std::filesystem::path;
    CHECK(whyNot("No car", [](const path& at) { std::filesystem::remove(at / "good.bin"); }) == "No car can't be used as a base model: there is no car in it");
    CHECK(whyNot("No body", [](const path& at) { std::filesystem::remove(at / "models/vehicles/good.model"); }).contains("models/vehicles/good.model, is missing"));
    CHECK(whyNot("No wheels", [](const path& at) { std::filesystem::remove(at / "models/vehicles/wheels/good.model"); }).contains("the 3D model of its wheels"));
    CHECK(whyNot("No handling", [](const path& at) { std::filesystem::remove(at / "good handling.bin"); }).contains("it doesn't say how it drives"));
    CHECK(whyNot("Empty", [](const path& at) { writeText(at / "models/vehicles/good.model", ""); }).contains("its 3D model can't be read"));
    CHECK(whyNot("Text", [](const path& at) { writeText(at / "good look.bin", "not a table"); }).contains("good look.bin is damaged"));
    CHECK(whyNot("Two", [&](const path& at) {
              const auto second = tools.create(installed(), "Dodge_Challenger_Stock", "Second", {folder.path, false, {}}, {}, {});
              REQUIRE(second);
              std::filesystem::copy(second->path / "second.bin", at / "second.bin");
          }).contains("there are 2 cars in it"));
    writeText(folder.path / "Nothing/readme.txt", "hello");
    CHECK_FALSE(tools.asStart(folder.path / "Nothing"));
    CHECK_FALSE(tools.create(installed(), letters(folder.path / "Nothing"), "New", {folder.path, false, {}}, {}, {}));
    CHECK_FALSE(tools.create(installed(), letters(folder.path / "Not there"), "New", {folder.path, false, {}}, {}, {}));
}

namespace {

/// Four corners in a plane, as a mesh on a node of its own.
struct Sheet4 {
    std::string node, material;
    std::array<std::array<float, 3>, 4> corners; ///< In order, seen from its front.
};

/// A .glb of them, looking along -z as the format has it.
ByteBuffer glbOf(const std::vector<Sheet4>& sheets, std::string_view materials)
{
    test::Writer numbers;
    for (const std::uint16_t i : {0, 1, 2, 0, 2, 3, 0, 0}) // (two for the sake of places at multiples of 4)
        numbers.put(i);
    std::string views = R"({"buffer": 0, "byteLength": 12})", accessors = R"({"bufferView": 0, "componentType": 5123, "count": 6, "type": "SCALAR"})", meshes, nodes, roots;
    for (std::size_t i = 0; i < sheets.size(); ++i) {
        const std::size_t at = numbers.bytes.size();
        for (const auto& corner : sheets[i].corners)
            for (const float value : corner)
                numbers.put(value);
        for (const float value : {0.f, 0.f, 1.f, 0.f, 1.f, 1.f, 0.f, 1.f})
            numbers.put(value);
        views += std::format(R"(, {{"buffer": 0, "byteOffset": {}, "byteLength": 48}}, {{"buffer": 0, "byteOffset": {}, "byteLength": 32}})", at, at + 48);
        accessors += std::format(R"(, {{"bufferView": {}, "componentType": 5126, "count": 4, "type": "VEC3"}}, {{"bufferView": {}, "componentType": 5126, "count": 4, "type": "VEC2"}})",
                                 2 * i + 1, 2 * i + 2);
        const std::string comma = i ? ", " : "";
        meshes += comma + std::format(R"({{"primitives": [{{"attributes": {{"POSITION": {}, "TEXCOORD_0": {}}}, "indices": 0, "material": {}}}]}})", 2 * i + 1, 2 * i + 2, sheets[i].material);
        nodes += comma + std::format(R"({{"name": "{}", "mesh": {}}})", sheets[i].node, i);
        roots += comma + std::to_string(i);
    }
    const std::size_t picture = numbers.bytes.size();
    numbers.put(test::jpegPicture());
    views += std::format(R"(, {{"buffer": 0, "byteOffset": {}, "byteLength": {}}})", picture, numbers.bytes.size() - picture);
    return test::glbFile(std::format(R"({{"asset": {{"version": "2.0"}}, "buffers": [{{"byteLength": {}}}], "bufferViews": [{}], "accessors": [{}], "meshes": [{}],
        "nodes": [{}], "scenes": [{{"nodes": [{}]}}], "materials": [{}], "textures": [{{"source": 0}}], "images": [{{"bufferView": {}, "mimeType": "image/jpeg"}}]}})",
                                     numbers.bytes.size(), views, accessors, meshes, nodes, roots, materials, 2 * sheets.size() + 1),
                         numbers.bytes);
}

/// A plain car of six sheets: 4 m long, 2 m wide, 1 m high.
ByteBuffer smallBody()
{
    return glbOf({{"Roof", "0", {{{-1, 1, 2}, {1, 1, 2}, {1, 1, -2}, {-1, 1, -2}}}},
                  {"Left", "1", {{{-1, 0, 2}, {-1, 1, 2}, {-1, 1, -2}, {-1, 0, -2}}}},
                  {"Right", "1", {{{1, 0, -2}, {1, 1, -2}, {1, 1, 2}, {1, 0, 2}}}},
                  {"e_door_left.001", "2", {{{-1.01f, 0.2f, 0.5f}, {-1.01f, 0.6f, 0.5f}, {-1.01f, 0.6f, -0.5f}, {-1.01f, 0.2f, -0.5f}}}},
                  {"Windscreen", "3", {{{-0.7f, 0.6f, -1}, {-0.7f, 0.9f, -0.6f}, {0.7f, 0.9f, -0.6f}, {0.7f, 0.6f, -1}}}},
                  {"e_handbrake_left", "2", {{{0, 0.3f, 0}, {0.1f, 0.3f, 0}, {0.1f, 0.3f, -0.1f}, {0, 0.3f, -0.1f}}}}},
                 R"({"name": "CARPAINT", "pbrMetallicRoughness": {"baseColorFactor": [0.5, 0.1, 0.02, 1], "metallicFactor": 0, "roughnessFactor": 0.2}},
                    {"name": "Sides", "pbrMetallicRoughness": {"baseColorTexture": {"index": 0}, "metallicFactor": 0, "roughnessFactor": 0.5}},
                    {"name": "Door", "pbrMetallicRoughness": {"baseColorFactor": [0, 0, 1, 1], "metallicFactor": 0, "roughnessFactor": 0.9}},
                    {"name": "Window glass", "alphaMode": "BLEND", "pbrMetallicRoughness": {"baseColorFactor": [0, 0, 0, 0.3], "metallicFactor": 0}})");
}

constexpr float kBodyFoot = -0.29858f; ///< Where the bodies of all custom cars begin, in metres from the middle of their wheels.

constexpr std::string_view kOwnCar = R"({"name": "Nissan Test", "class": 0, "base": "Opel_AstraExtreme_Stock", "replace": "Ford_FR100_Stock",
    "wheels": "Hennessey_ViperVenom1000Coupe_Stock", "sound": "Dodge_ViperGTSR_Stock", "sound_own": "revs.wav", "body_glb": "body.glb", "logo": "logo.png",
    "stats": {"speed": 8, "acceleration": 9, "drift": 2, "grip": 5, "strength": 2}, "paint": ["#1e9bff", "#0b1426"],
    "glb_fit": {"turn": 0, "size": 1, "wb": 0.1, "track": -0.1, "track_r": 0.05}, "exhaust": [[-0.5, 0, -2.1], [-0.4, 0, -2.1], [0.5, 0, -2.1]]})";

} // namespace

TEST_CASE("A car for Blur Map Builder becomes an add-on")
{
    if (installed().empty())
        SKIP("BLUR_DIR isn't set");
    const Folder folder;
    const BlurAddOnTools tools;
    AudioClip revs{48'000, 1, std::vector<std::int16_t>(48'000 * 5, 1000)};
    const auto source = folder.path / "Test (own) car.blurcar";
    {
        const ByteBuffer file = test::zipFile({{"car.json", bytesOf(kOwnCar)}, {"info.json", bytesOf("{}")}, {"body/body.glb", smallBody()},
                                               {"logo/logo.png", image::encodePng(plain(40, 10, {200, 0, 0, 255})).value()}, {"sounds/revs.wav", audio::encodeWav(revs)}});
        std::ofstream(source, std::ios::binary).write(reinterpret_cast<const char*>(file.data()), static_cast<std::streamsize>(file.size()));
    }
    const auto made = tools.convert(installed(), source, {folder.path / "addons", false, {}}, {}, {});
    if (!made)
        FAIL(made.error().message);
    CHECK(made->path == folder.path / "addons/Test (own) car");
    CHECK(std::filesystem::exists(source));
    const std::string key = "test_own_car";
    CHECK(tools.look(made->path)->about == "Nissan Test");

    // What the game knows about it.
    const json::Value car = valuesIn(made->path / (key + ".bin"), "AmaxVehicle"), handling = valuesIn(made->path / (key + " handling.bin"), "RP_CarDynamics");
    CHECK(car["class"].asString() == "A");
    CHECK(car["UiMaxSpeed"].asNumber() == 188); // the slowest of the class: 8 is the least it has
    CHECK(car["UiGrip"].asNumber() == 5);
    CHECK(car["HealthGroup"].asString() == "Low");
    CHECK(car["exhaustEmitters"].asArray().size() == 3);
    CHECK(car["exhaustEmitters"].asArray()[1]["exhaust"].asString() == "Left2");
    CHECK(valueAt(car["exhaustEmitters"].asArray()[2], "position.vx").asNumber() == Approx(0.5));
    CHECK(valueAt(car, "DriverOffset.vy").asNumber() == Approx(0.247 - 1.5).margin(0.001));
    CHECK(valueAt(handling, "geometry.wheelBase").asNumber() == Approx(2.829));
    CHECK(valueAt(handling, "geometry.trackWidthFront").asNumber() == Approx(1.643));
    CHECK(valueAt(handling, "geometry.trackWidthRear").asNumber() == Approx(1.871));
    CHECK(valueAt(handling, "tyres.frontTyres.radius").asNumber() == Approx(0.34).margin(0.03));
    const json::Value glass = valuesIn(made->path / (key + " look.bin"), "VEH_MaterialGlass"), paint = valuesIn(made->path / (key + " look.bin"), "VEH_PaintJob");
    CHECK(glass["maxAlpha"].asNumber() == Approx(0.1));
    CHECK(paint["colours"].asArray()[0]["g"].asNumber() == 1);
    const json::Value maker = valuesIn(made->path / (key + ".bin"), "AmaxManufacturer");
    CHECK(maker["Name"].asString() == "Nissan");
    CHECK(maker["UiTexture"].asString() == "man_" + key);

    // Its files.
    CHECK(settingsIn(made->path / "BlurAddOns.json")["addon"]["stand_in"].asString() == "Ford_FR100_Stock");
    // His eyes are where a driver has them in a car with windows as high as these: 0.9 * height - 0.9, from the middle of the car.
    const float glassTop = kBodyFoot + 0.9f * 4.44141f / 4;
    const json::Value cameras = settingsIn(made->path / "BlurAdvancedCamera.json");
    REQUIRE(cameras["interior"]["eyes"].asArray().size() == 3);
    CHECK(cameras["interior"]["eyes"].asArray()[1].asNumber() == Approx(0.9f * glassTop - 0.9f - (0.247f - 1.5f)).margin(0.006));
    CHECK(std::filesystem::exists(made->path / "audio/revs.wav"));
    const auto rev = RandomAccessFile::open(made->path / "audio/showroom.wav");
    REQUIRE(rev);
    const auto clip = audio::decodeWav((*rev)->read(0, static_cast<std::size_t>((*rev)->size())).value());
    REQUIRE(clip);
    CHECK(clip->seconds() == Approx(3.2).margin(0.05));
    CHECK(std::abs(int(clip->samples.back())) < 10);
    CHECK_FALSE(readText(made->path / "audio/README.txt").contains("the sound of the engine")); // it has its own
    CHECK(std::filesystem::exists(made->path / (key + " sound wiring.bin")));

    // The body, on the wheels of the other car.
    const auto file = RandomAccessFile::open(made->path / "models/vehicles" / (key + ".model"));
    REQUIRE(file);
    const auto mesh = ModelDecoder().decode((*file)->read(0, static_cast<std::size_t>((*file)->size())).value());
    REQUIRE(mesh);
    CHECK(mesh->emptyBuffers == 0);
    std::map<std::string, Box> boxes;
    std::size_t outside = 0, triangles = 0;
    for (const Mesh::Part& part : mesh->parts) {
        if (part.node < 0 || part.shadow || part.collision || part.lods.front().indexCount == 0)
            continue;
        const std::string element = toLower(mesh->nodes[static_cast<std::size_t>(part.node)].name);
        boxes[element].include(*mesh, part);
        if (PartName::of(element).isAtWheel())
            continue;
        for (std::uint32_t i = 0; i < part.lods.front().indexCount; i += 3) {
            std::array<Point, 3> p{}, n{};
            for (std::uint32_t k = 0; k < 3; ++k) {
                const std::size_t v = mesh->indices[part.lods.front().firstIndex + i + k];
                p[k] = {mesh->positions[3 * v], mesh->positions[3 * v + 1], mesh->positions[3 * v + 2]};
                n[k] = {mesh->normals[3 * v], mesh->normals[3 * v + 1], mesh->normals[3 * v + 2]};
            }
            const Point ab{p[1][0] - p[0][0], p[1][1] - p[0][1], p[1][2] - p[0][2]}, ac{p[2][0] - p[0][0], p[2][1] - p[0][1], p[2][2] - p[0][2]};
            const float facing = (ab[1] * ac[2] - ab[2] * ac[1]) * n[0][0] + (ab[2] * ac[0] - ab[0] * ac[2]) * n[0][1] + (ab[0] * ac[1] - ab[1] * ac[0]) * n[0][2];
            ++triangles;
            outside += facing > 0;
        }
    }
    CHECK(triangles == 12);
    CHECK(outside == 12);
    CHECK(std::ranges::any_of(mesh->parts, [](const Mesh::Part& part) { return part.color == 0x0000FF && part.mirror; })); // its blue door
    REQUIRE(boxes.contains("e_exterior"));
    REQUIRE(boxes.contains("e_door_left")); // the number behind its name doesn't matter
    CHECK_FALSE(boxes.contains("e_door_right"));
    CHECK(boxes["e_exterior"].size(2) == Approx(4.44).margin(0.02)); // as long as the Bowler
    CHECK(boxes["e_exterior"].low[1] == Approx(-0.299).margin(0.01));
    CHECK(boxes["e_door_left"].high[0] < -1);
    CHECK(std::ranges::any_of(boxes, [](const auto& box) { return box.first.starts_with("e_window_front"); }));
    CHECK(std::ranges::any_of(boxes, [](const auto& box) { return box.first.starts_with("e_tyre"); }));
    CHECK(std::ranges::any_of(made->notes, [](const std::string& note) { return note.contains("e_handbrake_left"); }));

    // The same as a single file. There is one of that name now, so it has to be told that it may replace it.
    CHECK_FALSE(tools.convert(installed(), source, {folder.path / "addons", true, {}}, {}, {}));
    gone.clear();
    REQUIRE(tools.convert(installed(), source, {folder.path / "addons", true, throwAway}, {}, {}));
    CHECK(gone == std::vector<std::string>{"Test (own) car"});
    CHECK(tools.look(folder.path / "addons/Test (own) car.pak"));
    CHECK_FALSE(tools.convert(installed(), folder.path / "nothing.blurcar", {folder.path / "addons", true, throwAway}, {}, {}));
}

TEST_CASE("A damaged add-on is an error, whatever is broken in it")
{
    // BLUR_DAMAGE: how many times, and BLUR_DAMAGED: which add-on, for a longer look than every time.
    if (installed().empty())
        SKIP("BLUR_DIR isn't set");
    const Folder folder;
    const BlurAddOnTools tools;
    const char* rounds = std::getenv("BLUR_DAMAGE");
    const char* chosen = std::getenv("BLUR_DAMAGED");
    std::filesystem::path place = chosen ? chosen : "";
    if (!chosen) {
        const auto made = tools.create(installed(), "Dodge_ViperACR_Stock", "Good", {folder.path, false, {}}, {}, {});
        REQUIRE(made);
        place = made->path;
    }
    const auto game = GameFiles::open(installed());
    REQUIRE(game);
    const auto good = readAddOn(place);
    REQUIRE(good);
    std::vector<std::size_t> wanted; // the files that are read
    for (std::size_t i = 0; i < good->files.size(); ++i)
        if (const std::string ending = extensionOf(std::filesystem::path(good->files[i].first)); ending != "txt" && ending != "wav" && ending != "lua" && ending != "json")
            wanted.push_back(i);

    const auto first = static_cast<unsigned>(std::getenv("BLUR_DAMAGE_FROM") ? std::atoi(std::getenv("BLUR_DAMAGE_FROM")) : 1);
    const unsigned last = first + static_cast<unsigned>(rounds ? std::atoi(rounds) : 40);
    std::map<std::string, int> outcomes;
    for (unsigned round = first; round < last; ++round) {
        std::mt19937 random(round);
        const auto any = [&](std::size_t below) { return below ? static_cast<std::size_t>(random()) % below : 0; };
        AddOnFiles files = *good;
        for (std::size_t times = 1 + any(3); times; --times) {
            auto& [path, data] = files.files[wanted[any(wanted.size())]];
            const std::size_t what = any(6), at = any(any(2) ? data.size() : std::min<std::size_t>(data.size(), 4096)); // (most counts are at the start)
            if (rounds)
                std::fprintf(stderr, "%u %s %zu at %zu\n", round, path.c_str(), what, at);
            constexpr std::array<std::uint32_t, 8> kNumbers{0, 1, 0xFFFFFFFF, 0x7FFFFFFF, 0x80000000, 0xFFFF, 0x10000, 0x00FFFFFF};
            if (what == 0)
                data.resize(at);
            else if (what == 1)
                for (std::size_t i = at; i < std::min(data.size(), at + 1 + any(8)); ++i)
                    data[i] = static_cast<std::byte>(random());
            else if (what <= 3 && at / 4 * 4 + 4 <= data.size())
                storeScalar(data, at / 4 * 4, kNumbers[any(kNumbers.size())]);
            else if (what == 4)
                data.erase(data.begin() + static_cast<std::ptrdiff_t>(at), data.begin() + static_cast<std::ptrdiff_t>(std::min(data.size(), at + 1 + any(64))));
            else if (what == 5)
                data.insert(data.begin() + static_cast<std::ptrdiff_t>(at), 1 + any(64), static_cast<std::byte>(random()));
        }
        const auto began = std::chrono::steady_clock::now();
        const auto done = guarded([&] { return renamedAddOn(*game, std::move(files), "New"); });
        const auto took = std::chrono::steady_clock::now() - began;
        ++outcomes[done ? "it can still be used" : done.error().message];
        INFO(round);
        CHECK(took < std::chrono::seconds(20));
    }
    if (rounds)
        for (const auto& [message, times] : outcomes)
            std::fprintf(stderr, "%5d  %s\n", times, message.c_str());
    CHECK(outcomes.size() > 1);
}
