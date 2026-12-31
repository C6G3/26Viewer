#pragma once

#include "viewer/core/Archive.hpp"
#include "viewer/core/ByteSource.hpp"

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace viewer {

/// Decoded audio: signed 16-bit PCM, channels interleaved (L R L R ...).
struct AudioClip {
    std::uint32_t sampleRate = 0;
    std::uint16_t channels = 0;
    std::vector<std::int16_t> samples;

    [[nodiscard]] std::uint64_t frames() const noexcept { return channels ? samples.size() / channels : 0; }
    [[nodiscard]] double seconds() const noexcept
    {
        return sampleRate ? static_cast<double>(frames()) / sampleRate : 0.0;
    }
};

/// What a sound bank says about one of its sounds (before decoding it).
struct SoundInfo {
    std::string name;
    std::uint32_t sampleRate = 0;
    std::uint16_t channels = 0;
    std::uint64_t frames = 0; ///< Samples per channel.
    bool looped = false;
    std::string codec;
    std::uint64_t dataSize = 0; ///< Encoded bytes.

    [[nodiscard]] double seconds() const noexcept
    {
        return sampleRate ? static_cast<double>(frames) / sampleRate : 0.0;
    }
};

/// A container of sounds (a game's audio bank, or a single .wav file).
/// decode() must be thread-safe.
class SoundBank {
public:
    virtual ~SoundBank() = default;
    [[nodiscard]] virtual std::string_view formatName() const noexcept = 0;
    [[nodiscard]] virtual std::span<const SoundInfo> sounds() const noexcept = 0;
    [[nodiscard]] virtual Result<AudioClip> decode(std::size_t index) const = 0;
    [[nodiscard]] virtual PropertyList describe() const { return {}; }
};

/// A sound the way a bank stores it (see SoundBankFormat::pack).
struct PackedSound {
    std::uint32_t sampleRate = 0;
    std::uint16_t channels = 0;
    std::uint64_t frames = 0; ///< Samples per channel.
    ByteBuffer data;
    /// Whether it begins again at its end. Nothing: like the sound it replaces; a new one plays once.
    std::optional<bool> isLooped{};
};

/// A sound for a bank that doesn't have it yet.
struct NewSound {
    std::string name; ///< See SoundBankFormat::nameFor().
    PackedSound sound;
};

/// What becomes of the sounds of a bank. They are counted from 0, in the bank's order.
struct BankChange {
    std::map<std::size_t, PackedSound> replacements;
    std::map<std::size_t, std::string> names; ///< Other names for some.
    std::set<std::size_t> removed;
    std::vector<NewSound> additions; ///< Behind the others.

    [[nodiscard]] bool empty() const noexcept { return replacements.empty() && names.empty() && removed.empty() && additions.empty(); }
};

/// Opens sound banks of one format from a byte source (only the parts that
/// are needed are read, so huge streaming banks stay cheap).
class SoundBankFormat {
public:
    virtual ~SoundBankFormat() = default;
    [[nodiscard]] virtual std::string_view name() const noexcept = 0;
    /// `header` holds up to the first 4 KiB of the file.
    [[nodiscard]] virtual bool canOpen(std::string_view extension, ByteSpan header) const = 0;
    [[nodiscard]] virtual Result<std::unique_ptr<SoundBank>> open(std::shared_ptr<const ByteSource> source) const = 0;

    /// Whether rebuild() is supported (banks can be imported / sounds replaced).
    [[nodiscard]] virtual bool canRebuild() const noexcept { return false; }
    /// Whether rebuild() does more than that: sounds can come and go, and get other names.
    [[nodiscard]] virtual bool canAdd() const noexcept { return false; }
    /// What a new sound called `wanted` (the name of a file, say) is called in a bank of this format.
    [[nodiscard]] virtual std::string nameFor(std::string_view wanted) const { return std::string(wanted); }
    /// The bank `original` for a file with another name, when banks hold their own name as well.
    [[nodiscard]] virtual std::optional<ByteBuffer> renamed(ByteSpan original, std::string_view fileName) const
    {
        (void)original;
        (void)fileName;
        return std::nullopt;
    }

    /// `clip` as rebuild() takes it: compressed already, if the format does that, so that a whole album fits into memory. The
    /// sound it replaces can decide how. Several threads can do this at once.
    [[nodiscard]] virtual PackedSound pack(const AudioClip& clip, const SoundInfo* inPlaceOf) const;
    /// A copy of the bank `original` with `change` in it; every other sound, name and setting stays exactly as it was.
    [[nodiscard]] virtual Result<ByteBuffer> rebuild(ByteSpan original, const BankChange& change) const
    {
        (void)original;
        (void)change;
        return std::unexpected(Error{ErrorCode::Unsupported, "this audio format can't be rebuilt yet"});
    }
    /// The same as rebuild(), told by what is different. Only a little of `original` is read for it. Nothing when more of the bank would have to move:
    /// then it takes a rebuild().
    [[nodiscard]] virtual Result<std::optional<FilePatch>> patch(const ByteSource& original, const BankChange& change) const
    {
        (void)original;
        (void)change;
        return std::nullopt;
    }
    /// The bank with other sounds in the place of some, which aren't packed yet: sound i becomes `replacements[i]` when that
    /// holds one.
    [[nodiscard]] Result<ByteBuffer> replaceSounds(ByteSpan original, std::span<const std::optional<AudioClip>> replacements) const;
};

namespace audio {

/// `clip` as plain 16-bit samples, and back.
[[nodiscard]] PackedSound asPcm(const AudioClip& clip);
[[nodiscard]] AudioClip fromPcm(const PackedSound& sound);

/// A RIFF/WAVE file (16-bit PCM) holding `clip`.
[[nodiscard]] ByteBuffer encodeWav(const AudioClip& clip);

/// Reads .wav files with whole numbers of 8 to 32 bits or real ones, as programs for recording write them.
Result<AudioClip> decodeWav(ByteSpan file);

/// File names (without ".wav") for a bank's sounds when exported to a folder:
/// the sound names made safe for any file system, with "_2", "_3"… added to
/// repeats. Import matches files back to sounds with the same names.
[[nodiscard]] std::vector<std::string> soundFileNames(std::span<const SoundInfo> sounds);

/// Treats a plain .wav file as a bank with one sound.
[[nodiscard]] std::shared_ptr<const SoundBankFormat> wavFormat();

} // namespace audio
} // namespace viewer
