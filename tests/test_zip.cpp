// .zip files, for the formats that are one under a name of their own.

#include "TestUtil.hpp"

#include "viewer/core/Zip.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <random>

using namespace viewer;

namespace {

Result<ZipFile> openZip(ByteBuffer file)
{
    return ZipFile::open(memorySource(std::move(file)));
}

/// Where in a .zip something that starts with these letters is ("PK\1\2": the first entry of its list).
std::size_t placeOf(const ByteBuffer& file, std::string_view letters)
{
    const std::string_view all(reinterpret_cast<const char*>(file.data()), file.size());
    return all.find(letters);
}

const ByteBuffer kText = test::sampleData(5000);
constexpr std::string_view kListEntry("PK\x01\x02", 4);

} // namespace

TEST_CASE("Zip files: what is in them, and reading it")
{
    const ByteBuffer file = test::zipFile({{"car.json", kText},
                                           {"body/", {}, false}, // a folder
                                           {"body/Mein Auto \xC3\xBC.glb", test::sampleData(300, 2), false},
                                           {"../outside.txt", kText},
                                           {"C:/windows.txt", kText},
                                           {"sounds\\engine.wav", {}, false}},
                                          "a comment at the end");
    CHECK(looksLikeZip(file));
    CHECK_FALSE(looksLikeZip(kText));
    const auto zip = openZip(file);
    REQUIRE(zip);
    REQUIRE(zip->entries().size() == 3); // no folder, nothing that leads out of the archive
    const ZipFile::Entry& car = zip->entries()[0];
    CHECK(car.path == "car.json");
    CHECK(car.size == kText.size());
    CHECK(car.packedSize < kText.size());
    CHECK(ZipFile::methodName(car) == "deflate");
    REQUIRE(car.modified);
    const auto day = std::chrono::floor<std::chrono::days>(*car.modified);
    CHECK(std::abs((day - std::chrono::sys_days(std::chrono::year(2026) / 1 / 1)).count()) <= 1); // (the PC's own time)
    CHECK(zip->read(car) == kText);

    const ZipFile::Entry* body = zip->find("BODY\\mein auto \xC3\xBC.GLB");
    REQUIRE(body);
    CHECK(ZipFile::methodName(*body) == "stored");
    CHECK(zip->read(*body) == test::sampleData(300, 2));
    CHECK(zip->dataOffset(*body).value() + 300 < file.size());
    CHECK(zip->entries()[2].path == "sounds/engine.wav");
    CHECK(zip->read(zip->entries()[2])->empty());
    CHECK(zip->find("body") == nullptr);

    CHECK(openZip(test::zipFile({}))->entries().empty());
}

TEST_CASE("Zip files: damage is told of, and nothing is read past the end")
{
    const ByteBuffer file = test::zipFile({{"a.txt", kText}});
    const std::size_t entry = placeOf(file, kListEntry);
    const auto readChanged = [&](std::size_t offset, auto value) {
        test::Writer changed(file);
        changed.patch(entry + offset, value);
        const auto zip = openZip(changed.bytes);
        REQUIRE(zip);
        const auto data = zip->read(zip->entries().at(0));
        return data ? std::string() : data.error().message;
    };
    CHECK(readChanged(16, std::uint32_t{0x12345678}).contains("checksum"));
    CHECK(readChanged(8, std::uint16_t{0x0801}).contains("password"));
    CHECK(readChanged(10, std::uint16_t{12}).contains("method 12"));
    CHECK(readChanged(24, std::uint32_t{0xFFFFFFF0}).contains("can't be")); // would ask for 4 GB
    CHECK(readChanged(42, std::uint32_t{7}).contains("isn't where"));
    CHECK_FALSE(readChanged(42, std::uint32_t{0x7FFFFFFF}).empty());

    for (std::size_t size = 0; size < file.size(); ++size) {
        const auto zip = openZip(ByteBuffer(file.begin(), file.begin() + static_cast<std::ptrdiff_t>(size)));
        CHECK_FALSE(zip); // the list of files is at the end
    }
    for (std::size_t at = placeOf(file, kListEntry); at < file.size(); ++at) {
        ByteBuffer damaged = file;
        damaged[at] ^= std::byte{0xFF};
        if (const auto zip = openZip(damaged))
            for (const ZipFile::Entry& e : zip->entries())
                (void)zip->read(e); // whatever comes of it
    }
}

