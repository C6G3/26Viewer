#pragma once

#include "viewer/core/Bytes.hpp"
#include "viewer/core/Error.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace viewer::games::gta5 {

/// The size of a block of memory, as resources write it: how many pages there are of each size. The
/// top 4 bits belong to the resource's version.
struct PageFlags {
    std::uint32_t value = 0;

    [[nodiscard]] std::uint64_t size() const noexcept;
    /// The pages' sizes, in the order they lie in memory. Nothing in a resource may cross from one page
    /// into the next.
    [[nodiscard]] std::vector<std::uint32_t> pages() const;
    /// Flags for `pageCount` pages of `pageSize` bytes (0x2000 << n).
    [[nodiscard]] static Result<PageFlags> of(std::uint32_t pageCount, std::uint32_t pageSize, std::uint32_t version);
};

/// The first 16 bytes of a resource on its own (.ytd, .yft, .ymap…): "RSC7", version, sizes. In an archive
/// they are part of the table of contents instead.
struct ResourceHeader {
    static constexpr std::uint32_t kMagic = 0x37435352; // "RSC7"
    static constexpr std::size_t kSize = 16;
    std::uint32_t version = 0;
    PageFlags system;   ///< The records.
    PageFlags graphics; ///< Data for the graphics card.

    [[nodiscard]] static bool startsLikeOne(ByteSpan file) noexcept;
    [[nodiscard]] static Result<ResourceHeader> read(ByteSpan file);
    /// The version stands in the flags as well, four bits in each.
    [[nodiscard]] static std::uint32_t versionOf(std::uint32_t systemFlags, std::uint32_t graphicsFlags) noexcept
    {
        return (systemFlags >> 28) << 4 | graphicsFlags >> 28;
    }
    void write(std::span<std::byte> out) const noexcept;
};

/// A resource, unpacked: a copy of two blocks of the game's memory. The records come first (the "system"
/// block), then data for the graphics card. A record points at another by its address: 0x50000000 + its
/// place in the first block, or 0x60000000 + its place in the second.
class Resource {
public:
    /// "This pointer leads nowhere." Reading there gives 0, so code can follow a chain of pointers and
    /// check only its end.
    static constexpr std::size_t kNowhere = SIZE_MAX / 2;
    static constexpr std::uint64_t kSystemBase = 0x50000000;
    static constexpr std::uint64_t kGraphicsBase = 0x60000000;

    /// Unpacks a resource file.
    static Result<Resource> open(ByteSpan file);

    [[nodiscard]] const ResourceHeader& header() const noexcept { return m_header; }
    [[nodiscard]] std::uint32_t version() const noexcept { return m_header.version; }
    [[nodiscard]] std::size_t systemSize() const noexcept { return m_systemSize; }
    [[nodiscard]] ByteSpan data() const noexcept { return m_data; }
    [[nodiscard]] std::size_t size() const noexcept { return m_data.size(); }

    [[nodiscard]] bool inside(std::size_t at, std::size_t count) const noexcept
    {
        return at <= m_data.size() && m_data.size() - at >= count;
    }
    /// The number at `at` (counted from the start of the records), or 0 outside the file.
    template <typename T>
    [[nodiscard]] T get(std::size_t at) const noexcept
    {
        return inside(at, sizeof(T)) ? loadScalar<T>(m_data, at) : T{};
    }
    template <std::size_t N>
    [[nodiscard]] std::array<float, N> floats(std::size_t at) const noexcept
    {
        std::array<float, N> out;
        for (std::size_t i = 0; i < N; ++i)
            out[i] = get<float>(at + 4 * i);
        return out;
    }
    [[nodiscard]] std::array<float, 3> vector(std::size_t at) const noexcept { return floats<3>(at); }
    /// Where an address leads, or kNowhere.
    [[nodiscard]] std::size_t place(std::uint64_t address) const noexcept;
    /// Where the pointer stored at `at` leads, or kNowhere.
    [[nodiscard]] std::size_t follow(std::size_t at) const noexcept { return place(get<std::uint64_t>(at)); }
    /// The text at `at`, up to its 0 (empty when there is none).
    [[nodiscard]] std::string text(std::size_t at) const;
    /// `count` bytes at `at`, or nothing when they aren't all there.
    [[nodiscard]] ByteSpan bytes(std::size_t at, std::size_t count) const noexcept
    {
        return inside(at, count) ? ByteSpan(m_data).subspan(at, count) : ByteSpan{};
    }
    /// A list of pointers: its place at `at` (u64), its length at `at` + 8 (u16).
    [[nodiscard]] std::vector<std::size_t> pointerList(std::size_t at) const;

    /// The unpacked bytes, to change some in place…
    [[nodiscard]] ByteBuffer& edit() noexcept { return m_data; }
    /// …and the file again.
    [[nodiscard]] Result<ByteBuffer> pack() const;

private:
    ResourceHeader m_header;
    ByteBuffer m_data; ///< Both blocks, one after the other.
    std::size_t m_systemSize = 0;
};

/// A resource file from two finished blocks. Each block's size must be what its flags say.
[[nodiscard]] Result<ByteBuffer> packResource(const ResourceHeader& header, ByteSpan blocks);

} // namespace viewer::games::gta5
