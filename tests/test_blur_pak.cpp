// Builds synthetic Blur PAK files in memory and reads them back, so the
// format logic is tested without needing the game installed. When the
// BLUR_DIR environment variable points at an install, real archives are
// checked too.

#include "TestUtil.hpp"

#include "McpServer.hpp"
#include "PakArchive.hpp"
#include "viewer/core/Compression.hpp"
#include "viewer/core/ContentRegistry.hpp"
#include "viewer/core/RandomAccessFile.hpp"
#include "viewer/core/Vfs.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <map>

using namespace viewer;
using viewer::games::blur::PakArchive;

namespace {

/// How all files of an archive are stored: the low byte of its flags.
enum class Storage : std::uint16_t { Stored = 1, Zlib = 2, Chunked = 4 };

struct FileSpec {
    std::string name;
    ByteBuffer data;
};

constexpr std::array<std::uint8_t, 14> kKey{'V', 'X', 'o', '4', '0', 'j', '3', '@', '$', '%', '\\', '%', '`', 'x'};
constexpr std::uint32_t kAlign = 0x100;
constexpr std::uint32_t kChunk = 64; // small chunks so tests exercise several
constexpr std::uint32_t kPlain = 0xFFFFFFFF;
constexpr std::uint64_t kMarch2010 = 1'269'986'242'652'460; // microseconds since 1970

/// Bytes that don't get smaller when they are packed.
ByteBuffer noise(std::size_t size, std::uint32_t seed)
{
    ByteBuffer out(size);
    for (std::byte& b : out) {
        seed = seed * 1664525 + 1013904223;
        b = static_cast<std::byte>(seed >> 24);
    }
    return out;
}

ByteBuffer encode(ByteSpan data, Storage storage, int version)
{
    test::Writer w;
    if (storage == Storage::Stored)
        return ByteBuffer(data.begin(), data.end());
    if (storage == Storage::Zlib) {
        const auto z = test::deflate(data, true);
        if (version == 1)
            w.put<std::uint32_t>(static_cast<std::uint32_t>(z.size()));
        w.put(z);
        return w.bytes;
    }
    w.put<std::uint32_t>(kChunk);
    for (std::size_t pos = 0; pos < data.size(); pos += kChunk) {
        const ByteSpan piece = data.subspan(pos, std::min<std::size_t>(kChunk, data.size() - pos));
        auto z = test::deflate(piece, false);
        if (z.size() < kChunk) {
            w.put<std::uint32_t>(static_cast<std::uint32_t>(z.size()));
        } else {
            w.put<std::uint32_t>(kPlain);
            z.assign(piece.begin(), piece.end());
            z.resize(kChunk);
        }
        w.put(z);
    }
    return w.bytes;
}

ByteBuffer buildPak(const std::vector<FileSpec>& files, Storage storage, std::uint32_t stride, int version = 2,
                    std::uint64_t time = kMarch2010)
{
    // Name table: "" then "\dir" then each "\dir\name".
    test::Writer names;
    names.put("", true);
    const auto dirOffset = static_cast<std::uint32_t>(names.bytes.size());
    names.put("\\dir", true);
    std::vector<std::uint32_t> nameOffsets;
    for (const auto& f : files) {
        nameOffsets.push_back(static_cast<std::uint32_t>(names.bytes.size()));
        names.put("\\dir\\" + f.name, true);
    }
    for (std::size_t i = 0; i < names.bytes.size(); ++i)
        names.bytes[i] ^= std::byte{kKey[i % kKey.size()]};

    test::Writer pak;
    pak.put("2KAP");
    pak.put<std::uint32_t>(static_cast<std::uint32_t>(version));
    pak.put<std::uint32_t>(kAlign);
    pak.put<std::uint32_t>(version == 1 ? 0x28 : 0x20);
    pak.padTo(0x40);
    pak.patch<std::uint16_t>(version == 1 ? 0x24 : 0x10, static_cast<std::uint16_t>(storage));
    pak.patch<std::uint32_t>(0x38, static_cast<std::uint32_t>(names.bytes.size()));
    pak.bytes.resize(0x3C);
    pak.put(names.bytes);
    pak.padTo(kAlign);

    const auto count = static_cast<std::uint32_t>(files.size() + 1); // + directory record
    const std::uint64_t tableOffset = pak.bytes.size();
    std::vector<ByteBuffer> blobs;
    for (const auto& f : files)
        blobs.push_back(encode(f.data, storage, version));

    // Data offsets (in alignment units) after the table.
    std::uint64_t cursor = (tableOffset + 8 + std::uint64_t{count} * stride + kAlign - 1) / kAlign * kAlign;
    std::vector<std::uint64_t> offsets;
    for (const auto& b : blobs) {
        offsets.push_back(cursor / kAlign);
        cursor = (cursor + b.size() + kAlign - 1) / kAlign * kAlign;
    }

    pak.put<std::uint32_t>(count);
    pak.put<std::uint32_t>(count * stride);
    auto entry = [&](std::uint32_t nameOff, std::uint32_t size, std::int64_t offset, std::uint32_t stored) {
        const std::size_t start = pak.bytes.size();
        pak.put<std::uint32_t>(nameOff * 2654435761u); // fake name hash (the reader doesn't check it)
        pak.put<std::uint32_t>(nameOff);
        pak.put<std::uint32_t>(dirOffset);
        pak.put<std::uint32_t>(size);
        pak.put<std::uint64_t>(time);
        pak.put<std::int64_t>(offset);
        if (version >= 2) {
            pak.put<std::uint32_t>(0xDEADBEEF);
            pak.put<std::uint32_t>(stored);
        }
        while (pak.bytes.size() < start + stride)
            pak.bytes.push_back(std::byte{0});
    };
    entry(dirOffset, 0, -1, 0);
    for (std::size_t i = 0; i < files.size(); ++i)
        entry(nameOffsets[i], static_cast<std::uint32_t>(files[i].data.size()), static_cast<std::int64_t>(offsets[i]),
              static_cast<std::uint32_t>(blobs[i].size()));

    for (std::size_t i = 0; i < blobs.size(); ++i) {
        pak.bytes.resize(offsets[i] * kAlign);
        pak.put(blobs[i]);
    }
    pak.padTo(kAlign);
    return pak.bytes;
}

std::vector<FileSpec> sampleFiles()
{
    return {
        {"engine.baf", test::sampleData(300, 1)},
        {"notes.txt", test::sampleData(5000, 2)},
        {"car.model", test::sampleData(1000, 3)},
        {"noise.texture", noise(3 * kChunk + 4, 4)},
    };
}

std::string property(const PropertyList& props, std::string_view name)
{
    for (const auto& p : props)
        if (p.name == name)
            return p.value;
    return {};
}

std::string hex32(std::uint32_t v)
{
    return std::format("0x{:08X}", v);
}

void checkArchive(const ByteBuffer& bytes, const std::vector<FileSpec>& files, const std::string& name)
{
    test::TempFile file(name, bytes);
    auto pak = PakArchive::open(file.path);
    REQUIRE(pak);
    const auto entries = (*pak)->entries();
    REQUIRE(entries.size() == files.size()); // directory record skipped
    for (std::size_t i = 0; i < files.size(); ++i) {
        INFO(files[i].name);
        CHECK(entries[i].path == "dir/" + files[i].name);
        CHECK(entries[i].size == files[i].data.size());
        CHECK(entries[i].modified.has_value());
        auto data = (*pak)->read(i);
        REQUIRE(data);
        CHECK(*data == files[i].data);
    }
}

} // namespace

