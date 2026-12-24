// Writing models as binary glTF 2.0 (.glb): a JSON description of the nodes,
// meshes and materials, followed by one block of vertices, indices and pictures.
// https://registry.khronos.org/glTF/specs/2.0/glTF-2.0.html

#include "viewer/core/Gltf.hpp"

#include "viewer/core/Animation.hpp"
#include "viewer/core/FileTypes.hpp"
#include "viewer/core/Json.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <map>
#include <optional>
#include <span>

namespace viewer::mesh {

namespace {

using json::Array;
using json::Object;
using json::Value;

constexpr std::uint32_t kUnused = std::numeric_limits<std::uint32_t>::max();

// glTF's numbers for what a value is stored as, and for what a block is used for.
constexpr int kByte = 5121;
constexpr int kInteger = 5125;
constexpr int kFloat = 5126;
constexpr int kVertexData = 34962;
constexpr int kIndexData = 34963;

constexpr Matrix43 kIdentity{1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};

/// A node's place with x mirrored, for left-handed models.
Matrix43 mirrored(Matrix43 m) noexcept
{
    for (const std::size_t at : {1, 2, 3, 6, 9})
        m[at] = -m[at];
    return m;
}

/// The transform, or only its position when it can't be undone (a scale of zero).
Matrix43 usable(const Matrix43& m) noexcept
{
    const float size = m[0] * (m[4] * m[8] - m[5] * m[7]) - m[1] * (m[3] * m[8] - m[5] * m[6])
                       + m[2] * (m[3] * m[7] - m[4] * m[6]);
    if (std::isfinite(size) && std::abs(size) > 1e-9f)
        return m;
    return {1, 0, 0, 0, 1, 0, 0, 0, 1, m[9], m[10], m[11]};
}

template <typename T>
ByteSpan bytesOf(const std::vector<T>& values) noexcept
{
    return std::as_bytes(std::span(values));
}

template <typename Numbers>
Array numbers(const Numbers& values)
{
    Array out;
    for (const float value : values)
        out.emplace_back(static_cast<double>(value));
    return out;
}

/// "veh_Paint_a_b_c.fx" and "Material 10" → "veh_Paint_a_b_c_10".
std::string materialName(const Mesh::Part& part)
{
    std::string name = part.shader.substr(0, part.shader.find(" ["));
    if (const std::size_t dot = name.rfind(".fx"); dot != std::string::npos)
        name.resize(dot);
    if (name.empty())
        return part.material.empty() ? "material" : part.material;
    const std::string number = part.material.substr(part.material.rfind(' ') + 1);
    if (!number.empty() && std::ranges::all_of(number, [](char c) { return c >= '0' && c <= '9'; }))
        name += "_" + number;
    return name;
}

/// A plain colour (r, g, b, opacity), metal and roughness for an effect, so that
/// the parts can be told apart before anyone sets up materials.
struct Look {
    std::array<double, 4> color{0.5, 0.5, 0.52, 1.0};
    double metal = 0.0;
    double rough = 0.6;
};

Look lookFor(const Mesh::Part& part)
{
    const std::string name = toLower(part.shader);
    const auto has = [&](std::string_view what) { return name.find(what) != std::string::npos; };
    if (part.color != 0) {
        const auto channel = [&](int shift) { return static_cast<double>((part.color >> shift) & 255u) / 255.0; };
        return {{channel(16), channel(8), channel(0), 1.0}, 0.0, 0.6};
    }
    if (has("_paint"))
        return {{0.42, 0.45, 0.50, 1.0}, 0.0, 0.25};
    if (has("glass"))
        return {{0.05, 0.07, 0.09, 0.4}, 0.0, 0.05};
    if (has("chrome") || has("alloy"))
        return {{0.75, 0.75, 0.78, 1.0}, 1.0, 0.15};
    if (has("light") || has("neon"))
        return {{1.0, 0.95, 0.85, 1.0}, 0.0, 0.3};
    if (has("matt") || has("detail"))
        return {{0.06, 0.06, 0.065, 1.0}, 0.0, 0.7};
    return {};
}

class Writer {
public:
    explicit Writer(const Mesh& mesh) : m_mesh(mesh), m_newIndex(mesh.vertexCount(), kUnused)
    {
        for (const Mesh::Node& node : mesh.nodes)
            m_places.push_back(usable(mesh.leftHanded ? mirrored(node.transform) : node.transform));
    }

