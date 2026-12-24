#pragma once

#include "viewer/core/Animation.hpp"

#include <array>

namespace viewer::games::rage {

/// The games count x to the right, y forwards and z up; the viewer x to the right, y up and z towards you.
/// The model is turned to face you, so its right side ends up on your left: x changes sign. That is a plain
/// rotation (nothing gets mirrored).
[[nodiscard]] std::array<float, 3> toViewer(const std::array<float, 3>& p) noexcept;
/// A bone's place relative to its parent, turned the same way.
[[nodiscard]] Matrix43 boneToViewer(const Transform& rest) noexcept;

} // namespace viewer::games::rage
