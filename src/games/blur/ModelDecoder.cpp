// Blur model geometry.
//
// The Scene chunk holds an "ARCH" stream: what is drawn, kept as the game keeps it. SceneStream reads it field by field.
// A part names everything it needs there: its index buffer, its vertex buffer and the place of its first corner in it,
// the element it moves with, its effect, its values and textures, and how near the camera has to be.
//
// The numbers of elements count within a group. A car has everything in the first one. In most other models that is an empty
// element by itself, and the second one has the model: a truck and its wheels. A list of parts hangs on the node of its group.
//
// Whether a part's indices are a triangle strip (stitched with degenerate triangles; most parts) or a plain triangle
// list (about 2,700 parts, e.g. the Viper's reversing lights and back indicators) is one of those fields, too. It can't
// be told from the indices: short strips look like lists. Vertex buffers holding only a position are shadow hulls
// (veh_Shadow.fx on cars); they are marked as such when there is real geometry.
//
// No buffer is empty in the game's own files, and it stops while loading a model that has an
// empty one (Direct3D refuses a size of zero). They are counted, so that it can be told.
//
// A stream that can't be read like that (damaged, or cut short) is searched for what looks like buffers and parts. See
// "A scene that can't be read".
//
// Textures are stored in the file: full ones (name, "RA" 01 00 header, hash, size, then the .texture Data layout and
// the pixels) and streamed ones, one record per size (16x16, 32x32...) whose pixels follow in a blob — the largest
// holds the most detailed level.
//
// Collision: the "Coll" chunk after Render (see Physics.cpp). A car part's
// body is tied to its element by the element's render tag.

#include "ModelDecoder.hpp"

#include "ChunkFile.hpp"
#include "Physics.hpp"
#include "SceneStream.hpp"

#include "viewer/core/FileTypes.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstring>
#include <format>
#include <map>
#include <optional>
#include <set>

namespace viewer::games::blur {

namespace {

// ---- What a model draws ----

/// Corners, and what is where in one (in bytes; -1: it has none).
struct VertexBuffer {
    ByteSpan data;
    std::uint32_t count = 0;
    std::uint32_t stride = 0;
    int positionAt = -1;
    bool halfPositions = false; ///< 4 halves instead of 3 or 4 floats.
    int normalAt = -1;
    int uvAt = -1; ///< The first texture coordinates.
    bool halfUvs = false;
    int slotsAt = -1;    ///< Skinning: four bone slots (bytes).
    int weightsAt = -1;  ///< Skinning: four weights (bytes, 0..255).
    int opennessAt = -1; ///< Of cars: how open the spot is, 106 if nothing covers it.
    bool isHull = false; ///< Nothing but positions.
};

/// What a part's effect is given.
struct MaterialValues {
    std::vector<Mesh::TextureSlot> textures;
    std::vector<Mesh::Constant> constants;
    std::vector<std::string> bones; ///< Skinned parts: the bone each slot means ("g_mPalette").
};

/// A part of the model: one effect on one element.
struct Drawn {
    struct Level {
        std::uint32_t start = 0;
        std::uint32_t count = 0; ///< 0: it isn't drawn at this level of detail.
    };
    std::vector<Level> levels; ///< Which of the indices, the most detailed level first.
    std::uint32_t primitive = scene::Geometry::kStrip;
    std::size_t indexBuffer = 0;
    std::size_t vertexBuffer = 0;
    std::uint32_t firstCorner = 0; ///< Its indices count from this one on.
    std::optional<std::size_t> group{}; ///< Which of the model's groups of elements it belongs to.
    int element = -1;                   ///< The element of the group that it belongs to (its name and placement).
    std::uint32_t material = 0;
    std::string effect;
    std::optional<float> within{}; ///< The game draws it only while the camera is this near (metres).
    MaterialValues values;
};

struct Drawing {
    std::vector<VertexBuffer> vertexBuffers;
    std::vector<std::vector<std::uint32_t>> indexBuffers;
    std::vector<Drawn> parts;
    std::size_t emptyBuffers = 0;
    std::size_t valueSets = 0;
    std::size_t textures = 0; ///< How many the scene has. MaterialValues count them in the order of the file.
    std::size_t leftOut = 0;  ///< Parts that aren't understood.
};

/// A node of MdlDat's Element table: name, parent and placement.
struct Element {
    std::string name;
    int parent = -1;
    float rotation[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1}; ///< Row vectors: p' = p * R + position
    float position[3] = {0, 0, 0};
    std::uint32_t tag = 0; ///< Render tag (0xC00000nn); physics bodies use it to name their element.
    std::optional<std::array<float, 6>> reach{}; ///< The box around all it draws and collides with, in its own space.

    [[nodiscard]] bool isIdentity() const noexcept
    {
        static constexpr float identity[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
        for (int i = 0; i < 9; ++i)
            if (std::abs(rotation[i] - identity[i]) > 1e-5f)
                return false;
        return position[0] == 0 && position[1] == 0 && position[2] == 0;
    }
};

/// The model's elements, and where its groups of them begin.
struct Hierarchy {
    static constexpr std::uint32_t kNothing = 0xFFFFFFFF; ///< The tag of an element that has nothing to show.
    std::vector<Element> elements;
    std::vector<std::size_t> groups; ///< The first element of each.