namespace {

/// Something that can't be packed any smaller, like a picture.
ByteBuffer noise(std::size_t size)
{
    std::mt19937 rng(7);
    ByteBuffer bytes(size);
    std::ranges::generate(bytes, [&] { return static_cast<std::byte>(rng()); });
    return bytes;
}

ArchiveChange put(std::string path, ByteBuffer data)
{
    return {.kind = ArchiveChange::Kind::Write, .path = std::move(path), .name = {}, .data = std::move(data)};
}
ArchiveChange folder(std::string path)
{
    return {.kind = ArchiveChange::Kind::AddFolder, .path = std::move(path), .name = {}, .data = {}};
}
ArchiveChange removal(std::string path)
{
    return {.kind = ArchiveChange::Kind::Remove, .path = std::move(path), .name = {}, .data = {}};
}
ArchiveChange renaming(std::string path, std::string name)
{
    return {.kind = ArchiveChange::Kind::Rename, .path = std::move(path), .name = std::move(name), .data = {}};
}

/// The .zip with these changes, opened again; its bytes go to `written`.
ZipFile changedZip(const ZipFile& zip, const std::vector<ArchiveChange>& changes, ByteBuffer* written = nullptr)
{
    auto bytes = zip.changed(changes);
    REQUIRE(bytes);
    if (written)
        *written = *bytes;
    auto again = openZip(std::move(*bytes));
    REQUIRE(again);
    return std::move(*again);
}

std::string problemOf(const ZipFile& zip, const ArchiveChange& change)
{
    const auto bytes = zip.changed(std::span(&change, 1));
    return bytes ? std::string() : bytes.error().message;
}

std::vector<std::string> pathsOf(const ZipFile& zip)
{
    std::vector<std::string> paths;
    for (const ZipFile::Entry& e : zip.entries())
        paths.push_back(e.path);
    return paths;
}

} // namespace

TEST_CASE("Zip files: changing what is in them")
{
    const ByteBuffer glb = test::sampleData(300, 2), first = test::zipFile({{"car.json", kText},
                                                                            {"body/", {}, false},
                                                                            {"body/my car.glb", glb, false},
                                                                            {"../outside.txt", kText},
                                                                            {"sounds\\engine.wav", kText}},
                                                                           "from another program");
    const auto zip = openZip(first);
    REQUIRE(zip);
    CHECK(zip->emptyFolders().empty());

    // Nothing to do: the same files, packed as they were.
    const ZipFile same = changedZip(*zip, {});
    CHECK(pathsOf(same) == std::vector<std::string>{"car.json", "body/my car.glb", "sounds/engine.wav"});
    CHECK(same.entries()[0].packedSize == zip->entries()[0].packedSize);
    CHECK(same.entries()[0].modified == zip->entries()[0].modified);

    // New contents, in any letter case; the others stay in their places.
    ByteBuffer written;
    const ByteBuffer longer = test::sampleData(9000, 5);
    const ZipFile edited = changedZip(*zip, {put("CAR.json", longer)}, &written);
    CHECK(pathsOf(edited) == pathsOf(*zip));
    CHECK(edited.read(edited.entries()[0]) == longer);
    CHECK(edited.entries()[0].modified != zip->entries()[0].modified);
    CHECK(edited.read(edited.entries()[1]) == glb);
    CHECK(ZipFile::methodName(edited.entries()[1]) == "stored");
    const std::string_view all(reinterpret_cast<const char*>(written.data()), written.size());
    CHECK(all.ends_with("from another program"));
    CHECK(all.contains("../outside.txt")); // what isn't shown isn't thrown away either
    CHECK_FALSE(all.contains(std::string_view("body/PK", 7))); // the folder is known by its file

    // What doesn't get smaller is stored as it is; an empty file is fine, too.
    const ByteBuffer picture = noise(300);
    const ZipFile more =
        changedZip(edited, {put("logo/a.png", picture), put("empty.txt", {}), put("\xC3\xBC/deep/x.txt", kText)});
    REQUIRE(more.entries().size() == 6);
    CHECK(ZipFile::methodName(more.entries()[3]) == "stored");
    CHECK(more.read(more.entries()[3]) == picture);
    CHECK(more.read(more.entries()[4])->empty());
    CHECK(ZipFile::methodName(more.entries()[5]) == "deflate");
    CHECK(more.entries()[5].path == "\xC3\xBC/deep/x.txt");

    // Renaming and removing files and whole folders.
    const ZipFile renamed = changedZip(more, {renaming("body/my car.glb", "Mein Auto \xC3\xBC.glb"), renaming("Body", "shell"),
                                              removal("logo"), removal("empty.txt")});
    CHECK(pathsOf(renamed) == std::vector<std::string>{"car.json", "shell/Mein Auto \xC3\xBC.glb", "sounds/engine.wav",
                                                       "\xC3\xBC/deep/x.txt"});
    CHECK(renamed.read(*renamed.find("shell/mein auto \xC3\xBC.glb")) == glb);
    CHECK(changedZip(renamed, {renaming("car.json", "Car.json")}).entries()[0].path == "Car.json");

    // Folders with nothing in them, until something is.
    const ZipFile empty = changedZip(renamed, {folder("textures"), folder("textures/new")});
    CHECK(empty.emptyFolders() == std::vector<std::string>{"textures/new"});
    CHECK(changedZip(empty, {put("textures/new/a.png", glb)}).emptyFolders().empty());
    CHECK(changedZip(empty, {removal("textures")}).emptyFolders().empty());

    CHECK(pathsOf(changedZip(*zip, {removal("car.json"), removal("body"), removal("sounds")})).empty());
}

