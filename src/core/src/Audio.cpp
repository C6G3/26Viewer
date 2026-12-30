#include "viewer/core/Audio.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <format>
#include <map>

namespace viewer {

PackedSound SoundBankFormat::pack(const AudioClip& clip, const SoundInfo*) const
{
    return audio::asPcm(clip);
}

Result<ByteBuffer> SoundBankFormat::replaceSounds(ByteSpan original, std::span<const std::optional<AudioClip>> replacements) const
{
    BankChange change;
    if (std::ranges::any_of(replacements, [](const auto& clip) { return clip.has_value(); })) {
        const auto bank = open(memorySource(ByteBuffer(original.begin(), original.end())));
        if (!bank)
            return std::unexpected(bank.error());
        const auto sounds = (*bank)->sounds();
        for (std::size_t i = 0; i < replacements.size(); ++i)
            if (replacements[i])
                change.replacements.emplace(i, pack(*replacements[i], i < sounds.size() ? &sounds[i] : nullptr));
    }
    return rebuild(original, change);
}

} // namespace viewer

namespace viewer::audio {

PackedSound asPcm(const AudioClip& clip)
{
    PackedSound sound{clip.sampleRate, clip.channels, clip.frames(), ByteBuffer(clip.samples.size() * 2)};
    std::memcpy(sound.data.data(), clip.samples.data(), sound.data.size());
    return sound;
}

AudioClip fromPcm(const PackedSound& sound)
{
    AudioClip clip{sound.sampleRate, sound.channels, std::vector<std::int16_t>(sound.data.size() / 2)};
    std::memcpy(clip.samples.data(), sound.data.data(), clip.samples.size() * 2);
    return clip;
}

namespace {

void putU32(ByteBuffer& out, std::uint32_t v)
{
    for (int i = 0; i < 4; ++i)
        out.push_back(static_cast<std::byte>(v >> (8 * i)));
}

void putU16(ByteBuffer& out, std::uint16_t v)
{
    out.push_back(static_cast<std::byte>(v));
    out.push_back(static_cast<std::byte>(v >> 8));
}

void putTag(ByteBuffer& out, const char (&tag)[5])
{
    for (int i = 0; i < 4; ++i)
        out.push_back(static_cast<std::byte>(tag[i]));
}

class WavBank final : public SoundBank {
public:
    WavBank(AudioClip clip, std::uint64_t dataSize) : m_clip(std::move(clip))
    {
        m_info.name = "audio";
        m_info.sampleRate = m_clip.sampleRate;
        m_info.channels = m_clip.channels;
        m_info.frames = m_clip.frames();
        m_info.codec = "PCM";
        m_info.dataSize = dataSize;
    }
    std::string_view formatName() const noexcept override { return "Wave audio"; }
    std::span<const SoundInfo> sounds() const noexcept override { return {&m_info, 1}; }
    Result<AudioClip> decode(std::size_t index) const override
    {
        if (index != 0)
            return fail(ErrorCode::NotFound, "sound {} out of range", index);
        return m_clip;
    }

private:
    AudioClip m_clip;
    SoundInfo m_info;
};

class WavFormat final : public SoundBankFormat {
public:
    std::string_view name() const noexcept override { return "Wave audio"; }
    bool canOpen(std::string_view, ByteSpan header) const override
    {
        return header.size() >= 12 && std::memcmp(header.data(), "RIFF", 4) == 0
               && std::memcmp(header.data() + 8, "WAVE", 4) == 0;
    }
    Result<std::unique_ptr<SoundBank>> open(std::shared_ptr<const ByteSource> source) const override
    {
        if (source->size() > (512ull << 20))
            return fail(ErrorCode::Unsupported, "wave file too large to preview");
        auto bytes = source->read(0, static_cast<std::size_t>(source->size()));
        if (!bytes)
            return std::unexpected(bytes.error());
        auto clip = decodeWav(*bytes);
        if (!clip)
            return std::unexpected(clip.error());
        return std::unique_ptr<SoundBank>(std::make_unique<WavBank>(std::move(*clip), bytes->size()));
    }
};

} // namespace

std::vector<std::string> soundFileNames(std::span<const SoundInfo> sounds)
{
    std::vector<std::string> names;
    std::map<std::string, int> seen; // lower-case name -> times used (Windows names ignore case)
    for (std::size_t i = 0; i < sounds.size(); ++i) {
        std::string name;
        for (char c : sounds[i].name)
            name += (static_cast<unsigned char>(c) < 32 || std::string_view("<>:\"/\\|?*").find(c) != std::string_view::npos)
                        ? '_'
                        : c;
        while (!name.empty() && (name.back() == ' ' || name.back() == '.'))
            name.pop_back(); // Windows drops these
        if (name.empty())
            name = std::format("sound_{}", i + 1);
        std::string key = name;
        for (char& c : key)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (const int n = ++seen[key]; n > 1)
            name += std::format("_{}", n);
        names.push_back(std::move(name));
    }
    return names;
}

ByteBuffer encodeWav(const AudioClip& clip)
{
    const auto dataBytes = static_cast<std::uint32_t>(clip.samples.size() * 2);
    ByteBuffer out;
    out.reserve(44 + dataBytes);
    putTag(out, "RIFF");
    putU32(out, 36 + dataBytes);
    putTag(out, "WAVE");
    putTag(out, "fmt ");
    putU32(out, 16);
    putU16(out, 1); // PCM
    putU16(out, clip.channels);
    putU32(out, clip.sampleRate);
    putU32(out, clip.sampleRate * clip.channels * 2u);
    putU16(out, static_cast<std::uint16_t>(clip.channels * 2));
    putU16(out, 16);
    putTag(out, "data");
    putU32(out, dataBytes);
    for (const std::int16_t s : clip.samples)
        putU16(out, static_cast<std::uint16_t>(s));
    return out;
}

namespace {

constexpr std::uint16_t kPcm = 1, kFloat = 3, kExtensible = 0xFFFE;

std::int16_t sampleAt(ByteSpan file, std::size_t at, std::uint16_t bits, bool isReal) noexcept
{
    if (isReal) {
        const double value = bits == 32 ? double{loadScalar<float>(file, at)} : loadScalar<double>(file, at);
        return value == value ? static_cast<std::int16_t>(std::lround(std::clamp(value, -1.0, 1.0) * 32767)) : std::int16_t{0};
    }
    if (bits == 8)
        return static_cast<std::int16_t>((std::to_integer<int>(file[at]) - 128) * 256);
    return static_cast<std::int16_t>(loadScalar<std::uint16_t>(file, at + bits / 8 - 2)); // the two upper bytes
}

} // namespace

Result<AudioClip> decodeWav(ByteSpan file)
{
    if (file.size() < 12 || std::memcmp(file.data(), "RIFF", 4) != 0 || std::memcmp(file.data() + 8, "WAVE", 4) != 0)
        return fail(ErrorCode::InvalidFormat, "not a RIFF/WAVE file");
    AudioClip clip;
    std::uint16_t format = 0;
    std::uint16_t bits = 0;
    std::size_t p = 12;
    while (p + 8 <= file.size()) {
        const auto size = loadScalar<std::uint32_t>(file, p + 4);
        const std::size_t body = p + 8;
        if (size > file.size() - body)
            return fail(ErrorCode::InvalidFormat, "truncated wave chunk");
        if (std::memcmp(file.data() + p, "fmt ", 4) == 0 && size >= 16) {
            format = loadScalar<std::uint16_t>(file, body);
            clip.channels = loadScalar<std::uint16_t>(file, body + 2);
            clip.sampleRate = loadScalar<std::uint32_t>(file, body + 4);
            bits = loadScalar<std::uint16_t>(file, body + 14);
            if (format == kExtensible && size >= 26) // the real one begins an identifier
                format = loadScalar<std::uint16_t>(file, body + 24);
        } else if (std::memcmp(file.data() + p, "data", 4) == 0) {
            const bool isWhole = format == kPcm && (bits == 8 || bits == 16 || bits == 24 || bits == 32), isReal = format == kFloat && (bits == 32 || bits == 64);
            if ((!isWhole && !isReal) || clip.channels == 0)
                return fail(ErrorCode::Unsupported, "wave files of this kind aren't supported (format {}, {} bits)", format, bits);
            const std::size_t width = bits / 8;
            clip.samples.resize(size / width);
            for (std::size_t i = 0; i < clip.samples.size(); ++i)
                clip.samples[i] = sampleAt(file, body + i * width, bits, isReal);
            return clip;
        }
        p = body + size + (size & 1); // chunks are word aligned
    }
    return fail(ErrorCode::InvalidFormat, "wave file has no data chunk");
}

std::shared_ptr<const SoundBankFormat> wavFormat()
{
    static const auto format = std::make_shared<WavFormat>();
    return format;
}

} // namespace viewer::audio
