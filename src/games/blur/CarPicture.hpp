#pragma once

#include "viewer/core/AddOns.hpp"
#include "viewer/core/Environment.hpp"
#include "viewer/core/Image.hpp"
#include "viewer/core/Mesh.hpp"

#include <cstdint>
#include <optional>

namespace viewer::games::blur {

inline constexpr std::uint32_t kCarPictureSize = 512;

/// A picture of a car for the menus, on a see-through background: from where the game's own ones are taken, and with its
/// headlights on as they have them. Without a graphics card, so that every front-end can make one.
/// `paint` (0xRRGGBB) is its colour. Without it, it has the one that is in the mesh. It mirrors what is `around` it. Without that,
/// this is the street, turned so that its trees are in the windscreen.
[[nodiscard]] Image pictureOfCar(const Mesh& car, std::optional<std::uint32_t> paint = {}, const Environment* around = nullptr,
                                 std::uint32_t size = kCarPictureSize);
/// The same in a style that somebody has chosen, or the outline (CarSilhouette.hpp).
[[nodiscard]] Image pictureOfCar(const Mesh& car, const PortraitStyle& style);

/// Whether the player can paint it in the game.
[[nodiscard]] bool isPaintable(const Mesh& car);

} // namespace viewer::games::blur
