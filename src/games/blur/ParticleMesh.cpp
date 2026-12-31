#include "ParticleMesh.hpp"

#include "ChunkFile.hpp"

#include <algorithm>
#include <cmath>
#include <format>

namespace viewer::games::blur {

namespace {

constexpr std::size_t kVertex = 14 * sizeof(float); // place 3, normal 3, picture 2, tangent 3, binormal 3

struct Thing {
    std::string name;
    std::size_t vertices = 0; ///< Of each of its shapes: three for a triangle.
    std::size_t shapes = 0;
    ByteSpan data;
};

Result<std::vector<Thing>> readThings(ByteSpan data)
{
    const auto root = readChunkHeader(data, 0);
    const auto chunk = root && root->name == "PtlData" ? readChunkHeader(data, root->payloadOffset() + 4) : std::nullopt; // (a number is between)
    if (!chunk)
        return fail(ErrorCode::InvalidFormat, "not a file with shapes of particles");
    BinaryReader in(data.subspan(chunk->payloadOffset(), chunk->payloadSize()));
    std::vector<Thing> things;
    const std::uint32_t count = in.read<std::uint32_t>().value_or(0);
    for (std::uint32_t i = 0; i < count; ++i) {
        Thing thing;
        const auto name = in.readFixedString(in.read<std::uint32_t>().value_or(0));
        const auto vertices = in.read<std::uint32_t>();
        const auto unknown = in.read<float>();
        const auto shapes = in.read<std::uint32_t>();
        const std::size_t most = in.remaining() / kVertex;
        if (!name || !vertices || !unknown || !shapes || *vertices > most || *shapes > most || std::size_t{*vertices} * *shapes > most)
            return fail(ErrorCode::InvalidFormat, "the file ends in the middle of shape {} of {}", i + 1, count);
        thing.name = *name;
        thing.vertices = *vertices;
        thing.shapes = *shapes;
        thing.data = in.readBytes(thing.vertices * thing.shapes * kVertex).value();
        things.push_back(std::move(thing));
    }
    return things;
}

} // namespace

bool ParticleMeshDecoder::canDecode(std::string_view extension, ByteSpan) const
{
    return extension == "particlemesh";
}

Result<Mesh> ParticleMeshDecoder::decode(ByteSpan data) const
{
    const auto things = readThings(data);
    if (!things)
        return std::unexpected(things.error());
    float reach = 0;
    for (const Thing& thing : *things)
        for (std::size_t v = 0; v < thing.vertices * thing.shapes; ++v)
            for (std::size_t axis = 0; axis < 3; ++axis) {
                const float place = loadScalar<float>(thing.data, v * kVertex + 4 * axis);
                if (!std::isfinite(place))
                    return fail(ErrorCode::InvalidFormat, "{} has a corner that is nowhere", thing.name);
                reach = std::max(reach, std::abs(place));
            }

    Mesh mesh;
    mesh.leftHanded = true; // Direct3D
    // They are all made around the same point. Side by side, one can see them.
    const float step = 2.2f * reach;
    for (std::size_t row = 0; row < things->size(); ++row) {
        const Thing& thing = (*things)[row];
        const int parent = static_cast<int>(mesh.nodes.size());
        mesh.nodes.push_back({.name = thing.name});
        mesh.nodes.back().transform[11] = step * static_cast<float>(row);
        for (std::size_t shape = 0; shape < thing.shapes; ++shape) {
            const std::array<float, 3> middle{step * static_cast<float>(shape), 0, step * static_cast<float>(row)};
            Mesh::Part part;
            part.name = std::format("{}_{}", thing.name, shape + 1);
            part.node = static_cast<int>(mesh.nodes.size());
            mesh.nodes.push_back({.name = part.name, .parent = parent});
            std::ranges::copy(middle, mesh.nodes.back().transform.begin() + 9);

            const std::size_t first = mesh.indices.size();
            for (std::size_t v = 0; v + 3 <= thing.vertices; v += 3) {
                const ByteSpan triangle = thing.data.subspan((shape * thing.vertices + v) * kVertex, 3 * kVertex);
                if (std::ranges::all_of(triangle, [](std::byte b) { return b == std::byte{0}; }))
                    continue; // a shape with fewer of them than the others is filled up with zeros
                for (std::size_t corner = 0; corner < 3; ++corner) {
                    const auto number = [&](std::size_t i) { return loadScalar<float>(triangle, corner * kVertex + 4 * i); };
                    mesh.indices.push_back(static_cast<std::uint32_t>(mesh.vertexCount()));
                    for (std::size_t axis = 0; axis < 3; ++axis)
                        mesh.positions.push_back(number(axis) + middle[axis]);
                    for (std::size_t axis = 0; axis < 3; ++axis)
                        mesh.normals.push_back(number(3 + axis));
                    mesh.uvs.insert(mesh.uvs.end(), {number(6), number(7)});
                }
            }
            part.lods = {{static_cast<std::uint32_t>(first), static_cast<std::uint32_t>(mesh.indices.size() - first)}};
            mesh.parts.push_back(std::move(part));
        }
    }
    if (mesh.indices.empty())
        return fail(ErrorCode::InvalidFormat, "there are no shapes in it");
    mesh.notes.push_back("The shapes are laid out side by side here; in the file they are all around the same point.");
    return mesh;
}

} // namespace viewer::games::blur
