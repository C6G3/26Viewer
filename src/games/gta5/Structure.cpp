#include "Structure.hpp"

#include "Bounds.hpp"
#include "Drawable.hpp"
#include "Names.hpp"
#include "Textures.hpp"

#include <cmath>
#include <format>
#include <map>
#include <numbers>

namespace viewer::games::gta5 {

namespace {

StructureNode line(std::string label, std::string detail = {})
{
    return {std::move(label), std::move(detail), 0, 0, {}};
}

std::string number(float value)
{
    return std::format("{:g}", std::abs(value) < 1e-6f ? 0.0f : value);
}

template <std::size_t N>
std::string numbers(const std::array<float, N>& values)
{
    std::string out;
    for (const float value : values)
        out += (out.empty() ? "" : ", ") + number(value);
    return out;
}

std::string_view bucketName(std::uint8_t bucket)
{
    switch (bucket) {
    case 0: return "solid";
    case 1: return "see-through";
    case 2: return "decal";
    case 3: return "cut out";
    case 6: return "water";
    case 7: return "reflected in water";
    default: return "?";
    }
}

/// What a bone may do: bits of its flags.
std::string boneFlags(std::uint16_t flags)
{
    static constexpr std::pair<std::uint16_t, std::string_view> kBits[] = {
        {0x0001, "RotX"},      {0x0002, "RotY"},      {0x0004, "RotZ"},   {0x0008, "LimitRotation"},
        {0x0010, "TransX"},    {0x0020, "TransY"},    {0x0040, "TransZ"}, {0x0080, "LimitTranslation"},
        {0x0100, "ScaleX"},    {0x0200, "ScaleY"},    {0x0400, "ScaleZ"}, {0x0800, "LimitScale"},
        {0x1000, "Unk0"},
    };
    std::string out;
    for (const auto& [bit, name] : kBits)
        if (flags & bit)
            out += (out.empty() ? "" : " ") + std::string(name);
    return out;
}

StructureNode materials(const std::vector<Shader>& shaders)
{
    StructureNode out = line("Materials", std::format("{}", shaders.size()));
    for (std::size_t i = 0; i < shaders.size(); ++i) {
        const Shader& shader = shaders[i];
        const std::string_view paint = paintLayerName(paintLayer(shader));
        StructureNode node = line(std::format("{}  {}", i, shader.label()),
                                  std::format("{}{}{}", shader.texture("DiffuseSampler"),
                                              paint.empty() ? "" : std::format("  [{}]", paint),
                                              std::format("  drawn as {}", bucketName(shader.bucket))));
        for (const ShaderTexture& texture : shader.textures)
            node.children.push_back(line(names::label(texture.parameter), texture.name.empty() ? "(none)" : texture.name));
        for (const ShaderValue& value : shader.values) {
            std::string rows;
            for (const auto& row : value.rows)
                rows += (rows.empty() ? "" : "  |  ") + numbers(row);
            node.children.push_back(line(names::label(value.parameter), std::move(rows)));
        }
        out.children.push_back(std::move(node));
    }
    return out;
}

StructureNode boneTree(const std::vector<Bone>& bones)
{
    StructureNode out = line("Bones", std::format("{}", bones.size()));
    const auto make = [&](std::size_t i) {
        const Bone& bone = bones[i];
        std::string detail = std::format("at {}  tag {}  {}", numbers(bone.rest.position), bone.tag, boneFlags(bone.flags));
        if (bone.turns) {
            constexpr float kDegrees = 180 / std::numbers::pi_v<float>;
            for (std::size_t axis = 0; axis < 3; ++axis)
                if (bone.turns->lowest[axis] != 0 || bone.turns->highest[axis] != 0)
                    detail += std::format("  {} {:.0f}°..{:.0f}°", "XYZ"[axis], bone.turns->lowest[axis] * kDegrees,
                                          bone.turns->highest[axis] * kDegrees);
        }
        return line(bone.name, std::move(detail));
    };
    // From the last bone to the first, so that a bone is complete when it goes into its parent.
    std::vector<StructureNode> nodes;
    for (std::size_t i = 0; i < bones.size(); ++i)
        nodes.push_back(make(i));
    for (std::size_t i = bones.size(); i-- > 0;) {
        const int parent = bones[i].parent;
        StructureNode& into = parent >= 0 && static_cast<std::size_t>(parent) < i ? nodes[static_cast<std::size_t>(parent)] : out;
        into.children.insert(into.children.begin(), std::move(nodes[i]));
    }
    return out;
}

StructureNode lampList(const std::vector<Lamp>& lamps, const std::vector<Bone>& bones)
{
    StructureNode out = line("Lamps", std::format("{}", lamps.size()));
    for (const Lamp& lamp : lamps) {
        std::string bone = std::format("bone {}", lamp.bone);
        for (const Bone& b : bones)
            if (b.tag == lamp.bone)
                bone = b.name;
        out.children.push_back(line(bone, std::format("{}, at {}, colour {} {} {}, strength {}, reaches {} m",
                                                      lamp.kind == 1 ? "point" : lamp.kind == 2 ? "spot" : "capsule",
                                                      numbers(lamp.position), lamp.colour[0], lamp.colour[1], lamp.colour[2],
                                                      number(lamp.intensity), number(lamp.reach))));
    }
    return out;
}

StructureNode describe(const Drawable& drawable)
{
    static constexpr std::string_view kLevels[] = {"High", "Medium", "Low", "Very low"};
    StructureNode out = line(drawable.name.empty() ? "Model" : drawable.name,
                             std::format("box {} to {}, radius {}", numbers(drawable.boxMin), numbers(drawable.boxMax),
                                         number(drawable.radius)));
    out.children.push_back(materials(drawable.shaders));
    if (!drawable.bones.empty())
        out.children.push_back(boneTree(drawable.bones));
    for (std::size_t level = 0; level < drawable.lods.size(); ++level) {
        std::uint64_t triangles = 0, vertices = 0;
        StructureNode node = line(std::string(kLevels[level]) + " detail");
        for (const ModelRef& model : drawable.lods[level])
            for (const GeometryRef& geometry : model.geometries) {
                triangles += geometry.triangles;
                vertices += geometry.vertices;
                const std::string where = model.skinned                          ? "skinned"
                                          : model.bone < drawable.bones.size() ? "on " + drawable.bones[model.bone].name
                                                                                 : "";
                const std::string material =
                    geometry.shader < drawable.shaders.size() ? drawable.shaders[geometry.shader].label() : "?";
                node.children.push_back(line(std::format("Mesh {}", node.children.size()),
                                             std::format("{} triangles, {} vertices, material {} {}, {}", geometry.triangles,
                                                         geometry.vertices, geometry.shader, material, where)));
            }
        if (node.children.empty())
            continue;
        node.detail = std::format("up to {} m: {} triangles, {} vertices in {} mesh(es)", number(drawable.lodDistances[level]),
                                  triangles, vertices, node.children.size());
        out.children.push_back(std::move(node));
    }
    if (!drawable.lamps.empty())
        out.children.push_back(lampList(drawable.lamps, drawable.bones));
    return out;
}

StructureNode shapes(const Resource& resource, std::size_t at, const Fragment* fragment)
{
    const auto found = readCollision(resource, at);
    StructureNode out = line("Collision", std::format("{} shape(s)", found.size()));
    for (std::size_t i = 0; i < found.size(); ++i) {
        const CollisionShape& shape = found[i];
        std::map<std::string, std::size_t> surfaces;
        for (const CollisionPiece& piece : shape.pieces)
            surfaces[std::string(surfaceName(piece.material))] += piece.indices.size() / 3;
        std::string detail = shape.kind.empty() ? "nothing" : shape.kind;
        for (const auto& [surface, triangles] : surfaces)
            detail += std::format(", {} ({})", surface, triangles);
        std::string label = std::format("Shape {}", i);
        if (fragment && i < fragment->children.size())
            if (const int bone = fragment->drawable.findBone(fragment->children[i].boneTag); bone >= 0)
                label = fragment->drawable.bones[static_cast<std::size_t>(bone)].name;
        out.children.push_back(line(std::move(label), std::move(detail)));
    }
    return out;
}

/// The pieces that can come off, each inside the one it is fixed to.
StructureNode groupTree(const Fragment& fragment)
{
    StructureNode out = line("Parts that move or come off", std::format("{}", fragment.groups.size()));
    std::vector<StructureNode> nodes;
    for (const FragmentGroup& group : fragment.groups) {
        std::string detail = std::format("mass {} kg, strength {}, latch {}, breaks at {}, {} shape(s)", number(group.mass),
                                         group.strength < 0 ? "never comes off" : number(group.strength),
                                         number(group.latchStrength), number(group.minDamageForce), group.childCount);
        if (fragment.glassWindows > 0 && group.glassWindow != 255)
            detail += std::format(", glass {}", group.glassWindow);
        nodes.push_back(line(group.name, std::move(detail)));
    }
    for (std::size_t i = nodes.size(); i-- > 0;) {
        const int parent = fragment.groups[i].parent;
        StructureNode& into = parent >= 0 && static_cast<std::size_t>(parent) < i ? nodes[static_cast<std::size_t>(parent)] : out;
        into.children.insert(into.children.begin(), std::move(nodes[i]));
    }
    return out;
}

StructureNode textureList(const Resource& resource, std::string_view extension)
{
    StructureNode out = line("Textures in the file");
    for (const std::size_t dictionary : textureDictionaries(resource, extension))
        for (const TextureRecord& t : readTextures(resource, dictionary))
            out.children.push_back(line(t.name, std::format("{}x{} {}, {} level(s), {} bytes", t.width, t.height,
                                                            t.format ? image::pixelFormatName(*t.format) : "?", t.levels, t.size)));
    out.detail = std::format("{}", out.children.size());
    return out;
}

} // namespace

bool ResourceStructure::canParse(std::string_view extension, ByteSpan data) const
{
    return ResourceHeader::startsLikeOne(data)
           && (extension == "ytd" || extension == "yft" || extension == "ydr" || extension == "ydd" || extension == "ybn"
               || extension == "ypt");
}

Result<StructureNode> ResourceStructure::parse(ByteSpan data) const
{
    const auto resource = Resource::open(data);
    if (!resource)
        return std::unexpected(resource.error());
    static const std::map<std::uint32_t, std::string_view> kKinds{
        {13, "texture dictionary"}, {162, "model with parts"}, {165, "model"}, {43, "collision"}, {68, "effects"}};
    const std::uint32_t version = resource->version();
    const auto kind = kKinds.find(version);
    StructureNode out = line("Resource", std::format("version {} ({}), unpacked {} + {} bytes", version,
                                                     kind != kKinds.end() ? kind->second : "?", resource->systemSize(),
                                                     resource->size() - resource->systemSize()));
    out.size = data.size();
    if (version == 162 || version == 165) {
        const auto file = readModelFile(*resource);
        if (!file)
            return std::unexpected(file.error());
        if (file->fragment) {
            const Fragment& fragment = *file->fragment;
            StructureNode model = describe(fragment.drawable);
            if (!fragment.name.empty())
                model.label = fragment.name;
            out.children.push_back(std::move(model));
            for (const Drawable& other : fragment.others)
                out.children.push_back(describe(other));
            if (!fragment.groups.empty())
                out.children.push_back(groupTree(fragment));
            if (fragment.collision != Resource::kNowhere)
                out.children.push_back(shapes(*resource, fragment.collision, &fragment));
            if (!fragment.lamps.empty())
                out.children.push_back(lampList(fragment.lamps, fragment.drawable.bones));
            if (fragment.vehicleWindows > 0) {
                StructureNode windows = line("Windows that crack", std::format("{}", fragment.vehicleWindows));
                for (const FragmentChild& child : fragment.children)
                    if (child.breakableWindow)
                        if (const int bone = fragment.drawable.findBone(child.boneTag); bone >= 0)
                            windows.children.push_back(line(fragment.drawable.bones[static_cast<std::size_t>(bone)].name));
                out.children.push_back(std::move(windows));
            }
        }
        for (const Drawable& drawable : file->drawables) {
            out.children.push_back(describe(drawable));
            if (drawable.collision != Resource::kNowhere)
                out.children.push_back(shapes(*resource, drawable.collision, nullptr));
        }
    } else if (version == 43) {
        out.children.push_back(shapes(*resource, 0, nullptr));
    }
    const std::string_view extension = version == 13 ? "ytd" : version == 162 ? "yft" : version == 68 ? "ypt" : "ydr";
    if (version != 43)
        if (StructureNode textures = textureList(*resource, extension); !textures.children.empty() || version == 13)
            out.children.push_back(std::move(textures));
    return out;
}

} // namespace viewer::games::gta5