    /// Which of `elements` it is, or -1. Without a group, it is one of the first group that has something to show.
    [[nodiscard]] int find(std::optional<std::size_t> group, int number) const
    {
        std::size_t first = 0;
        if (group && *group < groups.size()) {
            first = groups[*group];
        } else if (const auto shown = std::ranges::find_if(elements, [](const Element& e) { return e.tag != kNothing; }); shown != elements.end()) {
            const auto row = static_cast<std::size_t>(shown - elements.begin());
            for (const std::size_t start : groups)
                first = start <= row ? std::max(first, start) : first;
        }
        const std::size_t row = first + static_cast<std::size_t>(std::max(number, 0));
        return number >= 0 && row < elements.size() ? static_cast<int>(row) : -1;
    }
};

/// MdlDat { StrTab, Element, Models }: the model's named hierarchy (empty if absent).
///   StrTab:  u32 count, u32 offsets[count], u32 ?, then NUL-terminated strings
///   Element: 104-byte records — u32 0, f32 rotation[9], f32 position[3],
///            f32 bounds[6], u32 name (string index), u32 index, i32 parent,
///            i32 first child, i32 next sibling, u32 ?, u32 render tag
///   Models:  the groups, 100-byte records — f32 rotation[9], f32 position[3],
///            f32 bounds[6], u32 name, u32 index, u32 elements, u32 first element,
///            i32 parent, i32 first child, i32 next sibling
/// The index of an element, and what it says about others, counts within its group.
Hierarchy readHierarchy(ByteSpan d)
{
    Hierarchy out;
    std::vector<Element>& elements = out.elements;
    auto root = parseChunkFile(d);
    if (!root)
        return out;
    const Chunk* mdl = root->child("MdlDat");
    const Chunk* strtab = mdl ? mdl->child("StrTab") : nullptr;
    const Chunk* table = mdl ? mdl->child("Element") : nullptr;
    if (!strtab || !table || table->payloadSize() % 104)
        return out;

    const ByteSpan strings = d.subspan(strtab->payloadOffset(), strtab->payloadSize());
    if (strings.size() < 4)
        return out;
    const auto count = loadScalar<std::uint32_t>(strings, 0);
    const std::size_t pool = 8 + 4 * std::size_t{count};
    if (pool > strings.size())
        return out;
    const auto stringAt = [&](std::uint32_t index) -> std::string {
        if (index >= count)
            return {};
        const std::size_t start = pool + loadScalar<std::uint32_t>(strings, 4 + 4 * std::size_t{index});
        std::string text;
        for (std::size_t i = start; i < strings.size() && strings[i] != std::byte{0}; ++i)
            text += static_cast<char>(strings[i]);
        return text;
    };

    const ByteSpan records = d.subspan(table->payloadOffset(), table->payloadSize());
    for (std::size_t r = 0; r < records.size() / 104; ++r) {
        const std::size_t at = r * 104;
        Element e;
        for (int i = 0; i < 9; ++i)
            e.rotation[i] = loadScalar<float>(records, at + 4 + 4 * i);
        for (int i = 0; i < 3; ++i)
            e.position[i] = loadScalar<float>(records, at + 40 + 4 * i);
        e.name = stringAt(loadScalar<std::uint32_t>(records, at + 76));
        e.parent = loadScalar<std::int32_t>(records, at + 84);
        e.tag = loadScalar<std::uint32_t>(records, at + 100);
        std::array<float, 6> box;
        for (std::size_t i = 0; i < 6; ++i)
            box[i] = loadScalar<float>(records, at + 52 + 4 * i);
        // (an element with nothing on it has its corners swapped, at 8.5e37)
        if (std::ranges::all_of(box, [](float f) { return std::abs(f) < 1e30f; }) && box[0] <= box[3]
            && box[1] <= box[4] && box[2] <= box[5])
            e.reach = box;
        if (!std::ranges::all_of(e.rotation, [](float f) { return std::isfinite(f); })
            || !std::ranges::all_of(e.position, [](float f) { return std::isfinite(f); }))
            e = Element{e.name, e.parent, {1, 0, 0, 0, 1, 0, 0, 0, 1}, {0, 0, 0}, e.tag};
        elements.push_back(std::move(e));
    }

    if (const Chunk* models = mdl->child("Models"); models && models->payloadSize() % 100 == 0) {
        const ByteSpan rows = d.subspan(models->payloadOffset(), models->payloadSize());
        for (std::size_t at = 0; at < rows.size(); at += 100) {
            const std::size_t size = loadScalar<std::uint32_t>(rows, at + 80), first = loadScalar<std::uint32_t>(rows, at + 84);
            out.groups.push_back(std::min(first, elements.size()));
            for (std::size_t i = first; i < std::min(first + size, elements.size()); ++i)
                if (elements[i].parent >= 0)
                    elements[i].parent += static_cast<int>(first);
        }
    }
    for (Element& e : elements)
        if (e.parent < 0 || static_cast<std::size_t>(e.parent) >= elements.size())
            e.parent = -1;
    return out;
}

// ---- As the scene says it ----

/// What the viewer shows of the things a corner is made of. Characters keep their bones' slots and
/// weights as texture coordinates 3 and 4.
void readLayout(VertexBuffer& buffer, std::span<const scene::VertexElement> elements, std::span<const std::uint16_t> offsets)
{
    using enum scene::VertexElement::Type;
    using enum scene::VertexElement::Usage;
    constexpr std::uint32_t kWeights = 1, kSlots = 2;
    for (std::size_t i = 0; i < std::min(elements.size(), offsets.size()); ++i) {
        const std::uint32_t type = elements[i].type, usage = elements[i].usage, index = elements[i].index;
        const bool isFloats = type == kFloat3 || type == kFloat4, isHalves = type == kHalf2 || type == kHalf4;
        const std::uint32_t size = type == kFloat3 ? 12 : type == kFloat4 ? 16 : type == kHalf4 ? 8 : 4;
        if (offsets[i] + size > buffer.stride)
            continue;
        if (usage == kPosition && index == 0 && buffer.positionAt < 0 && (isFloats || type == kHalf4)) {
            buffer.positionAt = offsets[i];
            buffer.halfPositions = isHalves;
        } else if (usage == kNormal && index == 0 && buffer.normalAt < 0 && type == kShares) {
            buffer.normalAt = offsets[i];
        } else if (usage == kTexture && index == 0 && buffer.uvAt < 0 && (isFloats || isHalves)) {
            buffer.uvAt = offsets[i];
            buffer.halfUvs = isHalves;
        } else if (type == kBytes && ((usage == kTexture && index == 3) || usage == kSlots)) {
            buffer.slotsAt = offsets[i];
        } else if (type == kShares && ((usage == kTexture && index == 4) || usage == kWeights)) {
            buffer.weightsAt = offsets[i];
        } else if (usage == kColour && index == 0 && type == kShares) {
            buffer.opennessAt = offsets[i];
        }
    }
    buffer.isHull = offsets.size() == 1;
}

/// Things that the packages of a scene hold, counted through all of them.
struct Counted {
    std::vector<std::size_t> first; ///< The first one of each package, and behind the last how many there are.