    Result<ByteBuffer> write(const GlbOptions& options)
    {
        addTree();
        const auto model = [&](const Mesh::Part& part) { return !m_mesh.isHelper(part); };
        if (auto ok = addLevel(0, -1, model); !ok)
            return std::unexpected(ok.error());
        if (options.everything) {
            for (std::size_t level = 1; level < m_mesh.lodCount(); ++level)
                if (auto ok = addGroup(std::format("LOD{}", level), level, model); !ok)
                    return std::unexpected(ok.error());
            const auto shadow = [](const Mesh::Part& part) { return part.shadow; };
            if (auto ok = addGroup("Shadow", 0, shadow); !ok)
                return std::unexpected(ok.error());
            const auto collision = [&](const Mesh::Part& part) { return part.collision && m_mesh.isHelper(part); };
            if (auto ok = addGroup("Collision", 0, collision); !ok)
                return std::unexpected(ok.error());
        }
        if (m_meshes.empty())
            return fail(ErrorCode::NotFound, "the model has no triangles");
        return finished();
    }

private:
    /// The model's nodes, each placed relative to its parent. A node's index
    /// here is its index in the mesh.
    void addTree()
    {
        const auto parentOf = [&](std::size_t i) {
            const int parent = m_mesh.nodes[i].parent;
            const bool valid = parent >= 0 && static_cast<std::size_t>(parent) < m_mesh.nodes.size()
                               && static_cast<std::size_t>(parent) != i;
            return valid ? parent : -1;
        };
        for (std::size_t i = 0; i < m_mesh.nodes.size(); ++i) {
            const int parent = parentOf(i);
            const Matrix43 local =
                parent < 0 ? m_places[i]
                           : anim::multiply(m_places[i], anim::inverse(m_places[static_cast<std::size_t>(parent)]));
            addNode(m_mesh.nodes[i].name, local, -1);
        }
        for (std::size_t i = 0; i < m_mesh.nodes.size(); ++i) {
            if (const int parent = parentOf(i); parent >= 0)
                m_children[static_cast<std::size_t>(parent)].emplace_back(i);
            else
                m_roots.emplace_back(i);
        }
    }

    /// Adds a node, beneath `parent` (an index), or on its own when that is -1.
    std::size_t addNode(const std::string& name, const Matrix43& place, int parent, bool root = false)
    {
        const std::size_t index = m_nodes.size();
        Value node;
        node.set("name", name);
        if (place != kIdentity) {
            // (Column by column: the images of the x, y and z axes, then the position.)
            Array matrix;
            for (std::size_t column = 0; column < 4; ++column) {
                for (std::size_t row = 0; row < 3; ++row)
                    matrix.emplace_back(static_cast<double>(place[3 * column + row]));
                matrix.emplace_back(column == 3 ? 1.0 : 0.0);
            }
            node.set("matrix", std::move(matrix));
        }
        m_nodes.push_back(std::move(node));
        m_children.emplace_back();
        if (parent >= 0)
            m_children[static_cast<std::size_t>(parent)].emplace_back(index);
        else if (root)
            m_roots.emplace_back(index);
        return index;
    }

    template <typename Wanted>
    Result<void> addGroup(const std::string& name, std::size_t level, const Wanted& wanted)
    {
        const bool any = std::ranges::any_of(m_mesh.parts, [&](const Mesh::Part& part) {
            return wanted(part) && level < part.lods.size() && part.lods[level].indexCount > 0;
        });
        if (!any)
            return {};
        const std::size_t root = addNode(name, kIdentity, -1, true);
        return addLevel(level, static_cast<int>(root), wanted);
    }

    /// The wanted parts at one level: one glTF mesh per node, one primitive per
    /// part. `group`: put them beneath that node, in nodes of their own.
    template <typename Wanted>
    Result<void> addLevel(std::size_t level, int group, const Wanted& wanted)
    {
        struct Holder {
            int node;
            std::string name;
            auto operator<=>(const Holder&) const = default;
        };
        std::map<Holder, Array> holders;
        for (const Mesh::Part& part : m_mesh.parts) {
            if (!wanted(part) || level >= part.lods.size() || part.lods[level].indexCount < 3)
                continue;
            const bool hasNode = part.node >= 0 && static_cast<std::size_t>(part.node) < m_mesh.nodes.size();
            const Matrix43& place = hasNode ? m_places[static_cast<std::size_t>(part.node)] : kIdentity;
            auto primitive = makePrimitive(part, part.lods[level], place);
            if (!primitive)
                return std::unexpected(primitive.error());
            const Holder holder = hasNode ? Holder{part.node, m_mesh.nodes[static_cast<std::size_t>(part.node)].name}
                                          : Holder{-1, part.name};
            holders[holder].push_back(std::move(*primitive));
        }
        for (auto& [holder, primitives] : holders) {
            std::size_t node = static_cast<std::size_t>(std::max(holder.node, 0));
            if (holder.node < 0)
                node = addNode(holder.name, kIdentity, group, group < 0);
            else if (group >= 0)
                node = addNode(holder.name, m_places[node], group);
            m_nodes[node].set("mesh", m_meshes.size());
            m_meshes.push_back(Object{{"name", holder.name}, {"primitives", std::move(primitives)}});
        }
        return {};
    }

