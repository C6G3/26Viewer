#pragma once

#include "viewer/core/ContentRegistry.hpp"
#include "viewer/core/Mesh.hpp"

namespace viewer::games::blur {

/// A custom track (.blurmap) in 3D: its roads, hills, walls, power-ups and the objects placed on it. Models of the
/// game among those come from the open game.
class CustomTrackDecoder final : public MeshDecoder {
public:
    std::string_view name() const noexcept override { return "Blur custom track"; }
    bool canDecode(std::string_view extension, ByteSpan data) const override;
    Result<Mesh> decode(ByteSpan data) const override { return decodeWith(data, {}); }
    Result<Mesh> decodeWith(ByteSpan data, const DecompileContext& context) const override;
};

} // namespace viewer::games::blur
