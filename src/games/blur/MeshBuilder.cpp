#include "MeshBuilder.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace viewer::games::blur {

namespace {

constexpr std::uint32_t kUnused = std::numeric_limits<std::uint32_t>::max();

float dot(const std::array<float, 3>& a, float x, float y, float z) noexcept
{
    return a[0] * x + a[1] * y + a[2] * z;
}

bool turnsInsideOut(const Matrix43& m) noexcept
{
    return m[0] * (m[4] * m[8] - m[5] * m[7]) - m[1] * (m[3] * m[8] - m[5] * m[6]) + m[2] * (m[3] * m[7] - m[4] * m[6]) < 0;
}

} // namespace

int MeshBuilder::addNode(std::string name, int parent, std::array<float, 3> at)
{
    m_mesh.nodes.push_back({std::move(name), parent, {1, 0, 0, 0, 1, 0, 0, 0, 1, at[0], at[1], at[2]}, std::nullopt});
    return static_cast<int>(m_mesh.nodes.size()) - 1;
}

int MeshBuilder::textureOf(const Mesh& from, int texture)
{
    if (texture < 0 || static_cast<std::size_t>(texture) >= from.textures.size())
        return -1;
    const Mesh::Texture& picture = from.textures[static_cast<std::size_t>(texture)];
    const bool isDecoded = !picture.image.rgba.empty();
    const void* pixels = isDecoded ? static_cast<const void*>(picture.image.rgba.data()) : picture.stored.data.data();
    const auto [known, isNew] = m_textures.try_emplace({pixels, picture.name,
                                                        isDecoded ? picture.image.width : picture.stored.width,
                                                        isDecoded ? picture.image.height : picture.stored.height},
                                                       static_cast<int>(m_mesh.textures.size()));
    if (isNew)
        m_mesh.textures.push_back(picture);
    return known->second;
}

void MeshBuilder::add(const Mesh& from, const Matrix43& place,
                      const std::function<std::optional<int>(const Mesh::Part&)>& nodeFor, std::size_t levels)
{
    const bool hasNormals = from.normals.size() == from.positions.size();
    const bool hasUvs = from.uvs.size() == 2 * from.vertexCount();
    const bool hasOpenness = from.openness.size() == from.vertexCount();
    // Directions of a surface turn with the inverse, its rows and columns swapped.
    const Matrix43 back = anim::inverse(place);
    const bool insideOut = turnsInsideOut(place);
    std::vector<std::uint32_t> newIndex(from.vertexCount(), kUnused), used;
    for (const Mesh::Part& part : from.parts) {
        const auto node = nodeFor(part);
        if (!node)
            continue;
        Mesh::Part copy = part;
        copy.node = *node;
        copy.lods.clear();
        copy.bones.clear(); // (it stands still)
        for (Mesh::TextureSlot& slot : copy.textures)
            slot.texture = textureOf(from, slot.texture);
        for (std::size_t level = 0; level < std::min(levels, part.lods.size()); ++level) {
            const Mesh::Range& range = part.lods[level];
            const auto start = static_cast<std::uint32_t>(m_mesh.indices.size());
            for (std::size_t i = 0; i < range.indexCount; ++i) {
                const std::size_t corner = insideOut && i % 3 != 0 ? i + (i % 3 == 1 ? 1 : -1) : i; // the last two swapped
                const std::uint32_t vertex = from.indices[range.firstIndex + corner];
                if (newIndex[vertex] == kUnused) {
                    newIndex[vertex] = static_cast<std::uint32_t>(m_mesh.vertexCount());
                    used.push_back(vertex);
                    const std::size_t v = vertex;
                    m_mesh.positions.append_range(
                        anim::apply(place, {from.positions[3 * v], from.positions[3 * v + 1], from.positions[3 * v + 2]}));
                    std::array<float, 3> normal{};
                    if (hasNormals) {
                        const std::array<float, 3> n{from.normals[3 * v], from.normals[3 * v + 1], from.normals[3 * v + 2]};
                        normal = {dot(n, back[0], back[1], back[2]), dot(n, back[3], back[4], back[5]),
                                  dot(n, back[6], back[7], back[8])};
                        const float length = std::hypot(normal[0], normal[1], normal[2]);
                        for (float& value : normal)
                            value = length > 1e-20f ? value / length : 0.0f;
                    }
                    m_mesh.normals.append_range(normal);
                    m_mesh.uvs.push_back(hasUvs ? from.uvs[2 * v] : 0.0f);
                    m_mesh.uvs.push_back(hasUvs ? from.uvs[2 * v + 1] : 0.0f);
                    m_mesh.openness.push_back(hasOpenness ? from.openness[v] : 255);
                }
                m_mesh.indices.push_back(newIndex[vertex]);
            }
            copy.lods.push_back({start, range.indexCount});
        }
        m_mesh.parts.push_back(std::move(copy));
        for (const std::uint32_t vertex : used)
            newIndex[vertex] = kUnused;
        used.clear();
    }
}

Mesh::Part* MeshBuilder::add(const Sheet& sheet, std::string name, int node, std::uint32_t color)
{
    if (sheet.indices.empty())
        return nullptr;
    const auto first = static_cast<std::uint32_t>(m_mesh.vertexCount());
    const auto start = static_cast<std::uint32_t>(m_mesh.indices.size());
    m_mesh.positions.append_range(sheet.positions);
    m_mesh.normals.append_range(sheet.normals);
    m_mesh.normals.resize(m_mesh.positions.size());
    m_mesh.uvs.resize(m_mesh.positions.size() / 3 * 2);
    m_mesh.openness.resize(m_mesh.positions.size() / 3, 255);
    for (const std::uint32_t index : sheet.indices)
        m_mesh.indices.push_back(first + index);
    Mesh::Part part;
    part.name = std::move(name);
    part.material = part.name;
    part.node = node;
    part.color = color;
    part.lods = {{start, static_cast<std::uint32_t>(sheet.indices.size())}};
    m_mesh.parts.push_back(std::move(part));
    return &m_mesh.parts.back();
}

void Box::include(const std::array<float, 3>& p) noexcept
{
    for (std::size_t axis = 0; axis < 3; ++axis) {
        low[axis] = std::min(low[axis], p[axis]);
        high[axis] = std::max(high[axis], p[axis]);
    }
}

void Box::include(const Mesh& mesh, const Mesh::Part& part) noexcept
{
    if (part.lods.empty())
        return;
    const Mesh::Range& range = part.lods.front();
    for (std::size_t i = range.firstIndex; i < std::size_t{range.firstIndex} + range.indexCount; ++i) {
        const std::size_t v = mesh.indices[i];
        include({mesh.positions[3 * v], mesh.positions[3 * v + 1], mesh.positions[3 * v + 2]});
    }
}

} // namespace viewer::games::blur
