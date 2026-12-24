#pragma once

#include "viewer/core/Audio.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace viewer::games::gta5 {

/// Sound files (.awc): many short sounds ("streams"), or one long one with several channels (music, scenes).
class SoundFileFormat final : public SoundBankFormat {
public:
    std::string_view name() const noexcept override { return "GTA V sounds"; }
    bool canOpen(std::string_view extension, ByteSpan header) const override;
    Result<std::unique_ptr<SoundBank>> open(std::shared_ptr<const ByteSource> source) const override;
    bool canRebuild() const noexcept override { return true; }
    /// Files with separate sounds only, not those with one long sound.
    Result<ByteBuffer> rebuild(ByteSpan original, std::span<const std::optional<AudioClip>> replacements) const override;
};

namespace awc {

/// Unlocks / locks sound data, whole numbers of 4 bytes at once. (XXTEA with a change by Rockstar.)
void unlock(std::span<std::byte> data, const std::array<std::uint32_t, 4>& key) noexcept;
void lock(std::span<std::byte> data, const std::array<std::uint32_t, 4>& key) noexcept;

/// IMA ADPCM, 4 bits per sample, in blocks of 2048 bytes that each begin with the state to go on from.
inline constexpr std::size_t kBlockBytes = 2048;
inline constexpr std::size_t kBlockSamples = 2 * (kBlockBytes - 4);
[[nodiscard]] std::vector<std::int16_t> decodeAdpcm(ByteSpan data, std::size_t samples);
[[nodiscard]] ByteBuffer encodeAdpcm(std::span<const std::int16_t> samples);

} // namespace awc
} // namespace viewer::games::gta5
