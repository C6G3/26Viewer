// Records of GTA V's models. Offsets after CodeWalker's Drawable.cs and Frag.cs; see docs/formats/gta5.md.

#include "Drawable.hpp"

#include "Names.hpp"

#include "viewer/core/Mesh.hpp"

#include <algorithm>
#include <cmath>
#include <set>

namespace viewer::games::gta5 {

namespace {

constexpr std::size_t kNowhere = Resource::kNowhere;

std::vector<Shader> readShaders(const Resource& r, std::size_t group)
{
    std::vector<Shader> out;
    // Pictures the file holds itself: their records are in its texture dictionary.
    std::set<std::size_t> own;
    if (const std::size_t dictionary = r.follow(group + 0x08); dictionary != kNowhere)
        own.insert_range(r.pointerList(dictionary + 0x30));

    for (const std::size_t at : r.pointerList(group + 0x10)) {
        Shader shader;
        shader.name = r.get<std::uint32_t>(at + 0x08);
        shader.preset = r.get<std::uint32_t>(at + 0x18);
        shader.bucket = r.get<std::uint8_t>(at + 0x11);
        // First 16 bytes for each setting (a type and a pointer), then the numbers, then the names' hashes.
        const std::size_t settings = r.follow(at);
        const std::size_t count = r.get<std::uint8_t>(at + 0x10);
        std::size_t hashes = settings;
        for (std::size_t i = 0; i < count; ++i)
            hashes += 16 + std::size_t{16} * r.get<std::uint8_t>(settings + 16 * i);
        for (std::size_t i = 0; i < count && r.inside(settings, 16 * count); ++i) {
            const std::size_t rows = r.get<std::uint8_t>(settings + 16 * i);
            const std::size_t value = r.follow(settings + 16 * i + 8);
            const auto parameter = r.get<std::uint32_t>(hashes + 4 * i);
            if (rows == 0) {
                ShaderTexture texture{parameter, r.text(r.follow(value + 0x28)), kNowhere};
                if (own.contains(value))
                    texture.at = value;
                shader.textures.push_back(std::move(texture));
                continue;
            }
            ShaderValue numbers{parameter, {}};
            for (std::size_t row = 0; row < rows; ++row)
                numbers.rows.push_back(r.floats<4>(value + 16 * row));
            shader.values.push_back(std::move(numbers));
        }
        out.push_back(std::move(shader));
    }
    return out;
}

std::vector<Bone> readBones(const Resource& r, std::size_t skeleton, std::size_t joints)
{
    std::vector<Bone> out;
    const std::size_t bones = r.follow(skeleton + 0x20);
    const std::size_t count = r.get<std::uint16_t>(skeleton + 0x5E);
    if (!r.inside(bones, 0x50 * count))
        return out;
    for (std::size_t i = 0; i < count; ++i) {
        const std::size_t at = bones + 0x50 * i;
        Bone bone;
        bone.rest.rotation = r.floats<4>(at);
        bone.rest.position = r.vector(at + 0x10);
        bone.rest.scale = r.vector(at + 0x20);
        bone.parent = r.get<std::int16_t>(at + 0x32);
        bone.name = r.text(r.follow(at + 0x38));
        bone.flags = r.get<std::uint16_t>(at + 0x40);
        bone.tag = r.get<std::uint16_t>(at + 0x44);
        if (bone.parent >= static_cast<int>(i))
            bone.parent = -1; // a damaged file
        bone.place = anim::toMatrix(bone.rest);
        if (bone.parent >= 0)
            bone.place = anim::multiply(bone.place, out[static_cast<std::size_t>(bone.parent)].place);
        out.push_back(std::move(bone));
    }
    const std::size_t limits = r.follow(joints + 0x10);
    const std::size_t limitCount = r.get<std::uint16_t>(joints + 0x30);
    for (std::size_t i = 0; i < limitCount && r.inside(limits, 0xC0 * limitCount); ++i) {
        const std::size_t at = limits + 0xC0 * i;
        const auto tag = r.get<std::uint16_t>(at + 0x08);
        if (const auto bone = std::ranges::find(out, tag, &Bone::tag); bone != out.end())
            bone->turns = TurnLimit{r.vector(at + 0x5C), r.vector(at + 0x68)};
    }
    return out;
}

std::vector<ModelRef> readModels(const Resource& r, std::size_t list)
{
    std::vector<ModelRef> out;
    if (list == kNowhere)
        return out;
    for (const std::size_t at : r.pointerList(list)) {
        if (!r.inside(at, 0x30))
            continue;
        ModelRef model;
        model.at = at;
        const auto binding = r.get<std::uint32_t>(at + 0x28);
        model.bone = static_cast<std::uint8_t>(binding >> 24);
        model.skinned = (binding >> 8 & 0xFF) != 0;
        const std::size_t shaders = r.follow(at + 0x20);
        const auto geometries = r.pointerList(at + 0x08);
        for (std::size_t i = 0; i < geometries.size(); ++i) {
            if (!r.inside(geometries[i], 0x98))
                continue;
            GeometryRef geometry;
            geometry.at = geometries[i];
            geometry.shader = r.get<std::uint16_t>(shaders + 2 * i);
            // The geometry has these counts too (+0x5C, +0x60), but some tools leave them empty: the buffers know.
            geometry.triangles = r.get<std::uint32_t>(r.follow(geometry.at + 0x38) + 0x08) / 3;
            geometry.vertices = r.get<std::uint32_t>(r.follow(geometry.at + 0x18) + 0x18);
            model.geometries.push_back(geometry);
        }
        out.push_back(std::move(model));
    }
    return out;
}

std::vector<Lamp> readLamps(const Resource& r, std::size_t list)
{
    std::vector<Lamp> out;
    const std::size_t at = r.follow(list);
    const std::size_t count = r.get<std::uint16_t>(list + 8);
    for (std::size_t i = 0; i < count && r.inside(at, 0xA8 * count); ++i) {
        const std::size_t p = at + 0xA8 * i;
        Lamp lamp;
        lamp.position = r.vector(p + 0x08);
        for (std::size_t c = 0; c < 3; ++c)
            lamp.colour[c] = r.get<std::uint8_t>(p + 0x18 + c);
        lamp.intensity = r.get<float>(p + 0x1C);
        lamp.bone = r.get<std::uint16_t>(p + 0x24);
        lamp.kind = r.get<std::uint8_t>(p + 0x26);
        lamp.reach = r.get<float>(p + 0x2C);
        out.push_back(lamp);
    }
    return out;
}

/// "adder.#dr" is called adder.
std::string plainName(std::string name)
{
    if (const auto slash = name.find_last_of("/\\"); slash != std::string::npos)
        name.erase(0, slash + 1);
    return name.substr(0, name.find(".#"));
}

// ---- Vertices ----

/// What a vertex can hold, in the order it is stored.
enum Property : unsigned { Position, Weights, Bones, Normal, Colour0, Colour1, Uv0, Tangent = 14 };

/// How a value is stored: four bits of the declaration for each property.
enum class Form : std::uint8_t { None, Half2, Float, Half4, Unknown4, Float2, Float3, Float4, Bytes4, Colour, SignedBytes4 };

constexpr std::array<std::size_t, 16> kFormSizes{0, 4, 4, 8, 0, 8, 12, 16, 4, 4, 4, 0, 0, 0, 0, 0};

struct VertexLayout {
    std::size_t data = kNowhere;
    std::size_t stride = 0;
    std::size_t count = 0;
    std::array<std::size_t, 16> offsets{};
    std::array<Form, 16> forms{};
};

Result<VertexLayout> vertexLayout(const Resource& r, std::size_t geometry)
{
    const std::size_t buffer = r.follow(geometry + 0x18);
    const std::size_t declaration = r.follow(buffer + 0x30);
    VertexLayout out;
    out.stride = r.get<std::uint16_t>(buffer + 0x08);
    out.count = r.get<std::uint32_t>(buffer + 0x18);
    out.data = r.follow(buffer + 0x10);
    if (out.data == kNowhere)
        out.data = r.follow(buffer + 0x20);
    const auto present = r.get<std::uint32_t>(declaration);
    const auto forms = r.get<std::uint64_t>(declaration + 8);
    std::size_t offset = 0;
    for (unsigned property = 0; property < 16; ++property) {
        if ((present >> property & 1) == 0)
            continue;
        out.forms[property] = static_cast<Form>(forms >> (4 * property) & 0xF);
        out.offsets[property] = offset;
        offset += kFormSizes[static_cast<std::size_t>(out.forms[property])];
    }
    if (out.stride == 0 || offset > out.stride || !r.inside(out.data, out.stride * out.count))
        return fail(ErrorCode::OutOfBounds, "its vertices are outside the file");
    return out;
}

/// Up to four numbers of one property.
std::array<float, 4> readValue(ByteSpan vertex, std::size_t at, Form form) noexcept
{
    std::array<float, 4> out{};
    const auto floats = [&](std::size_t count) {
        for (std::size_t i = 0; i < count; ++i)
            out[i] = loadScalar<float>(vertex, at + 4 * i);
    };
    const auto halves = [&](std::size_t count) {
        for (std::size_t i = 0; i < count; ++i)
            out[i] = mesh::halfToFloat(loadScalar<std::uint16_t>(vertex, at + 2 * i));
    };
    switch (form) {
    case Form::Half2: halves(2); break;
    case Form::Half4: halves(4); break;
    case Form::Float: floats(1); break;
    case Form::Float2: floats(2); break;
    case Form::Float3: floats(3); break;
    case Form::Float4: floats(4); break;
    case Form::SignedBytes4: { // three directions with 10 bits each
        const auto packed = loadScalar<std::uint32_t>(vertex, at);
        for (std::size_t i = 0; i < 3; ++i) {
            const auto bits = static_cast<std::int32_t>(packed << (22 - 10 * i)) >> 22;
            out[i] = std::max(static_cast<float>(bits) / 511.0f, -1.0f);
        }
        break;
    }
    default: break;
    }
    return out;
}

} // namespace

// ---- Materials ---------------------------------------------------------------------------------------------

std::string Shader::label() const
{
    return names::label(name);
}

std::string Shader::texture(std::string_view parameter) const
{
    const std::uint32_t hash = joaat(parameter);
    const auto it = std::ranges::find(textures, hash, &ShaderTexture::parameter);
    return it != textures.end() ? it->name : std::string{};
}

const ShaderValue* Shader::value(std::string_view parameter) const
{
    const std::uint32_t hash = joaat(parameter);
    const auto it = std::ranges::find(values, hash, &ShaderValue::parameter);
    return it != values.end() ? &*it : nullptr;
}

PaintLayer paintLayer(const Shader& shader)
{
    const ShaderValue* colour = shader.value("matDiffuseColor");
    if (!colour || colour->rows.empty())
        return PaintLayer::None;
    const auto& [x, y, z, w] = colour->rows.front();
    if (x != 2.0f || y != z || y < 1.0f || y > 7.0f || y != std::floor(y))
        return PaintLayer::Custom;
    static constexpr std::array kLayers{PaintLayer::Primary, PaintLayer::Secondary,    PaintLayer::Pearlescent,
                                        PaintLayer::Wheel,   PaintLayer::Default,      PaintLayer::InteriorTrim,
                                        PaintLayer::InteriorDash};
    return kLayers[static_cast<std::size_t>(y) - 1];
}

std::string_view paintLayerName(PaintLayer layer) noexcept
{
    switch (layer) {
    case PaintLayer::Primary: return "PRIMARY";
    case PaintLayer::Secondary: return "SECONDARY";
    case PaintLayer::Pearlescent: return "PEARLESCENT";
    case PaintLayer::Wheel: return "WHEEL";
    case PaintLayer::InteriorTrim: return "INTERIOR TRIM";
    case PaintLayer::InteriorDash: return "DASHBOARD";
    default: return {};
    }
}

// ---- Models ------------------------------------------------------------------------------------------------

std::uint16_t boneTag(std::string_view name) noexcept
{
    // An ELF hash of the name in capitals, folded into 16 bits.
    std::uint32_t hash = 0;
    for (const char c : name) {
        const char upper = c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c;
        hash = (hash << 4) + static_cast<std::uint8_t>(upper);
        const std::uint32_t top = hash & 0xF0000000;
        if (top != 0)
            hash ^= top >> 24;
        hash &= ~top;
    }
    return static_cast<std::uint16_t>(hash % 0xFE8F + 0x170);
}

int Drawable::findBone(std::uint16_t tag) const noexcept
{
    const auto it = std::ranges::find(bones, tag, &Bone::tag);
    return it != bones.end() ? static_cast<int>(it - bones.begin()) : -1;
}

Drawable readDrawable(const Resource& r, std::size_t at, bool inFragment)
{
    Drawable out;
    out.at = at;
    out.shaders = readShaders(r, r.follow(at + 0x10));
    out.bones = readBones(r, r.follow(at + 0x18), r.follow(at + 0x90));
    out.radius = r.get<float>(at + 0x2C);
    out.boxMin = r.vector(at + 0x30);
    out.boxMax = r.vector(at + 0x40);
    out.lodDistances = r.floats<4>(at + 0x70);
    for (std::size_t level = 0; level < out.lods.size(); ++level)
        out.lods[level] = readModels(r, r.follow(at + 0x50 + 8 * level));
    if (inFragment) {
        out.collision = r.follow(at + 0xF0);
        out.name = plainName(r.text(r.follow(at + 0x130)));
    } else {
        out.name = plainName(r.text(r.follow(at + 0xA8)));
        out.lamps = readLamps(r, at + 0xB0);
        out.collision = r.follow(at + 0xC8);
    }
    return out;
}

Fragment readFragment(const Resource& r)
{
    Fragment out;
    out.name = r.text(r.follow(0x58));
    if (const std::size_t slash = out.name.find_last_of("/\\"); slash != std::string::npos)
        out.name.erase(0, slash + 1);
    if (const std::size_t at = r.follow(0x30); at != kNowhere)
        out.drawable = readDrawable(r, at, true);
    if (const std::size_t list = r.follow(0x38); list != kNowhere)
        for (std::size_t i = 0; i < std::min<std::size_t>(r.get<std::uint32_t>(0x48), 64); ++i)
            if (const std::size_t at = r.follow(list + 8 * i); at != kNowhere)
                out.others.push_back(readDrawable(r, at, true));
    out.glassWindows = r.get<std::uint8_t>(0xD9);
    out.lamps = readLamps(r, 0x110);

    const std::size_t physics = r.follow(r.follow(0xF0) + 0x10);
    if (physics == kNowhere)
        return out;
    out.collision = r.follow(physics + 0xE8);
    const std::size_t groups = r.follow(physics + 0xC8);
    for (std::size_t i = 0; i < r.get<std::uint8_t>(physics + 0x11A); ++i) {
        const std::size_t at = r.follow(groups + 8 * i);
        FragmentGroup group;
        group.strength = r.get<float>(at + 0x10);
        group.latchStrength = r.get<float>(at + 0x40);
        group.mass = r.get<float>(at + 0x44);
        const auto parent = r.get<std::uint8_t>(at + 0x4D);
        group.parent = parent == 255 ? -1 : parent;
        group.firstChild = r.get<std::uint8_t>(at + 0x4E);
        group.childCount = r.get<std::uint8_t>(at + 0x4F);
        group.glassWindow = r.get<std::uint8_t>(at + 0x52);
        group.glassFlags = r.get<std::uint8_t>(at + 0x53);
        group.minDamageForce = r.get<float>(at + 0x54);
        group.damageHealth = r.get<float>(at + 0x58);
        group.name = r.text(at + 0x80);
        out.groups.push_back(std::move(group));
    }
    const std::size_t children = r.follow(physics + 0xD0);
    for (std::size_t i = 0; i < r.get<std::uint8_t>(physics + 0x11E); ++i) {
        const std::size_t at = r.follow(children + 8 * i);
        FragmentChild child;
        child.mass = r.get<float>(at + 0x08);
        child.damagedMass = r.get<float>(at + 0x0C);
        child.group = r.get<std::uint16_t>(at + 0x10);
        child.boneTag = r.get<std::uint16_t>(at + 0x12);
        child.drawable = r.follow(at + 0xA0);
        out.children.push_back(child);
    }
    // ZModeler leaves the names of the groups empty (or full of leftovers): then the bone of the first shape names it.
    for (FragmentGroup& group : out.groups) {
        const bool readable = std::ranges::all_of(group.name, [](char c) { return c > ' ' && c < 127; });
        if (!group.name.empty() && readable)
            continue;
        const int bone = group.firstChild < out.children.size() ? out.drawable.findBone(out.children[group.firstChild].boneTag) : -1;
        group.name = bone >= 0 ? out.drawable.bones[static_cast<std::size_t>(bone)].name : "?";
    }
    // The windows of a vehicle that crack: "VGWH", u16 112, u16 count, u32 size, then for each window u32 number of
    // its child, u32 place of its pattern.
    if (const std::size_t windows = r.follow(0x120); windows != kNowhere) {
        out.vehicleWindows = r.get<std::uint16_t>(windows + 0x06);
        for (std::size_t i = 0; i < out.vehicleWindows; ++i) {
            const std::size_t child = r.get<std::uint32_t>(windows + 0x0C + 8 * i);
            if (child < out.children.size())
                out.children[child].breakableWindow = true;
        }
    }
    return out;
}

Result<ModelFile> readModelFile(const Resource& r)
{
    ModelFile out;
    switch (r.version()) {
    case 162: out.fragment = readFragment(r); break;
    case 165: {
        // A dictionary has hashes at +0x20 and models at +0x30; a model has its box there.
        const auto models = r.pointerList(0x30);
        const std::size_t hashes = r.follow(0x20);
        if (hashes != kNowhere && !models.empty() && r.follow(0x10) == kNowhere) {
            for (std::size_t i = 0; i < models.size(); ++i) {
                Drawable drawable = readDrawable(r, models[i], false);
                if (const std::string known = names::find(r.get<std::uint32_t>(hashes + 4 * i));
                    !known.empty() || drawable.name.empty())
                    drawable.name = known.empty() ? names::label(r.get<std::uint32_t>(hashes + 4 * i)) : known;
                out.drawables.push_back(std::move(drawable));
            }
        } else {
            out.drawables.push_back(readDrawable(r, 0, false));
        }
        break;
    }
    case 159:
    case 171:
        return fail(ErrorCode::Unsupported, "this model is for GTA V Enhanced, whose models can't be read yet");
    default: return fail(ErrorCode::Unsupported, "version {} isn't a model of GTA V", r.version());
    }
    return out;
}

Result<GeometryData> readGeometry(const Resource& r, const GeometryRef& geometry)
{
    const auto layout = vertexLayout(r, geometry.at);
    if (!layout)
        return std::unexpected(layout.error());
    const auto has = [&](Property property) { return layout->forms[property] != Form::None; };
    GeometryData out;
    const std::size_t count = layout->count;
    out.positions.reserve(3 * count);
    // Skinned vertices name their bones by their place in the geometry's own list.
    const std::size_t palette = r.follow(geometry.at + 0x68);
    const std::size_t paletteSize = r.get<std::uint16_t>(geometry.at + 0x72);
    const ByteSpan data = r.bytes(layout->data, layout->stride * count);
    for (std::size_t v = 0; v < count; ++v) {
        const ByteSpan vertex = data.subspan(v * layout->stride, layout->stride);
        const auto value = [&](Property property) {
            return readValue(vertex, layout->offsets[property], layout->forms[property]);
        };
        const auto bytes = [&](Property property, std::vector<std::uint8_t>& to) {
            for (std::size_t i = 0; i < 4; ++i)
                to.push_back(std::to_integer<std::uint8_t>(vertex[layout->offsets[property] + i]));
        };
        const auto position = value(Position);
        out.positions.insert(out.positions.end(), position.begin(), position.begin() + 3);
        if (has(Normal)) {
            const auto normal = value(Normal);
            out.normals.insert(out.normals.end(), normal.begin(), normal.begin() + 3);
        }
        if (has(Uv0)) {
            const auto uv = value(Uv0);
            out.uvs.insert(out.uvs.end(), uv.begin(), uv.begin() + 2);
        }
        if (has(Colour0))
            bytes(Colour0, out.colours);
        if (has(Colour1))
            bytes(Colour1, out.colours2);
        if (has(Weights) && has(Bones)) {
            bytes(Weights, out.weights);
            for (std::size_t i = 0; i < 4; ++i) {
                const auto slot = std::to_integer<std::size_t>(vertex[layout->offsets[Bones] + i]);
                out.bones.push_back(slot < paletteSize ? r.get<std::uint16_t>(palette + 2 * slot)
                                                       : static_cast<std::uint16_t>(paletteSize == 0 ? slot : 0));
            }
        }
    }

    const std::size_t indexBuffer = r.follow(geometry.at + 0x38);
    const std::size_t indices = r.follow(indexBuffer + 0x10);
    const std::size_t indexCount = r.get<std::uint32_t>(indexBuffer + 0x08) / 3 * 3;
    if (!r.inside(indices, 2 * indexCount))
        return fail(ErrorCode::OutOfBounds, "its triangles are outside the file");
    out.indices.reserve(indexCount);
    for (std::size_t i = 0; i < indexCount; ++i) {
        const std::uint32_t vertex = r.get<std::uint16_t>(indices + 2 * i);
        if (vertex >= count)
            return fail(ErrorCode::InvalidFormat, "a triangle uses a vertex that isn't there");
        out.indices.push_back(vertex);
    }
    return out;
}

} // namespace viewer::games::gta5