    [[nodiscard]] std::optional<std::size_t> numberOf(const scene::Index& index) const
    {
        if (std::size_t{index.package} + 1 >= first.size()
            || index.item >= first[std::size_t{index.package} + 1] - first[index.package])
            return std::nullopt;
        return first[index.package] + index.item;
    }
    [[nodiscard]] std::optional<std::size_t> numberOf(const std::vector<scene::Index>& slots, std::uint32_t slot) const
    {
        return slot < slots.size() ? numberOf(slots[slot]) : std::nullopt;
    }
};

/// The name of the bone behind a value of a palette: the only input of its row's type.
std::string boneOf(const scene::RenderList& list, const scene::Pair& row)
{
    if (row.second == 0 || row.second > list.extra.items.size())
        return {};
    const scene::MaterialList& table = list.extra.items[row.second - 1];
    if (row.first >= table.values.sets.size() || table.values.sets[row.first].type >= table.types.size())
        return {};
    const scene::MaterialType& type = table.types[table.values.sets[row.first].type];
    return type.effect == "AnimatedParam" && !type.inputs.empty() ? type.inputs.front().name : std::string{};
}

/// The sets of values that the parts of a render list name. `textureOf` counts the textures.
template <typename TextureOf>
std::vector<MaterialValues> valuesOf(const scene::RenderList& list, const TextureOf& textureOf)
{
    const std::vector<scene::MaterialType>& types = list.materials.types;
    std::vector<MaterialValues> out;
    for (const scene::ValueSet& set : (list.values.sets.empty() ? list.materials.values : list.values).sets) {
        MaterialValues& values = out.emplace_back();
        std::size_t next = 0;
        for (const scene::MaterialInput& input : types[set.type].inputs) {
            Mesh::Constant constant{input.name, {}};
            for (std::uint32_t k = 0; k < input.count && next < set.values.size(); ++k, ++next) {
                const scene::MaterialValue& value = set.values[next];
                if (input.type == scene::MaterialInput::kTexture)
                    values.textures.push_back({input.name, textureOf(loadScalar<std::uint32_t>(value.raw, 0))});
                else if (input.type == scene::MaterialInput::kFloat)
                    constant.values.push_back(loadScalar<float>(value.raw, 0));
                else if (input.type == scene::MaterialInput::kData && input.name == "g_mPalette")
                    values.bones.push_back(boneOf(list, value.pair));
            }
            if (!constant.values.empty())
                values.constants.push_back(std::move(constant));
        }
    }
    return out;
}

/// The group of elements that a list draws: the list hangs on a node that is called "Model1", say.
std::optional<std::size_t> groupOf(const scene::Scene& scene, const scene::RenderList& list)
{
    constexpr std::string_view kModel = "Model";
    const scene::Index& at = list.node.node.parent;
    if (at.package >= scene.packages.size() || scene.packages[at.package].levels.empty())
        return std::nullopt;
    const std::vector<scene::Object>& objects = scene.packages[at.package].levels.front().objects.items;
    if (at.item >= objects.size() || !objects[at.item].cull)
        return std::nullopt;
    const std::string_view name = objects[at.item].cull->node.name;
    std::size_t number = 0;
    if (!name.starts_with(kModel) || std::from_chars(name.data() + kModel.size(), name.data() + name.size(), number).ec != std::errc())
        return std::nullopt;
    return number;
}

/// Everything that a scene draws. The corners stay where they are, in `scene`.
Drawing drawingOf(const scene::Scene& scene)
{
    Drawing out;
    Counted vertexBuffers, indexBuffers, textures;
    out.textures = scene.object.textures.size(); // these come first in the file
    std::vector<const scene::RenderList*> lists;
    const auto addLists = [&](const std::vector<scene::Object>& objects) {
        for (const scene::Object& object : objects)
            if (object.list)
                lists.push_back(object.list.get());
    };
    addLists(scene.object.objects.items);
    const auto count = [&] {
        vertexBuffers.first.push_back(out.vertexBuffers.size());
        indexBuffers.first.push_back(out.indexBuffers.size());
        textures.first.push_back(out.textures);
    };
    for (const scene::Package& package : scene.packages) {
        count();
        if (package.levels.empty())
            continue;
        const scene::PackageLevel& level = package.levels.front(); // the others hold larger sizes of the textures
        for (const scene::VertexBuffer& from : level.vertexBuffers.items) {
            VertexBuffer& buffer = out.vertexBuffers.emplace_back();
            buffer.data = from.blob.data;
            buffer.stride = from.stride;
            buffer.count = static_cast<std::uint32_t>(std::min<std::size_t>(from.count, from.stride ? buffer.data.size() / from.stride : 0));
            readLayout(buffer, from.elements, from.offsets);
            out.emptyBuffers += buffer.count == 0;
        }
        for (const scene::IndexBuffer& from : level.indexBuffers.items) {
            const std::size_t size = from.format ? 4 : 2;
            std::vector<std::uint32_t>& indices = out.indexBuffers.emplace_back(std::min<std::size_t>(from.count, from.blob.data.size() / size));
            for (std::size_t i = 0; i < indices.size(); ++i)
                indices[i] = from.format ? loadScalar<std::uint32_t>(from.blob.data, i * size) : loadScalar<std::uint16_t>(from.blob.data, i * size);
            out.emptyBuffers += indices.empty();
        }
        out.textures += level.textures.size();
        addLists(level.objects.items);
    }
    count();

    for (const scene::RenderList* list : lists) {
        const auto textureOf = [&](std::uint32_t slot) {
            if (slot >= list->textures.items.size())
                return -1;
            const scene::Index& index = list->textures.items[slot];
            if (index.package == scene::Index::kNone)
                return index.item < scene.object.textures.size() ? static_cast<int>(index.item) : -1;
            const auto number = textures.numberOf(index);
            return number ? static_cast<int>(*number) : -1;
        };
        const std::vector<MaterialValues> values = valuesOf(*list, textureOf);
        const std::optional<std::size_t> group = groupOf(scene, *list);
        out.valueSets += values.size();
        const auto add = [&](const scene::Geometry& part, const scene::Bounds* bounds) {
            if (part.primitive > scene::Geometry::kStrip
                || std::ranges::all_of(part.ranges, [](const scene::Range& range) { return range.count == 0; }))
                return; // points, or nothing at any distance
            const auto indices = indexBuffers.numberOf(list->indexBuffers.items, part.indexBuffer);
            const auto corners = part.streams.empty() ? std::nullopt : vertexBuffers.numberOf(list->vertexBuffers.items, part.streams.front().buffer);
            if (!indices || !corners || out.vertexBuffers[*corners].count == 0 || part.streams.front().offset % out.vertexBuffers[*corners].stride) {
                ++out.leftOut;
                return;
            }
            Drawn drawn{.levels = {},
                        .primitive = part.primitive,
                        .indexBuffer = *indices,
                        .vertexBuffer = *corners,
                        .firstCorner = part.streams.front().offset / out.vertexBuffers[*corners].stride,
                        .group = group,
                        .element = static_cast<int>(part.element & 0xFFFF),
                        .material = part.effect,
                        .effect = part.effect < scene.object.effects.items.size() ? scene.object.effects.items[part.effect].name : std::string{},
                        .within = {},
                        .values = {}};
            for (const scene::Range& range : part.ranges)
                drawn.levels.push_back({range.start, range.count});
            if (bounds && bounds->box[7] > 0 && bounds->box[7] < 1e30f) // (8.5e37 means from anywhere)
                drawn.within = bounds->box[7];
            // Every pass has values of its own. A skinned part's bones may be in a later one's.
            for (std::size_t pass = 0; pass < part.streams.size(); ++pass) {
                const scene::Pair& set = part.streams[pass].values;
                if (set.second != 0 || set.first >= values.size())
                    continue;
                if (pass == 0)
                    drawn.values = values[set.first];
                else if (drawn.values.bones.empty())
                    drawn.values.bones = values[set.first].bones;
            }
            out.parts.push_back(std::move(drawn));
        };
        for (std::size_t i = 0; i < list->parts.items.size(); ++i)
            add(list->parts.items[i], i < list->bounds.items.size() ? &list->bounds.items[i] : nullptr);
        for (const scene::Geometry& part : list->geometry.items)
            add(part, nullptr);
        out.leftOut += list->instanced.items.size();
    }
    std::ranges::stable_sort(out.parts, {}, &Drawn::indexBuffer);
    return out;
}

// ---- The bytes of a scene ----

struct Blob {
    std::size_t start = 0;
    std::size_t size = 0;
};

class Scanner {
public:
    Scanner(ByteSpan d, std::size_t arch) : m_d(d), m_arch(arch) {}

    std::optional<Blob> blobAt(std::size_t p) const
    {
        if (p + 12 > m_d.size() || !isRA(p, 0))
            return std::nullopt;
        const auto size = u32(p + 4);
        if (u32(p + 8) != 16)
            return std::nullopt;
        const std::size_t rel = p + 12 + 5 - m_arch;
        const std::size_t start = m_arch + rel + ((16 - rel % 16) % 16);
        if (start + std::size_t{size} > m_d.size())
            return std::nullopt;
        for (std::size_t i = p + 12; i < start; ++i)
            if (m_d[i] != std::byte{0})
                return std::nullopt;
        return Blob{start, size};
    }

