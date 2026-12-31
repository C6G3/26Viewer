// Models as Wavefront .obj with their materials (.mtl), which nearly every 3D program opens.

#include "viewer/core/FileTypes.hpp"
#include "viewer/core/Mesh.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <limits>
#include <map>
#include <set>

namespace viewer::mesh {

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

int bumpTexture(const Mesh::Part& part)
{
    for (const Mesh::TextureSlot& slot : part.textures) {
        const std::string name = toLower(slot.name);
        if (slot.texture >= 0 && (name.contains("bump") || name.contains("normal")) && !name.contains("dent") && !name.contains("damage")
            && !name.contains("blend"))
            return slot.texture;
    }
    return -1;
}

bool looksLikeNormalMap(const Image& picture) noexcept
{
    std::array<std::uint64_t, 3> sum{};
    std::uint64_t count = 0;
    for (std::size_t at = 0; at + 3 < picture.rgba.size(); at += 4 * 7, ++count)
        for (std::size_t c = 0; c < 3; ++c)
            sum[c] += picture.rgba[at + c];
    if (count == 0)
        return false;
    const auto mean = [&](std::size_t c) { return static_cast<double>(sum[c]) / static_cast<double>(count); };
    return mean(2) > 200 && std::abs(mean(0) - 128) < 24 && std::abs(mean(1) - 128) < 24;
}

namespace {

/// Names end at a space in these files, and some programs stumble over other signs.
std::string plain(std::string_view name)
{
    std::string out(name);
    for (char& c : out)
        if (static_cast<unsigned char>(c) <= ' ' || std::string_view("\\/:*?\"<>|#").contains(c))
            c = '_';
    return out.empty() ? "unnamed" : out;
}

/// `name`, or with a number behind it when that is taken.
std::string unique(std::set<std::string>& taken, const std::string& name)
{
    std::string one = name;
    for (int n = 2; !taken.insert(toLower(one)).second; ++n)
        one = std::format("{}_{}", name, n);
    return one;
}

/// What the .mtl says about how see-through a texture is.
struct Texture {
    std::string file; ///< Empty: it can't be read.
    bool seeThrough = false;
    bool isNormalMap = false;
};

class ObjWriter {
public:
    ObjWriter(const Mesh& mesh, std::string_view name) : m_mesh(mesh), m_name(plain(name)) {}

    ObjModel write()
    {
        readTextures();
        m_out.obj = std::format("# {} triangles, from 26Viewer\nmtllib {}.mtl\n", m_mesh.triangleCount(), m_name);
        // Parts of one node are one object.
        std::map<int, std::vector<const Mesh::Part*>> byNode;
        std::vector<std::pair<std::string, std::vector<const Mesh::Part*>>> objects;
        for (const Mesh::Part& part : m_mesh.parts) {
            if (m_mesh.isHelper(part) || part.lods.empty() || part.lods.front().indexCount < 3)
                continue;
            const bool hasNode = part.node >= 0 && static_cast<std::size_t>(part.node) < m_mesh.nodes.size();
            if (hasNode)
                byNode[part.node].push_back(&part);
            else
                objects.emplace_back(part.name, std::vector{&part});
        }
        for (auto& [node, parts] : byNode)
            objects.emplace_back(m_mesh.nodes[static_cast<std::size_t>(node)].name, std::move(parts));
        std::set<std::string> names;
        for (const auto& [name, parts] : objects) {
            m_out.obj += std::format("o {}\n", unique(names, plain(name)));
            for (const Mesh::Part* part : parts)
                addPart(*part);
        }
        return std::move(m_out);
    }

private:
    void readTextures()
    {
        std::set<std::string> taken;
        for (const Mesh::Texture& texture : m_mesh.textures) {
            Texture& known = m_textures.emplace_back();
            const auto picture = textureImage(texture);
            if (!picture || picture->width == 0)
                continue;
            for (std::size_t at = 3; at < picture->rgba.size() && !known.seeThrough; at += 4)
                known.seeThrough = picture->rgba[at] < 250;
            known.isNormalMap = looksLikeNormalMap(*picture);
            known.file = std::format("{}_textures/{}.png", m_name, unique(taken, plain(texture.name)));
            m_out.pictures.push_back({m_textures.size() - 1, known.file});
        }
    }

    [[nodiscard]] const Texture* textureAt(int index) const
    {
        const bool there = index >= 0 && static_cast<std::size_t>(index) < m_textures.size();
        return there && !m_textures[static_cast<std::size_t>(index)].file.empty() ? &m_textures[static_cast<std::size_t>(index)] : nullptr;
    }

