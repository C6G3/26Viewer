// GTA V files made here: pictures, resources, game data, texts, names. No game needed.

#include "Drawable.hpp"
#include "GameData.hpp"
#include "HashLookup.hpp"
#include "Model.hpp"
#include "Names.hpp"
#include "ResourceBuilder.hpp"
#include "RpfArchive.hpp"
#include "Textures.hpp"

#include "viewer/core/Vfs.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdlib>

using namespace viewer;
using namespace viewer::games::gta5;

namespace {

NamedTexture picture(std::string name, image::PixelFormat format, std::uint32_t width, std::uint32_t height, std::uint32_t levels,
                     std::uint8_t fill)
{
    image::Surfaces s{format, width, height, levels, 1, {}};
    s.data.assign(image::chainSize(format, width, height, levels), static_cast<std::byte>(fill));
    return {std::move(name), std::move(s)};
}

/// Numbers with the big end first, as PSO files have them.
struct BigWriter {
    ByteBuffer bytes;
    template <typename T>
    BigWriter& add(T value)
    {
        if constexpr (std::is_floating_point_v<T>)
            return add(std::bit_cast<std::uint32_t>(value));
        else {
            for (std::size_t i = sizeof(T); i-- > 0;)
                bytes.push_back(static_cast<std::byte>(static_cast<std::uint64_t>(value) >> (8 * i)));
            return *this;
        }
    }
    BigWriter& text(std::string_view text)
    {
        bytes.append_range(asBytes(text));
        bytes.push_back(std::byte{0});
        return *this;
    }
};

} // namespace

TEST_CASE("GTA V names: hashes and back")
{
    CHECK(joaat("adder") == 0xB779A091);
    CHECK(joaat("ADDER") == joaat("adder"));
    CHECK(joaatExact("CVehicleKit") != joaat("CVehicleKit"));
    CHECK(names::find(joaatExact("CVehicleKit")) == "CVehicleKit");
    CHECK(names::label(joaat("vehicle_paint1")) == "vehicle_paint1");
    CHECK(names::label(0x12345678) == "hash_12345678");
    CHECK(names::parse("hash_12345678") == 0x12345678);
    CHECK(names::label(0).empty());
    names::learn({"some_new_model"});
    CHECK(names::find(joaat("some_new_model")) == "some_new_model");

    const HashLookup tool;
    const auto answers = tool.lookup("adder", {});
    REQUIRE_FALSE(answers.empty());
    CHECK(answers[0].value == "0xB779A091");
    CHECK(tool.lookup("0x" + std::format("{:X}", joaat("some_new_model")), {})[0].value == "some_new_model");
}

