// GTA V archives: reading, nesting, changing, tidying up — on archives made here, no game needed.

#include "TestUtil.hpp"

#include "Cipher.hpp"
#include "Resource.hpp"
#include "Rpf.hpp"
#include "RpfArchive.hpp"

#include "viewer/core/ContentRegistry.hpp"
#include "viewer/core/GameRegistry.hpp"
#include "viewer/core/Pack.hpp"
#include "viewer/core/RandomAccessFile.hpp"
#include "viewer/core/Vfs.hpp"

#include <catch2/catch_test_macros.hpp>

#include <map>
#include <random>
#include <ranges>

using namespace viewer;
using namespace viewer::games::gta5;
namespace fs = std::filesystem;
using test::TempDir;

namespace {

ByteBuffer bytesOf(std::string_view text)
{
    const ByteSpan bytes = asBytes(text);
    return {bytes.begin(), bytes.end()};
}

/// Bytes that don't compress, always the same for one `seed`.
ByteBuffer noise(std::size_t size, unsigned seed)
{
    std::mt19937 random(seed);
    ByteBuffer out(size);
    for (std::byte& b : out)
        b = static_cast<std::byte>(random());
    return out;
}

ArchiveChange put(std::string path, ByteBuffer data)
{
    return {.kind = ArchiveChange::Kind::Write, .path = std::move(path), .name = {}, .data = std::move(data)};
}

/// The archive's files with their contents, those of inner archives included ("a.rpf/b.txt").
std::map<std::string, ByteBuffer> contents(const Archive& archive, const std::string& prefix = {})
{
    std::map<std::string, ByteBuffer> out;
    for (std::size_t i = 0; i < archive.entries().size(); ++i) {
        const std::string path = prefix + archive.entries()[i].path;
        auto inner = archive.openNested(i);
        REQUIRE(inner);
        if (*inner) {
            out.merge(contents(**inner, path + '/'));
            continue;
        }
        auto data = archive.read(i);
        REQUIRE(data);
        CHECK(data->size() == archive.entries()[i].size);
        out.emplace(path, std::move(*data));
    }
    return out;
}

std::unique_ptr<Archive> openFresh(const fs::path& path)
{
    auto archive = RpfFormat{}.open(path);
    REQUIRE(archive);
    return std::move(*archive);
}

/// A resource of `size` bytes in its records block.
ByteBuffer resourceFile(std::uint32_t version, std::size_t pages)
{
    const auto system = PageFlags::of(static_cast<std::uint32_t>(pages), 0x2000, version >> 4);
    REQUIRE(system);
    const ResourceHeader header{version, *system, {(version & 0xF) << 28}};
    auto file = packResource(header, noise(static_cast<std::size_t>(system->size()), 7));
    REQUIRE(file);
    return *file;
}

} // namespace

TEST_CASE("GTA V: AES-256 as in the standard's example")
{
    Aes256::Key key;
    for (std::size_t i = 0; i < key.size(); ++i)
        key[i] = static_cast<std::byte>(i);
    const std::array<std::uint8_t, 16> locked{0x8E, 0xA2, 0xB7, 0xCA, 0x51, 0x67, 0x45, 0xBF,
                                              0xEA, 0xFC, 0x49, 0x90, 0x4B, 0x49, 0x60, 0x89};
    ByteBuffer block(16);
    for (std::size_t i = 0; i < 16; ++i)
        block[i] = static_cast<std::byte>(i * 0x11);
    const ByteBuffer plain = block;
    Aes256(key).encrypt(block);
    CHECK(std::ranges::equal(block, std::as_bytes(std::span(locked))));
    Aes256(key).decrypt(block);
    CHECK(block == plain);
}

TEST_CASE("GTA V: page flags say how big a block of memory is")
{
    const PageFlags flags{0x40020000}; // one page of 16 x 0x200
    CHECK(flags.size() == 0x2000);
    const auto made = PageFlags::of(5, 0x4000, 10);
    REQUIRE(made);
    CHECK(made->size() == 5 * 0x4000);
    CHECK(made->value >> 28 == 10);
    CHECK(made->pages() == std::vector<std::uint32_t>(5, 0x4000));
    CHECK_FALSE(PageFlags::of(200, 0x2000, 0));
    CHECK_FALSE(PageFlags::of(1, 0x3000, 0));
}

TEST_CASE("GTA V archives: an empty one opens")
{
    TempDir dir("gta5_rpf_1");
    const fs::path path = dir.path / "new.rpf";
    REQUIRE(writeFile(path, emptyRpf()));
    const auto archive = openFresh(path);
    CHECK(archive->entries().empty());
    CHECK(archive->canChange());
}

