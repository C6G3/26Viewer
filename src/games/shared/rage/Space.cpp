#include "rage/Space.hpp"

namespace viewer::games::rage {

std::array<float, 3> toViewer(const std::array<float, 3>& p) noexcept
{
    return {-p[0], p[2], p[1]};
}

Matrix43 boneToViewer(const Transform& rest) noexcept
{
    const auto& [x, y, z, w] = rest.rotation;
    Transform turned;
    turned.rotation = {-x, z, y, w};
    turned.position = toViewer(rest.position);
    turned.scale = {rest.scale[0], rest.scale[2], rest.scale[1]};
    return anim::toMatrix(turned);
}

} // namespace viewer::games::rage
