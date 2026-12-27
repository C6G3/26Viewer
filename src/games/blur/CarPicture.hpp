#pragma once

#include "viewer/core/Image.hpp"
#include "viewer/core/Mesh.hpp"

namespace viewer::games::blur {

/// A picture of a car for the menus: seen from the front and a little from above, on a see-through background. Without a
/// graphics card, so that every front-end can make one.
[[nodiscard]] Image pictureOfCar(const Mesh& car, std::uint32_t size = 512);

} // namespace viewer::games::blur
