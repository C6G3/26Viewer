// Blur audio banks (.baf) and model geometry (.model), on synthetic files built
// here. With BLUR_DIR set, real game files are checked too.

#include "TestUtil.hpp"

#include "AudioEntity.hpp"
#include "BafBank.hpp"
#include "ChunkFile.hpp"
#include "EngineSound.hpp"
#include "ModelDecoder.hpp"
#include "PakArchive.hpp"
#include "ParticleMesh.hpp"
#include "SceneStream.hpp"

#include "viewer/core/FileTypes.hpp"
#include "viewer/core/Text.hpp"

#include <catch2/catch_test_macros.hpp>

#include <utility>
#include <filesystem>
#include <chrono>
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <format>
#include <map>
#include <numbers>
#include <optional>
#include <set>

using namespace viewer;
using namespace viewer::games::blur;

namespace {

// ---- Audio banks -------------------------------------------------------------------------

/// One 33-byte ADPCM frame: header (filter << 4 | shift) then 64 nibbles.
ByteBuffer adpcmFrame(unsigned filter, unsigned shift, std::uint8_t fill)
{
    ByteBuffer f(33, std::byte{fill});
    f[0] = static_cast<std::byte>(filter << 4 | shift);
    return f;
}

void putName(test::Writer& w, std::string_view name, std::size_t size)
{
    std::string padded(name);
    padded.resize(size, '\0');
    w.put(padded);
}

/// BANK with one 4-bit ADPCM sound (type 7) and one PCM16 sound (type 3),
/// laid out like the game's banks ("DATA" + size + 8 before each sound's data).
ByteBuffer buildBank(const ByteBuffer& adpcm, std::uint16_t channels, std::uint32_t frames, const ByteBuffer& pcm)
{
    test::Writer w;
    w.put("BANK");
    w.put<std::uint32_t>(0x34);
    w.put<std::uint32_t>(4);
    w.put<std::uint32_t>(2);
    w.put<std::uint16_t>(0);
    putName(w, "TestBank", 32);
    w.bytes.resize(0x34);

    const std::uint32_t recordsEnd = 0x34 + 76 + 80;
    const std::uint32_t dataStart = recordsEnd + 8;
    // type 7
    w.put("WAVE");
    w.put<std::uint32_t>(76);
    w.put<std::uint32_t>(7);
    putName(w, "engine_loop", 32);
    w.put<std::uint32_t>(dataStart);
    w.put<std::uint32_t>(static_cast<std::uint32_t>(adpcm.size()));
    w.put<std::uint32_t>(0x3F800000); // volume 1.0
    w.put<std::uint32_t>(25);
    w.put<std::uint32_t>(0);
    w.put<std::uint32_t>(48000);
    w.put<std::uint32_t>(frames);
    w.put<std::uint16_t>(1); // loop
    w.put<std::uint8_t>(4);
    w.put<std::uint8_t>(static_cast<std::uint8_t>(channels));
    // type 3
    w.put("WAVE");
    w.put<std::uint32_t>(80);
    w.put<std::uint32_t>(3);
    putName(w, "sync", 32);
    w.put<std::uint32_t>(dataStart + static_cast<std::uint32_t>(adpcm.size()) + 8);
    w.put<std::uint32_t>(static_cast<std::uint32_t>(pcm.size()));
    w.put<std::uint32_t>(0x3F800000);
    w.put<std::uint32_t>(25);
    w.put<std::uint32_t>(48000);
    w.put<std::uint32_t>(16);
    w.put<std::uint32_t>(2);
    w.put<std::uint32_t>(0);
    w.put<std::uint32_t>(0xFF);
    REQUIRE(w.bytes.size() == recordsEnd);
    w.put("DATA");
    w.put<std::uint32_t>(static_cast<std::uint32_t>(adpcm.size() + 8));
    w.put(adpcm);
    w.put("DATA");
    w.put<std::uint32_t>(static_cast<std::uint32_t>(pcm.size() + 8));
    w.put(pcm);
    return w.bytes;
}

} // namespace

TEST_CASE("Blur ADPCM decodes nibbles, filters and stereo frames")
{
    SECTION("shift and nibble order")
    {
        // Byte 0x21: low nibble 1 first, then 2. Shift 0 → nibble << 12.
        const auto frame = adpcmFrame(0, 0, 0x21);
        const auto out = baf::decodeAdpcm(frame, 1, 64);
        REQUIRE(out.size() == 64);
        CHECK(out[0] == 4096);
        CHECK(out[1] == 8192);
        // Shift 4 divides by 16; negative nibbles (0xF = -1).
        const auto quiet = baf::decodeAdpcm(adpcmFrame(0, 4, 0xF1), 1, 2);
        CHECK(quiet == std::vector<std::int16_t>{256, -256});
    }
    SECTION("prediction filter 1 (0.9375 × previous sample)")
    {
        ByteBuffer frame = adpcmFrame(1, 0, 0x00);
        frame[1] = std::byte{0x01}; // first sample 4096, then pure prediction
        const auto out = baf::decodeAdpcm(frame, 1, 3);
        CHECK(out == std::vector<std::int16_t>{4096, 3840, 3600});
    }
    SECTION("stereo alternates frames L, R")
    {
        ByteBuffer data = adpcmFrame(0, 0, 0x11); // left: 4096
        const auto right = adpcmFrame(0, 0, 0x22); // right: 8192
        data.insert(data.end(), right.begin(), right.end());
        const auto out = baf::decodeAdpcm(data, 2, 64);
        REQUIRE(out.size() == 128);
        CHECK(out[0] == 4096);
        CHECK(out[1] == 8192);
        CHECK(out[126] == 4096);
        CHECK(out[127] == 8192);
    }
    SECTION("frame count caps the output")
    {
        CHECK(baf::decodeAdpcm(adpcmFrame(0, 0, 0x11), 1, 10).size() == 10);
    }
}

namespace {

/// A test tone (interleaved; the right channel is a fifth higher).
std::vector<std::int16_t> tone(std::uint32_t rate, std::uint16_t channels, std::size_t frames)
{
    std::vector<std::int16_t> s(frames * channels);
    for (std::size_t i = 0; i < frames; ++i)
        for (std::uint16_t c = 0; c < channels; ++c)
            s[i * channels + c] = static_cast<std::int16_t>(
                12000.0 * std::sin(2.0 * 3.14159265358979 * (440.0 * (1 + 0.5 * c)) * static_cast<double>(i) / rate));
    return s;
}

/// Error relative to the signal (0 = identical).
double relativeError(const std::vector<std::int16_t>& a, const std::vector<std::int16_t>& b)
{
    double signal = 0, noise = 0;
    for (std::size_t i = 0; i < std::min(a.size(), b.size()); ++i) {
        signal += static_cast<double>(a[i]) * a[i];
        noise += (static_cast<double>(a[i]) - b[i]) * (static_cast<double>(a[i]) - b[i]);
    }
    return signal > 0 ? std::sqrt(noise / signal) : 1.0;
}

} // namespace

TEST_CASE("Blur ADPCM encoding plays back close to the original")
{
    for (std::uint16_t channels : {1, 2}) {
        const auto input = tone(44100, channels, 10000); // not a multiple of 64 frames
        const ByteBuffer encoded = baf::encodeAdpcm(input, channels);
        CHECK(encoded.size() == (10000 + 63) / 64 * channels * 33);
        const auto decoded = baf::decodeAdpcm(encoded, channels, 10000);
        REQUIRE(decoded.size() == input.size());
        CHECK(relativeError(input, decoded) < 0.02); // ≈ 34 dB or better
    }
    const ByteBuffer silence = baf::encodeAdpcm(std::vector<std::int16_t>(64, 0), 1);
    CHECK(baf::decodeAdpcm(silence, 1, 64) == std::vector<std::int16_t>(64, 0));
}

