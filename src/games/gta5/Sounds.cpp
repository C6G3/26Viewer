// GTA V ".awc" sound files.
//
//   "ADAT" u16 version (1)  u16 flags  u32 streams  u32 size of this header
//          flags: 1 = u16 per stream follows (number of its first chunk), 2 = each sound's data is locked,
//          4 = one long sound with several channels, 8 = its blocks are locked; high byte 0xFF
//   then per stream: u32 = id (29 bits: the low bits of its name's hash) | number of chunks << 29
//   then per chunk:  u64 = offset (28 bits) | size (28 bits) | kind (8 bits: the low byte of its name's hash)
//   A file that doesn't begin with "ADAT" is locked as a whole.
//
// Chunks: format  u32 samples, i32 loop point (-1: none), u16 rate, i16 headroom, u16 loop begin, u16 loop end,
//                 u16 play end, u8 play begin, u8 codec (0 = PCM16, 4 = ADPCM), and mostly u16 loudest value of the
//                 first 4096 samples, u16 ?
//         peak    u16 loudest value (2 * |sample|) of each further 4096 samples
//         data    the samples
//         streamformat  u32 blocks, u32 bytes per block, u32 channels, then per channel: u32 id, u32 samples,
//                 i16 headroom, u16 rate, u8 codec, 3 unused
//         seektable     u32 first sample of each block
//   and others for engines (grains, loops), speech (gestures), music (midi, markers).
//
// A block of a long sound: per channel u32 first small block, u32 small blocks, 0, u32 samples, 0, 0; then per
// channel and small block u32 first sample; filled up to 2048 bytes; then per channel its small blocks of ADPCM.
//
// The layout is from CodeWalker's AwcFile.cs (dexyfex); checked against the game's 7,600 files.

#include "Sounds.hpp"

#include "KeyFinder.hpp"
#include "Names.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <format>

namespace viewer::games::gta5 {

namespace awc {

namespace {

constexpr std::array<int, 16> kIndexSteps{-1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8};
constexpr std::array<int, 89> kSteps{
    7,    8,    9,    10,   11,   12,   13,   14,   16,   17,   19,   21,    23,    25,    28,    31,    34,    37,
    41,   45,   50,   55,   60,   66,   73,   80,   88,   97,   107,  118,   130,   143,   157,   173,   190,   209,
    230,  253,  279,  307,  337,  371,  408,  449,  494,  544,  598,  658,   724,   796,   876,   963,   1060,  1166,
    1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660,  4026,  4428,  4871,  5358,  5894,  6484,
    7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767};

/// What a decoder carries from one sample to the next.
struct State {
    int value = 0;
    int index = 0;