    bool isRA(std::size_t p, unsigned version) const
    {
        return p + 4 <= m_d.size() && m_d[p] == std::byte{'R'} && m_d[p + 1] == std::byte{'A'}
               && std::to_integer<unsigned>(m_d[p + 2]) == version && m_d[p + 3] == std::byte{0};
    }
    std::uint32_t u32(std::size_t p) const { return loadScalar<std::uint32_t>(m_d, p); }
    std::uint16_t u16(std::size_t p) const { return loadScalar<std::uint16_t>(m_d, p); }

private:
    ByteSpan m_d;
    std::size_t m_arch;
};

std::size_t find(ByteSpan d, std::string_view what, std::size_t from = 0)
{
    const std::string_view hay(reinterpret_cast<const char*>(d.data()), d.size());
    const auto pos = hay.find(what, from);
    return pos == std::string_view::npos ? d.size() : pos;
}

// ---- A scene that can't be read ----
//
// Something in it isn't as the game expects it, so its records are searched for one by one, by what they look like:
//
//   vertex buffer  "RA" 00 00, u32 n, u16 elementOffsets[n], u32 vertexCount, blob; in front of it its elements,
//                  n x ("RA" 00 00, u32 type, u32 0, u32 usage, u32 usage index)
//   index buffer   "RA" 01 00, u32 indexCount, u32 0, blob (u16 indices)
//   draw group     "RA" 00 00, u32 n, then n draws (consecutive records, one per level of detail, most detailed first;
//                  unused slots are empty draws with minIndex 0x7FFFFFFF):
//   draw           "RA" 00 00, u32 startIndex, u32 indexCount, u32 minIndex, u32 vertexCount
//   streams        right after a group: "RA" 00 00, u32 count (1-4), then "RA" 00 00, u32 buffer, u32 ?,
//                  u32 byteOffset, u32 ?
//   blob           "RA" 00 00, u32 byteSize, u32 16, zero padding, data — the data starts at the first 16-byte boundary
//                  (counted from "ARCH") that is at least 5 bytes past the align field
//
// Draws tile each index buffer from start to end. A stream's buffer number means nothing without the list it counts in,
// so which buffer it is gets solved from what fits: every group with that number must, and a buffer has one number. It
// is a guess (cars whose parts were replaced fit in more ways than one).

struct Draw {
    std::size_t at = 0; ///< File position of the record (groups are consecutive records).
    std::uint32_t start = 0;
    std::uint32_t count = 0;
    std::uint32_t minIndex = 0;
    std::uint32_t vertices = 0;
};

struct Stream {
    std::uint32_t buffer = 0;
    std::uint32_t byteOffset = 0;
};

/// The draws for one mesh part at each level of detail, and where its vertices are.
struct Group {
    std::size_t indexBuffer = 0;
    std::vector<Draw> lods;
    std::size_t slots = 0; ///< LOD slots, including empty ones (the part isn't drawn at those levels).
    std::optional<Stream> stream;
    int element = -1;
    std::uint32_t material = 0;
    std::uint32_t primitive = scene::Geometry::kStrip;
    std::uint32_t highestIndex = 0;
    std::uint64_t vertexRange = 0; ///< max(minIndex + vertexCount)
};

/// Chain of draws covering [0, indexCount) exactly (dynamic programming from the end).
std::optional<std::vector<Draw>> tile(std::size_t indexCount, const std::vector<Draw>& candidates)
{
    std::map<std::uint32_t, std::vector<const Draw*>> byStart;
    for (const Draw& c : candidates)
        if (c.count >= 3 && c.vertices > 0 && std::size_t{c.start} + c.count <= indexCount)
            byStart[c.start].push_back(&c);
    std::map<std::size_t, const Draw*> next; // position -> draw starting there that reaches the end
    std::set<std::size_t> reaches{indexCount};
    for (auto it = byStart.rbegin(); it != byStart.rend(); ++it)
        for (const Draw* c : it->second)
            if (reaches.contains(std::size_t{c->start} + c->count)) {
                reaches.insert(c->start);
                next[c->start] = c;
                break;
            }
    if (!reaches.contains(0))
        return std::nullopt;
    std::vector<Draw> chain;
    for (std::size_t pos = 0; pos < indexCount; pos += chain.back().count)
        chain.push_back(*next.at(pos));
    return chain;
}

/// Does `group` fit in `vb` when its vertices start at the stream's byte offset?
bool fits(const VertexBuffer& vb, const Group& group)
{
    const std::uint32_t offset = group.stream ? group.stream->byteOffset : 0;
    if (offset % vb.stride)
        return false;
    const std::uint64_t first = offset / vb.stride;
    return first + group.highestIndex < vb.count && first + group.vertexRange <= vb.count;
}

/// Buffer number -> vertex buffer, solved like a puzzle: candidates must fit
/// every group using the number; a buffer taken by one number is removed from
/// the others; leftovers take the tightest fit.
std::map<std::uint32_t, std::size_t> solveBuffers(const std::vector<VertexBuffer>& vbs,
                                                  const std::vector<Group>& groups)
{
    std::map<std::uint32_t, std::vector<const Group*>> byNumber;
    for (const Group& g : groups)
        if (g.stream)
            byNumber[g.stream->buffer].push_back(&g);
    std::map<std::uint32_t, std::set<std::size_t>> candidates;
    for (const auto& [number, users] : byNumber)
        for (std::size_t i = 0; i < vbs.size(); ++i)
            if (std::ranges::all_of(users, [&](const Group* g) { return fits(vbs[i], *g); }))
                candidates[number].insert(i);

    std::map<std::uint32_t, std::size_t> mapping;
    for (bool changed = true; changed;) {
        changed = false;
        for (auto& [number, set] : candidates) {
            if (mapping.contains(number) || set.size() != 1)
                continue;
            const std::size_t buffer = *set.begin();
            mapping[number] = buffer;
            for (auto& [other, otherSet] : candidates)
                if (other != number)
                    otherSet.erase(buffer);
            changed = true;
        }
    }
    for (const auto& [number, set] : candidates) {
        if (mapping.contains(number) || set.empty())
            continue;
        std::uint64_t needed = 0;
        for (const Group* g : byNumber[number])
            needed = std::max(needed, g->vertexRange);
        mapping[number] = *std::ranges::min_element(set, {}, [&](std::size_t i) { return vbs[i].count - needed; });
    }
    return mapping;
}

/// Is there an element list (what a vertex is made of, n entries) right in front of `p`?
bool followsElementList(const Scanner& s, std::size_t p, std::uint32_t n)
{
    if (p < 20 * std::size_t{n})
        return false;
    for (std::uint32_t i = 0; i < n; ++i)
        if (const std::size_t q = p - 20 * (n - i); !s.isRA(q, 0) || s.u32(q + 8) != 0)
            return false;
    return true;
}

/// The vertex buffer whose record is at `p`, if there is one.
std::optional<VertexBuffer> vertexBufferAt(const Scanner& s, ByteSpan d, std::size_t p)
{
    const std::uint32_t n = s.u32(p + 4);
    if (n == 0 || n > 16 || p + 8 + 2 * std::size_t{n} + 4 > d.size())
        return std::nullopt;
    std::vector<std::uint16_t> offsets;
    for (std::uint32_t i = 0; i < n; ++i)
        offsets.push_back(s.u16(p + 8 + 2 * i));
    const std::size_t end = p + 8 + 2 * std::size_t{n};
    const auto blob = s.blobAt(end + 4);
    if (!blob)
        return std::nullopt;
    VertexBuffer vb;
    vb.data = d.subspan(blob->start, blob->size);
    vb.count = s.u32(end);
    const bool isNamed = followsElementList(s, p, n);
    if (vb.count == 0 && blob->size == 0 && isNamed)
        return vb;
    if (vb.count == 0 || blob->size % vb.count || offsets.front() != 0 || !std::ranges::is_sorted(offsets))
        return std::nullopt;
    vb.stride = static_cast<std::uint32_t>(blob->size / vb.count);
    if (offsets.back() >= vb.stride || vb.stride > 256)
        return std::nullopt;
    std::vector<scene::VertexElement> elements(isNamed ? n : 0);
    for (std::uint32_t i = 0; i < elements.size(); ++i) {
        const std::size_t q = p - 20 * std::size_t{n - i};
        elements[i].type = s.u32(q + 4);
        elements[i].usage = s.u32(q + 12);
        elements[i].index = s.u32(q + 16);
    }
    readLayout(vb, elements, offsets);
    // The position is always the first element. Its size says how it is kept.
    const std::uint32_t size = n > 1 ? offsets[1] : vb.stride;
    vb.positionAt = size == 8 || size == 12 || size == 16 ? 0 : -1;
    vb.halfPositions = size == 8;
    return vb;
}

/// Finds the groups of an index buffer among the draws.
void findGroups(const Scanner& s, ByteSpan d, const std::vector<std::uint32_t>& indices, std::size_t number, std::vector<Draw> draws,
                std::vector<Group>& groups)
{
    std::ranges::sort(draws, {}, &Draw::at);
    for (std::size_t i = 0; i < draws.size();) {
        Group g;
        g.indexBuffer = number;
        g.lods.push_back(draws[i++]);
        while (i < draws.size() && draws[i].at == g.lods.back().at + 20)
            g.lods.push_back(draws[i++]);
        // Unused LOD slots are empty draws (count 0, minIndex 0x7FFFFFFF) that
        // sit between the real draws and the streams.
        std::size_t end = g.lods.back().at + 20;
        g.slots = g.lods.size();
        while (end + 20 <= d.size() && s.isRA(end, 0) && s.u32(end + 8) == 0 && s.u32(end + 12) == scene::Range::kEmpty) {
            end += 20;
            ++g.slots;
        }
        if (end + 28 <= d.size() && s.isRA(end, 0) && s.isRA(end + 8, 0) && s.u32(end + 4) >= 1 && s.u32(end + 4) <= 4)
            g.stream = Stream{s.u32(end + 12), s.u32(end + 20)};
        // Before the group: "RA" 01 00, u32 material, u32 ?, u32 primitive, u32 index
        // buffer slot, u32 element (low 16 bits; the high bits are flags).
        if (const std::size_t first = g.lods.front().at; first >= 0x54 && s.isRA(first - 0x54, 1)) {
            g.material = s.u32(first - 0x50);
            g.primitive = s.u32(first - 0x48);
            g.element = static_cast<int>(s.u32(first - 0x40) & 0xFFFF);
        }
        for (const Draw& lod : g.lods) {
            const auto slice = std::span(indices).subspan(lod.start, lod.count);
            g.highestIndex = std::max(g.highestIndex, *std::ranges::max_element(slice));
            g.vertexRange = std::max<std::uint64_t>(g.vertexRange, std::uint64_t{lod.minIndex} + lod.vertices);
        }
        groups.push_back(std::move(g));
    }
}

/// Which vertex buffer each group is drawn from, as far as it can be told.
std::vector<std::optional<std::size_t>> guessBuffers(const std::vector<VertexBuffer>& vbs, const std::vector<Group>& groups)
{
    // Groups lie end to end in their buffer: a group whose vertices end where
    // the buffer ends ("exact"), or where another group with its stream number
    // starts ("chained"), sits in that buffer.
    const auto exactFit = [&](const Group& group, std::size_t i) {
        const std::uint32_t offset = group.stream ? group.stream->byteOffset : 0;
        return fits(vbs[i], group) && vbs[i].count == offset / vbs[i].stride + group.vertexRange;
    };
    const auto chainFit = [&](const Group& group, std::size_t i) {
        if (!group.stream || !fits(vbs[i], group))
            return false;
        const std::uint64_t end = std::uint64_t{group.stream->byteOffset} + group.vertexRange * vbs[i].stride;
        return std::ranges::any_of(groups, [&](const Group& other) {
            return &other != &group && other.stream && other.stream->buffer == group.stream->buffer
                   && other.stream->byteOffset == end && fits(vbs[i], other);
        });
    };
    // How many groups of a stream number line up in buffer i (one could be chance).
    const auto lineUps = [&](std::uint32_t number, std::size_t i) {
        return std::ranges::count_if(groups, [&](const Group& g) {
            return g.stream && g.stream->buffer == number && (exactFit(g, i) || chainFit(g, i));
        });
    };
    const auto mapping = solveBuffers(vbs, groups);
    std::vector<std::optional<std::size_t>> out;
    for (const Group& group : groups) {
        // The solved stream mapping — unless the group
        // doesn't line up in it and does in another buffer (exactly, or chained
        // where at least two groups of its number line up: buffer number 0 is
        // shared by several buffers, and all-zero streams on shadow hulls are
        // placeholders) — else an exact fit, a chained one, the smallest fit.
        std::optional<std::size_t>& buffer = out.emplace_back();
        if (group.stream)
            if (const auto it = mapping.find(group.stream->buffer); it != mapping.end() && fits(vbs[it->second], group))
                buffer = it->second;
        if (buffer && !exactFit(group, *buffer) && !chainFit(group, *buffer)) {
            const auto mappedLineUps = lineUps(group.stream->buffer, *buffer);
            std::optional<std::size_t> better;
            for (std::size_t i = 0; i < vbs.size() && !better; ++i)
                if (i != *buffer && exactFit(group, i))
                    better = i;
            for (std::size_t i = 0; i < vbs.size() && !better; ++i)
                if (i != *buffer && chainFit(group, i)) {
                    const auto n = lineUps(group.stream->buffer, i);
                    if (n >= 2 && n > mappedLineUps)
                        better = i;
                }
            if (better)
                buffer = better;
        }
        if (!buffer) {
            for (std::size_t i = 0; i < vbs.size() && !buffer; ++i)
                if (exactFit(group, i))
                    buffer = i;
            for (std::size_t i = 0; i < vbs.size() && !buffer; ++i)
                if (chainFit(group, i))
                    buffer = i;
            for (std::size_t i = 0; i < vbs.size(); ++i)
                if (fits(vbs[i], group) && (!buffer || (!exactFit(group, *buffer) && !chainFit(group, *buffer)
                                                        && vbs[i].count < vbs[*buffer].count)))
                    buffer = i;
        }
    }
    return out;
}

/// What can be found of a scene that can't be read: its shapes, without their materials.
Drawing searchScene(const Scanner& s, ByteSpan d, std::size_t arch)
{
    Drawing out;
    std::vector<Draw> candidates;
    for (std::size_t p = find(d, "RA", arch); p + 8 <= d.size(); p = find(d, "RA", p)) {
        if (s.isRA(p, 0)) {
            if (auto vb = vertexBufferAt(s, d, p)) {
                p = static_cast<std::size_t>(vb->data.data() - d.data()) + vb->data.size();
                if (vb->count)
                    out.vertexBuffers.push_back(*vb);
                else
                    ++out.emptyBuffers;
                continue;
            }
            if (p + 20 <= d.size())
                candidates.push_back({p, s.u32(p + 4), s.u32(p + 8), s.u32(p + 12), s.u32(p + 16)});
        } else if (s.isRA(p, 1) && p + 12 <= d.size()) {
            const std::uint32_t count = s.u32(p + 4);
            if (const auto blob = s.blobAt(p + 12); blob && blob->size == std::size_t{count} * 2) {
                p = blob->start + blob->size;
                if (count == 0) {
                    ++out.emptyBuffers;
                    continue;
                }
                std::vector<std::uint32_t>& indices = out.indexBuffers.emplace_back(count);
                for (std::uint32_t i = 0; i < count; ++i)
                    indices[i] = s.u16(blob->start + 2 * std::size_t{i});
                continue;
            }
        }
        p += 2;
    }
    if (out.vertexBuffers.empty())
        return out;
    std::vector<Group> groups;
    for (std::size_t i = 0; i < out.indexBuffers.size(); ++i) {
        if (auto chain = tile(out.indexBuffers[i].size(), candidates))
            findGroups(s, d, out.indexBuffers[i], i, std::move(*chain), groups);
        else
            ++out.leftOut;
    }
    const auto buffers = guessBuffers(out.vertexBuffers, groups);
    for (std::size_t i = 0; i < groups.size(); ++i) {
        const Group& group = groups[i];
        if (!buffers[i]) {
            ++out.leftOut;
            continue;
        }
        Drawn drawn;
        drawn.primitive = group.primitive;
        drawn.indexBuffer = group.indexBuffer;
        drawn.vertexBuffer = *buffers[i];
        drawn.firstCorner = group.stream ? group.stream->byteOffset / out.vertexBuffers[*buffers[i]].stride : 0;
        drawn.element = group.element;
        drawn.material = group.material;
        drawn.levels.resize(group.slots);
        for (std::size_t level = 0; level < group.lods.size(); ++level)
            drawn.levels[level] = {group.lods[level].start, group.lods[level].count};
        out.parts.push_back(std::move(drawn));
    }
    return out;
}

// ---- Textures ----

/// Consecutive mip levels of a texture stored together, from width x height down.
struct PixelRun {
    std::size_t offset = 0;
    std::size_t size = 0;
    std::uint32_t width = 0, height = 0;
};

/// A texture stored in the model: its pixels as one run (full textures) or
/// one run per stored size (streamed ones: each larger size holds just its
/// top level, the smallest the rest of the chain) — largest first, together
/// the whole mip chain.
struct StoredTexture {
    std::string name;
    image::PixelFormat format{};
    std::vector<PixelRun> runs;
    std::uint32_t mipCount = 0;
};

/// Every texture stored in the file.
std::vector<StoredTexture> findTextures(const Scanner& s, ByteSpan d, std::size_t arch)
{
    struct Candidate {
        std::string name;
        bool first = false; ///< A texture's own record, not a larger streamed size.
        std::uint32_t width = 0, height = 0;
        image::PixelFormat format{};
        std::size_t pixels = 0, size = 0;
    };
    std::vector<Candidate> found;
    for (std::size_t f = arch + 64; f + 28 <= d.size(); ++f) { // records aren't aligned
        // u32 width, height, depth, mips, format, 0, 3 — find it by the last three
        if (s.u32(f + 20) != 0 || s.u32(f + 24) != 3)
            continue;
        const auto format = image::fromD3DFormat(s.u32(f + 16));
        const auto w = s.u32(f), h = s.u32(f + 4), depth = s.u32(f + 8), mips = s.u32(f + 12);
        // the header in front: "RA" 01 00 and 12 words (full) or 13 (a streamed texture's
        // first size: ..., hash, 1, 28), or "RA" 00 00 and one word less in the oldest files;
        // its larger sizes have just "RA" 00 00, 2, 1, 28
        std::size_t ra = s.isRA(f - 52, 1) ? f - 52 : s.isRA(f - 56, 1) ? f - 56 : 0;
        const bool nextSize = !ra && s.isRA(f - 16, 0) && s.u32(f - 8) == 1 && s.u32(f - 4) == 28;
        if (const std::size_t oldest = s.u32(f - 4) == 28 ? f - 52 : f - 48; !ra && !nextSize && s.isRA(oldest, 0))
            ra = oldest;
        if (!format || w == 0 || h == 0 || w > 4096 || h > 4096 || depth != 1 || mips == 0 || mips > 13
            || (!ra && !nextSize))
            continue;
        Candidate c;
        c.width = w;
        c.height = h;
        c.format = *format;
        if (s.u32(f - 4) == 28) { // streamed: the pixels follow in a blob
            const auto blob = s.blobAt(f + 28);
            if (!blob)
                continue;
            c.pixels = blob->start;
            c.size = blob->size;
        } else {
            c.pixels = f + 28;
            c.size = s.u32(f - 4) - 28;
        }
        if (c.pixels + c.size > d.size() || c.size < image::surfaceSize(c.format, w, h))
            continue;
        c.first = ra != 0;
        // The name in front of the header (length-prefixed; it may be empty or
        // contain spaces: "_ac schnitzer_acs1_coupe").
        for (std::uint32_t len = 0; ra && len <= 64 && len + 4 <= ra; ++len) {
            if (s.u32(ra - len - 4) != len)
                continue;
            std::string name(reinterpret_cast<const char*>(d.data() + ra - len), len);
            if (std::ranges::all_of(name, [](char ch) { return ch >= 32 && ch < 127; }))
                c.name = std::move(name);
            break;
        }
        found.push_back(std::move(c));
    }
    // One texture per own record, in file order: the materials number them so
    // (two textures may share a name, e.g. several "DefaultColour"). A streamed
    // texture's larger sizes follow its record unnamed; each joins the texture
    // before it when it is the next size up. Then the sizes are chained: each
    // run must start at the level where the one before ended.
    std::vector<StoredTexture> textures;
    for (const Candidate& c : found) {
        const PixelRun run{c.pixels, c.size, c.width, c.height};
        if (c.first) {
            textures.push_back({c.name.empty() ? std::format("texture {}", textures.size() + 1) : c.name, c.format,
                                {run}, 0});
            continue;
        }
        if (textures.empty() || textures.back().format != c.format)
            continue;
        StoredTexture& t = textures.back();
        const auto same = std::ranges::find_if(t.runs, [&](const PixelRun& r) { return r.width == c.width && r.height == c.height; });
        if (same != t.runs.end()) {
            if (c.size > same->size)
                *same = run;
        } else if (const PixelRun& last = t.runs.back(); c.width == 2 * last.width || c.height == 2 * last.height) {
            t.runs.push_back(run);
        }
    }
    for (StoredTexture& t : textures) {
        std::ranges::sort(t.runs, std::greater{}, [](const PixelRun& r) { return std::uint64_t{r.width} * r.height; });
        std::uint32_t w = t.runs.front().width, h = t.runs.front().height;
        std::size_t kept = 0;
        bool complete = false; // reached the 1x1 level
        for (PixelRun& run : t.runs) {
            if (complete || run.width != w || run.height != h)
                break; // a gap in the chain: the rest can't be placed
            std::size_t used = 0;
            while (!complete && run.size - used >= image::surfaceSize(t.format, w, h)) {
                used += image::surfaceSize(t.format, w, h);
                ++t.mipCount;
                complete = w == 1 && h == 1;
                w = std::max(1u, w / 2);
                h = std::max(1u, h / 2);
            }
            run.size = used; // padding after the levels isn't part of the texture
            ++kept;
        }
        t.runs.resize(kept);
    }
    std::erase_if(textures, [](const StoredTexture& t) { return t.runs.empty() || t.mipCount == 0; });
    return textures;
}

/// The textures decoded for display (most detailed level of each).
std::vector<Mesh::Texture> readTextures(const Scanner& s, ByteSpan d, std::size_t arch)
{
    std::vector<Mesh::Texture> out;
    for (const StoredTexture& t : findTextures(s, d, arch)) {
        const PixelRun& top = t.runs.front();
        auto img = image::decodeSurface(d.subspan(top.offset, image::surfaceSize(t.format, top.width, top.height)),
                                        t.format, top.width, top.height);
        if (!img) { // kept (empty) so the materials' texture numbers still line up
            out.push_back({t.name, {}, {}});
            continue;
        }
        img->mipCount = t.mipCount;
        out.push_back({t.name, std::move(*img), {}});
    }
    return out;
}

/// The stored textures of a whole model file.
std::vector<StoredTexture> modelTextures(ByteSpan d)
{
    const std::size_t arch = find(d, "ARCH");
    if (arch == d.size())
        return {};
    return findTextures(Scanner(d, arch), d, arch);
}

// ---- The rest ----

/// The model's collision shapes (its "Coll" chunk) as collision parts, named
/// after the element each body moves with. Returns how many were added.
std::size_t addCollision(ByteSpan d, const std::vector<Element>& elements, Mesh& mesh)
{
    auto root = parseChunkFile(d);
    const Chunk* coll = root ? root->child("Coll") : nullptr;
    if (!coll)
        return 0;
    auto set = readPhysicsStream(d.subspan(coll->payloadOffset(), coll->payloadSize()));
    if (!set) {
        mesh.notes.push_back(std::format("Collision not read: {}", set.error().message));
        return 0;
    }
    std::map<std::uint32_t, int> byTag;
    for (std::size_t i = 0; i < elements.size(); ++i)
        byTag.try_emplace(elements[i].tag, static_cast<int>(i));
    const auto element = [&](const CollisionShape& shape) {
        const auto it = byTag.find(shape.owner);
        return it == byTag.end() ? -1 : it->second;
    };
    const std::size_t before = mesh.parts.size();
    appendCollisionParts(
        mesh, set->shapes, "Collision",
        [&](const CollisionShape& shape) {
            const int e = element(shape);
            return e >= 0 && !elements[static_cast<std::size_t>(e)].name.empty()
                       ? elements[static_cast<std::size_t>(e)].name
                       : std::format("Body {}", shape.object + 1);
        },
        element);
    for (std::size_t p = before; p < mesh.parts.size(); ++p)
        mesh.parts[p].color = 0xE8A33A; // one colour for a model's collision: it's drawn over the model
    return mesh.parts.size() - before;
}

/// The effects of cars are told in numbers what a surface looks like: how much it mirrors, seen straight on and at a flat
/// angle, two numbers more, and as light the colour of one that has no picture. (The game's tables have the colours of what
/// the player can paint and of rims, and what glass is like.)
void readSurface(Mesh::Part& part)
{
    const std::string effect = toLower(part.shader);
    const auto numbers = std::ranges::find(part.constants, "g_vMtlParameters", &Mesh::Constant::name);
    if (!effect.starts_with("veh_") || effect.starts_with("veh_glass") || numbers == part.constants.end() || numbers->values.size() < 7)
        return;
    const std::vector<float>& values = numbers->values;
    part.mirror = Mesh::Part::Mirror{std::clamp(values[0], 0.0f, 1.0f), std::clamp(values[1], 0.0f, 1.0f)};
    const bool isPlain = std::ranges::none_of(part.textures, [](const Mesh::TextureSlot& slot) { return slot.name == "g_MeshTexture"; });
    if (!isPlain || !(effect.starts_with("veh_default") || effect.starts_with("veh_matt") || effect.starts_with("veh_paint")))
        return;
    std::uint32_t colour = 0;
    for (std::size_t i = 4; i < 7; ++i)
        colour = colour << 8 | static_cast<std::uint32_t>(std::lround(255 * image::toScreen(values[i])));
    part.color = colour ? colour : 0x010101; // (0 is no colour)
}

/// Moves a part from its element's local space into model space: its vertices
/// are copied (other parts may share them) and transformed, p' = p * R + t.
void placePart(Mesh& mesh, Mesh::Part& part, const Element& e)
{
    std::map<std::uint32_t, std::uint32_t> copies;
    for (const Mesh::Range& range : part.lods)
        for (std::uint32_t i = range.firstIndex; i < range.firstIndex + range.indexCount; ++i) {
            const std::uint32_t v = mesh.indices[i];
            auto [it, added] = copies.try_emplace(v, static_cast<std::uint32_t>(mesh.vertexCount()));
            if (added) {
                const float x = mesh.positions[3 * v], y = mesh.positions[3 * v + 1], z = mesh.positions[3 * v + 2];
                const float* r = e.rotation;
                mesh.positions.insert(mesh.positions.end(), {x * r[0] + y * r[3] + z * r[6] + e.position[0],
                                                             x * r[1] + y * r[4] + z * r[7] + e.position[1],
                                                             x * r[2] + y * r[5] + z * r[8] + e.position[2]});
                // normals turn with the part (no translation); uvs are copied
                const float nx = mesh.normals[3 * v], ny = mesh.normals[3 * v + 1], nz = mesh.normals[3 * v + 2];
                float n[3] = {nx * r[0] + ny * r[3] + nz * r[6], nx * r[1] + ny * r[4] + nz * r[7],
                              nx * r[2] + ny * r[5] + nz * r[8]};
                if (const float len = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]); len > 0)
                    for (float& c : n)
                        c /= len;
                mesh.normals.insert(mesh.normals.end(), {n[0], n[1], n[2]});
                const float u = mesh.uvs[2 * v], uv = mesh.uvs[2 * v + 1];
                mesh.uvs.insert(mesh.uvs.end(), {u, uv});
                for (int k = 0; k < 4; ++k) {
                    mesh.boneSlots.push_back(mesh.boneSlots[4 * v + k]);
                    mesh.boneWeights.push_back(mesh.boneWeights[4 * v + k]);
                }
                mesh.openness.push_back(mesh.openness[v]);
            }
            mesh.indices[i] = it->second;
        }
}

} // namespace

