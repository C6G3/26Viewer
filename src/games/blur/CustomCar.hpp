#pragma once

#include "viewer/core/ContentRegistry.hpp"
#include "viewer/core/Mesh.hpp"

namespace viewer::games::blur {

/// A custom car (.blurcar) as it is in the game: the body in the file, fitted the way its maker set it, on the wheels
/// of the car it names. Those, and the body of a car without one of its own, come from the open game; without it the
/// file's own body is shown alone.
class CustomCarDecoder final : public MeshDecoder {
public:
    std::string_view name() const noexcept override { return "Blur custom car"; }
    bool canDecode(std::string_view extension, ByteSpan data) const override;
    Result<Mesh> decode(ByteSpan data) const override { return decodeWith(data, {}); }
    Result<Mesh> decodeWith(ByteSpan data, const DecompileContext& context) const override;
};

} // namespace viewer::games::blur
