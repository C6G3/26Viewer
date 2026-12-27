// Shared media helpers: WAV encode/decode, half floats, byte sources.

#include "TestUtil.hpp"

#include "viewer/core/Audio.hpp"
#include "viewer/core/ByteSource.hpp"
#include "viewer/core/Mesh.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>

#include <array>

using namespace viewer;

TEST_CASE("WAV files round-trip 16-bit PCM")
{
    AudioClip clip;
    clip.sampleRate = 22050;
    clip.channels = 2;
    clip.samples = {0, 1, -1, 32767, -32768, 1234};
    const ByteBuffer wav = audio::encodeWav(clip);
    CHECK(wav.size() == 44 + clip.samples.size() * 2);

    auto back = audio::decodeWav(wav);
    REQUIRE(back);
    CHECK(back->sampleRate == 22050);
    CHECK(back->channels == 2);
    CHECK(back->samples == clip.samples);
    CHECK(back->frames() == 3);
}

TEST_CASE("Wave files open as a one-sound bank")
{
    AudioClip clip{8000, 1, {1, 2, 3, 4}};
    const auto format = audio::wavFormat();
    const ByteBuffer wav = audio::encodeWav(clip);
    REQUIRE(format->canOpen("wav", wav));
    auto bank = format->open(memorySource(wav));
    REQUIRE(bank);
    REQUIRE((*bank)->sounds().size() == 1);
    CHECK((*bank)->sounds()[0].frames == 4);
    CHECK((*bank)->decode(0)->samples == clip.samples);
    CHECK_FALSE((*bank)->decode(1));
}

TEST_CASE("Wave files as programs for recording write them")
{
    // A quarter up, half down, all the way up.
    const std::array<double, 3> wanted{0.25, -0.5, 1.0};
    const auto file = [](std::uint16_t format, std::uint16_t bits, const ByteBuffer& data) {
        ByteBuffer out;
        const auto put = [&out](auto value) {
            out.resize(out.size() + sizeof(value));
            storeScalar(out, out.size() - sizeof(value), value);
        };
        const auto tag = [&out](std::string_view text) { out.append_range(asBytes(text)); };
        const bool isExtensible = format == 0xFFFE;
        tag("RIFF"), put(std::uint32_t{0}), tag("WAVE"), tag("fmt "), put(std::uint32_t{isExtensible ? 40u : 16u});
        put(format), put(std::uint16_t{1}), put(std::uint32_t{48'000}), put(std::uint32_t{0}), put(std::uint16_t{0}), put(bits);
        if (isExtensible)
            put(std::uint16_t{22}), put(bits), put(std::uint32_t{4}), put(std::uint16_t{1}), out.resize(out.size() + 14);
        tag("data"), put(static_cast<std::uint32_t>(data.size())), out.append_range(data);
        return out;
    };
    const auto whole = [&](std::size_t width) {
        ByteBuffer data;
        for (const double value : wanted) {
            const auto number = static_cast<std::int64_t>(value * (std::ldexp(1.0, static_cast<int>(8 * width) - 1) - 1));
            for (std::size_t b = 0; b < width; ++b)
                data.push_back(static_cast<std::byte>(number >> (8 * b)));
        }
        return data;
    };
    ByteBuffer real(12);
    for (std::size_t i = 0; i < 3; ++i)
        storeScalar(real, 4 * i, static_cast<float>(wanted[i]));
    for (const ByteBuffer& one : {file(1, 24, whole(3)), file(1, 32, whole(4)), file(0xFFFE, 24, whole(3)), file(3, 32, real)}) {
        const auto clip = audio::decodeWav(one);
        REQUIRE(clip);
        REQUIRE(clip->samples.size() == 3);
        for (std::size_t i = 0; i < 3; ++i)
            CHECK(std::abs(clip->samples[i] - wanted[i] * 32'767) <= 1);
    }
    CHECK_FALSE(audio::decodeWav(file(2, 4, whole(2)))); // packed
}

TEST_CASE("Broken wave files are rejected")
{
    CHECK_FALSE(audio::decodeWav(test::sampleData(64)));
    ByteBuffer wav = audio::encodeWav(AudioClip{8000, 1, {1, 2}});
    wav.resize(30); // cut inside the fmt chunk
    CHECK_FALSE(audio::decodeWav(wav));
}

TEST_CASE("Half floats convert to float")
{
    CHECK(mesh::halfToFloat(0x0000) == 0.0f);
    CHECK(mesh::halfToFloat(0x3C00) == 1.0f);
    CHECK(mesh::halfToFloat(0xC000) == -2.0f);
    CHECK(mesh::halfToFloat(0x3800) == 0.5f);
    CHECK(mesh::halfToFloat(0x0001) > 0.0f); // smallest subnormal
}

TEST_CASE("Byte sources read ranges and refuse reads past the end")
{
    const auto bytes = test::sampleData(100);
    const auto source = memorySource(bytes);
    CHECK(source->size() == 100);
    CHECK(source->read(10, 5).value() == ByteBuffer(bytes.begin() + 10, bytes.begin() + 15));
    CHECK_FALSE(source->read(98, 5));

    test::TempFile file("source.bin", bytes);
    auto onDisk = fileSource(file.path);
    REQUIRE(onDisk);
    CHECK((*onDisk)->read(90, 10).value() == ByteBuffer(bytes.begin() + 90, bytes.end()));
}