    int next(unsigned code) noexcept
    {
        const int step = kSteps[static_cast<std::size_t>(index)];
        const int change = (step >> 3) + (code & 4 ? step : 0) + (code & 2 ? step >> 1 : 0) + (code & 1 ? step >> 2 : 0);
        value = std::clamp(value + (code & 8 ? -change : change), -32768, 32767);
        index = std::clamp(index + kIndexSteps[code], 0, 88);
        return value;
    }
};

constexpr std::uint32_t kDelta = 0x9E3779B9;

std::uint32_t mix(std::uint32_t before, std::uint32_t after, std::uint32_t sum, std::uint32_t key) noexcept
{
    return ((before >> 5 ^ after << 2) + (after >> 3 ^ before << 4)) ^ ((sum ^ after) + (key ^ before ^ 0x7B3A207F));
}

} // namespace

void unlock(std::span<std::byte> data, const std::array<std::uint32_t, 4>& key) noexcept
{
    const std::size_t count = data.size() / 4;
    if (count < 2)
        return;
    std::vector<std::uint32_t> words(count);
    std::memcpy(words.data(), data.data(), count * 4);
    std::uint32_t sum = kDelta * static_cast<std::uint32_t>(6 + 52 / count);
    std::uint32_t after = words[0];
    for (; sum != 0; sum -= kDelta)
        for (std::size_t i = count; i-- > 0;) {
            const std::uint32_t before = words[i > 0 ? i - 1 : count - 1];
            words[i] -= mix(before, after, sum, key[(i & 3) ^ (sum >> 2 & 3)]);
            after = words[i];
        }
    std::memcpy(data.data(), words.data(), count * 4);
}

void lock(std::span<std::byte> data, const std::array<std::uint32_t, 4>& key) noexcept
{
    const std::size_t count = data.size() / 4;
    if (count < 2)
        return;
    std::vector<std::uint32_t> words(count);
    std::memcpy(words.data(), data.data(), count * 4);
    std::uint32_t before = words[count - 1];
    std::uint32_t sum = 0;
    for (std::size_t round = 6 + 52 / count; round > 0; --round) {
        sum += kDelta;
        for (std::size_t i = 0; i < count; ++i) {
            words[i] += mix(before, words[(i + 1) % count], sum, key[(i & 3) ^ (sum >> 2 & 3)]);
            before = words[i];
        }
    }
    std::memcpy(data.data(), words.data(), count * 4);
}

std::vector<std::int16_t> decodeAdpcm(ByteSpan data, std::size_t samples)
{
    std::vector<std::int16_t> out;
    out.reserve(std::min(samples, data.size() * 2));
    State state;
    for (std::size_t i = 0; i < data.size() && out.size() < samples; ++i) {
        if (i % kBlockBytes == 0) {
            if (i + 4 > data.size())
                break;
            state.index = std::clamp(static_cast<int>(std::to_integer<unsigned>(data[i])), 0, 88);
            state.value = static_cast<std::int16_t>(loadScalar<std::uint16_t>(data, i + 2));
            i += 3;
            continue;
        }
        const unsigned both = std::to_integer<unsigned>(data[i]);
        out.push_back(static_cast<std::int16_t>(state.next(both & 15)));
        if (out.size() < samples)
            out.push_back(static_cast<std::int16_t>(state.next(both >> 4)));
    }
    return out;
}

ByteBuffer encodeAdpcm(std::span<const std::int16_t> samples)
{
    ByteBuffer out;
    out.reserve(samples.size() / 2 + 4 * (samples.size() / kBlockSamples + 1));
    State state;
    for (std::size_t start = 0; start < samples.size(); start += kBlockSamples) {
        state.value = samples[start]; // exact again at the start of each block, as the game's own files are
        out.push_back(static_cast<std::byte>(state.index));
        out.push_back(std::byte{0});
        const auto value = static_cast<std::uint16_t>(static_cast<std::int16_t>(state.value));
        out.push_back(static_cast<std::byte>(value & 0xFF));
        out.push_back(static_cast<std::byte>(value >> 8));
        const std::size_t end = std::min(samples.size(), start + kBlockSamples);
        for (std::size_t i = start; i < end; i += 2) {
            unsigned both = 0;
            for (std::size_t half = 0; half < 2; ++half) {
                const int wanted = i + half < end ? samples[i + half] : state.value;
                // The code whose step comes nearest.
                const int step = kSteps[static_cast<std::size_t>(state.index)];
                const int distance = std::abs(wanted - state.value);
                const unsigned code = static_cast<unsigned>(std::min(distance * 4 / step, 7)) | (wanted < state.value ? 8u : 0u);
                state.next(code);
                both |= code << (4 * half);
            }
            out.push_back(static_cast<std::byte>(both));
        }
    }
    return out;
}

} // namespace awc

namespace {

enum class ChunkKind : std::uint8_t {
    Data = 0x55,
    Format = 0xFA,
    Animation = 0x5C,
    Peak = 0x36,
    Midi = 0x68,
    Gesture = 0x2B,
    Grains = 0x5A,
    Loops = 0xD9,
    Markers = 0xBD,
    StreamFormat = 0x48,
    SeekTable = 0xA3,
};

constexpr std::uint16_t kHasIndices = 1, kLockedSounds = 2, kChannels = 4, kLockedBlocks = 8;
constexpr std::uint32_t kIdMask = 0x1FFFFFFF;
constexpr std::uint32_t kPeakSamples = 4096;

struct Chunk {
    ChunkKind kind = ChunkKind::Data;
    std::uint32_t offset = 0;
    std::uint32_t size = 0;
};

struct Stream {
    std::uint32_t id = 0;
    std::vector<Chunk> chunks;

