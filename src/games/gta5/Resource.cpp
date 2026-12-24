#include "Resource.hpp"

#include "viewer/core/Compression.hpp"

#include <algorithm>

namespace viewer::games::gta5 {

namespace {

/// The counts of a PageFlags: from the biggest page (256 times the smallest) down to the smallest.
struct PageField {
    unsigned shift;
    std::uint32_t mask;
    unsigned scale; ///< Page size = smallest << scale.
};
constexpr std::array<PageField, 9> kFields{{
    {4, 0x1, 8},
    {5, 0x3, 7},
    {7, 0xF, 6},
    {11, 0x3F, 5},
    {17, 0x7F, 4},
    {24, 0x1, 3},
    {25, 0x1, 2},
    {26, 0x1, 1},
    {27, 0x1, 0},
}};

constexpr std::uint32_t smallestPage(std::uint32_t flags) noexcept
{
    return 0x200u << (flags & 0xF);
}

} // namespace

std::uint64_t PageFlags::size() const noexcept
{
    std::uint64_t units = 0;
    for (const PageField& field : kFields)
        units += static_cast<std::uint64_t>(value >> field.shift & field.mask) << field.scale;
    return units * smallestPage(value);
}

std::vector<std::uint32_t> PageFlags::pages() const
{
    std::vector<std::uint32_t> out;
    for (const PageField& field : kFields)
        out.insert(out.end(), value >> field.shift & field.mask, smallestPage(value) << field.scale);
    return out;
}

Result<PageFlags> PageFlags::of(std::uint32_t pageCount, std::uint32_t pageSize, std::uint32_t version)
{
    // The field with room for the most pages has 16 times the smallest size.
    PageFlags flags{(version & 0xF) << 28};
    if (pageCount == 0)
        return flags;
    std::uint32_t shift = 0;
    while (shift < 16 && (0x2000u << shift) < pageSize)
        ++shift;
    if (shift == 16 || (0x2000u << shift) != pageSize || pageCount > 0x7F)
        return fail(ErrorCode::Unsupported, "a resource can't have {} pages of {} bytes", pageCount, pageSize);
    flags.value |= pageCount << 17 | shift;
    return flags;
}

bool ResourceHeader::startsLikeOne(ByteSpan file) noexcept
{
    return file.size() >= kSize && loadScalar<std::uint32_t>(file, 0) == kMagic;
}

Result<ResourceHeader> ResourceHeader::read(ByteSpan file)
{
    if (!startsLikeOne(file))
        return fail(ErrorCode::InvalidFormat, "not a resource of GTA V (no \"RSC7\" at its start)");
    return ResourceHeader{loadScalar<std::uint32_t>(file, 4), {loadScalar<std::uint32_t>(file, 8)},
                          {loadScalar<std::uint32_t>(file, 12)}};
}

void ResourceHeader::write(std::span<std::byte> out) const noexcept
{
    storeScalar(out, 0, kMagic);
    storeScalar(out, 4, version);
    storeScalar(out, 8, system.value);
    storeScalar(out, 12, graphics.value);
}

Result<Resource> Resource::open(ByteSpan file)
{
    const auto header = ResourceHeader::read(file);
    if (!header)
        return std::unexpected(header.error());
    Resource out;
    out.m_header = *header;
    out.m_systemSize = static_cast<std::size_t>(header->system.size());
    const std::uint64_t size = header->system.size() + header->graphics.size();
    constexpr std::uint64_t kLimit = std::uint64_t{1} << 31;
    if (size > kLimit)
        return fail(ErrorCode::InvalidFormat, "its header asks for {} of memory", formatSize(size));
    if (auto ok = compression::inflateRawAppend(file.subspan(ResourceHeader::kSize), static_cast<std::size_t>(size),
                                                out.m_data);
        !ok)
        return std::unexpected(ok.error());
    return out;
}

std::size_t Resource::place(std::uint64_t address) const noexcept
{
    if (address >= kSystemBase && address - kSystemBase < m_systemSize)
        return static_cast<std::size_t>(address - kSystemBase);
    if (address >= kGraphicsBase && address - kGraphicsBase < m_data.size() - m_systemSize)
        return m_systemSize + static_cast<std::size_t>(address - kGraphicsBase);
    return kNowhere;
}

std::string Resource::text(std::size_t at) const
{
    if (at >= m_data.size())
        return {};
    return std::string(cstringAt(m_data, at));
}

std::vector<std::size_t> Resource::pointerList(std::size_t at) const
{
    std::vector<std::size_t> out;
    const std::size_t list = follow(at);
    const std::size_t count = get<std::uint16_t>(at + 8);
    if (list == kNowhere)
        return out;
    out.reserve(count);
    for (std::size_t i = 0; i < count; ++i)
        out.push_back(follow(list + 8 * i));
    return out;
}

Result<ByteBuffer> Resource::pack() const
{
    return packResource(m_header, m_data);
}

Result<ByteBuffer> packResource(const ResourceHeader& header, ByteSpan blocks)
{
    if (blocks.size() != header.system.size() + header.graphics.size())
        return fail(ErrorCode::InvalidFormat, "the resource has {} bytes, its header says {}", blocks.size(),
                    header.system.size() + header.graphics.size());
    ByteBuffer out(ResourceHeader::kSize);
    header.write(out);
    if (auto ok = compression::deflateRawAppend(blocks, out); !ok)
        return std::unexpected(ok.error());
    return out;
}

} // namespace viewer::games::gta5
