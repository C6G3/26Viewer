// .zip files, for the formats that are one under a name of their own.

#include "TestUtil.hpp"

#include "viewer/core/Zip.hpp"

#include <catch2/catch_test_macros.hpp>

#include <chrono>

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
