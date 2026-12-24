#pragma once

#include "viewer/core/Bytes.hpp"

#include <array>
#include <cstdint>

namespace viewer::image {

/// Decodes a BC7 block (16 bytes) into 16 RGBA pixels, row by row.
void decodeBc7Block(ByteSpan block, std::array<std::array<std::uint8_t, 4>, 16>& out) noexcept;

} // namespace viewer::image
