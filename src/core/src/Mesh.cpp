#include "viewer/core/Mesh.hpp"

#include "viewer/core/FileTypes.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <format>

namespace viewer {

std::size_t Mesh::lodCount() const noexcept
{
    std::size_t count = 0;
    for (const Part& part : parts)
        count = std::max(count, part.lods.size());
    return count;
}

std::size_t Mesh::triangleCount(std::size_t lod) const noexcept
{
    std::size_t triangles = 0;
    for (const Part& part : parts)
        if (!isHelper(part) && lod < part.lods.size())
            triangles += part.lods[lod].indexCount / 3;
    return triangles;
}

bool Mesh::isHelper(const Part& part) const noexcept
{
    if (part.shadow)
        return true;
    return part.collision
           && std::ranges::any_of(parts, [](const Part& other) { return !other.shadow && !other.collision; });
}

} // namespace viewer

namespace viewer::mesh {

float halfToFloat(std::uint16_t h) noexcept
{
    const std::uint32_t sign = (h & 0x8000u) << 16;
    const std::uint32_t exponent = (h >> 10) & 0x1Fu;
    const std::uint32_t mantissa = h & 0x3FFu;
    if (exponent == 0) { // zero / subnormal
        const float value = std::ldexp(static_cast<float>(mantissa), -24);
        return sign ? -value : value;
    }
    if (exponent == 31) // inf / NaN
        return std::bit_cast<float>(sign | 0x7F800000u | (mantissa << 13));
    return std::bit_cast<float>(sign | ((exponent + 112) << 23) | (mantissa << 13));
}

Result<Image> textureImage(const Mesh::Texture& texture)
{
    if (texture.image.width != 0 || texture.stored.data.empty())
        return texture.image;
    const image::Surfaces& s = texture.stored;
    const std::size_t top = image::surfaceSize(s.format, s.width, s.height);
    if (s.data.size() < top)
        return fail(ErrorCode::InvalidFormat, "texture {} is shorter than its largest level", texture.name);
    auto image = image::decodeSurface(ByteSpan(s.data).first(top), s.format, s.width, s.height);
    // The graphics card reads a texture that only has alpha as black. (Looked at as a picture it is a grey mask.)
    if (image && s.format == image::PixelFormat::A8)
        for (std::size_t i = 0; i < image->rgba.size(); i += 4) {
            image->rgba[i + 3] = image->rgba[i];
            image->rgba[i] = image->rgba[i + 1] = image->rgba[i + 2] = 0;
        }
    return image;
}

int colourTexture(const Mesh::Part& part)
{
    static constexpr std::string_view kColour[] = {"albedo", "meshtexture", "colour", "diffuse", "sofftexture", "neon"};
    bool named = false; // it has one, but the picture isn't here: no other picture can stand in for it
    for (const std::string_view want : kColour)
        for (const Mesh::TextureSlot& slot : part.textures) {
            const std::string name = toLower(slot.name);
            if (!name.contains(want) || name.contains("damage"))
                continue;
            if (slot.texture >= 0)
                return slot.texture;
            named = named || name.contains("diffusesampler");
        }
    if (named)
        return -1;
    // Otherwise the first plain picture ("tTexture" on effects): not a map of
    // normals, dents, scratches, distortion, masks or material settings.
    static constexpr std::string_view kNotColour[] = {"bump", "nrm",      "normal", "dent", "scratch", "distort",
                                                      "mask", "material", "spec",   "env",  "damage",  "lightmap"};
    for (const Mesh::TextureSlot& slot : part.textures) {
        const std::string name = toLower(slot.name);
        if (slot.texture >= 0 && std::ranges::none_of(kNotColour, [&](std::string_view no) { return name.contains(no); }))
            return slot.texture;
    }
    return -1;
}

AlphaUse alphaUse(const Mesh::Part& part, bool textureHasAlpha)
{
    const std::string effect = toLower(part.shader);
    if (effect.contains("flare"))
        return AlphaUse::Glow; // light flares: added light
    switch (part.alpha) { // the file says how (Blur levels)
    case Mesh::Part::Alpha::Opaque: return AlphaUse::Opaque;
    case Mesh::Part::Alpha::CutOut: return textureHasAlpha ? AlphaUse::CutOut : AlphaUse::Opaque;
    case Mesh::Part::Alpha::Blend: return AlphaUse::Blend;
    case Mesh::Part::Alpha::Unknown: break;
    }
    if (effect.contains("effect"))
        return AlphaUse::Glow; // effects (pickups, sprites) add light, scaled by the texture's alpha
    if (!textureHasAlpha)
        return AlphaUse::Opaque;
    // Cut-outs (fences, lamp glass, "veh_Alpha"); other car effects keep their
    // alpha for other uses (gloss), so they stay solid.
    return effect.contains("alpha") || !effect.starts_with("veh_") ? AlphaUse::CutOut : AlphaUse::Opaque;
}

Shine shineOf(const Mesh::Part& part)
{
    if (part.surface) {
        const float rough = part.surface->roughness, metal = part.surface->metallic;
        // Metal is nothing but a mirror. With a rough surface it is mostly meant to be paint, though, which isn't.
        const float isPaint = std::clamp((rough - 0.15f) * 5, 0.0f, 1.0f);
        return {.straight = 0.04f * (1 - metal), .flat = (1 - rough * 0.9f) * (1 - metal), .roughness = rough,
                .metal = metal * (0.95f - 0.4f * isPaint), .lacquer = metal * (1 - rough)};
    }
    const std::string effect = toLower(part.shader);
    if (effect.contains("_paint")) // flakes of metal under a clear coat
        return {.straight = 0, .flat = 0, .roughness = 0.45f, .metal = 0.3f, .lacquer = 1};
    if (effect.contains("_glass") || effect.contains("_vehglass"))
        return {.straight = 0.05f, .flat = 0.8f, .falloff = 4, .roughness = 0};
    if (effect.contains("_chrome"))
        return {.straight = 0.05f, .flat = 0.5f, .roughness = 0.04f, .metal = 0.95f};
    if (effect.contains("_alloy"))
        return {.straight = 0.03f, .flat = 0.4f, .roughness = 0.3f, .metal = 0.8f};
    if (part.mirror) {
        const auto [straight, flat] = *part.mirror;
        const bool isBlack = (part.color & 0xE0E0E0) == 0 && part.color;
        if (straight > 0.5f && isBlack) // chrome
            return {.straight = straight, .flat = flat, .falloff = 1, .roughness = 0.05f};
        if (straight > 0.15f) // metallic paint, or metal
            return {.straight = 0, .flat = 0, .roughness = 0.35f, .metal = std::min(straight, 0.9f), .lacquer = 0.8f};
        // Nothing real is without any shine. (In the game it changes evenly with the angle, but there it is darker all around.)
        return {.straight = std::max(straight, 0.012f), .flat = std::max(flat, 0.05f), .falloff = 3.5f, .roughness = flat > 0.02f ? 0.15f : 0.7f};
    }
    if (effect.contains("_light"))
        return {.straight = 0.08f, .flat = 0.8f, .falloff = 3, .roughness = 0.05f};
    if (effect.contains("_matt")) // rubber, plastic trim
        return {.straight = 0.02f, .flat = 0.15f, .falloff = 4, .roughness = 0.8f};
    return {};
}

std::filesystem::path objPath(const std::filesystem::path& source)
{
    std::filesystem::path out = source;
    if (out.extension() == ".model")
        out.replace_extension(".obj");
    else
        out += ".obj";
    return out;
}

std::string toObj(const Mesh& mesh)
{
    std::string out;
    // OBJ is right-handed: mirror x of left-handed (Direct3D) models and swap the winding.
    const float sx = mesh.leftHanded ? -1.0f : 1.0f;
    const bool uvs = mesh.uvs.size() == 2 * mesh.vertexCount();
    const bool normals = mesh.normals.size() == mesh.positions.size();
    for (std::size_t v = 0; v < mesh.vertexCount(); ++v)
        out += std::format("v {} {} {}\n", sx * mesh.positions[3 * v], mesh.positions[3 * v + 1], mesh.positions[3 * v + 2]);
    if (uvs) // OBJ's v points up, Direct3D's down
        for (std::size_t v = 0; v < mesh.vertexCount(); ++v)
            out += std::format("vt {} {}\n", mesh.uvs[2 * v], 1.0f - mesh.uvs[2 * v + 1]);
    if (normals)
        for (std::size_t v = 0; v < mesh.vertexCount(); ++v)
            out += std::format("vn {} {} {}\n", sx * mesh.normals[3 * v], mesh.normals[3 * v + 1], mesh.normals[3 * v + 2]);
    auto corner = [&](std::uint32_t index) {
        const std::uint32_t n = index + 1;
        if (uvs && normals)
            return std::format("{}/{}/{}", n, n, n);
        if (uvs)
            return std::format("{}/{}", n, n);
        if (normals)
            return std::format("{}//{}", n, n);
        return std::to_string(n);
    };
    for (const Mesh::Part& part : mesh.parts) {
        if (mesh.isHelper(part) || part.lods.empty())
            continue;
        // Group names end at a space in OBJ, so spaces become underscores.
        std::string group = std::format("{}_{}", part.name,
                                        part.material.empty() ? "" : part.material.substr(part.material.rfind(' ') + 1));
        std::ranges::replace(group, ' ', '_');
        out += std::format("g {}\n", group);
        const Mesh::Range& range = part.lods.front();
        for (std::uint32_t i = range.firstIndex; i + 2 < range.firstIndex + range.indexCount; i += 3) {
            const std::uint32_t b = mesh.leftHanded ? i + 2 : i + 1, c = mesh.leftHanded ? i + 1 : i + 2;
            out += std::format("f {} {} {}\n", corner(mesh.indices[i]), corner(mesh.indices[b]), corner(mesh.indices[c]));
        }
    }
    return out;
}

} // namespace viewer::mesh
