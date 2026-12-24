#pragma once

#include "Resource.hpp"

#include <cstdint>
#include <string_view>
#include <vector>

namespace viewer::games::gta5 {

/// Puts a resource together from blocks: finds a place for each, so that none crosses from one page of
/// memory into the next, and fills in the pointers between them.
class ResourceBuilder {
public:
    using Block = std::size_t; ///< Number of a block, as returned by the add functions.

    /// Records. The first one added is the resource's root and must have 16 bytes or more in front: the
    /// builder fills in the pointer at +8 (to the list of pages).
    Block addSystem(ByteBuffer data);
    Block addText(std::string_view text);
    /// Data for the graphics card.
    Block addGraphics(ByteBuffer data);
    /// Has `block`'s bytes `at` … `at` + 8 point at `target`.
    void point(Block block, std::size_t at, Block target, std::size_t targetOffset = 0);
    [[nodiscard]] ByteBuffer& data(Block block) noexcept { return m_blocks[block].data; }

    [[nodiscard]] Result<ByteBuffer> build(std::uint32_t version);

private:
    struct Entry {
        ByteBuffer data;
        bool graphics = false;
        std::uint64_t at = 0; ///< In its part.
    };
    struct Pointer {
        Block block;
        std::size_t at;
        Block target;
        std::size_t offset;
    };
    /// Finds places for the blocks of one part. Returns the pages.
    Result<PageFlags> place(bool graphics, std::size_t maxPages);

    std::vector<Entry> m_blocks;
    std::vector<Pointer> m_pointers;
};

} // namespace viewer::games::gta5
