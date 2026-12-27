#pragma once

#include "viewer/core/ContentRegistry.hpp"
#include "viewer/core/Mesh.hpp"

#include <cstdint>
#include <string>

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

struct MapBuilderFile;

/// What CustomCarDecoder makes of a file that is open already.
[[nodiscard]] Result<Mesh> customCar(const MapBuilderFile& car, const DecompileContext& context);
/// The body that a custom car brings along, fitted the way its maker set it: in the car's space, looking along +z.
[[nodiscard]] Result<Mesh> customCarBody(const MapBuilderFile& car);
/// One of the game's cars on its wheels ("Dodge_ViperACR_Stock"), painted in a colour (0xRRGGBB).
[[nodiscard]] Result<Mesh> gameCarOnWheels(const std::string& engineName, std::uint32_t paint, const DecompileContext& context);

} // namespace viewer::games::blur
