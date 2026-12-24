#pragma once

#include "viewer/core/Bytes.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <string_view>

namespace viewer::games::gta5 {

/// AES with a 256-bit key, each block on its own (ECB), as the game uses it.
class Aes256 {
public:
    using Key = std::array<std::byte, 32>;

    explicit Aes256(const Key& key) noexcept;

    /// Both work on whole blocks of 16 bytes; what is left at the end stays as it is.
    void decrypt(std::span<std::byte> data) const noexcept;
    void encrypt(std::span<std::byte> data) const noexcept;

private:
    std::array<std::array<std::uint8_t, 16>, 15> m_rounds{};
};

/// What locks and unlocks the game's archives.
struct GameKeys {
    static constexpr std::size_t kNgKeys = 101;
    static constexpr std::size_t kRounds = 17;

    Aes256::Key aes{};
    /// The keys of the cipher nearly all archives use ("NG"): one per archive, picked by its
    /// name and size.
    std::array<std::array<std::uint32_t, 4 * kRounds>, kNgKeys> ng{};
    std::array<std::array<std::array<std::uint32_t, 256>, 16>, kRounds> tables{};
    std::array<std::uint8_t, 256> nameTable{}; ///< For the hash that picks a key.
    std::array<std::uint32_t, 4> sound{};      ///< For encrypted .awc files.

    /// Unlocks something the game locked under `name`; `length` is its size as the game counts it.
    void unlock(std::span<std::byte> data, std::string_view name, std::uint32_t length) const noexcept;
};

} // namespace viewer::games::gta5