    [[nodiscard]] const Chunk* chunk(ChunkKind kind) const
    {
        const auto it = std::ranges::find(chunks, kind, &Chunk::kind);
        return it == chunks.end() ? nullptr : &*it;
    }
};

struct Header {
    std::uint16_t version = 1;
    std::uint16_t flags = 0;
    std::uint32_t size = 0;
    std::vector<Stream> streams;
};

/// How a sound or a channel is stored.
struct Coding {
    std::uint32_t id = 0;
    std::uint32_t samples = 0;
    std::uint16_t rate = 0;
    std::uint8_t codec = 0;
    std::int32_t loop = -1;
};

constexpr std::uint8_t kPcm = 0, kAdpcm = 4;

/// The name of a stream: its id is only the low 29 bits of the name's hash.
std::string streamName(std::uint32_t id)
{
    for (std::uint32_t top = 0; top < 8; ++top)
        if (std::string name = names::find(id | top << 29); !name.empty())
            return name;
    return std::format("0x{:08X}", id);
}

std::string_view codecName(std::uint8_t codec)
{
    return codec == kPcm ? "PCM" : codec == kAdpcm ? "ADPCM" : "unknown";
}

bool isOpen(ByteSpan data)
{
    return data.size() >= 16 && std::memcmp(data.data(), "ADAT", 4) == 0;
}

Result<std::array<std::uint32_t, 4>> soundKey()
{
    const auto keys = keysFor({});
    if (!keys)
        return std::unexpected(keys.error());
    return (*keys)->sound;
}

Result<Header> readHeader(const ByteSource& source)
{
    auto start = source.read(0, 16);
    if (!start)
        return std::unexpected(start.error());
    if (!isOpen(*start))
        return fail(ErrorCode::InvalidFormat, "not a sound file (no ADAT header)");
    Header header;
    header.version = loadScalar<std::uint16_t>(*start, 4);
    header.flags = loadScalar<std::uint16_t>(*start, 6);
    const auto count = loadScalar<std::uint32_t>(*start, 8);
    header.size = loadScalar<std::uint32_t>(*start, 12);
    const std::size_t first = 16 + (header.flags & kHasIndices ? 2 * std::size_t{count} : 0);
    if (header.size > source.size() || first + 4 * std::size_t{count} > header.size)
        return fail(ErrorCode::InvalidFormat, "a sound file with {} streams needs a longer header", count);
    const auto table = source.read(0, header.size);
    if (!table)
        return std::unexpected(table.error());
    std::size_t at = first + 4 * std::size_t{count};
    for (std::uint32_t i = 0; i < count; ++i) {
        const auto word = loadScalar<std::uint32_t>(*table, first + 4 * std::size_t{i});
        Stream stream{word & kIdMask, {}};
        for (std::uint32_t c = 0; c < word >> 29; ++c, at += 8) {
            if (at + 8 > table->size())
                return fail(ErrorCode::InvalidFormat, "the sound file's list of chunks is cut short");
            const auto packed = loadScalar<std::uint64_t>(*table, at);
            const Chunk chunk{static_cast<ChunkKind>(packed >> 56), static_cast<std::uint32_t>(packed & 0x0FFFFFFF),
                              static_cast<std::uint32_t>(packed >> 28 & 0x0FFFFFFF)};
            if (std::uint64_t{chunk.offset} + chunk.size > source.size())
                return fail(ErrorCode::InvalidFormat, "a chunk of the sound {} lies outside the file", streamName(stream.id));
            stream.chunks.push_back(chunk);
        }
        header.streams.push_back(std::move(stream));
    }
    return header;
}

Result<Coding> readCoding(const ByteSource& source, const Stream& stream)
{
    const Chunk* format = stream.chunk(ChunkKind::Format);
    if (!format || format->size < 20)
        return fail(ErrorCode::InvalidFormat, "the sound {} has no format", streamName(stream.id));
    const auto data = source.read(format->offset, 20);
    if (!data)
        return std::unexpected(data.error());
    return Coding{stream.id, loadScalar<std::uint32_t>(*data, 0), loadScalar<std::uint16_t>(*data, 8),
                  std::to_integer<std::uint8_t>((*data)[19]), static_cast<std::int32_t>(loadScalar<std::uint32_t>(*data, 4))};
}

Result<std::vector<std::int16_t>> decodeSamples(ByteSpan data, const Coding& coding)
{
    if (coding.codec == kAdpcm)
        return awc::decodeAdpcm(data, coding.samples);
    if (coding.codec != kPcm)
        return fail(ErrorCode::Unsupported, "sounds of kind {} can't be played yet", coding.codec);
    std::vector<std::int16_t> out(std::min<std::size_t>(data.size() / 2, coding.samples));
    if (!out.empty())
        std::memcpy(out.data(), data.data(), out.size() * 2);
    return out;
}

/// A file with one long sound: first all channels together, then each on its own.
struct LongSound {
    const Chunk* data = nullptr;
    std::uint32_t blocks = 0;
    std::uint32_t blockSize = 0;
    std::vector<Coding> channels;
};

class SoundFile final : public SoundBank {
public:
    SoundFile(std::shared_ptr<const ByteSource> source, Header header) : m_source(std::move(source)), m_header(std::move(header))
    {
    }