    /// A part's triangles, with only the vertices they use, relative to `place`.
    Result<Value> makePrimitive(const Mesh::Part& part, const Mesh::Range& range, const Matrix43& place)
    {
        const std::size_t end = std::size_t{range.firstIndex} + range.indexCount;
        if (end > m_mesh.indices.size())
            return fail(ErrorCode::OutOfBounds, "part {} has triangles past the end of the list", part.name);
        // Mirroring turns triangles inside out, so their corners change order.
        const std::array<std::size_t, 3> order =
            m_mesh.leftHanded ? std::array<std::size_t, 3>{0, 2, 1} : std::array<std::size_t, 3>{0, 1, 2};
        std::vector<std::uint32_t> indices, used;
        indices.reserve(range.indexCount);
        for (std::size_t i = range.firstIndex; i + 2 < end; i += 3)
            for (const std::size_t corner : order) {
                const std::uint32_t vertex = m_mesh.indices[i + corner];
                if (vertex >= m_newIndex.size())
                    return fail(ErrorCode::OutOfBounds, "part {} uses a vertex that isn't there", part.name);
                if (m_newIndex[vertex] == kUnused) {
                    m_newIndex[vertex] = static_cast<std::uint32_t>(used.size());
                    used.push_back(vertex);
                }
                indices.push_back(m_newIndex[vertex]);
            }
        for (const std::uint32_t vertex : used)
            m_newIndex[vertex] = kUnused;

        Value attributes;
        addPositions(attributes, used, place);
        addNormals(attributes, used, place);
        addPairs(attributes, "TEXCOORD_0", m_mesh.uvs, used);
        addPairs(attributes, "TEXCOORD_1", m_mesh.uvs2, used);
        if (m_mesh.colors.size() == 4 * m_mesh.vertexCount()) {
            std::vector<std::uint8_t> colors;
            colors.reserve(4 * used.size());
            for (const std::uint32_t vertex : used)
                colors.append_range(std::span(m_mesh.colors).subspan(4 * std::size_t{vertex}, 4));
            const std::size_t accessor = addAccessor(bytesOf(colors), kVertexData, kByte, "VEC4", used.size());
            m_accessors[accessor].set("normalized", true);
            attributes.set("_COLOR", accessor);
        }

        Value primitive;
        primitive.set("attributes", std::move(attributes));
        primitive.set("indices", addAccessor(bytesOf(indices), kIndexData, kInteger, "SCALAR", indices.size()));
        auto material = materialOf(part);
        if (!material)
            return std::unexpected(material.error());
        primitive.set("material", *material);
        return primitive;
    }

    /// A vertex's x, y, z from one of the mesh's lists, in glTF's axes.
    std::array<float, 3> triple(const std::vector<float>& values, std::uint32_t vertex) const noexcept
    {
        const std::size_t at = 3 * std::size_t{vertex};
        return {m_mesh.leftHanded ? -values[at] : values[at], values[at + 1], values[at + 2]};
    }

    void addPositions(Value& attributes, const std::vector<std::uint32_t>& used, const Matrix43& place)
    {
        const Matrix43 toNode = anim::inverse(place);
        std::vector<float> positions;
        positions.reserve(3 * used.size());
        std::array<float, 3> low, high;
        low.fill(std::numeric_limits<float>::max());
        high.fill(std::numeric_limits<float>::lowest());
        for (const std::uint32_t vertex : used) {
            const std::array<float, 3> p = anim::apply(toNode, triple(m_mesh.positions, vertex));
            for (std::size_t axis = 0; axis < 3; ++axis) {
                low[axis] = std::min(low[axis], p[axis]);
                high[axis] = std::max(high[axis], p[axis]);
            }
            positions.append_range(p);
        }
        const std::size_t accessor = addAccessor(bytesOf(positions), kVertexData, kFloat, "VEC3", used.size());
        m_accessors[accessor].set("min", numbers(low));
        m_accessors[accessor].set("max", numbers(high));
        attributes.set("POSITION", accessor);
    }

