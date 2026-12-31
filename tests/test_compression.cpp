#include "TestUtil.hpp"

#include "viewer/core/Compression.hpp"

#include <catch2/catch_test_macros.hpp>

using namespace viewer;

TEST_CASE("zlib round trip")
{
    const auto data = test::sampleData(100'000);
    const auto packed = test::deflate(data, true);
    CHECK(compression::looksLikeZlib(packed));
    auto out = compression::inflateZlib(packed, data.size());
    REQUIRE(out);
    CHECK(*out == data);
}

TEST_CASE("raw deflate appends to an existing buffer")
{
    const auto a = test::sampleData(3000, 1);
    const auto b = test::sampleData(5000, 2);
    ByteBuffer out = a;
    REQUIRE(compression::inflateRawAppend(test::deflate(b, false), b.size(), out));
    REQUIRE(out.size() == a.size() + b.size());
    CHECK(std::equal(b.begin(), b.end(), out.begin() + static_cast<std::ptrdiff_t>(a.size())));
}

TEST_CASE("corrupt or short streams are reported, not crashed on")
{
    const auto data = test::sampleData(1000);
    auto packed = test::deflate(data, true);
    CHECK_FALSE(compression::inflateZlib(packed, data.size() + 10)); // too short
    packed.resize(packed.size() / 2);
    CHECK_FALSE(compression::inflateZlib(packed, data.size())); // truncated
}

TEST_CASE("The beginning of a stream is enough to tell what is in it")
{
    const auto data = test::sampleData(300'000, 3);
    for (const bool isRaw : {false, true}) {
        const auto packed = test::deflate(data, !isRaw);
        const auto start = compression::inflateStart(packed, 4096, isRaw);
        REQUIRE(start);
        REQUIRE(start->size() == 4096);
        CHECK(std::equal(start->begin(), start->end(), data.begin()));
        // Cut off, it is good for as much as there is.
        const auto part = compression::inflateStart(ByteSpan(packed).first(packed.size() / 4), data.size(), isRaw);
        REQUIRE(part);
        CHECK(part->size() > 4096);
        CHECK(part->size() < data.size());
        CHECK(std::equal(part->begin(), part->end(), data.begin()));
        CHECK(compression::inflateStart(packed, data.size() * 2, isRaw).value() == data);
    }
}

TEST_CASE("Our compressors round-trip through our decompressors")
{
    const auto data = test::sampleData(70'000, 7);
    auto z = compression::deflateZlib(data);
    REQUIRE(z);
    CHECK(compression::looksLikeZlib(*z));
    CHECK(compression::inflateZlib(*z, data.size()).value() == data);

    ByteBuffer raw;
    REQUIRE(compression::deflateRawAppend(data, raw));
    ByteBuffer out;
    REQUIRE(compression::inflateRawAppend(raw, data.size(), out));
    CHECK(out == data);
}

TEST_CASE("crc32 matches the standard check value")
{
    CHECK(compression::crc32(asBytes("123456789")) == 0xCBF43926u);
}