    Result<void> read()
    {
        return m_header.flags & kChannels ? readLong() : readShort();
    }

    std::string_view formatName() const noexcept override { return "GTA V sounds"; }
    std::span<const SoundInfo> sounds() const noexcept override { return m_infos; }

    Result<AudioClip> decode(std::size_t index) const override
    {
        if (index >= m_infos.size())
            return fail(ErrorCode::NotFound, "sound {} out of range", index);
        if (m_long.data)
            return decodeLong(index);
        const auto& [chunk, coding] = m_sounds[index];
        auto data = m_source->read(chunk.offset, chunk.size);
        if (!data)
            return std::unexpected(data.error());
        if (m_header.flags & kLockedSounds) {
            const auto key = soundKey();
            if (!key)
                return std::unexpected(key.error());
            awc::unlock(*data, *key);
        }
        auto samples = decodeSamples(*data, coding);
        if (!samples)
            return std::unexpected(samples.error());
        return AudioClip{coding.rate, 1, std::move(*samples)};
    }

    PropertyList describe() const override
    {
        PropertyList out;
        double seconds = 0;
        for (std::size_t i = m_long.data ? 1 : 0; i < m_infos.size(); ++i)
            seconds += m_infos[i].seconds();
        if (m_long.data) {
            out.push_back({"Kind", std::format("One long sound with {} channel(s)", m_long.channels.size())});
            out.push_back({"Blocks", std::format("{} of {} bytes", m_long.blocks, m_long.blockSize)});
        } else {
            out.push_back({"Kind", std::format("{} separate sound(s), {:.1f} s in all", m_infos.size(), seconds)});
        }
        const bool locked = m_header.flags & (kLockedSounds | kLockedBlocks);
        out.push_back({"Locked", locked ? "The sound data (26Viewer unlocks it)" : "No"});
        return out;
    }

private:
    Result<void> readShort()
    {
        for (const Stream& stream : m_header.streams) {
            const Chunk* data = stream.chunk(ChunkKind::Data);
            if (!data || !stream.chunk(ChunkKind::Format))
                continue; // music notes, say
            const auto coding = readCoding(*m_source, stream);
            if (!coding)
                return std::unexpected(coding.error());
            m_sounds.emplace_back(*data, *coding);
            m_infos.push_back({streamName(stream.id), coding->rate, 1, coding->samples, coding->loop >= 0,
                               std::string(codecName(coding->codec)), data->size});
        }
        return {};
    }