TEST_CASE("How long new songs take to get into all the music of the game", "[.measure]")
{
    const char* place = std::getenv("BLUR_MUSIC"); // a copy of root_streaming.pak, because it is changed
    if (!place)
        SKIP("BLUR_MUSIC isn't set");
    const BafFormat format;
    const auto since = [start = std::chrono::steady_clock::now()]() mutable { return std::chrono::duration<double>(std::chrono::steady_clock::now() - std::exchange(start, std::chrono::steady_clock::now())).count(); };
    const auto open = [&](std::size_t& index) {
        auto pak = PakArchive::open(place).value();
        index = static_cast<std::size_t>(std::ranges::find(pak->entries(), "ingamemusic.baf", &ArchiveEntry::path) - pak->entries().begin());
        return pak;
    };
    std::size_t index = 0;
    const auto pak = open(index);
    const ByteBuffer before = pak->read(index).value();
    const auto old = std::filesystem::file_size(place);
    BankChange change;
    for (int i = 0; i < 4; ++i)
        change.additions.push_back({std::format("Measured{}", i), {48'000, 2, 9'000'000 / 66 * 64, ByteBuffer(9'000'000 / 66 * 66, std::byte(i + 1))}});
    auto took = since;
    (void)took();
    auto patch = format.patch(*pak->openEntry(index).value(), change).value();
    const double planned = took();
    REQUIRE(patch);
    const ByteBuffer expected = format.rebuild(before, change).value();
    CHECK((patch->appliedTo(before) == expected));
    (void)took();
    ArchiveChange one{.kind = ArchiveChange::Kind::Patch, .path = "ingamemusic.baf", .name = {}, .data = {}, .patch = std::move(*patch)};
    REQUIRE(pak->change(std::span(&one, 1)));
    WARN(std::format("planned in {:.2f} s, written in {:.2f} s, the archive has {} MB more", planned, took(), (std::filesystem::file_size(place) - old) / 1'000'000));
    const auto now = open(index);
    CHECK((now->read(index).value() == expected));
}

TEST_CASE("Blur audio banks rebuild unchanged, and with replaced sounds")
{
    const ByteBuffer adpcm = baf::encodeAdpcm(tone(48000, 1, 640), 1);
    const ByteBuffer pcm = test::sampleData(400);
    const ByteBuffer file = buildBank(adpcm, 1, 640, pcm);
    const BafFormat format;

    // Nothing replaced: byte for byte the same file.
    auto same = format.rebuild(file, {});
    REQUIRE(same);
    CHECK(*same == file);

    // Sound 1 becomes a stereo 22 kHz clip; the PCM sound stays as it was.
    std::vector<std::optional<AudioClip>> replacements(2);
    replacements[0] = AudioClip{22050, 2, tone(22050, 2, 3000)};
    auto rebuilt = format.replaceSounds(file, replacements);
    REQUIRE(rebuilt);
    auto bank = format.open(memorySource(*rebuilt));
    REQUIRE(bank);
    const auto sounds = (*bank)->sounds();
    REQUIRE(sounds.size() == 2);
    CHECK(sounds[0].name == "engine_loop");
    CHECK(sounds[0].sampleRate == 22050);
    CHECK(sounds[0].channels == 2);
    CHECK(sounds[0].frames == 3000);
    CHECK(sounds[0].looped); // settings are kept
    const auto clip = (*bank)->decode(0);
    REQUIRE(clip);
    CHECK(relativeError(replacements[0]->samples, clip->samples) < 0.02);
    CHECK((*bank)->decode(1)->samples == (*format.open(memorySource(file)))->decode(1)->samples);

    // A PCM sound is replaced with PCM.
    std::vector<std::optional<AudioClip>> pcmOnly(2);
    pcmOnly[1] = AudioClip{48000, 1, {1, 2, 3, 4}};
    auto withPcm = format.replaceSounds(file, pcmOnly);
    REQUIRE(withPcm);
    CHECK((*format.open(memorySource(*withPcm)))->decode(1)->samples == std::vector<std::int16_t>{1, 2, 3, 4});

    // New sounds come after the others, and may be used at once.
    const AudioClip song{44100, 2, tone(44100, 2, 5000)};
    const std::vector<NewSound> additions{{"FirstSong", format.pack(song, nullptr)}, {"SecondSong", format.pack({48000, 1, tone(48000, 1, 64)}, nullptr)}};
    auto longer = format.rebuild(file, {.replacements = {{0, format.pack(*replacements[0], &(*format.open(memorySource(file)))->sounds()[0])}},
                                        .names = {},
                                        .removed = {},
                                        .additions = additions});
    REQUIRE(longer);
    const auto four = format.open(memorySource(*longer)).value();
    REQUIRE(four->sounds().size() == 4);
    CHECK(four->sounds()[0].frames == 3000);
    CHECK(four->decode(1)->samples == (*format.open(memorySource(file)))->decode(1)->samples);
    CHECK(four->sounds()[2].name == "FirstSong");
    CHECK(four->sounds()[2].sampleRate == 44100);
    CHECK_FALSE(four->sounds()[2].looped); // unlike the one it has its other settings from
    CHECK(relativeError(song.samples, four->decode(2)->samples) < 0.02);
    CHECK(four->sounds()[3].name == "SecondSong");
    CHECK(four->sounds()[3].channels == 1);
    CHECK(format.rebuild(*longer, {}).value() == *longer);
    const auto with = [](std::vector<NewSound> added) { return BankChange{.replacements = {}, .names = {}, .removed = {}, .additions = std::move(added)}; };
    CHECK_FALSE(format.rebuild(*longer, with(additions))); // those names are taken
    CHECK_FALSE(format.rebuild(file, with({{"A name that has more letters than fit", additions[0].sound}})));

    // Sounds that go, and other names: the rest stays as it was.
    const auto fewer = format.rebuild(*longer, {.replacements = {}, .names = {{2, "Opening"}}, .removed = {0, 1}, .additions = {}});
    REQUIRE(fewer);
    const auto two = format.open(memorySource(*fewer)).value();
    REQUIRE(two->sounds().size() == 2);
    CHECK(two->sounds()[0].name == "Opening");
    CHECK(two->sounds()[1].name == "SecondSong");
    CHECK(two->decode(0)->samples == four->decode(2)->samples);
    CHECK(two->decode(1)->samples == four->decode(3)->samples);
    CHECK_FALSE(format.rebuild(*longer, {.replacements = {}, .names = {{2, "SECONDSONG"}}, .removed = {}, .additions = {}})); // (capitals make no difference)
    CHECK(format.rebuild(*longer, {.replacements = {}, .names = {{2, "SecondSong"}}, .removed = {3}, .additions = {}})); // the other one goes
    CHECK_FALSE(format.rebuild(*longer, {.replacements = {}, .names = {}, .removed = {0, 1, 2, 3}, .additions = {}}));

    // A sound that is to play over and over.
    PackedSound loop = additions[1].sound;
    loop.isLooped = true;
    const auto looped = format.rebuild(*longer, {.replacements = {{2, loop}}, .names = {}, .removed = {}, .additions = {{"Hum", loop}}});
    REQUIRE(looped);
    const auto five = format.open(memorySource(*looped)).value();
    CHECK(five->sounds()[2].looped);
    CHECK_FALSE(five->sounds()[3].looped);
    CHECK(five->sounds()[4].looped);

    // What needs no more than a few places of the bank is told that way, and comes to the same. (In a small bank everything moves when a record comes
    // in front of it, in one that is streamed there is room for that.)
    const auto patched = [&format](const ByteBuffer& from, const BankChange& change) -> std::optional<ByteBuffer> {
        const auto patch = format.patch(*memorySource(from), change);
        REQUIRE(patch);
        return *patch ? std::optional((*patch)->appliedTo(from)) : std::nullopt;
    };
    CHECK_FALSE(patched(*longer, with({{"Third", loop}})));
    const BankChange named{.replacements = {}, .names = {{2, "Opening"}}, .removed = {}, .additions = {}};
    CHECK(patched(*longer, named) == format.rebuild(*longer, named).value());
    ByteBuffer nothing(file.begin(), file.begin() + 0x34);
    storeScalar(nothing, 12, std::uint32_t{0});
    const ByteBuffer streamed = format.rebuild(nothing, with({{"One", additions[0].sound}, {"Two", loop}})).value();
    const BankChange more = with({{"Three", loop}, {"Four", additions[0].sound}});
    const auto grown = patched(streamed, more);
    CHECK(grown == format.rebuild(streamed, more).value());
    const BankChange lastGoes{.replacements = {}, .names = {{0, "Uno"}}, .removed = {2, 3}, .additions = {}};
    CHECK(patched(*grown, lastGoes) == format.rebuild(*grown, lastGoes).value());
    CHECK_FALSE(patched(*grown, {.replacements = {}, .names = {}, .removed = {0}, .additions = {}})); // the others move up
    CHECK_FALSE(format.patch(*memorySource(streamed), with({{"One", loop}})));                        // this name is taken

    // A bank says its own name, too.
    const auto other = format.renamed(*longer, "Other_Name.baf");
    REQUIRE(other);
    CHECK(other->size() == longer->size());
    CHECK(format.open(memorySource(*other)).value()->describe().front().value == "Other_Name");
    CHECK_FALSE(format.renamed(test::sampleData(100), "x.baf"));

    // A bank that the game streams from the disk: every sound starts at a multiple of 2 KiB.
    ByteBuffer empty(file.begin(), file.begin() + 0x34);
    empty[12] = std::byte{0};
    const auto stream = format.rebuild(empty, with(additions));
    REQUIRE(stream);
    CHECK(stream->size() % 0x800 == 0);
    CHECK(loadScalar<std::uint32_t>(*stream, 0x34 + 44) == 0x800);
    CHECK(loadScalar<std::uint32_t>(*stream, 0x34 + 76 + 44) % 0x800 == 0);
    CHECK(format.rebuild(*stream, {}).value() == *stream);
    CHECK(format.open(memorySource(*stream)).value()->decode(1)->samples == four->decode(3)->samples);

    // Too many replacements, or not a bank at all.
    CHECK(format.replaceSounds(file, std::vector<std::optional<AudioClip>>(3)).value() == file); // (none of them is there)
    CHECK_FALSE(format.rebuild(file, {.replacements = {{2, loop}}, .names = {}, .removed = {}, .additions = {}}));
    CHECK_FALSE(format.rebuild(test::sampleData(100), {}));
}

TEST_CASE("Songs get the names in a Blur bank that Blur Map Builder gives them")
{
    const BafFormat format;
    CHECK(format.nameFor("Some Band - a song (Official Audio)") == "SomeBandasongOfficialAudio");
    CHECK(format.nameFor("ANOTHER BAND - A LONGER NAME (Official Audio)") == "ANOTHERBANDALONGERNAMEOffici");
    CHECK(format.nameFor("\xC3\x9F") == "sound");
}

TEST_CASE("Exported sound file names are safe and unique")
{
    std::vector<SoundInfo> sounds(5);
    sounds[0].name = "engine/idle";
    sounds[1].name = "Engine/Idle"; // same name, other case
    sounds[2].name = "";
    sounds[3].name = "loop. ";
    sounds[4].name = "a:b*c?";
    CHECK(audio::soundFileNames(sounds)
          == std::vector<std::string>{"engine_idle", "Engine_Idle_2", "sound_3", "loop", "a_b_c_"});
}

TEST_CASE("Blur audio banks list and decode their sounds")
{
    ByteBuffer adpcm = adpcmFrame(0, 0, 0x11);
    const auto second = adpcmFrame(0, 0, 0x33);
    adpcm.insert(adpcm.end(), second.begin(), second.end());
    const ByteBuffer pcm = test::sampleData(400);
    const ByteBuffer file = buildBank(adpcm, 1, 100, pcm);

    const BafFormat format;
    REQUIRE(format.canOpen("baf", file));
    CHECK_FALSE(format.canOpen("baf", test::sampleData(64)));
    auto bank = format.open(memorySource(file));
    REQUIRE(bank);
    const auto sounds = (*bank)->sounds();
    REQUIRE(sounds.size() == 2);
    CHECK(sounds[0].name == "engine_loop");
    CHECK(sounds[0].channels == 1);
    CHECK(sounds[0].sampleRate == 48000);
    CHECK(sounds[0].frames == 100);
    CHECK(sounds[0].looped);
    CHECK(sounds[1].name == "sync");
    CHECK(sounds[1].channels == 2);
    CHECK(sounds[1].frames == 100); // 400 bytes of 16-bit stereo

    auto clip = (*bank)->decode(0);
    REQUIRE(clip);
    CHECK(clip->frames() == 100);
    CHECK(clip->samples[0] == 4096);
    CHECK(clip->samples[64] == 12288); // second frame: nibble 3
    auto raw = (*bank)->decode(1);
    REQUIRE(raw);
    CHECK(raw->samples.size() == 200);
    CHECK(raw->samples[0] == static_cast<std::int16_t>(loadScalar<std::uint16_t>(pcm, 0)));

    SECTION("truncated banks are rejected")
    {
        ByteBuffer cut = file;
        cut.resize(0x34 + 40);
        CHECK_FALSE(format.open(memorySource(cut)));
    }
}

namespace {

// ---- Models ------------------------------------------------------------------------------

/// Builds the bits of an ARCH scene stream the decoder understands.
struct SceneWriter {
    test::Writer w;
    std::size_t arch = 0;

    SceneWriter()
    {
        w.put("junk"); // ARCH needn't be at offset 0
        arch = w.bytes.size();
        w.put("ARCH");
        w.put<std::uint32_t>(1);
    }
    void blob(ByteSpan data)
    {
        w.put("RA");
        w.put<std::uint16_t>(0);
        w.put<std::uint32_t>(static_cast<std::uint32_t>(data.size()));
        w.put<std::uint32_t>(16);
        // First 16-byte boundary (from ARCH) at least 5 bytes on.
        std::size_t start = w.bytes.size() + 5;
        while ((start - arch) % 16)
            ++start;
        w.bytes.resize(start);
        w.put(data);
    }
    /// What each vertex of the next buffer is made of: position, normal, uv.
    void elementList()
    {
        for (const auto& [type, usage] : {std::pair{0x06u, 0u}, std::pair{0x0Bu, 3u}, std::pair{0x08u, 5u}}) {
            w.put("RA");
            w.put<std::uint16_t>(0);
            for (auto v : {type, 0u, usage, 0u})
                w.put<std::uint32_t>(v);
        }
    }
    void vertexBuffer(const std::vector<std::array<float, 3>>& positions)
    {
        w.put("RA");
        w.put<std::uint16_t>(0);
        w.put<std::uint32_t>(3); // position, normal, uv
        w.put<std::uint16_t>(0);
        w.put<std::uint16_t>(12);
        w.put<std::uint16_t>(16);
        w.put<std::uint32_t>(static_cast<std::uint32_t>(positions.size()));
        test::Writer data;
        for (const auto& p : positions) {
            for (float f : p) {
                std::uint32_t bits;
                std::memcpy(&bits, &f, 4);
                data.put<std::uint32_t>(bits);
            }
            data.put<std::uint32_t>(0x7F7F7F00); // normal
            data.put<std::uint32_t>(0);          // uv
        }
        blob(data.bytes);
    }
    void indexBuffer(const std::vector<std::uint16_t>& indices)
    {
        w.put("RA");
        w.put<std::uint16_t>(1);
        w.put<std::uint32_t>(static_cast<std::uint32_t>(indices.size()));
        w.put<std::uint32_t>(0);
        test::Writer data;
        for (auto i : indices)
            data.put<std::uint16_t>(i);
        blob(data.bytes);
    }
    struct DrawSpec {
        std::uint32_t start, count, minIndex, vertices;
    };
    /// A group of draws (levels of detail) and its vertex stream (buffer number, byte offset),
    /// optionally followed by unused LOD slots (empty draws, minIndex 0x7FFFFFFF). With a
    /// primitive (0 list, 1 strip, 2 points), the geometry record goes in front, as in the game:
    /// "RA" 01 00 + material, ?, primitive, index buffer slot, element; two MaterialIndex
    /// records; the states record.
    void group(const std::vector<DrawSpec>& lods, std::uint32_t bufferNumber, std::uint32_t byteOffset,
               std::uint32_t emptySlots = 0, std::optional<std::uint32_t> primitive = std::nullopt)
    {
        if (primitive) {
            w.put("RA");
            w.put<std::uint16_t>(1);
            for (auto v : {0u, 2u, *primitive, 0u, 0u})
                w.put<std::uint32_t>(v);
            for (int i = 0; i < 2; ++i) {
                w.put("RA");
                w.put<std::uint16_t>(0);
                w.put<std::uint32_t>(0);
                w.put<std::uint32_t>(0);
            }
            w.put("RA");
            w.put<std::uint16_t>(0);
            for (auto v : {1u, 5u, 0u, 0u, 1u, 0u})
                w.put<std::uint32_t>(v);
        }
        w.put("RA");
        w.put<std::uint16_t>(0);
        w.put<std::uint32_t>(static_cast<std::uint32_t>(lods.size() + emptySlots));
        for (const auto& d : lods) {
            w.put("RA");
            w.put<std::uint16_t>(0);
            for (auto v : {d.start, d.count, d.minIndex, d.vertices})
                w.put<std::uint32_t>(v);
        }
        for (std::uint32_t i = 0; i < emptySlots; ++i) {
            w.put("RA");
            w.put<std::uint16_t>(0);
            for (auto v : {lods.back().start + lods.back().count, 0u, 0x7FFFFFFFu, 0u})
                w.put<std::uint32_t>(v);
        }
        w.put("RA");
        w.put<std::uint16_t>(0);
        w.put<std::uint32_t>(1); // one stream
        w.put("RA");
        w.put<std::uint16_t>(0);
        for (auto v : {bufferNumber, 0u, byteOffset, 0u})
            w.put<std::uint32_t>(v);
        w.put("RA");
        w.put<std::uint16_t>(0);
        w.put<std::uint32_t>(0x12345678); // whatever comes next
    }
};

} // namespace

TEST_CASE("Blur models: vertex/index buffers and a stitched strip")
{
    SceneWriter s;
    s.vertexBuffer({{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {1, 1, 0}});
    s.indexBuffer({0, 1, 2, 3}); // strip: two triangles
    s.group({{0, 4, 0, 4}}, 0, 0);

    const ModelDecoder decoder;
    REQUIRE(decoder.canDecode("model", s.w.bytes));
    auto mesh = decoder.decode(s.w.bytes);
    REQUIRE(mesh);
    CHECK(mesh->vertexCount() == 4);
    CHECK(mesh->positions[3] == 1.0f); // vertex 1 x
    REQUIRE(mesh->triangleCount() == 2);
    // Strip winding alternates: (0,1,2) then (1,3,2).
    CHECK(std::vector<std::uint32_t>(mesh->indices.begin(), mesh->indices.end())
          == std::vector<std::uint32_t>{0, 1, 2, 1, 3, 2});
}

TEST_CASE("Blur models: the geometry record says strip, list or points")
{
    // The same six indices drawn three ways. As a list: (0,1,2) and (1,3,2). As a strip:
    // three triangles (one is degenerate). Points: nothing. Like the Viper's reversing
    // lights, list parts can't be told from strips by their indices.
    SceneWriter s;
    s.vertexBuffer({{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {1, 1, 0}});
    s.indexBuffer({0, 1, 2, 1, 3, 2, 0, 1, 2, 1, 3, 2, 0, 1, 2, 1, 3, 2});
    s.group({{0, 6, 0, 4}}, 0, 0, 0, 0u);  // list
    s.group({{6, 6, 0, 4}}, 0, 0, 0, 1u);  // strip
    s.group({{12, 6, 0, 4}}, 0, 0, 0, 2u); // points

    auto mesh = ModelDecoder().decode(s.w.bytes);
    REQUIRE(mesh);
    REQUIRE(mesh->parts.size() == 2); // the points part draws no triangles, so it isn't a part
    const auto triangles = [&](const Mesh::Part& p) {
        const Mesh::Range& r = p.lods[0];
        return std::vector<std::uint32_t>(mesh->indices.begin() + r.firstIndex,
                                          mesh->indices.begin() + r.firstIndex + r.indexCount);
    };
    CHECK(triangles(mesh->parts[0]) == std::vector<std::uint32_t>{0, 1, 2, 1, 3, 2});
    CHECK(triangles(mesh->parts[1]) == std::vector<std::uint32_t>{0, 1, 2, 2, 1, 3, 1, 2, 3});
}

TEST_CASE("Blur models: sub-meshes share a buffer via stream offsets; each keeps its LODs")
{
    SceneWriter s;
    // One buffer with two 3-vertex sub-meshes; each group indexes from 0.
    s.vertexBuffer({{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {5, 5, 5}, {6, 5, 5}, {5, 6, 5}});
    // Indices: part A (list), part A low LOD, part B (list).
    s.indexBuffer({0, 1, 2, 0, 1, 2, 0, 1, 2});
    s.group({{0, 3, 0, 3}, {3, 3, 0, 3}}, 7, 0);   // two LODs of part A
    s.group({{6, 3, 0, 3}}, 7, 3 * 20);             // part B starts at vertex 3

    auto mesh = ModelDecoder().decode(s.w.bytes);
    REQUIRE(mesh);
    REQUIRE(mesh->parts.size() == 2);
    CHECK(mesh->lodCount() == 2);
    CHECK(mesh->triangleCount(0) == 2); // LOD 0: part A + part B
    CHECK(mesh->triangleCount(1) == 1); // LOD 1: only part A has one
    const Mesh::Part& b = mesh->parts[1];
    REQUIRE(b.lods.size() == 1);
    CHECK(mesh->indices[b.lods[0].firstIndex] == 3); // part B → vertices 3..5
}

TEST_CASE("Blur models: empty LOD slots don't hide the stream")
{
    SceneWriter s;
    s.vertexBuffer({{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {5, 5, 5}, {6, 5, 5}, {5, 6, 5}});
    s.indexBuffer({0, 1, 2, 0, 1, 2});
    s.group({{0, 3, 0, 3}}, 7, 0);
    s.group({{3, 3, 0, 3}}, 7, 3 * 20, 2); // part B, then two unused LOD slots

    auto mesh = ModelDecoder().decode(s.w.bytes);
    REQUIRE(mesh);
    REQUIRE(mesh->triangleCount() == 2);
    const Mesh::Part& b = mesh->parts[1];
    CHECK(mesh->indices[b.lods[0].firstIndex] == 3); // part B still starts at vertex 3
    REQUIRE(b.lods.size() == 3);                     // its two empty slots are levels it isn't drawn at
    CHECK(b.lods[1].indexCount == 0);
    CHECK(mesh->lodCount() == 3);
}

TEST_CASE("Blur models: buffers with nothing in them are told of, as the game stops at one")
{
    const auto build = [](bool withEmptyOnes) {
        SceneWriter s;
        s.elementList();
        s.vertexBuffer({{0, 0, 0}, {1, 0, 0}, {0, 1, 0}});
        if (withEmptyOnes) {
            s.elementList();
            s.vertexBuffer({});
        }
        s.indexBuffer({0, 1, 2});
        if (withEmptyOnes)
            s.indexBuffer({});
        s.group({{0, 3, 0, 3}}, 0, 0);
        return s.w.bytes;
    };
    const auto good = ModelDecoder().decode(build(false));
    REQUIRE(good);
    CHECK(good->emptyBuffers == 0);
    CHECK(std::ranges::none_of(good->notes, [](const std::string& n) { return n.contains("nothing in them"); }));

    const auto bad = ModelDecoder().decode(build(true));
    REQUIRE(bad);
    CHECK(bad->emptyBuffers == 2);
    CHECK(bad->triangleCount() == 1); // the rest is read all the same
    CHECK(bad->vertexCount() == good->vertexCount());
    CHECK(std::ranges::any_of(bad->notes, [](const std::string& n) { return n.starts_with("2 more buffer(s)"); }));
}

TEST_CASE("Blur models without geometry fail cleanly")
{
    const ModelDecoder decoder;
    CHECK_FALSE(decoder.decode(test::sampleData(500)));
    SceneWriter s; // ARCH but no buffers
    CHECK_FALSE(decoder.decode(s.w.bytes));
}

TEST_CASE("Blur's shapes of particles lie side by side, without what only fills up the file")
{
    test::Writer w;
    w.put("PtlData", true);
    w.put<std::uint32_t>(0); // its size, see below
    w.put<std::uint32_t>(0x00430001);
    w.put<std::uint32_t>(102);
    w.put("UsrVar3", true);
    w.put<std::uint32_t>(0);
    w.put<std::uint32_t>(0x00410000);
    w.put<std::uint32_t>(2);
    const auto triangle = [&](float size) {
        for (const auto& [x, y] : {std::pair{0.0f, 0.0f}, {size, 0.0f}, {0.0f, size}})
            for (const float number : {x, y, 0.0f, /*normal*/ 0.0f, 0.0f, 1.0f, /*picture*/ x, y, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f})
                w.put(size > 0 ? number : 0.0f);
    };
    const auto thing = [&](std::string_view name, std::uint32_t vertices, std::uint32_t shapes) {
        w.put(static_cast<std::uint32_t>(name.size()));
        w.put(name);
        w.put(vertices);
        w.put(0.5f);
        w.put(shapes);
    };
    thing("_Sheet01", 6, 2);
    triangle(1);
    triangle(1);
    triangle(0.5f);
    triangle(0); // the second shape has one less
    thing("_Stick01", 3, 1);
    triangle(0.25f);
    w.patch(8, static_cast<std::uint32_t>(w.bytes.size()));
    w.patch(28, static_cast<std::uint32_t>(w.bytes.size() - 20));

    const ParticleMeshDecoder decoder;
    CHECK(decoder.canDecode("particlemesh", w.bytes));
    CHECK_FALSE(ModelDecoder().canDecode("particlemesh", w.bytes));
    const auto mesh = decoder.decode(w.bytes);
    REQUIRE(mesh);
    REQUIRE(mesh->parts.size() == 3);
    CHECK(mesh->parts[0].name == "_Sheet01_1");
    CHECK(mesh->parts[1].name == "_Sheet01_2");
    CHECK(mesh->parts[2].name == "_Stick01_1");
    CHECK(mesh->parts[1].lods[0].indexCount == 3);
    CHECK(mesh->triangleCount() == 4);
    CHECK(mesh->normals.size() == mesh->positions.size());
    CHECK(mesh->uvs.size() == 2 * mesh->vertexCount());
    // Each has a place of its own, and its node says where.
    REQUIRE(mesh->nodes.size() == 5);
    const Mesh::Node& second = mesh->nodes[static_cast<std::size_t>(mesh->parts[1].node)];
    CHECK(mesh->nodes[static_cast<std::size_t>(second.parent)].name == "_Sheet01");
    CHECK(second.transform[9] == 2.2f);
    CHECK(mesh->positions[3 * mesh->indices[mesh->parts[1].lods[0].firstIndex]] == 2.2f);
    CHECK(mesh->nodes[static_cast<std::size_t>(mesh->parts[2].node)].transform[11] == 2.2f);

    w.patch<std::uint32_t>(52, 1000); // more corners than there are
    CHECK_FALSE(decoder.decode(w.bytes));
    CHECK_FALSE(decoder.decode(ByteSpan(w.bytes).first(60)));
    CHECK_FALSE(decoder.decode(test::sampleData(500)));
}

TEST_CASE("Real Blur models and audio banks (set BLUR_DIR to enable)")
{
    const char* dir = std::getenv("BLUR_DIR");
    if (!dir) {
        SUCCEED("BLUR_DIR not set; skipping");
        return;
    }
    auto pak = PakArchive::open(std::filesystem::path(dir) / "cache" / "root.pak");
    REQUIRE(pak);
    const auto find = [&](std::string_view suffix) -> std::optional<std::size_t> {
        const auto entries = (*pak)->entries();
        for (std::size_t i = 0; i < entries.size(); ++i)
            if (entries[i].path.ends_with(suffix))
                return i;
        return std::nullopt;
    };

    const auto chair = find("uk_brighton/objects/cheapchair.model");
    REQUIRE(chair);
    auto mesh = ModelDecoder().decode((*pak)->read(*chair).value());
    REQUIRE(mesh);
    std::set<std::uint32_t> drawn; // vertices of the model itself (its collision shapes come after)
    for (const Mesh::Part& part : mesh->parts)
        if (!mesh->isHelper(part))
            for (std::uint32_t i = part.lods[0].firstIndex; i < part.lods[0].firstIndex + part.lods[0].indexCount; ++i)
                drawn.insert(mesh->indices[i]);
    CHECK(drawn.size() == 1147);
    CHECK(mesh->triangleCount() == 1004);

    // Part names, hierarchy and placement come from MdlDat's Element table.
    const auto audi = find("models/vehicles/audi_s3_stock.model");
    REQUIRE(audi);
    auto car = ModelDecoder().decode((*pak)->read(*audi).value());
    REQUIRE(car);
    CHECK(car->leftHanded);
    CHECK(car->emptyBuffers == 0);
    REQUIRE(car->nodes.size() == 92);
    const auto partNamed = [&](std::string_view name) -> const Mesh::Part* {
        for (const auto& p : car->parts)
            if (p.name == name)
                return &p;
        return nullptr;
    };
    const Mesh::Part* door = partNamed("e_door_left");
    REQUIRE(door);
    CHECK(car->nodes[static_cast<std::size_t>(door->node)].parent == 1); // under e_exterior
    // The file's own box of the door goes around all of its parts; the root draws nothing and has none.
    REQUIRE(car->nodes[static_cast<std::size_t>(door->node)].reach);
    const std::array<float, 6> reach = *car->nodes[static_cast<std::size_t>(door->node)].reach;
    float lowest = 1e9f, highest = -1e9f;
    for (const Mesh::Part& part : car->parts)
        if (part.node == door->node)
            for (const Mesh::Range& range : part.lods)
                for (std::uint32_t i = range.firstIndex; i < range.firstIndex + range.indexCount; ++i) {
                    lowest = std::min(lowest, car->positions[3 * car->indices[i] + 1]);
                    highest = std::max(highest, car->positions[3 * car->indices[i] + 1]);
                }
    CHECK(std::abs(reach[1] - lowest) < 0.003f);
    CHECK(std::abs(reach[4] - highest) < 0.003f);
    CHECK_FALSE(car->nodes[0].reach);
    // The front-left brake disc is modelled at the origin and placed at its wheel hub (x -0.82, z +1.29).
    const Mesh::Part* disc = partNamed("e_BrakeDisc_FrontLeft");
    REQUIRE(disc);
    const std::uint32_t v = car->indices[disc->lods[0].firstIndex];
    CHECK(car->positions[3 * v] < -0.6f);
    CHECK(car->positions[3 * v + 2] > 1.0f);
    // Small parts are drawn from nearby only: brakes 10 m, the cabin 20 m, windows 50 m; panels always.
    CHECK(disc->drawnWithin == 10.0f);
    REQUIRE(partNamed("e_interior"));
    CHECK(partNamed("e_interior")->drawnWithin == 20.0f);
    REQUIRE(partNamed("e_window_front"));
    CHECK(partNamed("e_window_front")->drawnWithin == 50.0f);
    REQUIRE(partNamed("e_bonnet"));
    CHECK_FALSE(partNamed("e_bonnet")->drawnWithin);
    CHECK_FALSE(door->drawnWithin);
    std::map<float, int> within; // metres (0: from anywhere) -> how many drawn parts
    for (const Mesh::Part& part : car->parts)
        if (!car->isHelper(part))
            ++within[part.drawnWithin.value_or(0.0f)];
    CHECK(within.size() == 4);
    CHECK(within[10.0f] == 15);
    CHECK(within[20.0f] == 16);
    CHECK(within[50.0f] == 21);

    // Normals (unit length, turned with their parts), texture coordinates, effects and textures.
    REQUIRE(car->normals.size() == car->positions.size());
    REQUIRE(car->uvs.size() == 2 * car->vertexCount());
    std::size_t unit = 0, used = 0;
    for (const Mesh::Part& part : car->parts) {
        if (car->isHelper(part))
            continue;
        for (std::uint32_t i = part.lods[0].firstIndex; i < part.lods[0].firstIndex + part.lods[0].indexCount; ++i) {
            const std::uint32_t n = car->indices[i];
            const float len = std::hypot(car->normals[3 * n], car->normals[3 * n + 1], car->normals[3 * n + 2]);
            unit += std::abs(len - 1.0f) < 0.02f;
            ++used;
        }
    }
    CHECK(unit > used * 99 / 100);
    // The game's own numbers: how open a corner is to the sky, and how much a surface mirrors. Black plastic has its colour.
    REQUIRE(car->openness.size() == car->vertexCount());
    const auto openness = [&](const Mesh::Part& part) {
        double sum = 0;
        for (std::uint32_t i = part.lods[0].firstIndex; i < part.lods[0].firstIndex + part.lods[0].indexCount; ++i)
            sum += car->openness[car->indices[i]];
        return sum / part.lods[0].indexCount;
    };
    CHECK(openness(*partNamed("e_bonnet")) > 230);
    CHECK(openness(*partNamed("e_interior")) < 150);
    CHECK(std::ranges::any_of(car->parts, [](const Mesh::Part& p) { return p.mirror && std::abs(p.mirror->flat - 0.35f) < 0.001f && p.color; }));
    CHECK(std::ranges::none_of(car->parts, [](const Mesh::Part& p) { return p.mirror && p.shader.contains("lass"); }));
    CHECK(door->shader.starts_with("veh_"));
    CHECK(door->shader.ends_with(".fx"));
    const auto texture = [&](std::string_view name) -> const Mesh::Texture* {
        for (const auto& t : car->textures)
            if (t.name == name)
                return &t;
        return nullptr;
    };
    std::string found;
    for (const auto& t : car->textures)
        found += std::format("{} {}x{}; ", t.name, t.image.width, t.image.height);
    INFO(found);
    const Mesh::Texture* interior = texture("audis3_1");
    REQUIRE(interior);
    CHECK(interior->image.width == 512);
    CHECK(interior->image.format.starts_with("DXT1"));
    REQUIRE(texture("paintdent"));
    CHECK(car->textures.size() >= 15);

    // Sub-meshes whose stream number several buffers share (0) find their own
    // buffer: no triangle stretches across the car (the ratrod's inner body and
    // engine, the shield pickup's rings, the Viper's interior).
    for (const char* name : {"models/vehicles/ratrod_na_stock.model", "shieldsuper.model",
                             "models/vehicles/dodge_viperacr_stock.model", "models/vehicles/corvette_c3_rat.model"}) {
        INFO(name);
        const auto at = find(name);
        REQUIRE(at);
        auto model = ModelDecoder().decode((*pak)->read(*at).value());
        REQUIRE(model);
        const auto length = [&](std::uint32_t a, std::uint32_t b) {
            const float* p = &model->positions[3 * a];
            const float* q = &model->positions[3 * b];
            return std::hypot(p[0] - q[0], p[1] - q[1], p[2] - q[2]);
        };
        std::size_t stretched = 0;
        for (const Mesh::Part& part : model->parts) {
            if (model->isHelper(part) || part.lods.empty())
                continue;
            const Mesh::Range& r = part.lods[0];
            for (std::uint32_t i = r.firstIndex; i + 2 < r.firstIndex + r.indexCount; i += 3) {
                const std::uint32_t a = model->indices[i], b = model->indices[i + 1], c = model->indices[i + 2];
                stretched += std::max({length(a, b), length(b, c), length(c, a)}) > 2.5f;
            }
        }
        CHECK(stretched == 0);
    }

    // A newspaper, a bottle and a piece of wood, in three, two and three shapes
    const auto litter = find("amax_particle_shapes.particlemesh");
    REQUIRE(litter);
    const auto pieces = ParticleMeshDecoder().decode((*pak)->read(*litter).value());
    REQUIRE(pieces);
    CHECK(pieces->parts.size() == 8);
    CHECK(pieces->triangleCount() == 126);

    const auto engine = find("audio/toyota_i6.baf");
    REQUIRE(engine);
    auto bank = BafFormat().open((*pak)->openEntry(*engine).value());
    REQUIRE(bank);
    REQUIRE((*bank)->sounds().size() == 26);
    for (std::size_t i = 0; i < (*bank)->sounds().size(); ++i) {
        auto clip = (*bank)->decode(i);
        REQUIRE(clip);
        CHECK(clip->frames() == (*bank)->sounds()[i].frames);
    }
}

TEST_CASE("Every part of a real Blur model lies where its file says (set BLUR_DIR to enable)")
{
    const char* dir = std::getenv("BLUR_DIR");
    if (!dir) {
        SUCCEED("BLUR_DIR not set; skipping");
        return;
    }
    // The scene has a box around each part. Triangles made of the corners of another part don't stay in it. And the element
    // that a part belongs to has a box around everything on it: a part on the wrong element doesn't stay in that one.
    auto pak = PakArchive::open(std::filesystem::path(dir) / "cache" / "root.pak");
    REQUIRE(pak);
    std::size_t models = 0, parts = 0, outside = 0, named = 0, strangers = 0;
    std::string which, whose;
    for (std::size_t i = 0; i < (*pak)->entries().size(); ++i) {
        if (!(*pak)->entries()[i].path.ends_with(".model"))
            continue;
        const ByteBuffer file = (*pak)->read(i).value();
        const auto mesh = ModelDecoder().decode(file);
        if (!mesh)
            continue; // two that hold no shapes
        ++models;
        const std::string_view all(reinterpret_cast<const char*>(file.data()), file.size());
        const auto scene = scene::read(ByteSpan(file).subspan(all.find("ARCH")));
        REQUIRE(scene);
        const auto chunks = parseChunkFile(file);
        REQUIRE(chunks);
        const Chunk* groups = chunks->child("MdlDat")->child("Models");
        REQUIRE(groups);
        const auto firstOf = [&](const scene::RenderList& list) { // a list hangs on the node of its group, "Model1"
            const scene::Index at = list.node.node.parent;
            const std::string& name = scene->packages.at(at.package).levels.front().objects.items.at(at.item).cull->node.name;
            return loadScalar<std::uint32_t>(file, groups->payloadOffset() + 100 * std::stoul(name.substr(5)) + 84);
        };
        std::multimap<int, std::array<float, 8>> boxes; // by element
        const auto add = [&](const std::vector<scene::Object>& objects) {
            for (const scene::Object& object : objects) {
                if (!object.list)
                    continue;
                const scene::RenderList& list = *object.list;
                for (std::size_t k = 0; k < std::min(list.parts.items.size(), list.bounds.items.size()); ++k)
                    boxes.emplace(static_cast<int>(firstOf(list) + (list.parts.items[k].element & 0xFFFF)), list.bounds.items[k].box);
                for (std::size_t k = 0; k < std::min(list.draws.items.size(), list.drawBounds.items.size()); ++k)
                    if (const std::uint32_t drawn = list.draws.items[k].geometry; drawn < list.geometry.items.size())
                        boxes.emplace(static_cast<int>(firstOf(list) + (list.geometry.items[drawn].element & 0xFFFF)), list.drawBounds.items[k].box);
            }
        };
        add(scene->object.objects.items);
        for (const scene::Package& package : scene->packages)
            if (!package.levels.empty())
                add(package.levels.front().objects.items);
        for (const Mesh::Part& part : mesh->parts) {
            if (part.collision || part.node < 0 || !part.bones.empty() || !boxes.contains(part.node))
                continue;
            const std::array<float, 12>& at = mesh->nodes[static_cast<std::size_t>(part.node)].transform;
            std::array<float, 6> own{1e9f, 1e9f, 1e9f, -1e9f, -1e9f, -1e9f}, placed = own;
            for (const Mesh::Range& range : part.lods)
                for (std::uint32_t k = range.firstIndex; k < range.firstIndex + range.indexCount; ++k) {
                    const float* p = &mesh->positions[3 * std::size_t{mesh->indices[k]}];
                    for (std::size_t axis = 0; axis < 3; ++axis) {
                        const float back = (p[0] - at[9]) * at[3 * axis] + (p[1] - at[10]) * at[3 * axis + 1] + (p[2] - at[11]) * at[3 * axis + 2];
                        own[axis] = std::min(own[axis], back);
                        own[axis + 3] = std::max(own[axis + 3], back);
                        placed[axis] = std::min(placed[axis], p[axis]);
                        placed[axis + 3] = std::max(placed[axis + 3], p[axis]);
                    }
                }
            float nearest = 1e9f, nearestPlaced = 1e9f;
            const auto [first, last] = boxes.equal_range(part.node);
            for (auto box = first; box != last; ++box) {
                float off = 0, offPlaced = 0;
                for (std::size_t axis = 0; axis < 3; ++axis) {
                    off = std::max({off, box->second[axis] - own[axis], own[axis + 3] - box->second[axis + 3]});
                    offPlaced = std::max({offPlaced, box->second[axis] - placed[axis], placed[axis + 3] - box->second[axis + 3]});
                }
                nearest = std::min(nearest, off);
                nearestPlaced = std::min(nearestPlaced, offPlaced);
            }
            // (What turns towards the camera, the glow of a lamp say, isn't where its corners are.)
            const bool isFlat = part.shader.contains("Flare") || part.shader.contains("Sprite");
            if (const auto& reach = mesh->nodes[static_cast<std::size_t>(part.node)].reach; reach && !isFlat) {
                float off = 0;
                for (std::size_t axis = 0; axis < 3; ++axis)
                    off = std::max({off, (*reach)[axis] - own[axis], own[axis + 3] - (*reach)[axis + 3]});
                ++named;
                if (off > 0.02f) {
                    ++strangers;
                    whose += std::format("{}: {} by {:.2f} m\n", (*pak)->entries()[i].path, part.name, off);
                }
            }
            ++parts;
            if (std::min(nearest, nearestPlaced) > 0.02f) {
                ++outside;
                which += std::format("{}: {} by {:.2f} m or {:.2f}\n", (*pak)->entries()[i].path, part.name, nearest, nearestPlaced);
            }
        }
    }
    INFO(outside << " of " << parts << "\n" << which.substr(0, 4000));
    INFO(strangers << " of " << named << "\n" << whose.substr(0, 4000));
    CHECK(models > 1500);
    CHECK(parts > 13'000);
    CHECK(outside == 0);
    CHECK(named > 13'000);
    CHECK(strangers == 0);
}

TEST_CASE("Every real Blur text file survives load + save byte for byte (set BLUR_DIR to enable)")
{
    const char* dir = std::getenv("BLUR_DIR");
    if (!dir) {
        SUCCEED("BLUR_DIR not set; skipping");
        return;
    }
    std::size_t checked = 0;
    for (const char* name : {"gamedata.pak", "root.pak"}) {
        auto pak = PakArchive::open(std::filesystem::path(dir) / "cache" / name);
        REQUIRE(pak);
        const auto entries = (*pak)->entries();
        for (std::size_t i = 0; i < entries.size(); ++i) {
            const std::string ext = extensionOf(entries[i].path);
            if (ext != "csv" && ext != "txt" && ext != "wbl")
                continue;
            const ByteBuffer original = (*pak)->read(i).value();
            auto doc = decodeText(original);
            REQUIRE(doc);
            auto saved = encodeText(*doc);
            REQUIRE(saved);
            INFO(entries[i].path);
            CHECK(*saved == original);
            ++checked;
        }
    }
    CHECK(checked > 400); // 480 event tables, the UTF-16 .txt files and the bank list
}

TEST_CASE("Every real Blur audio bank rebuilds byte for byte (set BLUR_DIR to enable)")
{
    const char* dir = std::getenv("BLUR_DIR");
    if (!dir) {
        SUCCEED("BLUR_DIR not set; skipping");
        return;
    }
    std::size_t checked = 0;
    for (const auto& entry : std::filesystem::directory_iterator(std::filesystem::path(dir) / "cache")) {
        if (entry.path().extension() != ".pak")
            continue;
        auto pak = PakArchive::open(entry.path());
        REQUIRE(pak);
        const auto entries = (*pak)->entries();
        for (std::size_t i = 0; i < entries.size(); ++i) {
            if (extensionOf(entries[i].path) != "baf")
                continue;
            const ByteBuffer original = (*pak)->read(i).value();
            INFO(entries[i].path);
            auto rebuilt = BafFormat().rebuild(original, {});
            REQUIRE(rebuilt);
            CHECK(*rebuilt == original);
            ++checked;
        }
    }
    CHECK(checked >= 193); // every bank in the game's archives
}

TEST_CASE("Real Blur materials bind the model's own textures (set BLUR_DIR to enable)")
{
    const char* dir = std::getenv("BLUR_DIR");
    if (!dir) {
        SUCCEED("BLUR_DIR not set; skipping");
        return;
    }
    auto pak = PakArchive::open(std::filesystem::path(dir) / "cache" / "root.pak");
    REQUIRE(pak);
    const auto entries = (*pak)->entries();
    const auto load = [&](std::string_view suffix) {
        const auto it = std::ranges::find_if(entries, [&](const auto& e) { return e.path.ends_with(suffix); });
        REQUIRE(it != entries.end());
        auto mesh = ModelDecoder().decode((*pak)->read(static_cast<std::size_t>(it - entries.begin())).value());
        REQUIRE(mesh);
        return std::move(*mesh);
    };
    const auto slot = [](const Mesh::Part& part, std::string_view name) {
        const auto it = std::ranges::find_if(part.textures, [&](const Mesh::TextureSlot& s) { return s.name == name; });
        return it == part.textures.end() ? -2 : it->texture;
    };

    // A lamp post: two diffuse/material pairs and a light flare, numbered in file order.
    const Mesh lamp = load("uk_london_hackney/lampostsandtrafficlights/lamposta.model");
    REQUIRE(lamp.textures.size() == 5);
    CHECK(lamp.textures[4].name == "lightflare_diff");
    const auto flare = std::ranges::find_if(lamp.parts, [](const Mesh::Part& p) { return p.shader == "LightFlare.fx"; });
    REQUIRE(flare != lamp.parts.end());
    CHECK(slot(*flare, "g_tColour") == 4);

    // The Audi: every visible part has its material's values, and texture indices
    // go through its texture table to keyed and streamed textures alike.
    const Mesh audi = load("models/vehicles/audi_s3_stock.model");
    CHECK(audi.textures.size() == 15);
    std::size_t visible = 0, withValues = 0;
    for (const Mesh::Part& p : audi.parts) {
        if (audi.isHelper(p) || p.shadow)
            continue;
        ++visible;
        withValues += !p.textures.empty() || !p.constants.empty();
        for (const Mesh::TextureSlot& s : p.textures)
            CHECK(s.texture >= 0);
    }
    CHECK(withValues == visible);
    CHECK(audi.textures[0].name == "paintdent");
    const auto named = [&](const char* shader, std::string_view slotName) -> std::string {
        const auto part = std::ranges::find_if(audi.parts, [&](const Mesh::Part& p) { return p.shader == shader; });
        REQUIRE(part != audi.parts.end());
        const int t = slot(*part, slotName);
        return t >= 0 ? audi.textures[static_cast<std::size_t>(t)].name : "";
    };
    CHECK(named("veh_Paint_a.fx", "g_DentTexture") == "paintdent");       // keyed
    CHECK(named("veh_Paint_a.fx", "g_ScratchTexture") == "audis3_scratch"); // streamed
    CHECK(named("veh_Paint_a.fx", "g_BumpTexture") == "petrol_bump");
    CHECK(named("veh_Light_c.fx", "g_sOffTexture") == "audis3_2");
    CHECK(named("veh_Matt_c_f_h.fx", "g_MeshTexture") == "tyretred");

    // Textures that share a name stay separate (the Baja Beetle has three DefaultColours).
    const Mesh baja = load("models/vehicles/volkswagen_beetle_offroad.model");
    CHECK(std::ranges::count_if(baja.textures, [](const Mesh::Texture& t) { return t.name == "DefaultColour"; }) == 3);
}

TEST_CASE("Every real Blur model's textures replace in place (set BLUR_DIR to enable)")
{
    const char* dir = std::getenv("BLUR_DIR");
    if (!dir) {
        SUCCEED("BLUR_DIR not set; skipping");
        return;
    }
    auto pak = PakArchive::open(std::filesystem::path(dir) / "cache" / "root.pak");
    REQUIRE(pak);
    const auto entries = (*pak)->entries();
    const ModelTextureDictionary dictionary;
    std::size_t models = 0, textures = 0;
    for (std::size_t i = 0; i < entries.size(); ++i) {
        const std::string ext = extensionOf(entries[i].path);
        if (ext != "model" && ext != "particlemesh")
            continue;
        const ByteBuffer original = (*pak)->read(i).value();
        if (!dictionary.canRead(ext, original))
            continue;
        INFO(entries[i].path);
        auto list = dictionary.list(original);
        REQUIRE(list);
        if (list->empty())
            continue;
        ++models;
        for (std::size_t t = 0; t < list->size(); ++t) {
            auto pixels = dictionary.surfaces(original, t);
            REQUIRE(pixels);
            CHECK(pixels->width == (*list)[t].width);
            CHECK(pixels->mipCount == (*list)[t].mipCount);
            // Writing a texture's own pixels back changes nothing...
            auto same = dictionary.replace(original, t, *pixels);
            REQUIRE(same);
            CHECK(*same == original);
            ++textures;
        }
        // ...and a changed texture reads back changed, everything else intact.
        auto pixels = dictionary.surfaces(original, 0).value();
        for (std::size_t b = 0; b < pixels.data.size(); ++b)
            pixels.data[b] = static_cast<std::byte>(b * 7);
        auto changed = dictionary.replace(original, 0, pixels);
        REQUIRE(changed);
        CHECK(changed->size() == original.size());
        CHECK(dictionary.surfaces(*changed, 0).value().data == pixels.data);
        if (list->size() > 1)
            CHECK(dictionary.surfaces(*changed, 1).value().data == dictionary.surfaces(original, 1).value().data);
        // The wrong size is refused.
        pixels.width *= 2;
        CHECK_FALSE(dictionary.replace(original, 0, pixels));
    }
    CHECK(models > 500);
    CHECK(textures > models);
}

TEST_CASE("Every real Blur texture rebuilds byte for byte (set BLUR_DIR to enable)")
{
    const char* dir = std::getenv("BLUR_DIR");
    if (!dir) {
        SUCCEED("BLUR_DIR not set; skipping");
        return;
    }
    const TextureDecoder decoder;
    std::size_t checked = 0, dds = 0;
    for (const auto& entry : std::filesystem::directory_iterator(std::filesystem::path(dir) / "cache")) {
        if (entry.path().extension() != ".pak")
            continue;
        auto pak = PakArchive::open(entry.path());
        REQUIRE(pak);
        const auto entries = (*pak)->entries();
        for (std::size_t i = 0; i < entries.size(); ++i) {
            const std::string ext = extensionOf(entries[i].path);
            if (ext != "texture" && ext != "dds")
                continue;
            const ByteBuffer original = (*pak)->read(i).value();
            INFO(entries[i].path);
            if (ext == "dds") { // plain .dds: the pixels read back as they were written
                auto s = image::readDds(original);
                REQUIRE(s);
                if (s->layers != 1 && s->layers != 6)
                    continue; // volume textures (colour look-up tables) aren't written
                auto written = image::writeDds(*s);
                REQUIRE(written);
                CHECK(image::readDds(*written)->data == s->data);
                ++dds;
                continue;
            }
            auto surfaces = decoder.surfaces(original);
            REQUIRE(surfaces);
            // Every stored level decodes on its own (the preview's mip / face pickers).
            for (std::uint32_t l = 0; l < surfaces->layers; ++l)
                for (std::uint32_t m = 0; m < surfaces->mipCount; ++m)
                    CHECK(image::decodeLevel(*surfaces, l, m));
            auto rebuilt = decoder.rebuild(original, *surfaces);
            REQUIRE(rebuilt);
            CHECK(*rebuilt == original);
            ++checked;
        }
    }
    CHECK(checked >= 321); // every .texture in the game's archives
    CHECK(dds > 0);
}

namespace {

/// A tiny audio entity: a control input, a rolloff fed by it and a product of both.
ByteBuffer buildAudioEntity()
{
    test::Writer w;
    w.put("JBOA");
    w.put<std::uint16_t>(11);
    w.put<std::uint16_t>(2);
    w.put<std::uint32_t>(0); // string pool offset, patched below
    w.put<std::uint32_t>(0); // entity name: "Test"
    w.put<std::uint32_t>(3); // components
    w.put<std::uint32_t>(6); // update rate
    // #0 ControlInput "Speed"
    w.put<std::uint32_t>(0x06);
    w.put<std::uint32_t>(5);
    // #1 Rolloff "Fade": input #0:0, five parameters
    w.put<std::uint32_t>(0x18);
    w.put<std::uint32_t>(11);
    w.put<std::uint16_t>(0);
    w.put<std::uint16_t>(0);
    for (float f : {1.0f, 1.0f, 1.0f, 10.0f, 300.0f}) {
        w.put<std::uint32_t>(0x0000ffff);
        w.put<std::uint32_t>(std::bit_cast<std::uint32_t>(f));
    }
    // #2 Product "Gain": two items, the second fed by #1:0
    w.put<std::uint32_t>(0x25);
    w.put<std::uint32_t>(16);
    w.put<std::uint16_t>(2);
    w.put<std::uint16_t>(0);
    w.put<std::uint32_t>(0x0000ffff);
    w.put<std::uint32_t>(std::bit_cast<std::uint32_t>(0.5f));
    w.put<std::uint16_t>(1);
    w.put<std::uint16_t>(0);
    w.put<std::uint32_t>(0);
    const auto pool = static_cast<std::uint32_t>(w.bytes.size());
    w.put("Test", true);
    w.put("Speed", true);
    w.put("Fade", true);
    w.put("Gain", true);
    w.patch<std::uint32_t>(8, pool);
    return w.bytes;
}

} // namespace

namespace {

/// The graph of an engine with one loop, which is played twice as fast at 10,000 revs.
ByteBuffer buildEngine(std::string_view mixer)
{
    test::Writer w;
    std::string pool;
    const auto text = [&](std::string_view words) {
        w.put(static_cast<std::uint32_t>(pool.size()));
        pool.append(words).push_back('\0');
    };
    const auto number = [&](float value) { w.put(std::bit_cast<std::uint32_t>(value)); };
    const auto counts = [&](std::uint16_t first, std::uint16_t second) {
        w.put(first);
        w.put(second);
    };
    const auto linked = [&](std::uint16_t part) { // (with what counts if there is no such part)
        counts(part, 0);
        number(0);
    };
    const auto fixed = [&](float value) {
        counts(0xFFFF, 0);
        number(value);
    };
    w.put("JBOA");
    counts(11, 2);
    w.put<std::uint32_t>(0);
    text("Engine");
    w.put<std::uint32_t>(4);
    w.put<std::uint32_t>(6);
    // #0 the revs
    w.put<std::uint32_t>(0x00);
    text("RPMInput");
    number(0);
    // #1 a curve from (0, 0) to (1, 2)
    w.put<std::uint32_t>(0x15);
    text("Speed");
    counts(0, 0);
    fixed(0);
    counts(2, 0);
    for (const float x : {0.0f, 1.0f}) {
        number(x);
        fixed(2 * x);
    }
    // #2 the loop: its bank and its name, speed, decibels, volume
    w.put<std::uint32_t>(0x3F);
    text("Loop");
    text("TestBank");
    text("engine_loop");
    fixed(0);
    linked(1);
    fixed(-6);
    fixed(1);
    fixed(0);
    counts(0xFFFF, 0);
    counts(0, 0);
    // #3 the mixer with one channel
    w.put<std::uint32_t>(0x44);
    text(mixer);
    fixed(0);
    fixed(1);
    counts(0, 1);
    fixed(0);
    fixed(1);
    counts(2, 0);
    w.patch<std::uint32_t>(8, static_cast<std::uint32_t>(w.bytes.size()));
    w.put(pool);
    return w.bytes;
}

} // namespace

TEST_CASE("An engine is revved as its graphs say")
{
    std::vector<std::int16_t> tone;
    for (int i = 0; i < 48'000; ++i)
        tone.push_back(static_cast<std::int16_t>(12'000 * std::sin(2 * std::numbers::pi * 200 * i / 48'000)));
    std::map<std::string, ByteBuffer> files{{"audio/dat/a_engine.dat", buildEngine("EngineMixer")}, {"audio/dat/a_exhaust.dat", buildEngine("ExhaustMixer")},
                                            {"audio/testbank.baf", buildBank(baf::encodeAdpcm(tone, 1), 1, 48'000, ByteBuffer(32))}};
    const auto read = [&](const std::string& path) -> Result<ByteBuffer> {
        const auto file = files.find(path);
        return file != files.end() ? Result<ByteBuffer>(file->second) : fail(ErrorCode::NotFound, "no {}", path);
    };
    const auto engine = EngineSound::open("a_engine.dat", "a_exhaust.dat", read);
    REQUIRE(engine);
    CHECK(engine->highestRevs() == 5'000);

    const auto steady = [&](float revs, bool isToLimit) {
        auto sound = engine->inShowroom({.revs = {{0, revs}, {1, revs}}, .throttle = {{0, 1}}, .volume = {}, .isToLimit = isToLimit});
        REQUIRE(sound);
        CHECK(sound->frames() == 48'000);
        CHECK(sound->channels == 2);
        return std::move(*sound);
    };
    const auto pitch = [](const AudioClip& sound) { // how often it goes up through nothing
        int count = 0;
        for (std::size_t i = 2; i < sound.samples.size(); i += 2)
            count += sound.samples[i - 2] < 0 && sound.samples[i] >= 0;
        return count;
    };
    CHECK(std::abs(pitch(steady(0.5f, false)) - 200) <= 3);
    CHECK(std::abs(pitch(steady(0.25f, false)) - 100) <= 3);
    CHECK(std::abs(pitch(steady(1, true)) - 200) <= 3); // the highest revs of this engine
    // However loud its loops are, it is as loud as the game's cars there: 15 decibels below the loudest there is.
    double sum = 0;
    const AudioClip sound = steady(0.5f, false);
    for (std::size_t i = sound.samples.size() / 2; i < sound.samples.size(); ++i)
        sum += double{sound.samples[i] / 32768.0} * (sound.samples[i] / 32768.0);
    CHECK(std::abs(10 * std::log10(sum / static_cast<double>(sound.samples.size() / 2)) + 15) < 0.5);

    CHECK_FALSE(engine->inShowroom({}));
    CHECK_FALSE(EngineSound::open("b_engine.dat", "a_exhaust.dat", read));
    for (std::size_t size = 0; size < files.at("audio/dat/a_engine.dat").size(); size += 5) { // damaged: an error or silence, nothing worse
        const ByteBuffer whole = files.at("audio/dat/a_engine.dat");
        files["audio/dat/c_engine.dat"].assign(whole.begin(), whole.begin() + static_cast<std::ptrdiff_t>(size));
        if (const auto damaged = EngineSound::open("c_engine.dat", "a_exhaust.dat", read))
            CHECK(damaged->inShowroom({.revs = {{0, 0.5f}, {0.2f, 0.5f}}, .throttle = {}, .volume = {}}));
    }
}

TEST_CASE("Blur audio entities parse and decompile to readable text")
{
    const ByteBuffer data = buildAudioEntity();
    auto e = parseAudioEntity(data);
    REQUIRE(e);
    CHECK(e->name == "Test");
    CHECK(e->updateRate == 6);
    REQUIRE(e->components.size() == 3);
    CHECK(e->components[1].typeName == "Rolloff");
    CHECK(e->components[1].name == "Fade");
    CHECK(e->components[2].offset + e->components[2].size == e->poolOffset);

    auto text = decompileAudioEntity(data);
    REQUIRE(text);
    CHECK(text->find("#1 Rolloff \"Fade\"") != std::string::npos);
    CHECK(text->find("input 1   #0:0 Speed") != std::string::npos);
    CHECK(text->find("param 5   = 300") != std::string::npos);
    CHECK(text->find("param 1   <- #1:0 Fade (default 0)") != std::string::npos);

    AudioEntityDecompiler decompiler;
    CHECK(decompiler.canDecompile("dat", data));
    CHECK_FALSE(decompiler.canDecompile("dat", asBytes("BANK and more bytes here.")));
    auto tree = AudioEntityStructureParser().parse(data);
    REQUIRE(tree);
    CHECK(tree->children[1].children.size() == 3);

    // Numbers can be edited and written back; links can't.
    REQUIRE(decompiler.canRecompile());
    auto same = decompiler.recompile(data, *text, {});
    REQUIRE(same);
    CHECK(*same == data);
    std::string edited = *text;
    edited.replace(edited.find("param 5   = 300"), 15, "param 5   = 450.5");
    edited.replace(edited.find("(default 0)"), 11, "(default 0.25)");
    edited.replace(edited.find("update_rate 6"), 13, "update_rate 3");
    auto rebuilt = decompiler.recompile(data, edited, {});
    REQUIRE(rebuilt);
    CHECK(rebuilt->size() == data.size());
    auto again = decompileAudioEntity(*rebuilt);
    REQUIRE(again);
    CHECK(again->find("param 5   = 450.5") != std::string::npos);
    CHECK(again->find("<- #1:0 Fade (default 0.25)") != std::string::npos);
    CHECK(parseAudioEntity(*rebuilt)->updateRate == 3);
    std::string relinked = *text;
    relinked.replace(relinked.find("<- #1:0 Fade"), 12, "<- #0:0 Speed");
    auto refused = decompiler.recompile(data, relinked, {});
    REQUIRE_FALSE(refused);
    CHECK(refused.error().message.starts_with("line "));

    ByteBuffer cut(data.begin(), data.begin() + 40); // a record running past the end
    CHECK_FALSE(parseAudioEntity(cut));
    ByteBuffer unknown = data;
    unknown[0x18] = std::byte{0x05}; // a type the game doesn't have
    CHECK_FALSE(parseAudioEntity(unknown));
}

TEST_CASE("Every real Blur audio entity decompiles (set BLUR_DIR to enable)")
{
    const char* dir = std::getenv("BLUR_DIR");
    if (!dir) {
        SUCCEED("BLUR_DIR not set; skipping");
        return;
    }
    auto pak = PakArchive::open(std::filesystem::path(dir) / "cache" / "root.pak");
    REQUIRE(pak);
    const auto entries = (*pak)->entries();
    std::size_t checked = 0;
    for (std::size_t i = 0; i < entries.size(); ++i) {
        if (!entries[i].path.starts_with("audio/dat/"))
            continue;
        const ByteBuffer data = (*pak)->read(i).value();
        INFO(entries[i].path);
        auto e = parseAudioEntity(data);
        REQUIRE(e);
        // every record ends exactly where the next begins, the last at the string pool
        REQUIRE(!e->components.empty());
        CHECK(e->components.back().offset + e->components.back().size == e->poolOffset);
        auto text = decompileAudioEntity(data);
        REQUIRE(text);
        CHECK(text->find("entity \"" + e->name + "\"") != std::string::npos);
        // The text compiles back to the same file.
        auto same = AudioEntityDecompiler().recompile(data, *text, {});
        REQUIRE(same);
        CHECK(*same == data);
        ++checked;
    }
    CHECK(checked == 365);
}