TEST_CASE("GTA V archives: files, folders and resources are added, changed, renamed and removed")
{
    TempDir dir("gta5_rpf_2");
    const fs::path path = dir.path / "dlc.rpf";
    REQUIRE(writeFile(path, emptyRpf()));
    std::map<std::string, ByteBuffer> expected{
        {"content.xml", bytesOf(std::string(3000, 'x'))},
        {"data/handling.meta", bytesOf("<CHandlingDataMgr/>")},
        {"data/noise.bin", noise(5000, 1)},
        {"x64/car.ytd", resourceFile(13, 2)},
        {"x64/sound.awc", bytesOf(std::string(2000, 'a'))},
    };
    std::vector<ArchiveChange> changes;
    for (const auto& [name, data] : expected)
        changes.push_back(put(name, data));
    changes.push_back({.kind = ArchiveChange::Kind::AddFolder, .path = "x64/empty", .name = {}, .data = {}});
    REQUIRE(openFresh(path)->change(changes));
    {
        const auto archive = openFresh(path);
        CHECK(contents(*archive) == expected);
        REQUIRE(archive->emptyFolders().size() == 1);
        CHECK(archive->emptyFolders()[0] == "x64/empty");
        CHECK(fs::file_size(path) % 512 == 0);
        // Sounds are kept as they are: the game reads them in place.
        for (const ArchiveEntry& entry : archive->entries()) {
            if (entry.path == "x64/sound.awc")
                CHECK(entry.packedSize == entry.size);
            if (entry.path == "content.xml")
                CHECK(entry.packedSize < entry.size);
        }
    }

    expected["data/handling.meta"] = noise(40'000, 2); // much bigger than before
    expected["readme.txt"] = expected.extract("content.xml").mapped();
    expected.erase("data/noise.bin");
    changes = {put("DATA/Handling.meta", expected["data/handling.meta"]),
               {.kind = ArchiveChange::Kind::Rename, .path = "content.xml", .name = "readme.txt", .data = {}},
               {.kind = ArchiveChange::Kind::Remove, .path = "data/noise.bin", .name = {}, .data = {}}};
    REQUIRE(openFresh(path)->change(changes));
    CHECK(contents(*openFresh(path)) == expected);

    SECTION("a change that can't be made leaves everything as it was")
    {
        const ByteBuffer before = readFile(path).value();
        changes = {put("new.txt", bytesOf("new")),
                   {.kind = ArchiveChange::Kind::Remove, .path = "not/there.txt", .name = {}, .data = {}}};
        CHECK_FALSE(openFresh(path)->change(changes));
        CHECK(contents(*openFresh(path)) == expected);
        CHECK(readFile(path).value() == before);
        CHECK_FALSE(openFresh(path)->change(std::vector<ArchiveChange>{
            {.kind = ArchiveChange::Kind::Rename, .path = "readme.txt", .name = "data", .data = {}}}));
    }
    SECTION("an object that was opened before a change still reads the right files")
    {
        const auto old = openFresh(path);
        REQUIRE(old->change(std::vector<ArchiveChange>{put("a_first.txt", noise(9000, 3))}));
        for (std::size_t i = 0; i < old->entries().size(); ++i) {
            const auto data = old->read(i);
            REQUIRE(data);
            CHECK(*data == expected.at(old->entries()[i].path));
        }
    }
    SECTION("folders go with everything in them")
    {
        REQUIRE(openFresh(path)->change(std::vector<ArchiveChange>{
            {.kind = ArchiveChange::Kind::Remove, .path = "x64", .name = {}, .data = {}}}));
        std::erase_if(expected, [](const auto& entry) { return entry.first.starts_with("x64/"); });
        CHECK(contents(*openFresh(path)) == expected);
    }
}

TEST_CASE("GTA V archives: inner archives grow, and those around them with them")
{
    TempDir dir("gta5_rpf_3");
    const fs::path path = dir.path / "dlc.rpf";
    REQUIRE(writeFile(path, emptyRpf()));
    std::map<std::string, ByteBuffer> expected{{"after.bin", noise(700, 1)}, {"big.bin", noise(200'000, 2)}};
    REQUIRE(openFresh(path)->change(std::vector<ArchiveChange>{
        put("x64/vehicles.rpf", emptyRpf()), put("after.bin", expected["after.bin"]), put("big.bin", expected["big.bin"])}));

    // An archive in an archive in the archive; each step changes the innermost one.
    const auto inner = [&](std::vector<std::string> steps) {
        std::unique_ptr<Archive> archive = openFresh(path);
        for (const std::string& step : steps) {
            std::unique_ptr<Archive> next;
            for (std::size_t i = 0; i < archive->entries().size(); ++i)
                if (archive->entries()[i].path == step) {
                    auto nested = archive->openNested(i);
                    REQUIRE(nested);
                    next = std::move(*nested);
                }
            REQUIRE(next);
            archive = std::move(next);
        }
        return archive;
    };
    REQUIRE(inner({"x64/vehicles.rpf"})->change(std::vector<ArchiveChange>{put("deep/mods.rpf", emptyRpf())}));
    for (unsigned i = 0; i < 30; ++i) {
        const std::string name = std::format("part_{}.bin", i);
        const ByteBuffer data = noise(300 + 1777 * i, 100 + i);
        const bool deep = i % 3 == 0;
        const std::vector<std::string> steps = deep ? std::vector<std::string>{"x64/vehicles.rpf", "deep/mods.rpf"}
                                                    : std::vector<std::string>{"x64/vehicles.rpf"};
        REQUIRE(inner(steps)->change(std::vector<ArchiveChange>{put(name, data)}));
        expected[(deep ? "x64/vehicles.rpf/deep/mods.rpf/" : "x64/vehicles.rpf/") + name] = data;
    }
    CHECK(contents(*openFresh(path)) == expected);

    // Without the gaps that all the moving left behind.
    const auto archive = openFresh(path);
    CHECK(archive->wastedBytes() > 0);
    const auto before = fs::file_size(path);
    REQUIRE(archive->compact());
    CHECK(fs::file_size(path) < before);
    CHECK(archive->wastedBytes() == 0);
    CHECK(contents(*archive) == expected);
    CHECK(contents(*openFresh(path)) == expected);
}

TEST_CASE("GTA V archives: a folder on the disk becomes one, with archives in it")
{
    TempDir dir("gta5_rpf_pack");
    const fs::path mod = dir.path / "mod";
    std::map<std::string, ByteBuffer> expected{{"content.xml", bytesOf("<files />")},
                                               {"data/handling.meta", noise(3000, 1)},
                                               {"x64/vehicles.rpf/car.yft", noise(50'000, 2)},
                                               {"x64/data/lang/americandlc.rpf/global.gxt2", noise(60, 3)}};
    for (const auto& [name, data] : expected) {
        fs::create_directories((mod / name).parent_path());
        REQUIRE(writeFile(mod / name, data));
    }
    fs::create_directories(mod / "x64" / "vehiclemods" / "car_mods.rpf"); // an empty archive
    ContentRegistry registry;
    registry.addArchiveFormat(std::make_shared<RpfFormat>());
    const fs::path path = dir.path / "dlc.rpf";
    REQUIRE(pack::archive(mod, path, registry));
    CHECK(contents(*openFresh(path)) == expected);
    const auto made = openFresh(path);
    CHECK(std::ranges::contains(made->entries(), std::string("x64/vehiclemods/car_mods.rpf"), &ArchiveEntry::path));
    CHECK_FALSE(pack::archive(mod, dir.path / "dlc.zip", registry));
    CHECK_FALSE(pack::archive(dir.path / "nothing", path, registry));

    // The same with a folder that goes into an archive that is there.
    const fs::path source = mod / "x64" / "vehicles.rpf";
    const auto changes = pack::files(std::span(&source, 1), "more", registry);
    REQUIRE(changes);
    REQUIRE(openFresh(path)->change(*changes));
    expected["more/vehicles.rpf/car.yft"] = expected["x64/vehicles.rpf/car.yft"];
    CHECK(contents(*openFresh(path)) == expected);
}

TEST_CASE("GTA V archives: more files than the table of contents had room for")
{
    TempDir dir("gta5_rpf_4");
    const fs::path path = dir.path / "many.rpf";
    REQUIRE(writeFile(path, emptyRpf()));
    std::map<std::string, ByteBuffer> expected;
    for (unsigned round = 0; round < 4; ++round) {
        std::vector<ArchiveChange> changes;
        for (unsigned i = 0; i < 60; ++i) {
            const std::string name = std::format("folder_{}/a_rather_long_file_name_{}.dat", i % 7, round * 60 + i);
            expected[name] = noise(10 + i * 13, round * 1000 + i);
            changes.push_back(put(name, expected[name]));
        }
        REQUIRE(openFresh(path)->change(changes));
        CHECK(contents(*openFresh(path)) == expected);
    }
}

TEST_CASE("GTA V archives: damaged ones are refused")
{
    TempDir dir("gta5_rpf_5");
    const fs::path path = dir.path / "bad.rpf";
    ByteBuffer data = emptyRpf();
    SECTION("too short for its table")
    {
        storeScalar(std::span(data), 4, std::uint32_t{5000});
    }
    SECTION("a folder that contains itself")
    {
        storeScalar(std::span(data), 16 + 8, std::uint32_t{0});
        storeScalar(std::span(data), 16 + 12, std::uint32_t{1});
    }
    SECTION("a folder with files that aren't there")
    {
        storeScalar(std::span(data), 16 + 8, std::uint32_t{1});
        storeScalar(std::span(data), 16 + 12, std::uint32_t{7});
    }
    REQUIRE(writeFile(path, data));
    CHECK_FALSE(RpfFormat{}.open(path));
}

TEST_CASE("GTA V archives in the tree: nested ones open like folders and can be changed")
{
    TempDir dir("gta5_rpf_6");
    const fs::path path = dir.path / "dlc.rpf";
    REQUIRE(writeFile(path, emptyRpf()));
    REQUIRE(openFresh(path)->change(std::vector<ArchiveChange>{put("x64/vehicles.rpf", emptyRpf()), put("setup2.xml", bytesOf("<a/>"))}));

    ContentRegistry content;
    content.addArchiveFormat(std::make_shared<RpfFormat>());
    const auto find = [](const Vfs& vfs, std::string_view where) {
        const VfsNode* node = &vfs.root();
        for (const auto part : where | std::views::split('/')) {
            node = node->child(std::string_view(part.begin(), part.end()));
            if (!node)
                break;
        }
        return node;
    };
    {
        Vfs vfs;
        vfs.mountDirectory(dir.path, content);
        const VfsNode* inner = find(vfs, "dlc.rpf/x64/vehicles.rpf");
        REQUIRE(inner);
        CHECK(inner->kind() == VfsNode::Kind::Archive);
        CHECK(inner->isNestedArchive());
        CHECK(inner->diskPath() == path);
        CHECK(Vfs::canChange(*inner));
        CHECK(Vfs::readWhole(*inner).value() == emptyRpf());
        REQUIRE(vfs.change(*inner, {put("cars/adder.txt", bytesOf("adder"))}));
        const VfsNode* folder = find(vfs, "dlc.rpf/x64");
        REQUIRE(vfs.change(*folder->parent(), {Vfs::renaming(*folder, "x64b")}));
    }
    Vfs vfs;
    vfs.mountDirectory(dir.path, content);
    const VfsNode* file = find(vfs, "dlc.rpf/x64b/vehicles.rpf/cars/adder.txt");
    REQUIRE(file);
    CHECK(vfs.read(*file).value() == bytesOf("adder"));
    CHECK(vfs.findByName("ADDER.TXT") == file);

    // The original of a file is found in the backup, through the archives around it.
    CHECK_FALSE(vfs.readBackup(*file, content));
    REQUIRE(ensureBackup(path, vfs.backupRoot()));
    REQUIRE(vfs.replace(*file, asBytes("changed")));
    CHECK(vfs.read(*file).value() == bytesOf("changed"));
    CHECK(vfs.readBackup(*file, content).value() == bytesOf("adder"));
}

TEST_CASE("GTA V archives: one that isn't an archive inside is told of with its place, and shown as a file")
{
    TempDir dir("gta5_rpf_8");
    const fs::path path = dir.path / "mods" / "dlc.rpf";
    REQUIRE(writeFile(path, emptyRpf()));
    REQUIRE(openFresh(path)->change(std::vector<ArchiveChange>{put("x64/lang/americandlc.rpf", bytesOf("<xml>of another pack</xml>"))}));
    REQUIRE(writeFile(dir.path / "launcher" / "Launcher.rpf", asBytes("nothing the game knows, but long enough to be a header")));

    ContentRegistry content;
    content.addArchiveFormat(std::make_shared<RpfFormat>());
    Vfs vfs;
    const MountReport report = vfs.mountDirectory(dir.path, content);
    CHECK(vfs.findByName("americandlc.rpf")->isFile());
    REQUIRE_FALSE(report.warnings.empty());
    CHECK(report.warnings.back().message == "'americandlc.rpf' isn't an archive (in mods/dlc.rpf/x64/lang)");
}

TEST_CASE("GTA V archives: only locked ones in the game's folder are the game's own")
{
    TempDir dir("gta5_rpf_7");
    REQUIRE(writeFile(dir.path / "GTA5.exe", asBytes("MZ")));
    const fs::path own = dir.path / "update" / "dlc.rpf";
    REQUIRE(writeFile(own, emptyRpf()));
    CHECK(openFresh(own)->changeWarning().empty()); // made by a mod tool: nothing to break
}

TEST_CASE("GTA V: the real game's archives", "[integration]")
{
    const char* folder = std::getenv("GTA5_DIR");
    if (!folder)
        SKIP("set GTA5_DIR to a GTA V install");
    GameRegistry games;
    // The vehicles' archive: locked with the game's cipher, and archives inside.
    const auto archive = openFresh(fs::path(folder) / "x64e.rpf");
    std::size_t inner = 0;
    for (std::size_t i = 0; i < archive->entries().size(); ++i) {
        auto nested = archive->openNested(i);
        REQUIRE(nested);
        inner += *nested ? 1 : 0;
    }
    CHECK(inner > 0);
    CHECK_FALSE(archive->changeWarning().empty()); // the game's own, and not in its mods folder
}
