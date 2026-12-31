// Blur ".baf" audio bank.
//
//   "BANK" u32 headerSize (0x34) u32 version (4) u32 soundCount, u16 0,
//          char[32] bank name
//   then soundCount "WAVE" records, each: "WAVE" u32 recordSize u32 type,
//          char[32] name, then (offsets from the record start):
//     type 7 (76 bytes, ADPCM):  +44 u32 dataOffset (from file start)
//                                +48 u32 dataSize  +52 f32 volume  +56 u32 25
//                                +64 u32 sampleRate +68 u32 frames
//                                +72 u16 loop  +74 u8 bits (4)  +75 u8 channels
//     type 3 (80 bytes, PCM16):  +44 offset +48 size +52 volume +56 25
//                                +60 rate +64 bits (16) +68 channels
//                                +76 u32 0xFF for a loop
//   then each sound's data in record order, as "DATA" u32 (size + 8) + data;
//   streaming banks pad with zeros so every data block starts on a 0x800
//   boundary, and pad the file to 0x800.
//
// The ADPCM is PlayStation-style ADPCM in 33-byte frames, recovered from the
// decoder in Blur.exe (0x540C80; filter table 0xE858F0, scale table 0xE85918).

#include "BafBank.hpp"

#include "viewer/core/FileTypes.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <format>
#include <functional>
#include <numeric>
#include <optional>

namespace viewer::games::blur {

namespace {

constexpr std::size_t kFrameBytes = 33;
constexpr std::size_t kFrameSamples = 64;
constexpr std::size_t kBankName = 0x12;
constexpr std::size_t kNameSize = 32; ///< Of a sound and of the bank, with the zero at its end.
constexpr std::uint32_t kPcm = 3;     ///< The two types of sounds there are.
constexpr std::uint32_t kAdpcm = 7;
constexpr std::uint32_t kPcmLoops = 0xFF;
constexpr std::string_view kPcmCodec = "PCM 16-bit";

struct Sound {
    SoundInfo info;
    std::uint32_t type = 0;
    std::uint64_t offset = 0;
};

class BafBank final : public SoundBank {
public:
    BafBank(std::shared_ptr<const ByteSource> source, std::string name, std::vector<Sound> sounds)
        : m_source(std::move(source)), m_name(std::move(name)), m_sounds(std::move(sounds))
    {
        for (const auto& s : m_sounds)
            m_infos.push_back(s.info);
    }

    std::string_view formatName() const noexcept override { return "Blur audio bank"; }
    std::span<const SoundInfo> sounds() const noexcept override { return m_infos; }

    Result<AudioClip> decode(std::size_t index) const override
    {
        if (index >= m_sounds.size())
            return fail(ErrorCode::NotFound, "sound {} out of range", index);
        const Sound& s = m_sounds[index];
        auto data = m_source->read(s.offset, static_cast<std::size_t>(s.info.dataSize));
        if (!data)
            return std::unexpected(data.error());
        AudioClip clip;
        clip.sampleRate = s.info.sampleRate;
        clip.channels = s.info.channels;
        if (s.type == kPcm) {
            const std::size_t count = data->size() / 2;
            clip.samples.resize(count);
            for (std::size_t i = 0; i < count; ++i)
                clip.samples[i] = static_cast<std::int16_t>(loadScalar<std::uint16_t>(*data, 2 * i));
        } else {
            clip.samples = baf::decodeAdpcm(*data, s.info.channels, s.info.frames);
        }
        return clip;
    }