// ---- Textures stored in models ------------------------------------------------------------

bool ModelTextureDictionary::canRead(std::string_view extension, ByteSpan) const
{
    return extension == "model" || extension == "particlemesh";
}

Result<std::vector<DictionaryTexture>> ModelTextureDictionary::list(ByteSpan data) const
{
    std::vector<DictionaryTexture> out;
    for (const StoredTexture& t : modelTextures(data))
        out.push_back({t.name, t.format, t.runs.front().width, t.runs.front().height, t.mipCount});
    return out;
}

Result<image::Surfaces> ModelTextureDictionary::surfaces(ByteSpan data, std::size_t index) const
{
    const auto textures = modelTextures(data);
    if (index >= textures.size())
        return fail(ErrorCode::NotFound, "no texture #{} in this model ({} textures)", index + 1, textures.size());
    const StoredTexture& t = textures[index];
    image::Surfaces s{t.format, t.runs.front().width, t.runs.front().height, t.mipCount, 1, {}};
    for (const PixelRun& run : t.runs)
        s.data.insert(s.data.end(), data.begin() + static_cast<std::ptrdiff_t>(run.offset),
                      data.begin() + static_cast<std::ptrdiff_t>(run.offset + run.size));
    return s;
}

Result<ByteBuffer> ModelTextureDictionary::replace(ByteSpan data, std::size_t index, const image::Surfaces& surfaces) const
{
    const auto textures = modelTextures(data);
    if (index >= textures.size())
        return fail(ErrorCode::NotFound, "no texture #{} in this model ({} textures)", index + 1, textures.size());
    const StoredTexture& t = textures[index];
    const std::uint32_t w = t.runs.front().width, h = t.runs.front().height;
    if (surfaces.format != t.format || surfaces.width != w || surfaces.height != h || surfaces.mipCount != t.mipCount
        || surfaces.layers != 1)
        return fail(ErrorCode::Unsupported, "{} must stay {}x{} {} with {} mip level(s)", t.name, w, h,
                    image::pixelFormatName(t.format), t.mipCount);
    std::size_t total = 0;
    for (const PixelRun& run : t.runs)
        total += run.size;
    if (surfaces.data.size() < total)
        return fail(ErrorCode::Unsupported, "{} needs {} bytes of pixels, got {}", t.name, total, surfaces.data.size());
    // Same size, format and levels: the pixels are overwritten where they are,
    // so the rest of the file doesn't move.
    ByteBuffer out(data.begin(), data.end());
    std::size_t from = 0;
    for (const PixelRun& run : t.runs) {
        std::copy_n(surfaces.data.begin() + static_cast<std::ptrdiff_t>(from), run.size,
                    out.begin() + static_cast<std::ptrdiff_t>(run.offset));
        from += run.size;
    }
    return out;
}

