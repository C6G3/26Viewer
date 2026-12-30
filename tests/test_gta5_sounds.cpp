// GTA V sound files (.awc), made here. No game needed.

#include "TestUtil.hpp"

#include "Names.hpp"
#include "Sounds.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <random>

using namespace viewer;
using namespace viewer::games::gta5;

TEST_CASE("GTA V sounds: locking is undone by unlocking")
{
    const std::array<std::uint32_t, 4> key{0x01234567, 0x89ABCDEF, 0x02468ACE, 0x13579BDF};
    std::mt19937 random(7);
    for (const std::size_t size : {8u, 12u, 400u, 4000u, 4003u}) {
        ByteBuffer original(size);
        for (std::byte& b : original)
            b = static_cast<std::byte>(random());
        ByteBuffer data = original;
        awc::lock(data, key);
        CHECK(data != original);
        awc::unlock(data, key);
        CHECK(data == original);
    }
}

TEST_CASE("GTA V sounds: ADPCM comes back close to the original")
{
    std::vector<std::int16_t> tone(10'000);
    for (std::size_t i = 0; i < tone.size(); ++i)
        tone[i] = static_cast<std::int16_t>(12'000 * std::sin(i * 0.05) + 3'000 * std::sin(i * 0.31));
    const ByteBuffer packed = awc::encodeAdpcm(tone);
    CHECK(packed.size() == 2 * awc::kBlockBytes + 4 + (tone.size() - 2 * awc::kBlockSamples) / 2);
    const auto back = awc::decodeAdpcm(packed, tone.size());
    REQUIRE(back.size() == tone.size());
    double error = 0;
    for (std::size_t i = 100; i < tone.size(); ++i)
        error += std::abs(back[i] - tone[i]);
    CHECK(error / static_cast<double>(tone.size()) < 400);
}

TEST_CASE("GTA V sounds: a file is read, and its sounds are replaced")
{
    // Two sounds: ADPCM with a peak chunk, and PCM that loops.
    const auto chunk = [](std::uint64_t kind, std::uint64_t offset, std::uint64_t size) { return offset | size << 28 | kind << 56; };
    std::vector<std::int16_t> first(9'000), second(500);
    for (std::size_t i = 0; i < first.size(); ++i)
        first[i] = static_cast<std::int16_t>(8'000 * std::sin(i * 0.02));
    for (std::size_t i = 0; i < second.size(); ++i)
        second[i] = static_cast<std::int16_t>(i * 20);
    const ByteBuffer packed = awc::encodeAdpcm(first);
    test::Writer file;
    file.put(std::string_view("ADAT"));
    file.put<std::uint16_t>(1);
    file.put<std::uint16_t>(0xFF01);
    file.put<std::uint32_t>(2);
    constexpr std::uint32_t kHeader = 16 + 4 + 8 + 5 * 8;
    file.put<std::uint32_t>(kHeader);
    file.put<std::uint16_t>(0);
    file.put<std::uint16_t>(3);
    file.put<std::uint32_t>((joaat("engine_idle") & 0x1FFFFFFF) | 3u << 29);
    file.put<std::uint32_t>((joaat("no such sound") & 0x1FFFFFFF) | 2u << 29);
    const std::uint64_t data = (kHeader + 2 + 24 + 24 + 15) / 16 * 16, last = (data + packed.size() + 15) / 16 * 16;
    file.put(chunk(0x36, kHeader, 2));
    file.put(chunk(0xFA, kHeader + 2, 24));
    file.put(chunk(0x55, data, packed.size()));
    file.put(chunk(0xFA, kHeader + 26, 24));
    file.put(chunk(0x55, last, second.size() * 2));
    file.put<std::uint16_t>(16'000);
    for (const bool adpcm : {true, false}) {
        file.put<std::uint32_t>(static_cast<std::uint32_t>(adpcm ? first.size() : second.size()));
        file.put<std::uint32_t>(adpcm ? 0xFFFFFFFF : 100); // loops from there
        file.put<std::uint16_t>(adpcm ? 32'000 : 22'050);
        for (int i = 0; i < 4; ++i)
            file.put<std::uint16_t>(0);
        file.put<std::uint8_t>(0);
        file.put<std::uint8_t>(adpcm ? 4 : 0);
        file.put<std::uint32_t>(16'000);
    }
    file.padTo(16);
    REQUIRE(file.bytes.size() == data);
    file.put(ByteSpan(packed));
    file.padTo(16);
    file.put(ByteSpan(std::as_bytes(std::span(second))));

    const SoundFileFormat format;
    REQUIRE(format.canOpen("awc", file.bytes));
    const auto bank = format.open(memorySource(file.bytes));
    REQUIRE(bank);
    REQUIRE((*bank)->sounds().size() == 2);
    const SoundInfo& idle = (*bank)->sounds()[0];
    CHECK(idle.name == "engine_idle");
    CHECK(idle.frames == first.size());
    CHECK(idle.sampleRate == 32'000);
    CHECK_FALSE(idle.looped);
    CHECK((*bank)->sounds()[1].looped);
    CHECK((*bank)->decode(1)->samples == second);
    CHECK(format.rebuild(file.bytes, {}).value() == file.bytes); // nothing changed: the same file

    // A longer stereo clip in the place of the first.
    AudioClip clip{44'100, 2, {}};
    for (std::size_t i = 0; i < 20'000; ++i)
        for (int channel = 0; channel < 2; ++channel)
            clip.samples.push_back(static_cast<std::int16_t>(6'000 * std::sin(i * 0.03)));
    const auto changed = format.replaceSounds(file.bytes, std::vector<std::optional<AudioClip>>{clip});
    REQUIRE(changed);
    const auto again = format.open(memorySource(*changed));
    REQUIRE(again);
    CHECK((*again)->sounds()[0].frames == 20'000);
    CHECK((*again)->sounds()[0].sampleRate == 44'100);
    CHECK((*again)->sounds()[0].channels == 1);
    CHECK((*again)->decode(1)->samples == second); // the other one stays
    const auto heard = (*again)->decode(0);
    REQUIRE(heard);
    CHECK(std::abs(heard->samples[12'345] - clip.samples[2 * 12'345]) < 600);
}