    PropertyList describe() const override
    {
        double seconds = 0;
        for (const auto& s : m_infos)
            seconds += s.seconds();
        return {{"Bank", m_name},
                {"Sounds", std::to_string(m_infos.size())},
                {"Total length", std::format("{:.1f} s", seconds)}};
    }

private:
    std::shared_ptr<const ByteSource> m_source;
    std::string m_name;
    std::vector<Sound> m_sounds;
    std::vector<SoundInfo> m_infos;
};

std::string fixedString(ByteSpan data, std::size_t offset, std::size_t size)
{
    std::string s;
    for (std::size_t i = offset; i < offset + size && i < data.size(); ++i) {
        const char c = static_cast<char>(data[i]);
        if (c == '\0')
            break;
        s.push_back(c);
    }
    return s;
}

} // namespace

bool BafFormat::canOpen(std::string_view, ByteSpan header) const
{
    return header.size() >= 0x34 && std::memcmp(header.data(), "BANK", 4) == 0;
}

Result<std::unique_ptr<SoundBank>> BafFormat::open(std::shared_ptr<const ByteSource> source) const
{
    if (source->size() < 0x34)
        return fail(ErrorCode::InvalidFormat, "file too small for a BANK header");
    auto header = source->read(0, 0x34);
    if (!header)
        return std::unexpected(header.error());
    if (std::memcmp(header->data(), "BANK", 4) != 0)
        return fail(ErrorCode::InvalidFormat, "not a Blur audio bank (no BANK header)");
    const auto headerSize = loadScalar<std::uint32_t>(*header, 4);
    const auto count = loadScalar<std::uint32_t>(*header, 12);
    if (headerSize < 0x34 || count > 100000)
        return fail(ErrorCode::InvalidFormat, "implausible BANK header");

    // The WAVE records follow the header; read them in one go (80 bytes each at most).
    const auto recordsEnd = std::min<std::uint64_t>(source->size(), headerSize + std::uint64_t{count} * 80);
    auto records = source->read(0, static_cast<std::size_t>(recordsEnd));
    if (!records)
        return std::unexpected(records.error());
    const ByteSpan r = *records;

    std::vector<Sound> sounds;
    std::size_t p = headerSize;
    for (std::uint32_t i = 0; i < count; ++i) {
        if (p + 76 > r.size() || std::memcmp(r.data() + p, "WAVE", 4) != 0)
            return fail(ErrorCode::InvalidFormat, "WAVE record {} missing", i);
        const auto size = loadScalar<std::uint32_t>(r, p + 4);
        const auto type = loadScalar<std::uint32_t>(r, p + 8);
        if (size < 76 || p + size > r.size())
            return fail(ErrorCode::InvalidFormat, "bad WAVE record {}", i);
        Sound s;
        s.type = type;
        s.info.name = fixedString(r, p + 12, kNameSize);
        s.offset = loadScalar<std::uint32_t>(r, p + 44);
        s.info.dataSize = loadScalar<std::uint32_t>(r, p + 48);
        if (type == kPcm) {
            s.info.looped = size >= 80 && p + 80 <= r.size() && loadScalar<std::uint32_t>(r, p + 76) != 0;
            s.info.sampleRate = loadScalar<std::uint32_t>(r, p + 60);
            s.info.channels = static_cast<std::uint16_t>(loadScalar<std::uint32_t>(r, p + 68));
            s.info.codec = kPcmCodec;
            s.info.frames = s.info.channels ? s.info.dataSize / (2u * s.info.channels) : 0;
        } else {
            s.info.sampleRate = loadScalar<std::uint32_t>(r, p + 64);
            s.info.frames = loadScalar<std::uint32_t>(r, p + 68);
            s.info.looped = loadScalar<std::uint16_t>(r, p + 72) != 0;
            s.info.channels = std::to_integer<std::uint16_t>(r[p + 75]);
            s.info.codec = "ADPCM 4-bit";
        }
        if (s.info.channels == 0 || s.info.channels > 8 || s.offset + s.info.dataSize > source->size())
            return fail(ErrorCode::InvalidFormat, "sound '{}' has bad data bounds", s.info.name);
        sounds.push_back(std::move(s));
        p += size;
    }
    return std::unique_ptr<SoundBank>(
        std::make_unique<BafBank>(std::move(source), fixedString(*header, kBankName, kNameSize), std::move(sounds)));
}

std::vector<std::int16_t> baf::decodeAdpcm(ByteSpan data, unsigned channels, std::uint64_t frames)
{
    // Filter coefficients (Blur.exe 0xE858F0) — the classic PS-ADPCM table.
    static constexpr std::array<std::array<float, 2>, 5> kFilters{{
        {0.0f, 0.0f}, {0.9375f, 0.0f}, {1.796875f, -0.8125f}, {1.53125f, -0.859375f}, {1.90625f, -0.9375f}}};

    if (channels == 0)
        return {};
    const std::size_t frameCount = data.size() / kFrameBytes;
    const std::size_t perChannel = frameCount / channels;
    const auto outFrames = static_cast<std::size_t>(std::min<std::uint64_t>(frames, perChannel * kFrameSamples));
    std::vector<std::int16_t> out(outFrames * channels);

    for (unsigned c = 0; c < channels; ++c) {
        // History is kept unclamped in floating point, like the game.
        float h1 = 0.0f;
        float h2 = 0.0f;
        std::size_t written = 0;
        for (std::size_t f = 0; f < perChannel && written < outFrames; ++f) {
            const std::size_t base = (f * channels + c) * kFrameBytes;
            const auto head = std::to_integer<unsigned>(data[base]);
            const unsigned filter = head >> 4;
            const float scale = std::ldexp(4096.0f, -static_cast<int>(head & 0x0F)); // nibble << 12 >> shift
            const auto& k = filter < kFilters.size() ? kFilters[filter] : kFilters[0];
            for (std::size_t i = 1; i < kFrameBytes && written < outFrames; ++i) {
                const auto byte = std::to_integer<unsigned>(data[base + i]);
                for (const unsigned nibble : {byte & 0x0Fu, byte >> 4}) {
                    if (written >= outFrames)
                        break;
                    const int signedNibble = nibble >= 8 ? static_cast<int>(nibble) - 16 : static_cast<int>(nibble);
                    const float sample = static_cast<float>(signedNibble) * scale + h1 * k[0] + h2 * k[1];
                    h2 = h1;
                    h1 = sample;
                    out[written * channels + c] =
                        static_cast<std::int16_t>(std::clamp(std::lround(sample), -32768L, 32767L));
                    ++written;
                }
            }
        }
    }
    return out;
}

ByteBuffer baf::encodeAdpcm(std::span<const std::int16_t> samples, unsigned channels)
{
    static constexpr std::array<std::array<float, 2>, 5> kFilters{{
        {0.0f, 0.0f}, {0.9375f, 0.0f}, {1.796875f, -0.8125f}, {1.53125f, -0.859375f}, {1.90625f, -0.9375f}}};
    if (channels == 0)
        return {};
    const std::size_t frames = samples.size() / channels;
    const std::size_t blocks = (frames + kFrameSamples - 1) / kFrameSamples;
    ByteBuffer out(blocks * channels * kFrameBytes);

    for (unsigned c = 0; c < channels; ++c) {
        float h1 = 0.0f; // decoder history, kept exactly as the game's decoder keeps it
        float h2 = 0.0f;
        std::array<float, kFrameSamples> x{};
        for (std::size_t b = 0; b < blocks; ++b) {
            for (std::size_t i = 0; i < kFrameSamples; ++i) {
                const std::size_t frame = b * kFrameSamples + i;
                x[i] = frame < frames ? static_cast<float>(samples[frame * channels + c]) : 0.0f;
            }
            // Try every filter; for each, the shift that fits its largest residual and its
            // neighbours, simulating the decoder; keep the combination with the least error.
            struct Choice {
                unsigned filter = 0, shift = 0;
                double error = 1e300;
            } best;
            for (unsigned f = 0; f < kFilters.size(); ++f) {
                const auto& k = kFilters[f];
                float p1 = h1, p2 = h2, peak = 0.0f;
                for (float v : x) { // residuals against the ideal signal
                    peak = std::max(peak, std::abs(v - (p1 * k[0] + p2 * k[1])));
                    p2 = p1;
                    p1 = v;
                }
                int fit = 12;
                while (fit > 0 && peak > 7.0f * std::ldexp(4096.0f, -fit))
                    --fit;
                for (int shift = std::max(0, fit - 1); shift <= std::min(12, fit + 1); ++shift) {
                    const float scale = std::ldexp(4096.0f, -shift);
                    float s1 = h1, s2 = h2;
                    double error = 0;
                    for (float v : x) {
                        const float predicted = s1 * k[0] + s2 * k[1];
                        const float n = std::clamp(std::round((v - predicted) / scale), -8.0f, 7.0f);
                        const float y = n * scale + predicted;
                        const double d = v - std::clamp(y, -32768.0f, 32767.0f);
                        error += d * d;
                        s2 = s1;
                        s1 = y;
                    }
                    if (error < best.error)
                        best = {f, static_cast<unsigned>(shift), error};
                }
            }
            // Emit the frame with the chosen filter and shift.
            std::byte* frame = out.data() + (b * channels + c) * kFrameBytes;
            frame[0] = static_cast<std::byte>(best.filter << 4 | best.shift);
            const auto& k = kFilters[best.filter];
            const float scale = std::ldexp(4096.0f, -static_cast<int>(best.shift));
            for (std::size_t i = 0; i < kFrameSamples; ++i) {
                const float predicted = h1 * k[0] + h2 * k[1];
                const int n = static_cast<int>(std::clamp(std::round((x[i] - predicted) / scale), -8.0f, 7.0f));
                const float y = static_cast<float>(n) * scale + predicted;
                h2 = h1;
                h1 = y;
                const auto nibble = static_cast<unsigned>(n & 0x0F);
                std::byte& target = frame[1 + i / 2];
                target |= static_cast<std::byte>(i % 2 ? nibble << 4 : nibble); // low nibble first
            }
        }
    }
    return out;
}

std::string BafFormat::nameFor(std::string_view wanted) const
{
    // Letters and digits only, cut at 28 of the 31 characters there is room for: as Blur Map Builder names the songs it
    // puts in, so that both know a song of the other again.
    constexpr std::size_t kLongest = 28;
    std::string name;
    for (const char c : wanted)
        if (((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) && name.size() < kLongest)
            name += c;
    return name.empty() ? "sound" : name;
}

namespace {

constexpr std::size_t kRecordSize = 76;     ///< Of a new sound, ADPCM.
constexpr std::size_t kStreamUnit = 0x800;  ///< Data in streaming banks starts at multiples of this.
constexpr std::string_view kDataTag = "DATA";

/// Where the sounds' data is in a bank.
struct Layout {
    std::vector<std::size_t> places;
    std::size_t end = 0;
};

/// The data comes behind the records in their order, each piece behind "DATA" and its size.
Layout layOut(std::size_t recordsEnd, std::span<const std::size_t> sizes, bool isStream)
{
    const auto whole = [isStream](std::size_t at) { return isStream ? (at + kStreamUnit - 1) / kStreamUnit * kStreamUnit : at; };
    Layout layout;
    std::size_t at = recordsEnd;
    for (const std::size_t size : sizes) {
        layout.places.push_back(whole(at + 8));
        at = layout.places.back() + size;
    }
    layout.end = whole(at);
    return layout;
}

} // namespace

PackedSound BafFormat::pack(const AudioClip& clip, const SoundInfo* inPlaceOf) const
{
    if (inPlaceOf && inPlaceOf->codec == kPcmCodec)
        return audio::asPcm(clip);
    return {clip.sampleRate, clip.channels, clip.frames(), baf::encodeAdpcm(clip.samples, clip.channels)};
}

std::optional<ByteBuffer> BafFormat::renamed(ByteSpan original, std::string_view fileName) const
{
    const std::string_view name = fileName.substr(0, fileName.rfind('.'));
    if (!canOpen("baf", original) || name.empty() || name.size() >= kNameSize)
        return std::nullopt;
    ByteBuffer out(original.begin(), original.end());
    std::memset(out.data() + kBankName, 0, kNameSize);
    std::memcpy(out.data() + kBankName, name.data(), name.size());
    return out;
}

namespace {

/// Reads some bytes of a bank.
using Reader = std::function<Result<ByteBuffer>(std::uint64_t at, std::size_t count)>;

/// A bank with its records, and where the data of its sounds is.
struct Records {
    ByteBuffer head; ///< Up to the end of the records.
    std::size_t headerSize = 0;
    std::vector<std::size_t> starts, places, sizes;
    std::uint64_t end = 0; ///< Of the bank.
    bool isStream = false;

    [[nodiscard]] ByteSpan recordOf(std::size_t i) const { return ByteSpan(head).subspan(starts[i], loadScalar<std::uint32_t>(head, starts[i] + 4)); }
};

Result<Records> recordsOf(const Reader& read, std::uint64_t size)
{
    const auto start = size < 0x34 ? fail(ErrorCode::InvalidFormat, "too short") : read(0, 0x34);
    if (!start || std::memcmp(start->data(), "BANK", 4) != 0)
        return fail(ErrorCode::InvalidFormat, "not a Blur audio bank (no BANK header)");
    Records bank;
    bank.end = size;
    bank.headerSize = loadScalar<std::uint32_t>(*start, 4);
    const auto count = loadScalar<std::uint32_t>(*start, 12);
    if (bank.headerSize < 0x34 || bank.headerSize > size)
        return fail(ErrorCode::InvalidFormat, "the header of this bank is damaged");
    auto header = read(0, bank.headerSize);
    if (!header)
        return std::unexpected(header.error());
    bank.head = std::move(*header);
    for (std::uint32_t i = 0; i < count; ++i) {
        const std::size_t p = bank.head.size();
        const auto fixed = p + kRecordSize <= size ? read(p, kRecordSize) : fail(ErrorCode::InvalidFormat, "");
        if (!fixed || std::memcmp(fixed->data(), "WAVE", 4) != 0)
            return fail(ErrorCode::InvalidFormat, "WAVE record {} missing", i);
        const auto recordSize = loadScalar<std::uint32_t>(*fixed, 4);
        const std::uint64_t place = loadScalar<std::uint32_t>(*fixed, 44), length = loadScalar<std::uint32_t>(*fixed, 48);
        if (recordSize < kRecordSize || p + recordSize > size || place + length > size)
            return fail(ErrorCode::InvalidFormat, "sound {} has bad data bounds", i);
        const auto record = read(p, recordSize);
        if (!record)
            return std::unexpected(record.error());
        bank.starts.push_back(p);
        bank.places.push_back(static_cast<std::size_t>(place));
        bank.sizes.push_back(static_cast<std::size_t>(length));
        bank.head.append_range(*record);
    }
    const std::size_t firstData = bank.places.empty() ? 0 : std::ranges::min(bank.places);
    bank.isStream = !bank.places.empty() && firstData % kStreamUnit == 0 && firstData > bank.head.size() + 8;
    return bank;
}

/// The sounds get the places that the game's own banks give them, whatever wrote this one. That is fine as long as there is
/// nothing else in it that would get lost: before each sound "DATA" and its size, and zeros between them.
Result<void> checkGaps(const Records& bank, const Reader& read)
{
    std::vector<std::size_t> order(bank.places.size());
    std::ranges::iota(order, std::size_t{0});
    std::ranges::sort(order, {}, [&bank](std::size_t i) { return bank.places[i]; });
    std::uint64_t at = bank.head.size();
    const auto isEmptyUpTo = [&](std::uint64_t end) {
        constexpr std::uint64_t kAtOnce = 1u << 20;
        for (; at < end; at += std::min(kAtOnce, end - at)) {
            const auto bytes = read(at, static_cast<std::size_t>(std::min(kAtOnce, end - at)));
            if (!bytes || !std::ranges::all_of(*bytes, [](std::byte b) { return b == std::byte{0}; }))
                return false;
        }
        return true;
    };
    for (const std::size_t i : order) {
        const auto name = [&] { return fixedString(bank.recordOf(i), 12, kNameSize); };
        const auto tag = bank.places[i] >= at + 8 && isEmptyUpTo(bank.places[i] - 8) ? read(bank.places[i] - 8, 8) : fail(ErrorCode::Unsupported, "");
        if (!tag || std::memcmp(tag->data(), kDataTag.data(), kDataTag.size()) != 0 || loadScalar<std::uint32_t>(*tag, 4) != bank.sizes[i] + 8)
            return fail(ErrorCode::Unsupported, "{} lies in this bank in a way that isn't known: nothing was changed", name());
        at = bank.places[i] + bank.sizes[i];
    }
    if (!isEmptyUpTo(bank.end))
        return fail(ErrorCode::Unsupported, "there is something at the end of this bank that isn't known: nothing was changed");
    return {};
}

/// A bank with a change in it: its new beginning, and which sound comes where.
struct Arranged {
    struct Sound {
        std::optional<std::size_t> old;      ///< Its number in the bank as it was.
        const PackedSound* fresh = nullptr;  ///< Its new contents.
        std::size_t size = 0;
    };
    std::vector<Sound> sounds;
    Layout layout;
    ByteBuffer head;
};

Result<Arranged> arrange(const Records& bank, const BankChange& change)
{
    /// A sound as it is in the bank, and what becomes of it.
    struct Placed {
        std::optional<std::size_t> old;
        ByteSpan record; ///< Empty for a new one.
        std::uint32_t type = kAdpcm;
        std::string name;
        const PackedSound* fresh = nullptr;
        bool isNamed = false; ///< Its name is new, too.
    };
    const std::size_t count = bank.starts.size();
    std::vector<Placed> sounds;
    for (std::size_t i = 0; i < count; ++i) {
        const ByteSpan record = bank.recordOf(i);
        sounds.push_back({i, record, loadScalar<std::uint32_t>(record, 8), fixedString(record, 12, kNameSize), nullptr, false});
    }

    const auto isUsable = [](const PackedSound& sound) { return sound.channels > 0 && sound.channels <= 8 && sound.sampleRate > 0 && !sound.data.empty(); };
    for (const auto& [index, sound] : change.replacements) {
        if (index >= count)
            return fail(ErrorCode::NotFound, "there is no sound {} in a bank of {}", index + 1, count);
        if (!isUsable(sound))
            return fail(ErrorCode::InvalidFormat, "replacement for sound {} has no usable audio", index + 1);
        sounds[index].fresh = &sound;
    }
    for (const auto& [index, name] : change.names) {
        if (index >= count)
            return fail(ErrorCode::NotFound, "there is no sound {} in a bank of {}", index + 1, count);
        sounds[index].name = name;
        sounds[index].isNamed = true;
    }
    // (Of the settings, only the volume of the last one that is there is worth taking over.)
    const auto like = std::ranges::find_last(sounds, kAdpcm, &Placed::type);
    const ByteSpan model = like.empty() ? ByteSpan() : like.begin()->record;
    for (std::size_t i = count; i-- > 0;)
        if (change.removed.contains(i))
            sounds.erase(sounds.begin() + static_cast<std::ptrdiff_t>(i));
    for (const NewSound& addition : change.additions) {
        if (!isUsable(addition.sound))
            return fail(ErrorCode::InvalidFormat, "'{}' has no usable audio", addition.name);
        sounds.push_back({std::nullopt, ByteSpan(), kAdpcm, addition.name, &addition.sound, true});
    }
    if (sounds.empty() && count > 0)
        return fail(ErrorCode::Unsupported, "a bank needs at least one sound");
    for (const Placed& sound : sounds) {
        if (!sound.isNamed)
            continue;
        if (sound.name.empty() || sound.name.size() >= kNameSize)
            return fail(ErrorCode::Unsupported, "'{}' is no name for a sound: 1 to 31 characters fit in", sound.name);
        if (std::ranges::count(sounds, toLower(sound.name), [](const Placed& other) { return toLower(other.name); }) > 1)
            return fail(ErrorCode::InvalidFormat, "there is a sound called {} already", sound.name);
    }

    Arranged out;
    std::size_t end = bank.headerSize;
    std::vector<std::size_t> sizes;
    for (const Placed& sound : sounds) {
        end += sound.record.empty() ? kRecordSize : sound.record.size();
        sizes.push_back(sound.fresh ? sound.fresh->data.size() : bank.sizes[*sound.old]);
        out.sounds.push_back({sound.old, sound.fresh, sizes.back()});
    }
    out.layout = layOut(end, sizes, bank.isStream || bank.places.empty());
    if (out.layout.end > UINT32_MAX)
        return fail(ErrorCode::Unsupported, "the bank would get larger than the 4 GiB there can be in one");
    out.head.assign(bank.head.begin(), bank.head.begin() + static_cast<std::ptrdiff_t>(bank.headerSize));
    out.head.resize(end);
    const auto put = [&out](std::size_t place, const auto& value) { std::memcpy(out.head.data() + place, &value, sizeof value); };
    put(12, static_cast<std::uint32_t>(sounds.size()));

    std::size_t record = bank.headerSize;
    for (std::size_t i = 0; i < sounds.size(); ++i) {
        const Placed& sound = sounds[i];
        const std::size_t recordSize = sound.record.empty() ? kRecordSize : sound.record.size();
        const ByteSpan from = sound.record.empty() ? model : sound.record;
        if (!from.empty()) {
            std::ranges::copy(from.first(std::min(from.size(), recordSize)), out.head.begin() + static_cast<std::ptrdiff_t>(record));
        } else {
            std::memcpy(out.head.data() + record, "WAVE", 4);
            put(record + 8, kAdpcm);
            put(record + 52, 1.0f);
            put(record + 56, std::uint32_t{25});
        }
        put(record + 4, static_cast<std::uint32_t>(recordSize));
        if (sound.isNamed) {
            std::memset(out.head.data() + record + 12, 0, kNameSize);
            std::memcpy(out.head.data() + record + 12, sound.name.data(), sound.name.size());
        }
        put(record + 44, static_cast<std::uint32_t>(out.layout.places[i]));
        put(record + 48, static_cast<std::uint32_t>(sizes[i]));
        if (sound.record.empty() && !sound.fresh->isLooped)
            put(record + 72, std::uint16_t{0}); // plays once, whatever the one it is like does
        if (const PackedSound* fresh = sound.fresh) {
            if (sound.type == kPcm) {
                put(record + 60, fresh->sampleRate);
                put(record + 64, std::uint32_t{16});
                put(record + 68, std::uint32_t{fresh->channels});
                if (fresh->isLooped)
                    put(record + 76, *fresh->isLooped ? kPcmLoops : 0);
            } else {
                put(record + 64, fresh->sampleRate);
                put(record + 68, static_cast<std::uint32_t>(fresh->frames));
                out.head[record + 74] = std::byte{4};
                out.head[record + 75] = static_cast<std::byte>(fresh->channels);
                if (fresh->isLooped)
                    put(record + 72, static_cast<std::uint16_t>(*fresh->isLooped ? 1 : 0));
            }
        }
        record += recordSize;
    }
    return out;
}

/// "DATA" and the size, as they stand before a sound.
void putTag(std::span<std::byte, 8> at, std::size_t size)
{
    std::memcpy(at.data(), kDataTag.data(), kDataTag.size());
    const auto whole = static_cast<std::uint32_t>(size + 8);
    std::memcpy(at.data() + 4, &whole, sizeof whole);
}

} // namespace

Result<ByteBuffer> BafFormat::rebuild(ByteSpan original, const BankChange& change) const
{
    const Reader read = [original](std::uint64_t at, std::size_t count) -> Result<ByteBuffer> {
        if (at > original.size() || count > original.size() - at)
            return fail(ErrorCode::InvalidFormat, "the bank ends too early");
        const ByteSpan bytes = original.subspan(static_cast<std::size_t>(at), count);
        return ByteBuffer(bytes.begin(), bytes.end());
    };
    const auto bank = recordsOf(read, original.size());
    if (!bank)
        return std::unexpected(bank.error());
    if (change.empty())
        return ByteBuffer(original.begin(), original.end());
    if (auto ok = checkGaps(*bank, read); !ok)
        return std::unexpected(ok.error());
    const auto arranged = arrange(*bank, change);
    if (!arranged)
        return std::unexpected(arranged.error());
    ByteBuffer out = arranged->head;
    out.resize(arranged->layout.end);
    for (std::size_t i = 0; i < arranged->sounds.size(); ++i) {
        const Arranged::Sound& sound = arranged->sounds[i];
        const std::size_t place = arranged->layout.places[i];
        putTag(std::span(out).subspan(place - 8).first<8>(), sound.size);
        std::ranges::copy(sound.fresh ? ByteSpan(sound.fresh->data) : original.subspan(bank->places[*sound.old], sound.size), out.begin() + static_cast<std::ptrdiff_t>(place));
    }
    return out;
}

Result<std::optional<FilePatch>> BafFormat::patch(const ByteSource& original, const BankChange& change) const
{
    const Reader read = [&original](std::uint64_t at, std::size_t count) { return original.read(at, count); };
    const auto bank = recordsOf(read, original.size());
    if (!bank)
        return std::unexpected(bank.error());
    if (auto ok = checkGaps(*bank, read); !ok)
        return std::unexpected(ok.error());
    auto arranged = arrange(*bank, change);
    if (!arranged)
        return std::unexpected(arranged.error());
    // Every sound that stays has to stay where it is.
    std::uint64_t kept = bank->head.size();
    for (std::size_t i = 0; i < arranged->sounds.size(); ++i) {
        const Arranged::Sound& sound = arranged->sounds[i];
        if (!sound.old)
            continue;
        if (sound.fresh || bank->places[*sound.old] != arranged->layout.places[i])
            return std::nullopt;
        kept = std::max<std::uint64_t>(kept, arranged->layout.places[i] + sound.size);
    }
    FilePatch patch{.size = arranged->layout.end, .pieces = {}};
    // (Where there were more records there are zeros now, and behind the last sound that is left as well.)
    const std::uint64_t oldEnd = bank->head.size();
    ByteBuffer head = std::move(arranged->head);
    head.resize(std::max<std::size_t>(head.size(), static_cast<std::size_t>(std::min(oldEnd, patch.size))));
    const std::uint64_t headEnd = head.size();
    patch.pieces.push_back({0, std::move(head)});
    ByteBuffer rest(static_cast<std::size_t>(patch.size - std::max(kept, headEnd)));
    const std::uint64_t from = std::max(kept, headEnd);
    for (std::size_t i = 0; i < arranged->sounds.size(); ++i) {
        const Arranged::Sound& sound = arranged->sounds[i];
        if (sound.old)
            continue;
        const std::uint64_t place = arranged->layout.places[i];
        if (place < from + 8)
            return std::nullopt;
        putTag(std::span(rest).subspan(static_cast<std::size_t>(place - 8 - from)).first<8>(), sound.size);
        std::ranges::copy(sound.fresh->data, rest.begin() + static_cast<std::ptrdiff_t>(place - from));
    }
    if (!rest.empty())
        patch.pieces.push_back({from, std::move(rest)});
    return patch;
}

} // namespace viewer::games::blur