TEST_CASE("GTA V textures: a dictionary is made, read, and changed to other sizes")
{
    using enum image::PixelFormat;
    const std::vector<NamedTexture> textures{picture("Adder_body", BC1, 512, 256, 7, 0x11), picture("plate01", BC3, 64, 64, 5, 0x22),
                                             picture("icon", A8R8G8B8, 16, 16, 3, 0x33), picture("mod_sign", BC7, 128, 128, 1, 0x44)};
    const auto file = makeTextureDictionary(textures);
    REQUIRE(file);
    const TextureFile format;
    REQUIRE(format.canRead("ytd", *file));
    const auto list = format.list(*file);
    REQUIRE(list);
    REQUIRE(list->size() == 4);
    for (std::size_t i = 0; i < list->size(); ++i) {
        const auto source = std::ranges::find((*list)[i].name.empty() ? textures : textures, (*list)[i].name, &NamedTexture::name);
        REQUIRE(source != textures.end());
        CHECK((*list)[i].width == source->surfaces.width);
        CHECK((*list)[i].mipCount == source->surfaces.mipCount);
        const auto surfaces = format.surfaces(*file, i);
        REQUIRE(surfaces);
        CHECK(surfaces->format == source->surfaces.format);
        CHECK(surfaces->data == source->surfaces.data);
        if (i > 0) // sorted by hash: the game looks them up like that
            CHECK(joaat((*list)[i - 1].name) < joaat((*list)[i].name));
    }

    const auto at = [&](const ByteBuffer& data, std::string_view name) {
        const auto all = format.list(data);
        REQUIRE(all);
        return static_cast<std::size_t>(std::ranges::find(*all, name, &DictionaryTexture::name) - all->begin());
    };
    SECTION("same size: only its pixels change")
    {
        const auto changed = format.replace(*file, at(*file, "plate01"), picture("", BC3, 64, 64, 5, 0x99).surfaces);
        REQUIRE(changed);
        CHECK(format.surfaces(*changed, at(*changed, "plate01"))->data[0] == std::byte{0x99});
        CHECK(format.surfaces(*changed, at(*changed, "icon"))->data == textures[2].surfaces.data);
    }
    SECTION("another size and format: the file is written anew")
    {
        const auto bigger = picture("", BC1, 2048, 2048, 10, 0x77);
        const auto changed = format.replace(*file, at(*file, "plate01"), bigger.surfaces);
        REQUIRE(changed);
        const auto surfaces = format.surfaces(*changed, at(*changed, "plate01"));
        REQUIRE(surfaces);
        CHECK(surfaces->width == 2048);
        CHECK(surfaces->data == bigger.surfaces.data);
        CHECK(format.surfaces(*changed, at(*changed, "Adder_body"))->data == textures[0].surfaces.data);
    }
    SECTION("what the game can't have is refused")
    {
        CHECK_FALSE(makeTextureDictionary(std::vector{picture("odd", BC1, 30, 30, 1, 0)}));
        CHECK_FALSE(makeTextureDictionary(std::vector{picture("a", BC1, 8, 8, 1, 0), picture("A", BC1, 8, 8, 1, 0)}));
        CHECK_FALSE(makeTextureDictionary(std::vector{picture("", BC1, 8, 8, 1, 0)}));
    }
    SECTION("an empty one is possible")
    {
        const auto none = makeTextureDictionary({});
        REQUIRE(none);
        CHECK(format.list(*none)->empty());
    }
}

TEST_CASE("GTA V resources: many big pictures find a place")
{
    // Pages have to be big enough for the biggest picture, but there can only be a few of each size.
    std::vector<NamedTexture> textures;
    for (std::uint8_t i = 0; i < 40; ++i)
        textures.push_back(picture(std::format("picture_{}", i), image::PixelFormat::BC3, i % 5 == 0 ? 2048 : 256 << (i % 3),
                                   512, 6, static_cast<std::uint8_t>(i + 1)));
    const auto file = makeTextureDictionary(textures);
    REQUIRE(file);
    const auto resource = Resource::open(*file);
    REQUIRE(resource);
    const auto pages = resource->header().graphics.pages();
    CHECK(pages.size() + resource->header().system.pages().size() <= 128);
    // No picture may cross from one page into the next.
    for (const TextureRecord& t : readTextures(*resource, 0)) {
        std::size_t start = resource->systemSize();
        bool inOnePage = false;
        for (const std::uint32_t page : pages) {
            inOnePage = inOnePage || (t.pixels >= start && t.pixels + t.size <= start + page);
            start += page;
        }
        CHECK(inOnePage);
        const auto surfaces = textureSurfaces(*resource, t);
        REQUIRE(surfaces);
        const auto source = std::ranges::find(textures, t.name, &NamedTexture::name);
        CHECK(surfaces->data == source->surfaces.data);
    }
}

TEST_CASE("GTA V texts: read, changed, added")
{
    const TextTableDecompiler tables;
    const auto file = tables.recompile({}, "0x00000001 = First\nADDER = Adder\\nby Truffade\n", {});
    REQUIRE(file);
    REQUIRE(tables.canDecompile("gxt2", *file));
    const auto text = tables.decompile(*file);
    REQUIRE(text);
    CHECK(text->find("0x00000001 = First\n") != std::string::npos);
    CHECK(text->find("Adder\\nby Truffade\n") != std::string::npos);
    const auto more = tables.recompile(*file, *text + "chirsport = Chiron Pur Sport\n", {});
    REQUIRE(more);
    CHECK(tables.decompile(*more)->find("Chiron Pur Sport") != std::string::npos);
    CHECK_FALSE(tables.recompile(*file, "ADDER = a\nadder = b\n", {})); // the same text twice
    CHECK_FALSE(tables.recompile(*file, "no equals sign\n", {}));
}

