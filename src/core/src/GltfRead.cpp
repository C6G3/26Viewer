// Reading models from binary glTF 2.0 (.glb): a JSON description of the scene, then one block of vertices, indices and
// pictures. https://registry.khronos.org/glTF/specs/2.0/glTF-2.0.html
//
// Vertices are placed by their nodes while reading, so a Mesh has everything in one space. A list that points outside
// the file is an error; a picture that can't be read only leaves its part in one colour.

#include "viewer/core/Gltf.hpp"

#include "viewer/core/Animation.hpp"
#include "viewer/core/Json.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <optional>
#include <set>

namespace viewer::mesh {

namespace {

using json::Value;

constexpr std::uint32_t kMagic = 0x46546C67, kJson = 0x4E4F534A, kBinary = 0x004E4942; // "glTF", "JSON", "BIN"
constexpr Matrix43 kIdentity{1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};
constexpr int kDeepest = 200;                         ///< Nodes in nodes. More is a mistake.
constexpr std::size_t kMostVertices = 50'000'000;     ///< Of all parts. A file can use the same vertices many times.
constexpr int kTriangles = 4, kStrip = 5, kFan = 6;   ///< How a primitive's corners make triangles.

/// A whole number that can be an index or a size.
std::optional<std::size_t> count(const Value& value) noexcept
{
    const double number = value.asNumber(-1);
    if (!value.isNumber() || number < 0 || number > 4294967295.0 || number != std::floor(number))
        return std::nullopt;
    return static_cast<std::size_t>(number);
}

/// The entry of one of the file's lists that `index` points to, or null.
const Value* entry(const Value& list, const Value& index) noexcept
{
    const auto at = count(index);
    return at && *at < list.asArray().size() ? &list.asArray()[*at] : nullptr;
}

/// `N` numbers of a list, or what is usual when they aren't there.
template <std::size_t N>
std::array<float, N> numbers(const Value& list, std::array<float, N> usual) noexcept
{
    if (list.asArray().size() == N)
        for (std::size_t i = 0; i < N; ++i)
            usual[i] = static_cast<float>(list.asArray()[i].asNumber(usual[i]));
    return usual;
}

float number(const Value& value, double usual) noexcept
{
    return static_cast<float>(value.asNumber(usual));
}

/// A node's place relative to the one around it.
Matrix43 placeOf(const Value& node) noexcept
{
    if (node["matrix"].isArray()) { // column by column: the images of the axes, then the position
        constexpr std::array<float, 16> kUsual{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
        const auto m = numbers<16>(node["matrix"], kUsual);
        return {m[0], m[1], m[2], m[4], m[5], m[6], m[8], m[9], m[10], m[12], m[13], m[14]};
    }
    Transform t;
    t.position = numbers<3>(node["translation"], t.position);
    t.rotation = numbers<4>(node["rotation"], t.rotation);
    t.scale = numbers<3>(node["scale"], t.scale);
    return anim::toMatrix(t);
}

/// How directions of a surface turn with `m`: its inverse transposed, but for the length.
Matrix43 forNormals(const Matrix43& m, float& size) noexcept
{
    const Matrix43 out{m[4] * m[8] - m[5] * m[7], m[5] * m[6] - m[3] * m[8], m[3] * m[7] - m[4] * m[6],
                       m[2] * m[7] - m[1] * m[8], m[0] * m[8] - m[2] * m[6], m[1] * m[6] - m[0] * m[7],
                       m[1] * m[5] - m[2] * m[4], m[2] * m[3] - m[0] * m[5], m[0] * m[4] - m[1] * m[3],
                       0,                         0,                         0};
    size = m[0] * out[0] + m[1] * out[1] + m[2] * out[2];
    return out;
}

/// Light as numbers → as a screen shows it, 0 to 255.
std::uint32_t screenValue(float light) noexcept
{
    const float v = std::clamp(light, 0.0f, 1.0f);
    return static_cast<std::uint32_t>(
        std::lround(255.0f * (v <= 0.0031308f ? 12.92f * v : 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f)));
}

/// A colour for Mesh::Part::color, where 0 means that there is none: the darkest is almost black.
std::uint32_t screenColor(const std::array<float, 4>& light) noexcept
{
    const std::uint32_t color = screenValue(light[0]) << 16 | screenValue(light[1]) << 8 | screenValue(light[2]);
    return color ? color : 0x010101;
}

class Reader {
public:
    explicit Reader(bool ignoresBones = false) noexcept : m_ignoresBones(ignoresBones) {}

    Result<Mesh> read(ByteSpan file)
    {
        if (auto ok = openFile(file); !ok)
            return std::unexpected(ok.error());
        const Value& scenes = m_file["scenes"];
        const std::size_t nodes = m_file["nodes"].asArray().size();
        m_visited.assign(nodes, false);
        const Value* scene = scenes.asArray().empty() ? nullptr : entry(scenes, m_file["scene"]);
        if (!scene && !scenes.asArray().empty())
            scene = &scenes.asArray().front();
        if (scene) {
            for (const Value& root : (*scene)["nodes"].asArray())
                if (auto ok = addNode(count(root), -1, kIdentity, 0); !ok)
                    return std::unexpected(ok.error());
        } else { // no scene: every node that isn't in another one
            std::set<std::size_t> inner;
            for (const Value& node : m_file["nodes"].asArray())
                for (const Value& child : node["children"].asArray())
                    inner.insert(count(child).value_or(nodes));
            for (std::size_t i = 0; i < nodes; ++i)
                if (!inner.contains(i))
                    if (auto ok = addNode(i, -1, kIdentity, 0); !ok)
                        return std::unexpected(ok.error());
        }
        if (m_mesh.indices.empty())
            return fail(ErrorCode::NotFound, "the .glb file has no triangles");
        for (const auto& [what, times] : m_leftOut)
            m_mesh.notes.push_back(std::format("Not shown: {}{}", what, times > 1 ? std::format(" ({}x)", times) : ""));
        return std::move(m_mesh);
    }

    Result<std::vector<GlbPicture>> pictures(ByteSpan file)
    {
        if (auto ok = openFile(file); !ok)
            return std::unexpected(ok.error());
        std::vector<GlbPicture> out;
        for (const Value& image : m_file["images"].asArray())
            if (const Value* view = entry(m_file["bufferViews"], image["bufferView"]))
                if (const auto bytes = bytesOf(*view))
                    out.push_back({pictureName(image, out.size()), ByteBuffer(bytes->begin(), bytes->end())});
        return out;
    }

    Result<ByteBuffer> withPicture(ByteSpan file, std::size_t index, ByteSpan picture)
    {
        if (auto ok = openFile(file); !ok)
            return std::unexpected(ok.error());
        const bool isPng = picture.size() > 4 && loadScalar<std::uint32_t>(picture, 0) == 0x474E5089;
        if (!isPng && (picture.size() < 4 || (loadScalar<std::uint32_t>(picture, 0) & 0xFFFFFF) != 0xFFD8FF))
            return fail(ErrorCode::Unsupported, "only .png and .jpg pictures can be put into a .glb file");
        json::Array images = m_file["images"].asArray(), views = m_file["bufferViews"].asArray();
        Value* image = nullptr;
        for (std::size_t seen = 0; Value& one : images)
            if (const Value* view = entry(m_file["bufferViews"], one["bufferView"]); view && bytesOf(*view) && seen++ == index)
                image = &one;
        if (!image)
            return fail(ErrorCode::NotFound, "there is no picture #{} in this .glb file", index + 1);

        // The block of data is put together anew, view by view, so that the old picture leaves nothing behind.
        const std::size_t old = *count((*image)["bufferView"]);
        const auto users = [&](const json::Array& list) {
            return std::ranges::count_if(list, [&](const Value& one) { return count(one["bufferView"]) == old; });
        };
        const std::size_t place = users(images) + users(m_file["accessors"].asArray()) > 1 ? views.size() : old;
        if (place == views.size())
            views.push_back(json::Object{{"buffer", 0}});
        ByteBuffer binary;
        for (std::size_t i = 0; i < views.size(); ++i) {
            if (!views[i]["extensions"].isNull())
                return fail(ErrorCode::Unsupported, "the model's data is packed in a way that can't be changed");
            const auto data = i == place ? Result<ByteSpan>(picture) : bytesOf(views[i]);
            if (!data) // (in a file of its own, or past the end: it stays as it is)
                continue;
            binary.resize((binary.size() + 7) / 8 * 8);
            views[i].set("byteOffset", binary.size());
            views[i].set("byteLength", data->size());
            binary.append_range(*data);
        }
        json::Array buffers = m_file["buffers"].asArray();
        buffers.front().set("byteLength", binary.size());
        image->set("bufferView", place);
        image->set("mimeType", isPng ? "image/png" : "image/jpeg");
        m_file.set("images", std::move(images));
        m_file.set("bufferViews", std::move(views));
        m_file.set("buffers", std::move(buffers));

        std::string text = json::write(m_file);
        text.resize((text.size() + 3) / 4 * 4, ' ');
        binary.resize((binary.size() + 3) / 4 * 4);
        ByteBuffer out;
        const auto put = [&](std::initializer_list<std::size_t> values) {
            for (const std::size_t value : values)
                for (int shift = 0; shift < 32; shift += 8)
                    out.push_back(static_cast<std::byte>(value >> shift));
        };
        put({kMagic, 2, 12 + 8 + text.size() + 8 + binary.size(), text.size(), kJson});
        out.append_range(asBytes(text));
        put({binary.size(), kBinary});
        out.append_range(binary);
        return out;
    }

private:
    static std::string pictureName(const Value& image, std::size_t index)
    {
        const std::string name = image["name"].asString();
        return name.empty() ? std::format("picture {}", index + 1) : name;
    }

    Result<void> openFile(ByteSpan file)
    {
        if (file.size() < 20 || loadScalar<std::uint32_t>(file, 0) != kMagic)
            return fail(ErrorCode::InvalidFormat, "this isn't a .glb file");
        if (const auto version = loadScalar<std::uint32_t>(file, 4); version != 2)
            return fail(ErrorCode::Unsupported, "glTF version {} can't be read (only 2)", version);
        for (std::size_t at = 12; at + 8 <= file.size();) {
            const std::size_t size = loadScalar<std::uint32_t>(file, at);
            const auto kind = loadScalar<std::uint32_t>(file, at + 4);
            if (size > file.size() - at - 8)
                return fail(ErrorCode::InvalidFormat, "the .glb file is cut short");
            const ByteSpan body = file.subspan(at + 8, size);
            if (kind == kJson && m_file.isNull()) {
                auto parsed = json::parse({reinterpret_cast<const char*>(body.data()), body.size()});
                if (!parsed)
                    return fail(ErrorCode::InvalidFormat, "the .glb file's description is damaged: {}",
                                parsed.error().message);
                m_file = std::move(*parsed);
            } else if (kind == kBinary && m_binary.empty()) {
                m_binary = body;
            }
            at += 8 + (size + 3) / 4 * 4;
        }
        if (!m_file.isObject())
            return fail(ErrorCode::InvalidFormat, "the .glb file has no description of what is in it");
        for (const Value& needed : m_file["extensionsRequired"].asArray()) {
            const std::string name = needed.asString();
            if (name.contains("draco") || name.contains("meshopt"))
                return fail(ErrorCode::Unsupported, "the model's geometry is compressed ({}), which can't be read", name);
        }
        return {};
    }

    // ---- numbers -------------------------------------------------------------------------------------------

    /// Bytes of the binary block that one of the file's "bufferViews" stands for.
    Result<ByteSpan> bytesOf(const Value& view) const
    {
        const auto offset = count(view["byteOffset"]).value_or(0), size = count(view["byteLength"]).value_or(0);
        if (count(view["buffer"]).value_or(0) != 0 || entry(m_file["buffers"], 0) == nullptr
            || (*entry(m_file["buffers"], 0))["uri"].isString())
            return fail(ErrorCode::Unsupported, "part of the model is in a separate file");
        if (offset > m_binary.size() || size > m_binary.size() - offset)
            return fail(ErrorCode::OutOfBounds, "the .glb file points past its end");
        return m_binary.subspan(offset, size);
    }

    /// The values of one of the file's "accessors" as `Number`s, `width` for each of its elements.
    template <typename Number>
    Result<std::vector<Number>> valuesOf(const Value& index, std::size_t width) const
    {
        const Value* accessor = entry(m_file["accessors"], index);
        if (!accessor)
            return fail(ErrorCode::InvalidFormat, "the .glb file uses a list of numbers that isn't there");
        const std::string type = (*accessor)["type"].asString();
        const std::size_t stored = type == "SCALAR" ? 1 : type == "VEC2" ? 2 : type == "VEC3" ? 3 : type == "VEC4" ? 4 : 0;
        const int component = static_cast<int>((*accessor)["componentType"].asNumber());
        const std::size_t size = component == 5120 || component == 5121   ? 1
                                 : component == 5122 || component == 5123 ? 2
                                 : component == 5125 || component == 5126 ? 4
                                                                          : 0;
        const auto elements = count((*accessor)["count"]);
        if (stored < width || size == 0 || !elements)
            return fail(ErrorCode::InvalidFormat, "the .glb file has a list of an unexpected kind ({}, {})", type, component);
        if (!(*accessor)["sparse"].isNull())
            return fail(ErrorCode::Unsupported, "the model stores vertices as differences (\"sparse\"), which can't be read");
        if (*elements > kMostVertices * 6)
            return fail(ErrorCode::Unsupported, "the model is too big ({} values in one list)", *elements);
        std::vector<Number> out;
        const Value* view = entry(m_file["bufferViews"], (*accessor)["bufferView"]);
        if (!view) { // as the standard has it, all zero
            if (*elements > kMostVertices)
                return fail(ErrorCode::Unsupported, "the model is too big");
            out.assign(*elements * width, Number{});
            return out;
        }
        const auto bytes = bytesOf(*view);
        if (!bytes)
            return std::unexpected(bytes.error());
        const std::size_t offset = count((*accessor)["byteOffset"]).value_or(0);
        const std::size_t packed = size * stored, stride = std::max(count((*view)["byteStride"]).value_or(0), packed);
        if (*elements > 0 && (offset > bytes->size() || packed > bytes->size() - offset
                              || (*elements - 1) > (bytes->size() - offset - packed) / stride))
            return fail(ErrorCode::OutOfBounds, "the .glb file points past its end");
        const bool shares = (*accessor)["normalized"].asBool(); // whole numbers that stand for 0 to 1, or -1 to 1
        out.reserve(*elements * width);
        for (std::size_t e = 0; e < *elements; ++e)
            for (std::size_t c = 0; c < width; ++c)
                out.push_back(valueAt<Number>(*bytes, offset + e * stride + c * size, component, shares));
        return out;
    }

    template <typename Number>
    static Number valueAt(ByteSpan bytes, std::size_t at, int component, bool share) noexcept
    {
        const auto as = [&](auto stored, float most) {
            return share ? static_cast<Number>(std::max(static_cast<float>(stored) / most, -1.0f))
                         : static_cast<Number>(stored);
        };
        switch (component) {
        case 5120: return as(loadScalar<std::int8_t>(bytes, at), 127.0f);
        case 5121: return as(loadScalar<std::uint8_t>(bytes, at), 255.0f);
        case 5122: return as(loadScalar<std::int16_t>(bytes, at), 32767.0f);
        case 5123: return as(loadScalar<std::uint16_t>(bytes, at), 65535.0f);
        case 5125: return static_cast<Number>(loadScalar<std::uint32_t>(bytes, at));
        default: return static_cast<Number>(loadScalar<float>(bytes, at));
        }
    }

    // ---- the scene -----------------------------------------------------------------------------------------

    Result<void> addNode(std::optional<std::size_t> index, int parent, const Matrix43& around, int depth)
    {
        const auto& nodes = m_file["nodes"].asArray();
        if (!index || *index >= nodes.size() || depth > kDeepest || m_visited[*index])
            return {}; // (a node is in one place only)
        m_visited[*index] = true;
        const Value& node = nodes[*index];
        const Matrix43 place = anim::multiply(placeOf(node), around);
        const Value* mesh = entry(m_file["meshes"], node["mesh"]);
        std::string name = node["name"].asString();
        if (name.empty())
            name = mesh ? (*mesh)["name"].asString("Mesh") : "Node " + std::to_string(*index + 1);
        const int self = static_cast<int>(m_mesh.nodes.size());
        m_mesh.nodes.push_back({name, parent, place, std::nullopt});
        if (mesh) {
            // What bones move is stored where it is at rest: the node's own place doesn't count.
            const Matrix43& used = m_ignoresBones || node["skin"].isNull() ? place : kIdentity;
            for (const Value& primitive : (*mesh)["primitives"].asArray())
                if (auto ok = addPrimitive(primitive, name, self, used); !ok)
                    return ok;
        }
        for (const Value& child : node["children"].asArray())
            if (auto ok = addNode(count(child), self, place, depth + 1); !ok)
                return ok;
        return {};
    }

    Result<void> addPrimitive(const Value& primitive, const std::string& name, int node, const Matrix43& place)
    {
        const int mode = static_cast<int>(primitive["mode"].asNumber(kTriangles));
        const Value& attributes = primitive["attributes"];
        if (mode < kTriangles || mode > kFan) {
            ++m_leftOut["lines and points"];
            return {};
        }
        if (attributes["POSITION"].isNull())
            return {};
        const auto positions = valuesOf<float>(attributes["POSITION"], 3);
        if (!positions)
            return std::unexpected(positions.error());
        const std::size_t vertices = positions->size() / 3, first = m_mesh.vertexCount();
        if (vertices > kMostVertices || first > kMostVertices - vertices)
            return fail(ErrorCode::Unsupported, "the model is too big (more than {} vertices)", kMostVertices);

        std::vector<std::uint32_t> corners;
        if (primitive["indices"].isNull()) {
            for (std::size_t v = 0; v < vertices; ++v)
                corners.push_back(static_cast<std::uint32_t>(v));
        } else if (auto indices = valuesOf<std::uint32_t>(primitive["indices"], 1)) {
            corners = std::move(*indices);
        } else {
            return std::unexpected(indices.error());
        }
        if (std::ranges::any_of(corners, [&](std::uint32_t v) { return v >= vertices; }))
            return fail(ErrorCode::OutOfBounds, "'{}' has triangles with corners that aren't there", name);

        const Material material = materialOf(primitive["material"]);
        float size = 1;
        const Matrix43 turn = forNormals(place, size);
        addVertices(*positions, place);
        if (auto ok = addNormals(attributes["NORMAL"], vertices, turn, size); !ok)
            return ok;
        if (auto ok = addUvs(attributes, vertices, material); !ok)
            return ok;

        Mesh::Part part = material.part;
        part.name = name;
        part.node = node;
        const auto start = static_cast<std::uint32_t>(m_mesh.indices.size());
        addTriangles(corners, mode, static_cast<std::uint32_t>(first), /*insideOut=*/size < 0);
        part.lods = {{start, static_cast<std::uint32_t>(m_mesh.indices.size()) - start}};
        if (part.lods.front().indexCount > 0)
            m_mesh.parts.push_back(std::move(part));
        return {};
    }

    void addVertices(const std::vector<float>& positions, const Matrix43& place)
    {
        for (std::size_t at = 0; at + 2 < positions.size(); at += 3)
            m_mesh.positions.append_range(anim::apply(place, {positions[at], positions[at + 1], positions[at + 2]}));
    }

    Result<void> addNormals(const Value& index, std::size_t vertices, const Matrix43& turn, float size)
    {
        std::vector<float> normals;
        if (!index.isNull()) {
            auto stored = valuesOf<float>(index, 3);
            if (!stored)
                return std::unexpected(stored.error());
            normals = std::move(*stored);
        }
        normals.resize(3 * vertices); // (without one, the viewer works it out from the triangles)
        for (std::size_t at = 0; at < normals.size(); at += 3) {
            std::array<float, 3> n = anim::rotate(turn, {normals[at], normals[at + 1], normals[at + 2]});
            const float length = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
            for (float& value : n)
                value = length > 1e-20f ? (size < 0 ? -value : value) / length : 0.0f;
            m_mesh.normals.append_range(n);
        }
        return {};
    }

    void addTriangles(const std::vector<std::uint32_t>& corners, int mode, std::uint32_t first, bool insideOut)
    {
        const auto add = [&](std::uint32_t a, std::uint32_t b, std::uint32_t c) {
            if (a == b || b == c || a == c)
                return;
            if (insideOut)
                std::swap(b, c);
            m_mesh.indices.insert(m_mesh.indices.end(), {first + a, first + b, first + c});
        };
        if (mode == kTriangles)
            for (std::size_t i = 0; i + 2 < corners.size(); i += 3)
                add(corners[i], corners[i + 1], corners[i + 2]);
        else if (mode == kStrip)
            for (std::size_t i = 0; i + 2 < corners.size(); ++i)
                add(corners[i], corners[i + 1 + i % 2], corners[i + 2 - i % 2]);
        else
            for (std::size_t i = 1; i + 1 < corners.size(); ++i)
                add(corners[0], corners[i], corners[i + 1]);
    }

    // ---- materials ----------------------------------------------------------------------------------------

    struct Material {
        Mesh::Part part; ///< What it says about a part: colour, texture, how it shines.
        std::string uvs = "TEXCOORD_0";
        /// Where the picture lies on the part: u' = m[0] u + m[1] v + m[2], v' = m[3] u + m[4] v + m[5].
        std::array<float, 6> move{1, 0, 0, 0, 1, 0};
    };

    Result<void> addUvs(const Value& attributes, std::size_t vertices, const Material& material)
    {
        const Value& index = attributes[material.uvs].isNull() ? attributes["TEXCOORD_0"] : attributes[material.uvs];
        std::vector<float> uvs;
        if (!index.isNull()) {
            auto stored = valuesOf<float>(index, 2);
            if (!stored)
                return std::unexpected(stored.error());
            uvs = std::move(*stored);
        }
        uvs.resize(2 * vertices);
        const auto& m = material.move;
        for (std::size_t at = 0; at < uvs.size(); at += 2) {
            const float u = uvs[at], v = uvs[at + 1];
            m_mesh.uvs.push_back(m[0] * u + m[1] * v + m[2]);
            m_mesh.uvs.push_back(m[3] * u + m[4] * v + m[5]);
        }
        return {};
    }

    const Material& materialOf(const Value& index)
    {
        const Value* source = entry(m_file["materials"], index);
        const std::size_t key = source ? *count(index) : m_file["materials"].asArray().size();
        const auto [known, isNew] = m_materials.try_emplace(key);
        if (!isNew)
            return known->second;
        Material& material = known->second;
        static const Value kNone;
        const Value& from = source ? *source : kNone;
        const Value& metal = from["pbrMetallicRoughness"];
        // (An older way to say the same: a "diffuse" colour and picture.)
        const Value& older = from["extensions"]["KHR_materials_pbrSpecularGlossiness"];
        const bool isOlder = metal.isNull() && !older.isNull();
        const Value& picture = isOlder ? older["diffuseTexture"] : metal["baseColorTexture"];
        const auto color = numbers<4>(isOlder ? older["diffuseFactor"] : metal["baseColorFactor"], {1, 1, 1, 1});

        Mesh::Part& part = material.part;
        part.material = from["name"].asString();
        if (part.material.empty())
            part.material = source ? std::format("Material {}", key + 1) : "No material";
        part.color = screenColor(color);
        // Without any word on it the standard has bare metal; a plain surface is nearer to what is meant.
        const bool says = !metal["metallicFactor"].isNull() || !metal["metallicRoughnessTexture"].isNull();
        part.surface = Mesh::Part::Surface{
            .metallic = std::clamp(says ? number(metal["metallicFactor"], 1.0) : 0.0f, 0.0f, 1.0f),
            .roughness = std::clamp(isOlder ? 1.0f - number(older["glossinessFactor"], 1.0)
                                            : number(metal["roughnessFactor"], says ? 1.0 : 0.6),
                                    0.0f, 1.0f),
            .opacity = 1.0f,
            .glow = 0.0f};
        // A lamp: light of its own, in the colour that is shown anyway. (With a picture of its own only parts glow.)
        if (const auto light = numbers<3>(from["emissiveFactor"], {0, 0, 0}); from["emissiveTexture"].isNull())
            part.surface->glow = std::clamp(std::max({light[0], light[1], light[2]}), 0.0f, 1.0f) * 0.7f;

        const std::string mode = from["alphaMode"].asString("OPAQUE");
        const bool blends = mode == "BLEND";
        const auto texture = picture.isNull() ? std::nullopt : textureOf(picture);
        part.alpha = mode == "MASK" ? Mesh::Part::Alpha::CutOut : Mesh::Part::Alpha::Opaque;
        if (blends) {
            part.surface->opacity = std::clamp(color[3], 0.0f, 1.0f);
            // Many programs write "BLEND" for every picture that has room for see-through parts.
            if (texture && m_seeThrough[static_cast<std::size_t>(*texture)])
                part.alpha = Mesh::Part::Alpha::Blend;
        }
        // Glass can say how much light goes through it, instead of having a colour that is see-through.
        const float through = std::clamp(number(from["extensions"]["KHR_materials_transmission"]["transmissionFactor"], 0), 0.0f, 1.0f);
        if (through > 0 && !texture)
            part.surface->opacity = std::min(part.surface->opacity, 1 - 0.8f * through);
        if (texture) {
            part.textures.push_back({"baseColorTexture", *texture});
            part.tint = Mesh::Part::Tint::Fixed;
            const Value& moved = picture["extensions"]["KHR_texture_transform"];
            const auto set = count(moved["texCoord"].isNull() ? picture["texCoord"] : moved["texCoord"]).value_or(0);
            material.uvs = std::format("TEXCOORD_{}", set);
            const auto offset = numbers<2>(moved["offset"], {0, 0}), scale = numbers<2>(moved["scale"], {1, 1});
            const float angle = number(moved["rotation"], 0), c = std::cos(angle), s = std::sin(angle);
            material.move = {c * scale[0], s * scale[1], offset[0], -s * scale[0], c * scale[1], offset[1]};
        }
        return material;
    }

    /// The picture a material uses, as an index into Mesh::textures; nothing when it can't be read.
    std::optional<int> textureOf(const Value& use)
    {
        const Value* texture = entry(m_file["textures"], use["index"]);
        const auto source = texture ? count((*texture)["source"]) : std::nullopt;
        const Value* image = source ? entry(m_file["images"], (*texture)["source"]) : nullptr;
        if (!image) {
            ++m_leftOut["a picture of a kind that can't be read"];
            return std::nullopt;
        }
        if (const auto known = m_pictures.find(*source); known != m_pictures.end())
            return known->second;
        const std::string name = pictureName(*image, *source);
        std::optional<int> index;
        const Value* view = entry(m_file["bufferViews"], (*image)["bufferView"]);
        const auto bytes = view ? bytesOf(*view) : Result<ByteSpan>(fail(ErrorCode::NotFound, "it is a separate file"));
        if (auto picture = bytes ? image::decodePicture(*bytes) : Result<Image>(std::unexpected(bytes.error()))) {
            bool seeThrough = false;
            for (std::size_t at = 3; at < picture->rgba.size() && !seeThrough; at += 4)
                seeThrough = picture->rgba[at] < 250;
            index = static_cast<int>(m_mesh.textures.size());
            m_mesh.textures.push_back({name, std::move(*picture), {}});
            m_seeThrough.push_back(seeThrough);
        } else {
            ++m_leftOut[std::format("the picture '{}' ({})", name, picture.error().message)];
        }
        m_pictures.emplace(*source, index);
        return index;
    }

    Value m_file;
    ByteSpan m_binary;
    Mesh m_mesh;
    std::vector<bool> m_visited;                       ///< Per node.
    std::vector<bool> m_seeThrough;                    ///< Per texture of the mesh.
    std::map<std::size_t, std::optional<int>> m_pictures; ///< The file's image → the mesh's texture.
    std::map<std::size_t, Material> m_materials;
    std::map<std::string, int> m_leftOut;              ///< What isn't shown, and how often.
    bool m_ignoresBones;
};

} // namespace

Result<Mesh> fromGlb(ByteSpan file, bool ignoresBones)
{
    return Reader(ignoresBones).read(file);
}

Result<std::vector<GlbPicture>> glbPictures(ByteSpan file)
{
    return Reader().pictures(file);
}

Result<ByteBuffer> replaceGlbPicture(ByteSpan file, std::size_t index, ByteSpan picture)
{
    return Reader().withPicture(file, index, picture);
}

} // namespace viewer::mesh
