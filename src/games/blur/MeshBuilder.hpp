#pragma once

#include "viewer/core/Animation.hpp"
#include "viewer/core/Mesh.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

namespace viewer::games::blur {

/// Triangles that are being put together, to become a part of a mesh.
struct Sheet {
    std::vector<float> positions; ///< x, y, z per corner point.
    std::vector<float> normals;   ///< The same, or empty: the viewer works them out.
    std::vector<std::uint32_t> indices;

    std::uint32_t point(double x, double y, double z)
    {
        positions.insert(positions.end(), {static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)});
        return static_cast<std::uint32_t>(positions.size() / 3 - 1);
    }
    void triangle(std::uint32_t a, std::uint32_t b, std::uint32_t c) { indices.insert(indices.end(), {a, b, c}); }
    /// Four corners in order around it.
    void quad(std::uint32_t a, std::uint32_t b, std::uint32_t c, std::uint32_t d)
    {
        triangle(a, b, c);
        triangle(a, c, d);
    }
};

/// Puts a mesh together from other meshes and from sheets, in Blur's space (left-handed: x right, y up, z forward).
class MeshBuilder {
public:
    MeshBuilder() { m_mesh.leftHanded = true; }

    [[nodiscard]] Mesh& mesh() noexcept { return m_mesh; }

    /// A node to put parts on, whose middle is at `at`.
    int addNode(std::string name, int parent = -1, std::array<float, 3> at = {0, 0, 0});
    /// Adds parts of `from`, moved by `place`. `nodeFor` gives the node for a part, or nothing to leave it out. Their
    /// pictures come along, each once however often a model is added.
    void add(const Mesh& from, const Matrix43& place, const std::function<std::optional<int>(const Mesh::Part&)>& nodeFor,
             std::size_t levels = 1);
    /// Adds a sheet as a part in one colour. One without triangles isn't added.
    Mesh::Part* add(const Sheet& sheet, std::string name, int node, std::uint32_t color);

private:
    [[nodiscard]] int textureOf(const Mesh& from, int texture);

    Mesh m_mesh;
    /// Pictures that are here already: where the pixels were and what the picture is called → its number. (Not which
    /// model it came from: the next one can lie at the same address when that is gone.)
    std::map<std::tuple<const void*, std::string, std::uint32_t, std::uint32_t>, int> m_textures;
};

/// The space that some parts of a mesh take up.
struct Box {
    std::array<float, 3> low{1e30f, 1e30f, 1e30f};
    std::array<float, 3> high{-1e30f, -1e30f, -1e30f};

    void include(const std::array<float, 3>& p) noexcept;
    /// Every corner of a part's triangles at the most detailed level.
    void include(const Mesh& mesh, const Mesh::Part& part) noexcept;
    [[nodiscard]] bool empty() const noexcept { return low[0] > high[0]; }
    [[nodiscard]] float middle(std::size_t axis) const noexcept { return (low[axis] + high[axis]) / 2; }
    [[nodiscard]] float size(std::size_t axis) const noexcept { return high[axis] - low[axis]; }
};

} // namespace viewer::games::blur
