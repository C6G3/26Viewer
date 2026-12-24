#pragma once

#include "Resource.hpp"

#include "viewer/core/Animation.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace viewer::games::gta5 {

/// Triangles of a collision shape that share a surface material.
struct CollisionPiece {
    std::uint8_t material = 0; ///< Number in the game's materials.dat.
    std::vector<float> positions; ///< x, y, z per vertex, in the game's coordinates.
    std::vector<std::uint32_t> indices;
};

/// One shape of a collision file: a box, a ball, a mesh…
struct CollisionShape {
    std::string kind; ///< "Box", "Geometry"…
    std::array<float, 3> boxMin{};
    std::array<float, 3> boxMax{};
    float margin = 0;
    std::uint32_t flags = 0;    ///< What it is (only in a composite).
    std::uint32_t touches = 0;  ///< What can touch it.
    std::vector<CollisionPiece> pieces;
};

/// The shapes at `at`: one, or a composite's (an empty entry for a missing one, so that the numbers of a
/// fragment's children still fit).
[[nodiscard]] std::vector<CollisionShape> readCollision(const Resource& resource, std::size_t at);

/// "CONCRETE", "CAR_GLASS_WEAK"…
[[nodiscard]] std::string_view surfaceName(std::uint8_t material) noexcept;
/// A colour to tell surfaces apart: 0xRRGGBB.
[[nodiscard]] std::uint32_t surfaceColour(std::uint8_t material) noexcept;

} // namespace viewer::games::gta5