TEST_CASE("GTA V game data: a PSO file as XML and back")
{
    // <CTest> with a number, a name, a list of records and a choice.
    const std::uint32_t kTest = joaatExact("CTest"), kPart = joaatExact("CPart"), kKind = joaatExact("eKind");
    names::learn({"front", "rear"});
    BigWriter data;
    data.add<std::uint32_t>(0x5053494E).add<std::uint32_t>(16 + 32 + 16).add<std::uint64_t>(0);
    // Block 1 at 16: speed (float), model (hash), parts (list: block 2), kind (choice), 8 spare bytes.
    data.add(1.5f).add<std::uint32_t>(joaat("front"));
    data.add<std::uint32_t>(2).add<std::uint32_t>(0).add<std::uint16_t>(2).add<std::uint16_t>(2).add<std::uint32_t>(0);
    data.add<std::uint32_t>(1).add<std::uint32_t>(0);
    // Block 2 at 48: two records of 8 bytes.
    data.add<std::uint32_t>(joaat("front")).add<std::int32_t>(-3).add<std::uint32_t>(joaat("rear")).add<std::int32_t>(7);
    // The list of blocks.
    data.add<std::uint32_t>(0x504D4150).add<std::uint32_t>(16 + 32).add<std::uint32_t>(1).add<std::uint16_t>(2).add<std::uint16_t>(0x7070);
    data.add(kTest).add<std::uint32_t>(16).add<std::uint32_t>(0).add<std::uint32_t>(32);
    data.add(kPart).add<std::uint32_t>(48).add<std::uint32_t>(0).add<std::uint32_t>(16);
    // What the records look like.
    BigWriter schema;
    const std::uint32_t first = 12 + 3 * 8;
    const std::uint32_t testSize = 12 + 5 * 12, partSize = 12 + 2 * 12;
    schema.add<std::uint32_t>(0x50534348).add<std::uint32_t>(first + testSize + partSize + 4 + 16).add<std::uint32_t>(3);
    schema.add(kTest).add(first).add(kPart).add(first + testSize).add(kKind).add(first + testSize + partSize);
    const auto field = [&](std::uint32_t name, int type, int kind, int offset, std::uint32_t key) {
        schema.add(name).add(static_cast<std::uint8_t>(type)).add(static_cast<std::uint8_t>(kind)).add(static_cast<std::uint16_t>(offset)).add(key);
    };
    schema.add<std::uint32_t>(5).add<std::uint32_t>(32).add<std::uint32_t>(0);
    field(joaatExact("speed"), 7, 0, 0, 0);
    field(joaatExact("modelName"), 0x0B, 7, 4, 0);
    field(0x100, 0x0C, 0, 0, kPart);
    field(joaatExact("parts"), 0x0D, 0, 8, 2);
    field(joaatExact("kind"), 0x0E, 0, 24, kKind);
    schema.add<std::uint32_t>(2).add<std::uint32_t>(8).add<std::uint32_t>(0);
    field(joaatExact("name"), 0x0B, 7, 0, 0);
    field(joaatExact("value"), 5, 0, 4, 0);
    schema.add<std::uint32_t>(0x01000002).add(joaatExact("front")).add<std::int32_t>(0).add(joaatExact("rear")).add<std::int32_t>(1);
    data.bytes.append_range(schema.bytes);

    const GameDataDecompiler reader;
    REQUIRE(reader.canDecompile("ymt", data.bytes));
    const auto xml = reader.decompile(data.bytes);
    REQUIRE(xml);
    INFO(*xml);
    CHECK(xml->find("value=\"1.5\" />") != std::string::npos);
    CHECK(xml->find(">front</") != std::string::npos);
    CHECK(xml->find("value=\"-3\" />") != std::string::npos);
    CHECK(xml->find("value=\"7\" />") != std::string::npos); // both records of the list
    CHECK(xml->find(">rear</") != std::string::npos);

    std::string edited = *xml;
    edited.replace(edited.find("1.5"), 3, "2.25");
    edited.replace(edited.find("-3"), 2, "12");
    const auto changed = reader.recompile(data.bytes, edited, {});
    REQUIRE(changed);
    CHECK(changed->size() == data.bytes.size());
    CHECK(reader.decompile(*changed).value() == edited);
    CHECK(reader.recompile(data.bytes, *xml, {}).value() == data.bytes);
    edited.replace(edited.find("2.25"), 4, "fast");
    CHECK_FALSE(reader.recompile(data.bytes, edited, {}));
    CHECK_FALSE(reader.recompile(data.bytes, *xml + "<more />\n", {}));
    CHECK_FALSE(reader.recompile(data.bytes, xml->substr(0, xml->size() / 2), {}));
}

