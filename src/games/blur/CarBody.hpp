#pragma once

#include "CarModel.hpp"

#include "viewer/core/Mesh.hpp"

#include <array>
#include <string>
#include <vector>

namespace viewer::games::blur {

/// One of the game's cars with a body of somebody's own.
struct NewBody {
    ByteBuffer model; ///< The .model file.
    Box box;          ///< Around the body, in the car.
    float glassTop = 0; ///< How high its windows reach.
    std::vector<std::string> notes;
};

/// Takes everything but the wheels away from a car of the game (its .model file) and puts `body` in its place, as it is: a mesh
/// that is called like a part of the game ("e_door_left") becomes that part, all others are the body. Its materials and pictures
/// come along. Only glass is told apart by itself, because the game can see through nothing but windows and lamp covers.
///
/// `hubs`: where the middles of the right wheels are, front and back. `takesPaint`: what is called paint in it gets the colour
/// that the player picks.
[[nodiscard]] Result<NewBody> withBody(ByteSpan car, const Mesh& body, const std::array<Point, 2>& hubs, bool takesPaint);

} // namespace viewer::games::blur
