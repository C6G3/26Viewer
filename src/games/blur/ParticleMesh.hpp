#pragma once

#include "viewer/core/ContentRegistry.hpp"

namespace viewer::games::blur {

/// Blur's .particlemesh: small things that effects throw about (a newspaper, a bottle, a piece of wood), each in a few shapes. They
/// are laid out in rows here, one for each thing. See docs/formats/blur.md ("Particle shapes").
class ParticleMeshDecoder final : public MeshDecoder {
public:
    std::string_view name() const noexcept override { return "Blur particle shapes"; }
    bool canDecode(std::string_view extension, ByteSpan data) const override;
    Result<Mesh> decode(ByteSpan data) const override;
};

} // namespace viewer::games::blur