    void addNormals(Value& attributes, const std::vector<std::uint32_t>& used, const Matrix43& place)
    {
        if (m_mesh.normals.size() != m_mesh.positions.size())
            return;
        std::vector<float> normals;
        normals.reserve(3 * used.size());
        bool any = false;
        for (const std::uint32_t vertex : used) {
            const std::array<float, 3> n = triple(m_mesh.normals, vertex);
            std::array<float, 3> turned{};
            float length = 0;
            for (std::size_t axis = 0; axis < 3; ++axis) {
                turned[axis] = n[0] * place[3 * axis] + n[1] * place[3 * axis + 1] + n[2] * place[3 * axis + 2];
                length += turned[axis] * turned[axis];
            }
            length = std::sqrt(length);
            if (length > 1e-6f) {
                any = true;
                for (float& value : turned)
                    value /= length;
            } else {
                turned = {0, 1, 0};
            }
            normals.append_range(turned);
        }
        if (any)
            attributes.set("NORMAL", addAccessor(bytesOf(normals), kVertexData, kFloat, "VEC3", used.size()));
    }

    void addPairs(Value& attributes, std::string_view name, const std::vector<float>& values,
                  const std::vector<std::uint32_t>& used)
    {
        if (values.size() != 2 * m_mesh.vertexCount())
            return;
        std::vector<float> pairs;
        pairs.reserve(2 * used.size());
        for (const std::uint32_t vertex : used)
            pairs.append_range(std::span(values).subspan(2 * std::size_t{vertex}, 2));
        attributes.set(name, addAccessor(bytesOf(pairs), kVertexData, kFloat, "VEC2", used.size()));
    }

    // ---- materials and pictures ---------------------------------------------------------

    Result<std::size_t> materialOf(const Mesh::Part& part)
    {
        Value textures{Object{}}, constants{Object{}};
        for (const Mesh::TextureSlot& slot : part.textures)
            textures.set(slot.name, slot.texture >= 0 && static_cast<std::size_t>(slot.texture) < m_mesh.textures.size()
                                        ? m_mesh.textures[static_cast<std::size_t>(slot.texture)].name
                                        : std::string("(not in the file)"));
        for (const Mesh::Constant& constant : part.constants)
            constants.set(constant.name, numbers(constant.values));
        Value extras;
        extras.set("shader", part.shader);
        extras.set("material", part.material);
        if (!part.textures.empty())
            extras.set("textures", std::move(textures));
        if (!part.constants.empty())
            extras.set("constants", std::move(constants));

        const std::string name = materialName(part);
        const std::string key = std::format("{} {} {}", name, static_cast<int>(part.alpha), json::write(extras));
        if (const auto known = m_materialOf.find(key); known != m_materialOf.end())
            return known->second;

        const Look look = lookFor(part);
        Array color;
        for (const double channel : look.color)
            color.emplace_back(channel);
        Value surface;
        std::optional<Picture> picture;
        if (const int texture = colourTexture(part);
            texture >= 0 && static_cast<std::size_t>(texture) < m_mesh.textures.size()) {
            auto added = pictureOf(static_cast<std::size_t>(texture));
            if (!added)
                return std::unexpected(added.error());
            picture = *added;
            surface.set("baseColorTexture", Object{{"index", picture->texture}});
        } else {
            surface.set("baseColorFactor", std::move(color));
        }
        surface.set("metallicFactor", look.metal);
        surface.set("roughnessFactor", look.rough);

        Value material;
        material.set("name", name);
        material.set("pbrMetallicRoughness", std::move(surface));
        material.set("doubleSided", true);
        const AlphaUse use = alphaUse(part, picture && picture->seeThrough);
        if (use == AlphaUse::CutOut)
            material.set("alphaMode", "MASK");
        else if (use != AlphaUse::Opaque || (!picture && look.color[3] < 1.0))
            material.set("alphaMode", "BLEND");
        material.set("extras", std::move(extras));
        m_materials.push_back(std::move(material));
        m_materialOf.emplace(key, m_materials.size() - 1);
        return m_materials.size() - 1;
    }

    struct Picture {
        std::size_t texture = 0; ///< Its index in the file's "textures".
        bool seeThrough = false; ///< Some of it isn't solid.
    };