    std::string materialOf(const Mesh::Part& part)
    {
        const Texture* picture = textureAt(colourTexture(part));
        const Texture* bumps = textureAt(bumpTexture(part));
        if (bumps && !bumps->isNormalMap)
            bumps = nullptr;
        const Look look = lookFor(part);
        const Shine shine = shineOf(part);
        const AlphaUse use = alphaUse(part, picture && picture->seeThrough);
        const float opacity = part.surface ? part.surface->opacity : picture ? 1.0f : static_cast<float>(look.color[3]);
        std::string text;
        // Where there is a picture, its colours count alone.
        const std::array<double, 3> colour = picture ? std::array{1.0, 1.0, 1.0} : std::array{look.color[0], look.color[1], look.color[2]};
        text += std::format("Kd {:.4f} {:.4f} {:.4f}\n", colour[0], colour[1], colour[2]);
        const float mirror = std::clamp(std::max(shine.straight, shine.metal * 0.5f), 0.0f, 1.0f);
        text += std::format("Ks {0:.4f} {0:.4f} {0:.4f}\n", mirror);
        text += std::format("Ns {:.1f}\n", (1 - shine.roughness) * (1 - shine.roughness) * 1000);
        text += std::format("Pr {:.3f}\nPm {:.3f}\n", shine.roughness, shine.metal); // for programs that know more than the old format
        text += std::format("d {:.4f}\nillum 2\n", opacity);
        const bool glows = use == AlphaUse::Glow || toLower(part.shader).contains("neon") || (part.surface && part.surface->glow > 0);
        if (picture) {
            text += std::format("map_Kd {}\n", picture->file);
            if (use != AlphaUse::Opaque && picture->seeThrough)
                text += std::format("map_d {}\n", picture->file);
            if (glows)
                text += std::format("Ke 1.0 1.0 1.0\nmap_Ke {}\n", picture->file);
        } else if (glows) {
            text += std::format("Ke {:.4f} {:.4f} {:.4f}\n", colour[0], colour[1], colour[2]);
        }
        if (bumps)
            text += std::format("map_Bump -bm 1.0 {}\n", bumps->file);

        const std::string wanted = plain(materialName(part));
        const auto [known, added] = m_materials.try_emplace(wanted + '\n' + text);
        if (added) {
            known->second = unique(m_materialNames, wanted);
            m_out.mtl += std::format("newmtl {}\n{}", known->second, part.shader.empty() ? "" : "# drawn with " + part.shader + "\n");
            m_out.mtl += text + '\n';
        }
        return known->second;
    }

    /// The vertices that the part uses, and its triangles.
    void addPart(const Mesh::Part& part)
    {
        std::string& out = m_out.obj;
        // OBJ is right-handed: mirror x of left-handed (Direct3D) models and swap the winding.
        const float sx = m_mesh.leftHanded ? -1.0f : 1.0f;
        const std::size_t count = m_mesh.vertexCount();
        const bool uvs = m_mesh.uvs.size() == 2 * count, normals = m_mesh.normals.size() == m_mesh.positions.size();
        const Mesh::Range& range = part.lods.front();
        const std::size_t end = std::min(std::size_t{range.firstIndex} + range.indexCount, m_mesh.indices.size());
        std::map<std::uint32_t, std::uint32_t> numbers;
        std::vector<std::uint32_t> used, corners;
        for (std::size_t i = range.firstIndex; i + 2 < end; i += 3) {
            const std::array<std::uint32_t, 3> t{m_mesh.indices[i], m_mesh.indices[i + (m_mesh.leftHanded ? 2 : 1)],
                                                 m_mesh.indices[i + (m_mesh.leftHanded ? 1 : 2)]};
            if (std::ranges::any_of(t, [&](std::uint32_t v) { return v >= count; }))
                continue;
            for (const std::uint32_t v : t) {
                const auto [at, added] = numbers.try_emplace(v, static_cast<std::uint32_t>(used.size()));
                if (added)
                    used.push_back(v);
                corners.push_back(m_first + at->second);
            }
        }
        const auto number = [](float value) { return std::isfinite(value) ? value : 0.0f; };
        for (const std::uint32_t v : used)
            out += std::format("v {} {} {}\n", number(sx * m_mesh.positions[3 * std::size_t{v}]), number(m_mesh.positions[3 * std::size_t{v} + 1]),
                               number(m_mesh.positions[3 * std::size_t{v} + 2]));
        if (uvs) // OBJ's v points up, Direct3D's down
            for (const std::uint32_t v : used)
                out += std::format("vt {} {}\n", number(m_mesh.uvs[2 * std::size_t{v}]), 1.0f - number(m_mesh.uvs[2 * std::size_t{v} + 1]));
        if (normals)
            for (const std::uint32_t v : used)
                out += std::format("vn {:.5f} {:.5f} {:.5f}\n", number(sx * m_mesh.normals[3 * std::size_t{v}]),
                                   number(m_mesh.normals[3 * std::size_t{v} + 1]), number(m_mesh.normals[3 * std::size_t{v} + 2]));
        out += std::format("g {}\nusemtl {}\n", plain(part.material.empty() ? part.name : part.name + "_" + part.material.substr(part.material.rfind(' ') + 1)),
                           materialOf(part));
        for (std::size_t i = 0; i + 2 < corners.size(); i += 3) {
            out += 'f';
            for (std::size_t k = 0; k < 3; ++k) {
                const std::uint32_t n = corners[i + k];
                if (uvs && normals)
                    out += std::format(" {0}/{0}/{0}", n);
                else if (uvs)
                    out += std::format(" {0}/{0}", n);
                else if (normals)
                    out += std::format(" {0}//{0}", n);
                else
                    out += std::format(" {}", n);
            }
            out += '\n';
        }
        m_first += static_cast<std::uint32_t>(used.size());
    }

    const Mesh& m_mesh;
    std::string m_name;
    ObjModel m_out;
    std::vector<Texture> m_textures;
    std::map<std::string, std::string> m_materials; ///< What a material says -> its name.
    std::set<std::string> m_materialNames;
    std::uint32_t m_first = 1; ///< The number of the next vertex.
};

} // namespace

ObjModel toObj(const Mesh& mesh, std::string_view name)
{
    return ObjWriter(mesh, name).write();
}

} // namespace viewer::mesh
