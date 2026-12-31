#include "viewer/core/Archive.hpp"

#include <algorithm>

namespace viewer {

ByteBuffer FilePatch::appliedTo(ByteBuffer original) const
{
    original.resize(static_cast<std::size_t>(size));
    for (const Piece& piece : pieces)
        if (piece.at < size)
            std::ranges::copy(ByteSpan(piece.data).first(static_cast<std::size_t>(std::min<std::uint64_t>(piece.data.size(), size - piece.at))),
                              original.begin() + static_cast<std::ptrdiff_t>(piece.at));
    return original;
}

Result<ByteBuffer> Archive::readStart(std::size_t index, std::size_t count) const
{
    auto bytes = read(index);
    if (bytes && bytes->size() > count)
        bytes->resize(count);
    return bytes;
}

Result<std::shared_ptr<const ByteSource>> Archive::openEntry(std::size_t index) const
{
    auto bytes = read(index);
    if (!bytes)
        return std::unexpected(bytes.error());
    return memorySource(std::move(*bytes));
}

} // namespace viewer