TEST_CASE("GTA V paint layers: which of a car's colours a material takes")
{
    const auto layerOf = [](std::array<float, 4> colour) {
        Shader shader;
        shader.values.push_back({joaat("matDiffuseColor"), {colour}});
        return paintLayer(shader);
    };
    CHECK(layerOf({2, 1, 1, 0}) == PaintLayer::Primary);
    CHECK(layerOf({2, 6, 6, 0}) == PaintLayer::InteriorTrim);
    CHECK(layerOf({2, 7, 7, 0}) == PaintLayer::InteriorDash);
    CHECK(layerOf({1, 1, 1, 0}) == PaintLayer::Custom);
    CHECK(paintLayer(Shader{}) == PaintLayer::None);
}

TEST_CASE("GTA V vehicles.meta: whose pictures a car uses")
{
    using Names = std::vector<std::string>;
    VehicleTextures::Lists lists;
    lists.add("<InitDatas><Item>\n <modelName>adder</modelName>\n <txdName>adder</txdName></Item><Item><modelName>towtruck4</modelName>"
              "<txdName>towtruck</txdName></Item></InitDatas><x><parent>no</parent></x><txdRelationships>\n<Item>\n "
              "<parent>vehshare</parent>\n <child>vehicles_supergt_interior</child>\n</Item><Item><parent> vehicles_supergt_interior "
              "</parent><child>Adder</child></Item></txdRelationships>");
    CHECK(lists.parents.size() == 2);
    CHECK(lists.of("adder") == Names{"adder", "vehicles_supergt_interior", "vehshare"});
    CHECK(lists.of("adder_wing_1") == lists.of("adder")); // a tuning part has its vehicle's
    CHECK(lists.of("towtruck4") == Names{"towtruck", "vehshare"});
    CHECK(lists.of("my_new_car") == Names{"my_new_car", "vehshare"}); // in no list
    lists.add("<txdRelationships><Item><parent>adder</parent><child>vehshare</child></Item></txdRelationships>");
    CHECK(lists.of("adder").size() == 3); // in circles
}

TEST_CASE("GTA V: a real car from the game", "[integration]")
{
    const char* folder = std::getenv("GTA5_DIR");
    if (!folder)
        SKIP("set GTA5_DIR to a GTA V install");
    ContentRegistry content;
    content.addArchiveFormat(std::make_shared<RpfFormat>());
    Vfs vfs;
    REQUIRE(vfs.mountArchive(std::filesystem::path(folder) / "x64e.rpf", content));
    const VfsNode* file = vfs.findByName("adder.yft");
    REQUIRE(file);
    const auto data = vfs.read(*file);
    REQUIRE(data);
    const auto resource = Resource::open(*data);
    REQUIRE(resource);
    const Fragment car = readFragment(*resource);
    REQUIRE(car.drawable.bones.size() > 60);
    for (std::size_t i = 1; i < car.drawable.bones.size(); ++i) // (the first one's number is 0)
        CHECK(boneTag(car.drawable.bones[i].name) == car.drawable.bones[i].tag);
    const auto door = std::ranges::find(car.drawable.bones, "door_dside_f", &Bone::name);
    REQUIRE(door != car.drawable.bones.end());
    CHECK(door->turns.has_value());
    CHECK(car.vehicleWindows > 3);
    const auto mesh = ModelDecoder{}.decodeWith(*data, vfs.decompileContext(*file));
    REQUIRE(mesh);
    CHECK(mesh->lodCount() >= 3);
    CHECK(mesh->textures.size() > 10);
    // Where they come from. (In this archive alone no list says whose cabin the car has.)
    REQUIRE(mesh->textureFiles.size() == 2);
    CHECK(mesh->textureFiles[0].name == "adder.ytd");
    CHECK(mesh->textureFiles[1].name == "vehshare.ytd");
    CHECK(mesh->textureFiles[1].path == "x64e.rpf/levels/gta5/vehicles.rpf/vehshare.ytd");
    CHECK(mesh->textureFiles[0].taken + mesh->textureFiles[1].taken == mesh->textures.size());
    CHECK_FALSE(mesh->missingTextures.empty());
}