    Result<void> readLong()
    {
        for (const Stream& stream : m_header.streams) {
            const Chunk* format = stream.chunk(ChunkKind::StreamFormat);
            const Chunk* data = stream.chunk(ChunkKind::Data);
            if (!format || !data || format->size < 12)
                continue;
            const auto bytes = m_source->read(format->offset, format->size);
            if (!bytes)
                return std::unexpected(bytes.error());
            m_long = {data, loadScalar<std::uint32_t>(*bytes, 0), loadScalar<std::uint32_t>(*bytes, 4), {}};
            const auto channels = loadScalar<std::uint32_t>(*bytes, 8);
            if (channels > 64 || 12 + 16 * std::size_t{channels} > bytes->size() || m_long.blockSize == 0)
                return fail(ErrorCode::InvalidFormat, "a sound with {} channels", channels);
            for (std::size_t at = 12; at < 12 + 16 * std::size_t{channels}; at += 16)
                m_long.channels.push_back({loadScalar<std::uint32_t>(*bytes, at) & kIdMask,
                                           loadScalar<std::uint32_t>(*bytes, at + 4), loadScalar<std::uint16_t>(*bytes, at + 10),
                                           std::to_integer<std::uint8_t>((*bytes)[at + 12]), -1});
            break;
        }
        if (!m_long.data || m_long.channels.empty())
            return fail(ErrorCode::InvalidFormat, "the sound file has no sound");
        const Coding& first = m_long.channels.front();
        const std::size_t count = m_long.channels.size();
        m_infos.push_back({count > 1 ? std::format("all {} channels", count) : streamName(first.id), first.rate,
                           static_cast<std::uint16_t>(std::min<std::size_t>(count, 2)), first.samples, false,
                           std::string(codecName(first.codec)), m_long.data->size});
        if (count > 1)
            for (const Coding& channel : m_long.channels)
                m_infos.push_back({streamName(channel.id), channel.rate, 1, channel.samples, false,
                                   std::string(codecName(channel.codec)), m_long.data->size / count});
        return {};
    }

    /// The samples of the wanted channels (all, or one), channel by channel.
    Result<std::vector<std::vector<std::int16_t>>> readChannels(std::size_t first, std::size_t count) const
    {
        std::array<std::uint32_t, 4> key{};
        if (m_header.flags & kLockedBlocks) {
            const auto found = soundKey();
            if (!found)
                return std::unexpected(found.error());
            key = *found;
        }
        const std::size_t channels = m_long.channels.size();
        std::vector<std::vector<std::int16_t>> out(count);
        for (std::uint32_t b = 0; b < m_long.blocks; ++b) {
            const std::uint64_t start = std::uint64_t{b} * m_long.blockSize;
            if (start >= m_long.data->size)
                break;
            auto block = m_source->read(m_long.data->offset + start,
                                        static_cast<std::size_t>(std::min<std::uint64_t>(m_long.blockSize, m_long.data->size - start)));
            if (!block)
                return std::unexpected(block.error());
            if (m_header.flags & kLockedBlocks)
                awc::unlock(*block, key);
            // The channels' lines, and the first samples of all small blocks, which aren't needed.
            if (24 * channels > block->size())
                return fail(ErrorCode::InvalidFormat, "block {} is too short for {} channels", b, channels);
            std::size_t small = 0;
            for (std::size_t c = 0; c < channels; ++c)
                small += loadScalar<std::uint32_t>(*block, 24 * c + 4);
            std::size_t at = 24 * channels + 4 * small;
            at += (awc::kBlockBytes - at % awc::kBlockBytes) % awc::kBlockBytes;
            for (std::size_t c = 0; c < channels; ++c) {
                const std::size_t bytes = std::size_t{loadScalar<std::uint32_t>(*block, 24 * c + 4)} * awc::kBlockBytes;
                if (at + bytes > block->size())
                    return fail(ErrorCode::InvalidFormat, "block {} is too short for its samples", b);
                if (c >= first && c < first + count) {
                    Coding coding = m_long.channels[c];
                    std::vector<std::int16_t>& channel = out[c - first];
                    coding.samples = std::min(loadScalar<std::uint32_t>(*block, 24 * c + 12),
                                              coding.samples - std::min<std::uint32_t>(coding.samples,
                                                                                       static_cast<std::uint32_t>(channel.size())));
                    const auto samples = decodeSamples(ByteSpan(*block).subspan(at, bytes), coding);
                    if (!samples)
                        return std::unexpected(samples.error());
                    channel.insert(channel.end(), samples->begin(), samples->end());
                }
                at += bytes;
            }
        }
        return out;
    }

