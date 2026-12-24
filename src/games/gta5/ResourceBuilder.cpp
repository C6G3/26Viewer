#include "ResourceBuilder.hpp"

#include <algorithm>
#include <array>

namespace viewer::games::gta5 {

namespace {

constexpr std::uint64_t aligned(std::uint64_t size) noexcept
{
    return (size + 15) / 16 * 16;
}

/// Page sizes come in nine steps, each half of the one before; this is how many of each a resource can have,
/// and where that number stands in its flags. The ordinary page is the fifth.
struct PageClass {
    std::uint32_t most;
    unsigned shift;
};
constexpr std::array<PageClass, 9> kClasses{
    {{1, 4}, {3, 5}, {15, 7}, {63, 11}, {127, 17}, {1, 24}, {1, 25}, {1, 26}, {1, 27}}};
constexpr std::size_t kOrdinary = 4;
constexpr std::size_t kMostPages = 128;

} // namespace

ResourceBuilder::Block ResourceBuilder::addSystem(ByteBuffer data)
{
    m_blocks.push_back({std::move(data), false, 0});
    return m_blocks.size() - 1;
}

ResourceBuilder::Block ResourceBuilder::addText(std::string_view text)
{
    const ByteSpan bytes = asBytes(text);
    ByteBuffer data(bytes.begin(), bytes.end());
    data.push_back(std::byte{0});
    return addSystem(std::move(data));
}

ResourceBuilder::Block ResourceBuilder::addGraphics(ByteBuffer data)
{
    m_blocks.push_back({std::move(data), true, 0});
    return m_blocks.size() - 1;
}

void ResourceBuilder::point(Block block, std::size_t at, Block target, std::size_t targetOffset)
{
    m_pointers.push_back({block, at, target, targetOffset});
}

Result<PageFlags> ResourceBuilder::place(bool graphics, std::size_t maxPages)
{
    std::vector<Entry*> blocks;
    for (Entry& entry : m_blocks)
        if (entry.graphics == graphics)
            blocks.push_back(&entry);
    if (blocks.empty())
        return PageFlags{};
    // The root stays in front: it is where the game starts reading. The others go by size, biggest first.
    std::stable_sort(blocks.begin() + (graphics ? 0 : 1), blocks.end(),
                     [](const Entry* a, const Entry* b) { return a->data.size() > b->data.size(); });

    struct Page {
        std::size_t kind;
        std::uint64_t used = 0;
        std::vector<Entry*> blocks;
    };
    for (unsigned shift = 0; shift < 16; ++shift) {
        const auto pageSize = [&](std::size_t kind) { return std::uint64_t{0x200} << shift << (8 - kind); };
        std::vector<Page> pages;
        bool fits = true;
        const std::uint64_t rootSize = graphics ? 0 : aligned(blocks.front()->data.size());
        for (std::size_t i = 0; i < blocks.size() && fits; ++i) {
            const std::uint64_t size = aligned(blocks[i]->data.size());
            const auto page = std::ranges::find_if(
                pages, [&](const Page& p) { return pageSize(p.kind) - p.used >= size; });
            if (page != pages.end()) {
                page->used += size;
                page->blocks.push_back(blocks[i]);
                continue;
            }
            // The first page also has to take the biggest block, which follows the root.
            const std::uint64_t needed =
                !graphics && i == 0 && blocks.size() > 1 ? rootSize + aligned(blocks[1]->data.size()) : size;
            std::size_t kind = kOrdinary;
            while (kind > 0 && pageSize(kind) < needed)
                --kind;
            fits = pageSize(kind) >= needed;
            pages.push_back({kind, size, {blocks[i]}});
        }
        if (!fits)
            continue;
        // The last page may be smaller when little is in it.
        Page& last = pages.back();
        while (last.kind + 1 < kClasses.size() && last.kind >= kOrdinary && pageSize(last.kind + 1) >= last.used)
            ++last.kind;
        std::array<std::uint32_t, kClasses.size()> counts{};
        for (const Page& page : pages)
            ++counts[page.kind];
        bool possible = pages.size() <= maxPages;
        for (std::size_t kind = 0; kind < counts.size(); ++kind)
            possible = possible && counts[kind] <= kClasses[kind].most;
        // In memory the big pages come first, and the root has to be in the very first one.
        possible = possible && (graphics || std::ranges::none_of(pages, [&](const Page& p) { return p.kind < pages.front().kind; }));
        if (!possible)
            continue;

        std::ranges::stable_sort(pages, {}, &Page::kind);
        std::uint64_t start = 0;
        for (const Page& page : pages) {
            std::uint64_t at = start;
            for (Entry* block : page.blocks) {
                block->at = at;
                at += aligned(block->data.size());
            }
            start += pageSize(page.kind);
        }
        PageFlags flags{shift};
        for (std::size_t kind = 0; kind < counts.size(); ++kind)
            flags.value |= counts[kind] << kClasses[kind].shift;
        return flags;
    }
    return fail(ErrorCode::Unsupported, "too much data for one resource file");
}

Result<ByteBuffer> ResourceBuilder::build(std::uint32_t version)
{
    // The list of pages: how many there are, and room for a number for each.
    const Block pageList = addSystem(ByteBuffer(16 + 8 * kMostPages));
    point(0, 8, pageList);
    auto graphics = place(true, kMostPages - 1);
    if (!graphics)
        return std::unexpected(graphics.error());
    const std::size_t graphicsPages = graphics->pages().size();
    auto system = place(false, kMostPages - graphicsPages);
    if (!system)
        return std::unexpected(system.error());
    m_blocks[pageList].data[8] = static_cast<std::byte>(system->pages().size());
    m_blocks[pageList].data[9] = static_cast<std::byte>(graphicsPages);

    for (const Pointer& pointer : m_pointers) {
        const Entry& target = m_blocks[pointer.target];
        storeScalar(std::span(m_blocks[pointer.block].data), pointer.at,
                    (target.graphics ? Resource::kGraphicsBase : Resource::kSystemBase) + target.at + pointer.offset);
    }
    const std::uint64_t systemSize = system->size();
    ByteBuffer memory(static_cast<std::size_t>(systemSize + graphics->size()));
    for (const Entry& entry : m_blocks)
        std::ranges::copy(entry.data,
                          memory.begin() + static_cast<std::ptrdiff_t>(entry.at + (entry.graphics ? systemSize : 0)));
    system->value |= (version >> 4 & 0xF) << 28;
    graphics->value |= (version & 0xF) << 28;
    return packResource({version, *system, *graphics}, memory);
}

} // namespace viewer::games::gta5