bool ModelDecoder::canDecode(std::string_view extension, ByteSpan) const
{
    return extension == "model" || extension == "particlemesh";
}

Result<Mesh> ModelDecoder::decode(ByteSpan d) const
{
    const std::size_t arch = find(d, "ARCH");
    if (arch == d.size())
        return fail(ErrorCode::InvalidFormat, "no scene data (ARCH) in this model");
    const Scanner s(d, arch);
    const auto scene = scene::read(d.subspan(arch));
    const Drawing drawing = scene ? drawingOf(*scene) : searchScene(s, d, arch);
    const std::vector<VertexBuffer>& vbs = drawing.vertexBuffers;
    const auto vertexBuffers = std::ranges::count_if(vbs, [](const VertexBuffer& vb) { return vb.count != 0; });
    const auto indexBuffers = std::ranges::count_if(drawing.indexBuffers, [](const auto& indices) { return !indices.empty(); });
    if (vertexBuffers == 0 || indexBuffers == 0)
        return fail(ErrorCode::InvalidFormat, "no geometry found ({} vertex / {} index buffers)", vertexBuffers, indexBuffers);

    Mesh mesh;
    mesh.leftHanded = true; // Direct3D
    mesh.emptyBuffers = drawing.emptyBuffers;
    const Hierarchy hierarchy = readHierarchy(d);
    const std::vector<Element>& elements = hierarchy.elements;
    for (const Element& e : elements) {
        Mesh::Node node{e.name, e.parent};
        std::copy(std::begin(e.rotation), std::end(e.rotation), node.transform.begin());
        std::copy(std::begin(e.position), std::end(e.position), node.transform.begin() + 9);
        node.reach = e.reach;
        mesh.nodes.push_back(std::move(node));
    }
    std::map<std::size_t, std::uint32_t> baseVertex; // vb index -> first vertex in mesh.positions
    bool hasNormals = false, hasUvs = false, hasSkin = false, hasOpenness = false; // these stay as long as positions until the end
    const bool isCar = std::ranges::any_of(drawing.parts, [](const Drawn& drawn) { return toLower(drawn.effect).starts_with("veh_"); });
    const auto addVertexBuffer = [&](std::size_t vbIndex) -> std::optional<std::uint32_t> {
        if (const auto it = baseVertex.find(vbIndex); it != baseVertex.end())
            return it->second;
        const VertexBuffer& vb = vbs[vbIndex];
        if (vb.positionAt < 0)
            return std::nullopt;
        const auto base = static_cast<std::uint32_t>(mesh.vertexCount());
        const auto numberAt = [&](std::size_t at, std::size_t which, bool half) {
            const float value = half ? mesh::halfToFloat(loadScalar<std::uint16_t>(vb.data, at + 2 * which))
                                     : loadScalar<float>(vb.data, at + 4 * which);
            return std::isfinite(value) ? value : 0.0f;
        };
        const auto byteAt = [&](std::size_t at) { return static_cast<float>(std::to_integer<std::uint8_t>(vb.data[at])); };
        for (std::uint32_t v = 0; v < vb.count; ++v) {
            const std::size_t at = std::size_t{v} * vb.stride;
            for (std::size_t axis = 0; axis < 3; ++axis)
                mesh.positions.push_back(numberAt(at + static_cast<std::size_t>(vb.positionAt), axis, vb.halfPositions));
            if (vb.normalAt >= 0) {
                for (std::size_t axis = 0; axis < 3; ++axis)
                    mesh.normals.push_back(byteAt(at + static_cast<std::size_t>(vb.normalAt) + axis) / 127.5f - 1.0f);
                hasNormals = true;
            } else {
                mesh.normals.insert(mesh.normals.end(), {0.0f, 0.0f, 0.0f});
            }
            if (vb.uvAt >= 0) {
                for (std::size_t k = 0; k < 2; ++k)
                    mesh.uvs.push_back(numberAt(at + static_cast<std::size_t>(vb.uvAt), k, vb.halfUvs));
                hasUvs = true;
            } else {
                mesh.uvs.insert(mesh.uvs.end(), {0.0f, 0.0f});
            }
            if (vb.slotsAt >= 0 && vb.weightsAt >= 0) {
                for (std::size_t k = 0; k < 4; ++k) {
                    mesh.boneSlots.push_back(std::to_integer<std::uint8_t>(vb.data[at + static_cast<std::size_t>(vb.slotsAt) + k]));
                    mesh.boneWeights.push_back(byteAt(at + static_cast<std::size_t>(vb.weightsAt) + k) / 255.0f);
                }
                hasSkin = true;
            } else {
                mesh.boneSlots.insert(mesh.boneSlots.end(), {0, 0, 0, 0});
                mesh.boneWeights.insert(mesh.boneWeights.end(), {0.0f, 0.0f, 0.0f, 0.0f});
            }
            const bool isKnown = isCar && vb.opennessAt >= 0;
            hasOpenness |= isKnown;
            mesh.openness.push_back(isKnown ? static_cast<std::uint8_t>(std::min(byteAt(at + static_cast<std::size_t>(vb.opennessAt)) * 255 / 106, 255.0f)) : 255);
        }
        baseVertex[vbIndex] = base;
        return base;
    };

    const bool hasRealGeometry = std::ranges::any_of(vbs, [](const VertexBuffer& vb) { return vb.count != 0 && !vb.isHull; });
    std::size_t skipped = drawing.leftOut;
    std::size_t shadows = 0;
    for (const Drawn& drawn : drawing.parts) {
        const std::vector<std::uint32_t>& indices = drawing.indexBuffers[drawn.indexBuffer];
        const VertexBuffer& vb = vbs[drawn.vertexBuffer];
        // Does it stay within its buffers?
        const bool isWhole = std::ranges::all_of(drawn.levels, [&](const Drawn::Level& level) {
            if (level.count == 0)
                return true;
            if (std::uint64_t{level.start} + level.count > indices.size())
                return false;
            const auto slice = std::span(indices).subspan(level.start, level.count);
            return std::uint64_t{drawn.firstCorner} + *std::ranges::max_element(slice) < vb.count;
        });
        const auto bufferStart = isWhole ? addVertexBuffer(drawn.vertexBuffer) : std::nullopt;
        if (!bufferStart) {
            ++skipped;
            continue;
        }
        const std::uint32_t base = *bufferStart + drawn.firstCorner;

        Mesh::Part part;
        part.shadow = hasRealGeometry && vb.isHull;
        part.group = part.shadow ? std::string("Shadow hulls") : std::format("Buffer {}", drawn.vertexBuffer + 1);
        for (const Drawn::Level& level : drawn.levels) {
            Mesh::Range range{static_cast<std::uint32_t>(mesh.indices.size()), 0};
            const auto slice = level.count ? std::span(indices).subspan(level.start, level.count) : std::span<const std::uint32_t>();
            const auto emit = [&](std::uint32_t a, std::uint32_t b, std::uint32_t c) {
                if (a == b || b == c || a == c)
                    return; // degenerate (strip stitching)
                mesh.indices.insert(mesh.indices.end(), {base + a, base + b, base + c});
            };
            // (Blur.exe FUN_006e5310 turns the number into the Direct3D primitive)
            if (drawn.primitive == scene::Geometry::kList) {
                for (std::size_t i = 0; i + 2 < slice.size(); i += 3)
                    emit(slice[i], slice[i + 1], slice[i + 2]);
            } else if (drawn.primitive == scene::Geometry::kStrip) {
                for (std::size_t i = 0; i + 2 < slice.size(); ++i) // strips alternate winding
                    i % 2 ? emit(slice[i], slice[i + 2], slice[i + 1]) : emit(slice[i], slice[i + 1], slice[i + 2]);
            }
            range.indexCount = static_cast<std::uint32_t>(mesh.indices.size()) - range.firstIndex;
            part.lods.push_back(range);
        }
        if (std::ranges::all_of(part.lods, [](const Mesh::Range& r) { return r.indexCount == 0; }))
            continue;
        shadows += part.shadow;
        const int row = hierarchy.find(drawn.group, drawn.element);
        const Element* const element = row >= 0 && !elements[static_cast<std::size_t>(row)].name.empty() ? &elements[static_cast<std::size_t>(row)] : nullptr;
        part.node = element ? row : -1;
        part.name = element ? element->name : std::format("Part {}", mesh.parts.size() + 1);
        part.material = std::format("Material {}", drawn.material);
        part.shader = drawn.effect;
        part.drawnWithin = drawn.within;
        part.textures = drawn.values.textures;
        part.constants = drawn.values.constants;
        part.bones = drawn.values.bones;
        readSurface(part);
        if (element && !element->isIdentity())
            placePart(mesh, part, *element);
        mesh.parts.push_back(std::move(part));
    }
    if (mesh.indices.empty())
        return fail(ErrorCode::InvalidFormat, "no drawable triangles found");
    if (!hasNormals)
        mesh.normals.clear();
    if (!hasUvs)
        mesh.uvs.clear();
    if (!hasOpenness)
        mesh.openness.clear();
    if (!hasSkin || std::ranges::none_of(mesh.parts, [](const Mesh::Part& p) { return !p.bones.empty(); })) {
        mesh.boneSlots.clear();
        mesh.boneWeights.clear();
    }
    mesh.textures = readTextures(s, d, arch);
    const auto textured = std::ranges::count_if(mesh.parts, [](const Mesh::Part& p) { return !p.textures.empty(); });
    if (drawing.valueSets)
        mesh.notes.push_back(std::format("{} material value set(s); {} part(s) with textures", drawing.valueSets, textured));
    if (textured && drawing.textures != mesh.textures.size()) { // (one that doesn't decode is kept empty, so they are as many)
        for (Mesh::Part& part : mesh.parts)
            for (Mesh::TextureSlot& slot : part.textures)
                slot.texture = -1;
        mesh.notes.push_back(std::format("{} of this model's {} textures were found, so none are shown on it", mesh.textures.size(), drawing.textures));
    }
    const std::size_t collisionParts = addCollision(d, elements, mesh);
    mesh.notes.push_back(std::format("{} vertex buffer(s), {} index buffer(s), {} part(s), {} detail level(s)",
                                     vertexBuffers, indexBuffers, mesh.parts.size(), mesh.lodCount()));
    if (!scene)
        mesh.notes.push_back(std::format("The game can't read this model ({}). What is shown was searched for in it: parts may be "
                                         "missing or wrong, and they have no materials",
                                         scene.error().message));
    if (mesh.emptyBuffers)
        mesh.notes.push_back(std::format("{} more buffer(s) with nothing in them: the game stops while loading this "
                                         "model",
                                         mesh.emptyBuffers));
    if (shadows)
        mesh.notes.push_back(std::format("{} shadow-hull part(s) (hidden until ticked in the parts list)", shadows));
    if (skipped)
        mesh.notes.push_back(std::format("{} part(s) not understood yet", skipped));
    if (collisionParts)
        mesh.notes.push_back(std::format("{} collision shape(s) (shown with \"Collision\")", collisionParts));
    if (!mesh.textures.empty()) {
        std::string list;
        for (const Mesh::Texture& t : mesh.textures)
            list += std::format("{}{} ({}x{} {})", list.empty() ? "" : ", ", t.name, t.image.width, t.image.height,
                                t.image.format);
        mesh.notes.push_back(std::format("{} texture(s) in the file: {}", mesh.textures.size(), list));
    }
    return mesh;
}

} // namespace viewer::games::blur