    Result<AudioClip> decodeLong(std::size_t index) const
    {
        const std::size_t count = m_long.channels.size();
        const bool all = index == 0;
        auto channels = readChannels(all ? 0 : index - 1, all ? count : 1);
        if (!channels)
            return std::unexpected(channels.error());
        AudioClip clip;
        clip.sampleRate = m_infos[index].sampleRate;
        clip.channels = m_infos[index].channels;
        if (channels->size() == 1) {
            clip.samples = std::move(channels->front());
            return clip;
        }
        const std::size_t frames = std::ranges::max(*channels, {}, &std::vector<std::int16_t>::size).size();
        clip.samples.resize(2 * frames);
        for (std::size_t side = 0; side < 2; ++side) {
            std::vector<const std::vector<std::int16_t>*> heard;
            for (std::size_t c = 0; c < count; ++c)
                if (sideOf(c) != 1 - static_cast<int>(side))
                    heard.push_back(&(*channels)[c]);
            for (std::size_t i = 0; i < frames; ++i) {
                int sum = 0;
                for (const auto* channel : heard)
                    sum += i < channel->size() ? (*channel)[i] : 0;
                clip.samples[2 * i + side] = static_cast<std::int16_t>(std::clamp(sum, -32768, 32767));
            }
        }
        return clip;
    }

    /// Where a channel is heard: 0 left, 1 right, -1 both. Its name says so; two unknown ones are left and right.
    [[nodiscard]] int sideOf(std::size_t channel) const
    {
        const auto named = [this](std::size_t c) {
            const std::string name = streamName(m_long.channels[c].id);
            return name.ends_with("_left") || name.ends_with(".l")    ? 0
                   : name.ends_with("_right") || name.ends_with(".r") ? 1
                                                                      : -1;
        };
        const int side = named(channel);
        return side < 0 && m_long.channels.size() == 2 && named(1 - channel) < 0 ? static_cast<int>(channel) : side;
    }