    Result<Picture> pictureOf(std::size_t texture)
    {
        if (const auto known = m_pictures.find(texture); known != m_pictures.end())
            return known->second;
        const Mesh::Texture& source = m_mesh.textures[texture];
        auto image = textureImage(source);
        if (!image)
            return std::unexpected(image.error());
        auto png = image::encodePng(*image);
        if (!png)
            return std::unexpected(png.error());
        Picture picture;
        for (std::size_t at = 3; at < image->rgba.size() && !picture.seeThrough; at += 4)
            picture.seeThrough = image->rgba[at] < 250;
        picture.texture = m_textures.size();
        m_textures.push_back(Object{{"source", m_images.size()}, {"name", source.name}});
        m_images.push_back(
            Object{{"name", source.name}, {"mimeType", "image/png"}, {"bufferView", addBlock(*png, 0)}});
        m_pictures.emplace(texture, picture);
        return picture;
    }

    // ---- the binary block ---------------------------------------------------------------

    std::size_t addBlock(ByteSpan data, int use)
    {
        m_binary.resize((m_binary.size() + 3) / 4 * 4);
        Value view;
        view.set("buffer", 0);
        view.set("byteOffset", m_binary.size());
        view.set("byteLength", data.size());
        if (use != 0)
            view.set("target", use);
        m_binary.append_range(data);
        m_views.push_back(std::move(view));
        return m_views.size() - 1;
    }

    std::size_t addAccessor(ByteSpan data, int use, int component, std::string_view type, std::size_t count)
    {
        Value accessor;
        accessor.set("bufferView", addBlock(data, use));
        accessor.set("componentType", component);
        accessor.set("count", count);
        accessor.set("type", type);
        m_accessors.push_back(std::move(accessor));
        return m_accessors.size() - 1;
    }

    Result<ByteBuffer> finished()
    {
        for (std::size_t i = 0; i < m_nodes.size(); ++i)
            if (!m_children[i].empty())
                m_nodes[i].set("children", std::move(m_children[i]));
        m_binary.resize((m_binary.size() + 3) / 4 * 4);

        Value document;
        document.set("asset", Object{{"version", "2.0"}, {"generator", "26Viewer"}});
        document.set("scene", 0);
        document.set("scenes", Array{Object{{"nodes", std::move(m_roots)}}});
        // (glTF doesn't allow empty lists.)
        const auto list = [&](std::string_view name, Array& values) {
            if (!values.empty())
                document.set(name, std::move(values));
        };
        list("nodes", m_nodes);
        list("meshes", m_meshes);
        list("materials", m_materials);
        list("textures", m_textures);
        list("images", m_images);
        list("accessors", m_accessors);
        list("bufferViews", m_views);
        document.set("buffers", Array{Object{{"byteLength", m_binary.size()}}});
        std::string text = json::write(document);
        text.resize((text.size() + 3) / 4 * 4, ' ');

        const std::size_t total = 12 + 8 + text.size() + 8 + m_binary.size();
        if (total > std::numeric_limits<std::uint32_t>::max())
            return fail(ErrorCode::Unsupported, "the model is too big for one .glb file (4 GB)");
        ByteBuffer out(12 + 8);
        storeScalar(out, 0, std::uint32_t{0x46546C67}); // "glTF"
        storeScalar(out, 4, std::uint32_t{2});
        storeScalar(out, 8, static_cast<std::uint32_t>(total));
        storeScalar(out, 12, static_cast<std::uint32_t>(text.size()));
        storeScalar(out, 16, std::uint32_t{0x4E4F534A}); // "JSON"
        out.reserve(total);
        out.append_range(asBytes(text));
        const std::size_t binary = out.size();
        out.resize(binary + 8);
        storeScalar(out, binary, static_cast<std::uint32_t>(m_binary.size()));
        storeScalar(out, binary + 4, std::uint32_t{0x004E4942}); // "BIN"
        out.append_range(m_binary);
        return out;
    }

    const Mesh& m_mesh;
    std::vector<Matrix43> m_places;        ///< Where each of the mesh's nodes is, in glTF's axes.
    std::vector<std::uint32_t> m_newIndex; ///< A vertex's index in the part being written.
    std::vector<Array> m_children;         ///< Of each node.
    Array m_roots, m_nodes, m_meshes, m_materials, m_textures, m_images, m_accessors, m_views;
    std::map<std::string, std::size_t> m_materialOf;
    std::map<std::size_t, Picture> m_pictures;
    ByteBuffer m_binary;
};

} // namespace

Result<ByteBuffer> toGlb(const Mesh& mesh, const GlbOptions& options)
{
    if (mesh.positions.empty())
        return fail(ErrorCode::NotFound, "the model has no vertices");
    return Writer(mesh).write(options);
}

} // namespace viewer::mesh