TEST_CASE("Blur PAK v2: plain, zlib and chunked archives")
{
    const auto files = sampleFiles();
    for (const Storage storage : {Storage::Stored, Storage::Zlib, Storage::Chunked})
        for (const std::uint32_t stride : {40u, 64u})
            DYNAMIC_SECTION("flags " << static_cast<int>(storage) << ", stride " << stride)
            {
                checkArchive(buildPak(files, storage, stride), files, "v2.pak");
            }
}

TEST_CASE("Blur PAK v1 (size-prefixed zlib)")
{
    std::vector<FileSpec> files{{"shader.fxb", test::sampleData(4000, 9)}};
    checkArchive(buildPak(files, Storage::Zlib, 32, 1), files, "v1.pak");
}

TEST_CASE("The dates in a Blur PAK")
{
    using namespace std::chrono;
    const auto day = [](const ArchiveEntry& entry) { return year_month_day(floor<days>(entry.modified.value())); };
    // As the game writes them, and as older versions of 26Viewer wrote them when they replaced a file.
    for (const std::uint64_t time : {kMarch2010, std::uint64_t{129'144'160'000'000'000}}) {
        test::TempFile file("dates.pak", buildPak(sampleFiles(), Storage::Chunked, 40, 2, time));
        CHECK(day(PakArchive::open(file.path).value()->entries()[0]).year() == 2010y);
        CHECK(day(PakArchive::open(file.path).value()->entries()[0]).month() == March);
        REQUIRE(PakArchive::open(file.path).value()->replace(1, test::sampleData(50, 1)));
        const auto now = system_clock::now();
        const auto changed = PakArchive::open(file.path).value()->entries()[1].modified.value();
        CHECK((changed <= now && now - changed < 1min));
    }
}

TEST_CASE("Replacing entries keeps names, encodings and the other files intact")
{
    for (const Storage storage : {Storage::Stored, Storage::Zlib, Storage::Chunked}) {
        for (const std::uint32_t stride : {40u, 64u}) {
            DYNAMIC_SECTION("flags " << static_cast<int>(storage) << ", stride " << stride)
            {
                auto files = sampleFiles();
                test::TempFile file("replace.pak", buildPak(files, storage, stride));
                for (std::size_t i = 0; i < files.size(); ++i) {
                    files[i].data = i == 3 ? noise(150'000, 5) : test::sampleData(200 + 700 * i, static_cast<unsigned>(50 + i));
                    REQUIRE(PakArchive::open(file.path).value()->replace(i, files[i].data));
                }

                auto pak = PakArchive::open(file.path);
                REQUIRE(pak);
                REQUIRE((*pak)->entries().size() == files.size());
                for (std::size_t i = 0; i < files.size(); ++i) {
                    INFO(files[i].name);
                    CHECK((*pak)->entries()[i].path == "dir/" + files[i].name);
                    auto data = (*pak)->read(i);
                    REQUIRE(data);
                    CHECK(*data == files[i].data);
                    for (const std::size_t count : {std::size_t{100}, std::size_t{70'000}}) { // (more than a chunk)
                        const auto start = (*pak)->readStart(i, count);
                        REQUIRE(start);
                        CHECK(std::ranges::equal(*start, ByteSpan(*data).first(std::min(count, data->size()))));
                    }
                }
            }
        }
    }
}

TEST_CASE("No chunk is larger than the game's buffer for it")
{
    test::TempFile file("chunks.pak", buildPak(sampleFiles(), Storage::Chunked, 40));
    // The game reads every packed chunk into 64 KiB of memory. Noise only grows when it is packed.
    for (const std::size_t size : {std::size_t{65536}, std::size_t{65535}, std::size_t{65520}, std::size_t{200'003}}) {
        INFO(size);
        const auto data = noise(size, 6);
        REQUIRE(PakArchive::open(file.path).value()->replace(0, data));
        auto pak = PakArchive::open(file.path).value();
        CHECK(pak->read(0).value() == data);

        const auto place = std::stoull(property(pak->describeEntry(0), "Data offset"), nullptr, 16);
        const auto stored = pak->entries()[0].packedSize;
        const ByteBuffer raw = readFile(file.path).value();
        CHECK(loadScalar<std::uint32_t>(raw, place) == 0x10000);
        std::uint64_t at = 4;
        while (at < stored) {
            const auto packed = loadScalar<std::uint32_t>(raw, place + at);
            const std::uint32_t length = packed == kPlain ? 0x10000 : packed;
            CHECK(length <= 0x10000);
            at += 4 + std::uint64_t{length};
        }
        CHECK(at == stored);
    }
}

TEST_CASE("One file of a changed archive is restored from the archive's backup")
{
    namespace fs = std::filesystem;
    const fs::path game = test::tempPath("restore_one");
    std::error_code ec;
    fs::remove_all(game, ec);
    const fs::path archive = game / "cache" / "data.pak";
    auto files = sampleFiles();
    REQUIRE(writeFile(archive, buildPak(files, Storage::Chunked, 40)));

    ContentRegistry content;
    content.addArchiveFormat(std::make_shared<viewer::games::blur::PakFormat>());
    // The archive's files in the order of `files` (the tree sorts them by name).
    const auto mounted = [&](Vfs& vfs) -> std::vector<const VfsNode*> {
        vfs.mountDirectory(game, content);
        const auto all = Vfs::collectFiles(vfs.root());
        std::vector<const VfsNode*> out;
        for (const FileSpec& f : files)
            if (const auto it = std::ranges::find_if(all, [&](const VfsNode* n) { return n->name() == f.name; });
                it != all.end())
                out.push_back(*it);
        CHECK(all.size() == files.size()); // the backup folder isn't mounted
        return out;
    };

    // Back up into "<game>/backup/cache/data.pak", then change two files.
    {
        Vfs vfs;
        const auto nodes = mounted(vfs);
        REQUIRE(nodes.size() == files.size());
        REQUIRE(ensureBackup(archive, vfs.backupRoot()) == game / "backup" / "cache" / "data.pak");
        REQUIRE(vfs.replace(*nodes[0], test::sampleData(300, 5)));
    }
    {
        Vfs vfs;
        const auto nodes = mounted(vfs);
        REQUIRE(nodes.size() == files.size());
        REQUIRE(vfs.replace(*nodes[1], test::sampleData(900, 6)));
    }
    // Put back only the second one, as it is in the backup.
    {
        Vfs vfs;
        const auto nodes = mounted(vfs);
        auto original = vfs.readBackup(*nodes[1], content);
        REQUIRE(original);
        CHECK(*original == files[1].data);
        REQUIRE(vfs.replace(*nodes[1], *original));
    }
    Vfs vfs;
    const auto nodes = mounted(vfs);
    CHECK(vfs.read(*nodes[1]).value() == files[1].data);  // restored
    CHECK(vfs.read(*nodes[0]).value() == test::sampleData(300, 5)); // keeps its change
    fs::remove_all(game, ec);
}

TEST_CASE("MCP server: an archive is backed up by its own path or by a file in it")
{
    namespace fs = std::filesystem;
    const fs::path game = test::tempPath("backup_archive");
    for (const char* path : {"cache/data.pak", "data.pak", "data.pak/dir", "cache/data.pak/dir/notes.txt"}) {
        INFO(path);
        std::error_code ec;
        fs::remove_all(game, ec);
        const ByteBuffer pak = buildPak(sampleFiles(), Storage::Chunked, 40);
        REQUIRE(writeFile(game / "cache" / "data.pak", pak));
        {
            mcp::Server server({game, true, "1"});
            const auto answer = server.handle(std::format(
                R"({{"jsonrpc":"2.0","id":1,"method":"tools/call","params":{{"name":"backup","arguments":{{"path":"{}"}}}}}})",
                path));
            REQUIRE(answer);
            INFO(*answer);
            CHECK(answer->find("backed up to") != std::string::npos);
        }
        CHECK(readFile(game / "backup" / "cache" / "data.pak").value() == pak);
        fs::remove_all(game, ec);
    }
}

namespace {

using Change = ArchiveChange;
using Kind = ArchiveChange::Kind;

/// What is in an archive now, checked the way the game goes through it: the table sorted by hash, every folder with its own entry.
std::map<std::string, ByteBuffer> contentsOf(const std::filesystem::path& file)
{
    const auto pak = PakArchive::open(file).value();
    std::map<std::string, ByteBuffer> files;
    for (std::size_t i = 0; i < pak->entries().size(); ++i)
        CHECK(files.emplace(pak->entries()[i].path, pak->read(i).value()).second);

    const ByteBuffer raw = readFile(file).value();
    const auto namesSize = loadScalar<std::uint32_t>(raw, 0x38) != 0 ? loadScalar<std::uint32_t>(raw, 0x38) : loadScalar<std::uint32_t>(raw, kAlign);
    const std::size_t names = loadScalar<std::uint32_t>(raw, 0x38) != 0 ? 0x3C : kAlign + 4;
    const std::size_t table = (names + namesSize + kAlign - 1) / kAlign * kAlign;
    const auto count = loadScalar<std::uint32_t>(raw, table);
    const std::uint32_t stride = loadScalar<std::uint32_t>(raw, table + 4) / count;
    const auto nameOf = [&](std::size_t record) {
        std::string name;
        for (std::size_t at = loadScalar<std::uint32_t>(raw, table + 8 + record + 4);; ++at) {
            const char c = static_cast<char>(std::to_integer<std::uint8_t>(raw[names + at]) ^ kKey[at % kKey.size()]);
            if (c == 0)
                return name;
            name += c;
        }
    };
    std::uint32_t before = 0;
    std::size_t found = 0;
    for (std::uint32_t i = 0; i < count; ++i) {
        const std::size_t record = std::size_t{i} * stride;
        const std::string name = nameOf(record);
        INFO(name);
        const auto hash = loadScalar<std::uint32_t>(raw, table + 8 + record);
        CHECK(hash == PakArchive::nameHash(name));
        CHECK((i == 0 || hash > before));
        before = hash;
        const auto around = loadScalar<std::uint32_t>(raw, table + 8 + record + 8);
        if (name == "\\")
            CHECK(around == 0xFFFFFFFF);
        else
            CHECK(nameOf(around) == (name.rfind('\\') == 0 ? "\\" : name.substr(0, name.rfind('\\'))));
        found += loadScalar<std::int64_t>(raw, table + 8 + record + 24) != -1;
    }
    CHECK(found == files.size());
    return files;
}

} // namespace

TEST_CASE("Files come and go in a Blur PAK")
{
    for (const Storage storage : {Storage::Stored, Storage::Zlib, Storage::Chunked}) {
        for (const std::uint32_t stride : {40u, 64u}) {
            DYNAMIC_SECTION("flags " << static_cast<int>(storage) << ", stride " << stride)
            {
                const auto files = sampleFiles();
                test::TempFile file("change.pak", buildPak(files, storage, stride));
                REQUIRE(PakArchive::open(file.path).value()->canChange());
                std::vector<Change> changes;
                changes.push_back({Kind::Write, "Dir/New.txt", {}, test::sampleData(700, 21)});
                changes.push_back({Kind::Write, "songs/deep/Cover One.jpg", {}, noise(9000, 22)});
                changes.push_back({Kind::Write, "dir/engine.baf", {}, test::sampleData(40, 23)});
                changes.push_back({Kind::Write, "dir/nothing.txt", {}, {}});
                changes.push_back({Kind::Remove, "dir/notes.txt", {}, {}});
                changes.push_back({Kind::Rename, "dir/car.model", "Truck.model", {}});
                changes.push_back({Kind::AddFolder, "dir/empty", {}, {}});
                REQUIRE(PakArchive::open(file.path).value()->change(changes));

                const std::map<std::string, ByteBuffer> expected{
                    {"dir/new.txt", test::sampleData(700, 21)}, {"songs/deep/cover one.jpg", noise(9000, 22)},
                    {"dir/engine.baf", test::sampleData(40, 23)}, {"dir/nothing.txt", {}},
                    {"dir/truck.model", files[2].data},          {"dir/noise.texture", files[3].data}};
                CHECK((contentsOf(file.path) == expected));
                {
                    const auto pak = PakArchive::open(file.path).value();
                    REQUIRE(pak->emptyFolders().size() == 1);
                    CHECK(pak->emptyFolders()[0] == "dir/empty");
                    CHECK(pak->wastedBytes() > 0); // notes.txt and the old engine.baf
                    const auto before = std::filesystem::file_size(file.path);
                    const auto wasted = pak->wastedBytes();
                    REQUIRE(pak->compact());
                    CHECK(std::filesystem::file_size(file.path) == before - wasted);
                }
                CHECK((contentsOf(file.path) == expected));
                CHECK(PakArchive::open(file.path).value()->wastedBytes() == 0);

                // Whole folders.
                REQUIRE(PakArchive::open(file.path).value()->change(std::vector<Change>{{Kind::Rename, "songs", "music", {}}, {Kind::Remove, "dir", {}, {}}}));
                CHECK((contentsOf(file.path) == std::map<std::string, ByteBuffer>{{"music/deep/cover one.jpg", noise(9000, 22)}}));
                CHECK(PakArchive::open(file.path).value()->emptyFolders().empty());
            }
        }
    }
}

TEST_CASE("A Blur PAK takes more files than its table has room for")
{
    const auto files = sampleFiles();
    test::TempFile file("grow.pak", buildPak(files, Storage::Chunked, 40));
    std::map<std::string, ByteBuffer> expected;
    for (const FileSpec& f : files)
        expected.emplace("dir/" + f.name, f.data);
    std::vector<Change> changes;
    for (unsigned i = 0; i < 300; ++i) {
        const std::string path = std::format("more/a folder with a long name {}/file number {}.bin", i % 7, i);
        changes.push_back({Kind::Write, path, {}, test::sampleData(100 + i, i)});
        expected.emplace(path, test::sampleData(100 + i, i));
    }
    REQUIRE(PakArchive::open(file.path).value()->change(changes)); // the four files lay where the table is now
    CHECK((contentsOf(file.path) == expected));
}

TEST_CASE("A Blur PAK is changed as a whole or not at all, and without growing each time")
{
    const auto files = sampleFiles();
    const ByteBuffer original = buildPak(files, Storage::Stored, 40);
    test::TempFile file("whole.pak", original);
    const auto refused = [&](std::vector<Change> changes) {
        changes.insert(changes.begin(), Change{Kind::Write, "dir/new.txt", {}, noise(5000, 1)});
        const auto done = PakArchive::open(file.path).value()->change(changes);
        CHECK((readFile(file.path).value() == original));
        return done ? std::string("it was done") : done.error().message;
    };
    CHECK(refused({{Kind::Remove, "dir/none.txt", {}, {}}}) == "'dir/none.txt' isn't in this archive");
    CHECK(refused({{Kind::Rename, "dir/notes.txt", "ENGINE.baf", {}}}) == "'ENGINE.baf' is there already");
    CHECK(refused({{Kind::Rename, "dir/notes.txt", "a/b", {}}}) == "'a/b' can't be a file name");
    CHECK(refused({{Kind::Write, "dir/notes.txt/a.txt", {}, {}}}) == "dir/notes.txt is a file, not a folder");
    CHECK(refused({{Kind::Write, "dir", {}, {}}}) == "'dir' is there already");
    CHECK(refused({{Kind::Write, "dir/caf\xC3\xA9.txt", {}, {}}}).contains("plain letters"));

    // New contents of the same size take turns between two places.
    std::uintmax_t size = 0;
    for (unsigned i = 0; i < 6; ++i) {
        REQUIRE(PakArchive::open(file.path).value()->replace(1, noise(5000, i)));
        CHECK((PakArchive::open(file.path).value()->read(1).value() == noise(5000, i)));
        if (i == 1)
            size = std::filesystem::file_size(file.path);
    }
    CHECK(std::filesystem::file_size(file.path) == size);
}

TEST_CASE("A large file in a Blur PAK is changed only where it is different")
{
    const auto files = sampleFiles();
    for (const Storage storage : {Storage::Stored, Storage::Chunked})
        DYNAMIC_SECTION("flags " << static_cast<int>(storage))
        {
            test::TempFile file("patch.pak", buildPak(files, storage, 40));
            const auto indexOf = [&](const PakArchive& pak, std::string_view path) {
                return static_cast<std::size_t>(std::ranges::find(pak.entries(), path, &ArchiveEntry::path) - pak.entries().begin());
            };
            // A bank of 200 KB at the end of the archive.
            const ByteBuffer large = noise(200'000, 7);
            for (const ByteBuffer& contents : {noise(10, 7), large}) // (the first time the table gets longer, and what lay there moves)
                REQUIRE(PakArchive::open(file.path).value()->change(std::vector<Change>{{Kind::Write, "music.baf", {}, contents}}));
            auto expected = contentsOf(file.path);
            const auto before = PakArchive::open(file.path).value();
            const std::size_t bank = indexOf(*before, "music.baf");
            const std::string lay = before->describeEntry(bank).at(1).value;

            // Longer, with another beginning and something in the middle.
            const auto patchTo = [&](FilePatch patch) {
                Change change{Kind::Patch, "music.baf", {}, {}};
                change.patch = std::move(patch);
                expected["music.baf"] = change.patch.appliedTo(expected.at("music.baf"));
                const auto done = PakArchive::open(file.path).value()->change(std::vector<Change>{std::move(change)});
                INFO((done ? std::string() : done.error().message));
                REQUIRE(done);
                CHECK((contentsOf(file.path) == expected));
                const auto now = PakArchive::open(file.path).value();
                const std::size_t index = indexOf(*now, "music.baf");
                CHECK(now->describeEntry(index).at(3).value == std::format("0x{:08X}", PakArchive::contentHash(expected.at("music.baf"))));
                return now->describeEntry(index).at(1).value;
            };
            const bool stays = storage == Storage::Stored;
            for (FilePatch patch : {FilePatch{260'000, {{0, noise(100, 1)}, {70'000, noise(10, 2)}, {199'990, noise(50, 3)}, {250'000, noise(9'000, 4)}}},
                                    FilePatch{150'001, {{3, noise(5, 5)}}},      // shorter
                                    FilePatch{180'000, {}}}) {                   // and where there was something before, there are zeros now
                const std::string place = patchTo(std::move(patch));
                CHECK((!stays || place == lay));
            }

            // Something else lies behind it: then all of it goes to where there is room.
            REQUIRE(PakArchive::open(file.path).value()->change(std::vector<Change>{{Kind::Write, "next.txt", {}, noise(3'000, 6)}}));
            expected = contentsOf(file.path);
            CHECK(patchTo({400'000, {{390'000, noise(10'000, 8)}}}) != lay);

            // What isn't there can't be patched.
            Change none{Kind::Patch, "none.baf", {}, {}};
            CHECK_FALSE(PakArchive::open(file.path).value()->change(std::vector<Change>{std::move(none)}));
        }
}

TEST_CASE("A Blur PAK that has changed since it was opened isn't written to")
{
    // Two that have it open, the way the app had it for a moment right after a change: the second one knows nothing of what the first has done.
    const auto files = sampleFiles();
    test::TempFile file("stale.pak", buildPak(files, Storage::Stored, 40));
    REQUIRE(PakArchive::open(file.path).value()->replace(3, noise(9000, 1)));
    REQUIRE(PakArchive::open(file.path).value()->replace(3, noise(100, 1))); // a gap is left
    const auto first = PakArchive::open(file.path).value(), second = PakArchive::open(file.path).value();
    const ByteBuffer one = noise(5000, 2), other = noise(5000, 3);
    REQUIRE(first->replace(1, one));
    const ByteBuffer after = readFile(file.path).value();
    const auto late = second->replace(2, other); // it would take the same gap, and the first change would be gone
    CHECK((PakArchive::open(file.path).value()->read(1).value() == one));
    REQUIRE_FALSE(late);
    CHECK(late.error().message.contains("has changed on the disk"));
    CHECK_FALSE(second->change(std::vector<Change>{{Kind::Remove, "dir/notes.txt", {}, {}}}));
    CHECK_FALSE(second->compact());
    CHECK_FALSE(first->replace(1, other)); // its own change isn't in there either
    CHECK((readFile(file.path).value() == after));

    // Opened anew it works, and both changes are there.
    REQUIRE(PakArchive::open(file.path).value()->replace(2, other));
    const auto now = PakArchive::open(file.path).value();
    CHECK((now->read(1).value() == one));
    CHECK((now->read(2).value() == other));
}

TEST_CASE("Blur name and content hashes")
{
    // Values taken from the shipped lut_rampak.pak.
    CHECK(PakArchive::nameHash("\\models\\objects\\shared\\construction") == 0x00D10931u);
    CHECK(PakArchive::nameHash("\\Models/Objects/Shared/Construction") == 0x00D10931u);
    CHECK(PakArchive::nameHash("\\ui") == 0x033EA576u);

    CHECK(PakArchive::contentHash({}) == 0u);
    const auto small = test::sampleData(1000, 1);
    CHECK(PakArchive::contentHash(small) == (compression::crc32(small) ^ 0xFFFFFFFFu));
    // Larger data: one ~CRC-32 per 32 KiB block, added together.
    const auto large = test::sampleData(80000, 2);
    const ByteSpan l(large);
    const std::uint32_t expected = (compression::crc32(l.subspan(0, 32768)) ^ 0xFFFFFFFFu)
                                   + (compression::crc32(l.subspan(32768, 32768)) ^ 0xFFFFFFFFu)
                                   + (compression::crc32(l.subspan(65536)) ^ 0xFFFFFFFFu);
    CHECK(PakArchive::contentHash(large) == expected);
}

TEST_CASE("Replacing writes Blur's content hash, also for files over 32 KiB")
{
    auto files = sampleFiles();
    test::TempFile file("replace_hash.pak", buildPak(files, Storage::Chunked, 40));
    const auto replacement = test::sampleData(100000, 77);
    std::string nameHashBefore;
    {
        auto pak = PakArchive::open(file.path);
        REQUIRE(pak);
        nameHashBefore = property((*pak)->describeEntry(2), "Name hash");
        auto report = (*pak)->replace(2, replacement);
        REQUIRE(report);
        CHECK(report->warnings.empty());
    }
    auto pak = PakArchive::open(file.path);
    REQUIRE(pak);
    CHECK((*pak)->read(2).value() == replacement);
    CHECK(property((*pak)->describeEntry(2), "Hash") == hex32(PakArchive::contentHash(replacement)));
    CHECK(property((*pak)->describeEntry(2), "Name hash") == nameHashBefore); // name unchanged
}

TEST_CASE("Replacing in a v1 archive")
{
    std::vector<FileSpec> files{{"a.fxb", test::sampleData(4000, 9)}, {"b.fxb", test::sampleData(100, 10)}};
    test::TempFile file("replace_v1.pak", buildPak(files, Storage::Zlib, 32, 1));
    {
        auto pak = PakArchive::open(file.path);
        REQUIRE(pak);
        REQUIRE((*pak)->replace(0, test::sampleData(9000, 11)));
    }
    auto pak = PakArchive::open(file.path);
    REQUIRE(pak);
    CHECK((*pak)->read(0).value() == test::sampleData(9000, 11));
    CHECK((*pak)->read(1).value() == files[1].data);
}

TEST_CASE("Corrupt PAK files are rejected with an error")
{
    auto bytes = buildPak(sampleFiles(), Storage::Chunked, 40);
    SECTION("an unknown way of storing files")
    {
        bytes[0x10] = std::byte{8};
        test::TempFile file("unknown_flags.pak", bytes);
        CHECK_FALSE(PakArchive::open(file.path));
    }
    SECTION("bad magic")
    {
        bytes[0] = std::byte{'X'};
        test::TempFile file("bad_magic.pak", bytes);
        CHECK_FALSE(PakArchive::open(file.path));
    }
    SECTION("truncated file")
    {
        bytes.resize(0x30);
        test::TempFile file("truncated.pak", bytes);
        CHECK_FALSE(PakArchive::open(file.path));
    }
}

TEST_CASE("Files are added to a real Blur archive (set BLUR_DIR to enable)")
{
    const char* dir = std::getenv("BLUR_DIR");
    if (!dir) {
        SUCCEED("BLUR_DIR not set; skipping");
        return;
    }
    test::TempFile file("real.pak", readFile(std::filesystem::path(dir) / "cache" / "boot.pak").value());
    std::map<std::string, std::uint32_t> before;
    const auto hashes = [&] {
        std::map<std::string, std::uint32_t> all;
        const auto pak = PakArchive::open(file.path).value();
        for (std::size_t i = 0; i < pak->entries().size(); ++i)
            all.emplace(pak->entries()[i].path, PakArchive::contentHash(pak->read(i).value()));
        return all;
    };
    before = hashes();
    std::vector<Change> changes;
    for (unsigned i = 0; i < 40; ++i) { // more than its table has room for
        const std::string path = std::format("songs/number {}.txt", i);
        changes.push_back({Kind::Write, path, {}, test::sampleData(3000, i)});
        before.emplace(path, PakArchive::contentHash(test::sampleData(3000, i)));
    }
    REQUIRE(PakArchive::open(file.path).value()->change(changes));
    CHECK(hashes() == before);
    CHECK(PakArchive::open(file.path).value()->emptyFolders().empty()); // the game has folders with nothing in them there
    REQUIRE(PakArchive::open(file.path).value()->compact());
    CHECK(hashes() == before);
    CHECK(PakArchive::open(file.path).value()->wastedBytes() == 0);
}

TEST_CASE("Real Blur archives (set BLUR_DIR to enable)")
{
    const char* dir = std::getenv("BLUR_DIR");
    if (!dir) {
        SUCCEED("BLUR_DIR not set; skipping");
        return;
    }
    auto pak = PakArchive::open(std::filesystem::path(dir) / "cache" / "gamedata_boot.pak");
    REQUIRE(pak);
    CHECK((*pak)->entries().size() == 48);
    for (std::size_t i = 0; i < (*pak)->entries().size(); ++i) {
        const auto& entry = (*pak)->entries()[i];
        INFO(entry.path);
        auto data = (*pak)->read(i);
        REQUIRE(data);
        CHECK(data->size() == entry.size);
        const auto props = (*pak)->describeEntry(i);
        CHECK(property(props, "Hash") == hex32(PakArchive::contentHash(*data)));
        CHECK(property(props, "Name hash") == hex32(PakArchive::nameHash("\\" + entry.path)));
    }
}
