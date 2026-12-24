#pragma once

#include "viewer/core/Mesh.hpp"

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

namespace viewer::mcp {

/// What a model is made of, as text: its size, the tree of named nodes, and each
/// part's node, effect, triangles, place and textures. Places are given with x to
/// the right, y up and z forward, whichever way the game itself has them.
[[nodiscard]] std::string describeModel(const Mesh& mesh, std::string_view where);

/// Writes a model for other 3D programs: <folder>/<name>.glb, and its textures as
/// pictures in <folder>/<name>_textures. Returns what was written and how to open it.
[[nodiscard]] Result<std::string> exportModel(const Mesh& mesh, const std::filesystem::path& folder,
                                              const std::string& name, bool everything);

/// A model, and how many bytes its file has.
struct ModelFile {
    const Mesh& mesh;
    std::uint64_t bytes = 0;
};

/// Compares a model with the one it is to take the place of, and lists what is
/// likely to go wrong in the game (missing elements, collision shapes that don't
/// fit the new body, far more triangles…).
[[nodiscard]] std::string compareModels(const ModelFile& made, const ModelFile& original);

} // namespace viewer::mcp