    std::shared_ptr<const ByteSource> m_source;
    Header m_header;
    std::vector<std::pair<Chunk, Coding>> m_sounds; ///< Where the samples are, and how they are stored.
    LongSound m_long;
    std::vector<SoundInfo> m_infos;
};

} // namespace

bool SoundFileFormat::canOpen(std::string_view extension, ByteSpan header) const
{
    return extension == "awc" && header.size() >= 16;
}

Result<std::unique_ptr<SoundBank>> SoundFileFormat::open(std::shared_ptr<const ByteSource> source) const
{
    if (source->size() < 16)
        return fail(ErrorCode::InvalidFormat, "too short for a sound file");
    const auto start = source->read(0, 16);
    if (!start)
        return std::unexpected(start.error());
    if (!isOpen(*start)) { // locked as a whole
        auto all = source->read(0, static_cast<std::size_t>(source->size()));
        if (!all)
            return std::unexpected(all.error());
        const auto key = soundKey();
        if (!key)
            return std::unexpected(key.error());
        awc::unlock(*all, *key);
        source = memorySource(std::move(*all));
    }
    auto header = readHeader(*source);
    if (!header)
        return std::unexpected(header.error());
    auto file = std::make_unique<SoundFile>(std::move(source), std::move(*header));
    if (auto ok = file->read(); !ok)
        return std::unexpected(ok.error());
    return file;
}

Result<ByteBuffer> SoundFileFormat::rebuild(ByteSpan original, const BankChange& change) const
{
    if (!change.additions.empty() || !change.removed.empty() || !change.names.empty())
        return fail(ErrorCode::Unsupported, "{} can only have their sounds replaced so far", name());
    ByteBuffer file(original.begin(), original.end());
    std::array<std::uint32_t, 4> key{};
    const bool lockedWhole = !isOpen(original);
    if (lockedWhole) {
        const auto found = soundKey();
        if (!found)
            return std::unexpected(found.error());
        key = *found;
        awc::unlock(file, key);
    }
    const auto header = readHeader(*memorySource(file));
    if (!header)
        return std::unexpected(header.error());
    if (header->flags & kChannels)
        return fail(ErrorCode::Unsupported, "a long sound with several channels can't be replaced yet");
    if (header->flags & kLockedSounds && !lockedWhole) {
        const auto found = soundKey();
        if (!found)
            return std::unexpected(found.error());
        key = *found;
    }

    /// A chunk to be written, and where it was: chunks keep their order.
    struct Piece {
        ChunkKind kind;
        std::uint32_t place;
        ByteBuffer data;
    };
    std::vector<std::vector<Piece>> streams;
    for (const Stream& stream : header->streams) {
        auto& pieces = streams.emplace_back();
        for (const Chunk& chunk : stream.chunks) {
            const auto bytes = ByteSpan(file).subspan(chunk.offset, chunk.size);
            pieces.push_back({chunk.kind, chunk.offset, ByteBuffer(bytes.begin(), bytes.end())});
        }
    }
    bool aligned = true; // speech is packed without gaps
    const auto write = [&] {
        std::size_t chunks = 0;
        for (const auto& pieces : streams)
            chunks += pieces.size();
        const std::size_t ids = 16 + (header->flags & kHasIndices ? 2 * streams.size() : 0);
        const std::size_t table = ids + 4 * streams.size();
        ByteBuffer out(table + 8 * chunks);
        const auto put = [&out](std::size_t at, const auto& value) { std::memcpy(out.data() + at, &value, sizeof value); };
        std::memcpy(out.data(), "ADAT", 4);
        put(4, header->version);
        put(6, header->flags);
        put(8, static_cast<std::uint32_t>(streams.size()));
        put(12, static_cast<std::uint32_t>(out.size()));
        std::vector<std::pair<const Piece*, std::size_t>> order; // with its line in the table
        for (std::size_t i = 0; i < streams.size(); ++i) {
            if (header->flags & kHasIndices)
                put(16 + 2 * i, static_cast<std::uint16_t>(order.size()));
            put(ids + 4 * i, header->streams[i].id | static_cast<std::uint32_t>(streams[i].size()) << 29);
            for (const Piece& piece : streams[i])
                order.emplace_back(&piece, table + 8 * order.size());
        }
        std::ranges::stable_sort(order, {}, [](const auto& entry) { return entry.first->place; });
        for (const auto& [piece, line] : order) {
            const std::size_t align = !aligned                                                         ? 1
                                      : piece->kind == ChunkKind::Data || piece->kind == ChunkKind::Midi ? 16
                                      : piece->kind == ChunkKind::Markers || piece->kind == ChunkKind::Grains
                                              || piece->kind == ChunkKind::Loops
                                          ? 4
                                          : 1;
            out.resize(out.size() + (align - out.size() % align) % align);
            put(line, std::uint64_t{out.size()} | std::uint64_t{piece->data.size()} << 28
                          | std::uint64_t{static_cast<std::uint8_t>(piece->kind)} << 56);
            out.insert(out.end(), piece->data.begin(), piece->data.end());
        }
        return out;
    };
    // Only files whose layout this writes exactly as the game's makers did.
    const auto isExact = [&] {
        const ByteBuffer same = write();
        return same.size() <= file.size() && file.size() - same.size() < 16
               && std::equal(same.begin(), same.end(), file.begin());
    };
    if (!isExact()) {
        aligned = false;
        if (!isExact())
            return fail(ErrorCode::Unsupported, "the sounds of this file lie in an order that can't be written yet");
    }

    std::size_t number = 0; // among the sounds that can be played
    for (std::vector<Piece>& pieces : streams) {
        const auto format = std::ranges::find(pieces, ChunkKind::Format, &Piece::kind);
        const auto data = std::ranges::find(pieces, ChunkKind::Data, &Piece::kind);
        if (format == pieces.end() || data == pieces.end())
            continue;
        const std::size_t index = number++;
        const auto replacement = change.replacements.find(index);
        if (replacement == change.replacements.end())
            continue;
        const AudioClip clip = audio::fromPcm(replacement->second);
        if (clip.channels == 0 || clip.frames() == 0 || clip.sampleRate == 0 || clip.sampleRate > 0xFFFF)
            return fail(ErrorCode::InvalidFormat, "the new sound {} has no usable audio", index + 1);
        // The file's sounds have one channel: the game places them in the world.
        std::vector<std::int16_t> samples(clip.frames());
        for (std::size_t i = 0; i < samples.size(); ++i) {
            int sum = 0;
            for (std::size_t c = 0; c < clip.channels; ++c)
                sum += clip.samples[i * clip.channels + c];
            samples[i] = static_cast<std::int16_t>(sum / clip.channels);
        }
        const auto loudest = [&samples](std::size_t start) {
            int most = 0;
            for (std::size_t i = start; i < std::min<std::size_t>(samples.size(), start + kPeakSamples); ++i)
                most = std::max(most, std::abs(static_cast<int>(samples[i])));
            return static_cast<std::uint16_t>(std::min(2 * most, 0xFFFF));
        };
        const auto put = [&](std::size_t at, const auto& value) { std::memcpy(format->data.data() + at, &value, sizeof value); };
        const auto count = static_cast<std::uint32_t>(samples.size());
        put(0, count);
        if (const auto loop = static_cast<std::int32_t>(loadScalar<std::uint32_t>(format->data, 4));
            loop >= 0 && static_cast<std::uint32_t>(loop) >= count)
            put(4, std::int32_t{0});
        put(8, static_cast<std::uint16_t>(clip.sampleRate));
        if (format->data.size() >= 24)
            put(20, loudest(0));
        if (std::to_integer<std::uint8_t>(format->data[19]) == kAdpcm) {
            data->data = awc::encodeAdpcm(samples);
        } else {
            data->data.resize(2 * samples.size());
            std::memcpy(data->data.data(), samples.data(), data->data.size());
        }
        if (header->flags & kLockedSounds) {
            data->data.resize((data->data.size() + 3) / 4 * 4);
            awc::lock(data->data, key);
        }
        ByteBuffer peaks;
        for (std::size_t start = kPeakSamples; start + kPeakSamples <= samples.size(); start += kPeakSamples) {
            const std::uint16_t peak = loudest(start);
            peaks.push_back(static_cast<std::byte>(peak & 0xFF));
            peaks.push_back(static_cast<std::byte>(peak >> 8));
        }
        const std::uint32_t place = format->place;
        std::erase_if(pieces, [](const Piece& piece) { return piece.kind == ChunkKind::Peak; });
        if (!peaks.empty())
            pieces.insert(pieces.begin(), {ChunkKind::Peak, place, std::move(peaks)});
    }
    ByteBuffer out = write();
    if (lockedWhole) {
        out.resize((out.size() + 3) / 4 * 4);
        awc::lock(out, key);
    }
    return out;
}

} // namespace viewer::games::gta5