TEST_CASE("Zip files: changes that can't be made leave everything as it is")
{
    const auto zip = openZip(test::zipFile({{"car.json", kText}, {"body/a.glb", kText}}));
    REQUIRE(zip);
    CHECK(problemOf(*zip, put("", kText)).contains("path"));
    CHECK(problemOf(*zip, put("../a.txt", kText)).contains("path"));
    CHECK(problemOf(*zip, put("C:/a.txt", kText)).contains("path"));
    CHECK(problemOf(*zip, put("body", kText)).contains("is a folder"));
    CHECK(problemOf(*zip, put("car.json/a.txt", kText)).contains("not a folder"));
    CHECK(problemOf(*zip, folder("BODY")).contains("already"));
    CHECK(problemOf(*zip, removal("gone.txt")).contains("isn't in"));
    CHECK(problemOf(*zip, renaming("gone.txt", "a")).contains("isn't in"));
    CHECK(problemOf(*zip, renaming("car.json", "body")).contains("already"));
    CHECK(problemOf(*zip, renaming("car.json", "a/b")).contains("file name"));
    CHECK(problemOf(*zip, renaming("car.json", "..")).contains("file name"));
    CHECK(problemOf(*zip, renaming("car.json", "")).contains("file name"));

    // A password: the headers can't be written anew without it.
    test::Writer locked(test::zipFile({{"car.json", kText}}));
    locked.patch(placeOf(locked.bytes, kListEntry) + 8, std::uint16_t{0x0801});
    CHECK(problemOf(*openZip(locked.bytes), put("new.txt", kText)).contains("password"));
}

TEST_CASE("Zip files: written by a program that adds the sizes after the data")
{
    // Such a file's own header has zeros for its checksum and sizes, and a flag that says so.
    const ByteBuffer plain = test::zipFile({{"a.txt", kText}, {"b.txt", kText}});
    const std::size_t list = placeOf(plain, kListEntry), second = placeOf(plain, std::string_view("b.txt")) - 30;
    test::Writer streamed(ByteBuffer(plain.begin(), plain.begin() + static_cast<std::ptrdiff_t>(second)));
    streamed.patch(6, std::uint16_t{0x0808});
    for (std::size_t at = 14; at < 26; at += 4)
        streamed.patch(at, std::uint32_t{0});
    streamed.put(std::string_view("PK\x07\x08", 4));
    streamed.put(ByteSpan(plain).subspan(list + 16, 12)); // checksum and sizes, as the list has them
    const auto shift = static_cast<std::uint32_t>(streamed.bytes.size() - second);
    streamed.put(ByteSpan(plain).subspan(second));
    streamed.patch(list + shift + 8, std::uint16_t{0x0808});
    const std::size_t next = list + shift + 46 + 5; // the second record of the list
    streamed.patch(next + 42, static_cast<std::uint32_t>(second + shift));
    streamed.patch(streamed.bytes.size() - 6, static_cast<std::uint32_t>(list + shift));
    const auto zip = openZip(streamed.bytes);
    REQUIRE(zip);
    CHECK(zip->read(zip->entries()[0]) == kText);

    ByteBuffer written;
    const ZipFile changed = changedZip(*zip, {put("b.txt", test::sampleData(10))}, &written);
    CHECK(changed.read(changed.entries()[0]) == kText);
    CHECK(changed.read(changed.entries()[1]) == test::sampleData(10));
    // Now the sizes are where every program looks for them.
    CHECK(loadScalar<std::uint16_t>(written, 6) == 0x0800);
    CHECK(loadScalar<std::uint32_t>(written, 22) == kText.size());
    CHECK(placeOf(written, std::string_view("PK\x07\x08", 4)) == std::string::npos);
}
