#pragma once

#include "viewer/core/Image.hpp"
#include "viewer/core/Mesh.hpp"

#include <cstdint>

namespace viewer::games::blur {

/// The outline of a car for the menus, the way the game has its own ones (ui/data/ipf/car_icons.ipf): seen from its left side, so
/// that it looks to the left, in one colour. One sees through its windows and through deep openings in its sides, and there is a
/// gap around each wheel.
[[nodiscard]] Image silhouetteOfCar(const Mesh& car, std::uint32_t size);

} // namespace viewer::games::blur
