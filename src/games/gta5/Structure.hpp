#pragma once

#include "viewer/core/ContentRegistry.hpp"

namespace viewer::games::gta5 {

/// What is in a resource, as a tree: a model's materials with all their settings, its bones, detail levels,
/// parts that come off, collision and lamps; a texture file's textures.
class ResourceStructure final : public StructureParser {
public:
    std::string_view name() const noexcept override { return "GTA V file contents"; }
    bool canParse(std::string_view extension, ByteSpan data) const override;
    Result<StructureNode> parse(ByteSpan data) const override;
};

} // namespace viewer::games::gta5
