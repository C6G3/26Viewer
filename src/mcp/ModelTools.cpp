// Models for AI assistants: described as text, written as .glb for Blender, and
// compared with the file whose place they are to take.

#include "ModelTools.hpp"

#include "Place.hpp"

#include "viewer/core/Export.hpp"
#include "viewer/core/FileTypes.hpp"
#include "viewer/core/Gltf.hpp"
#include "viewer/core/RandomAccessFile.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <format>
#include <functional>
#include <limits>
#include <map>
#include <set>
#include <vector>

namespace viewer::mcp {

namespace fs = std::filesystem;

namespace {

using Point = std::array<float, 3>;

/// Two decimals, and no "-0.00".
std::string metres(float value)
{
    const float rounded = std::round(value * 100.0f) / 100.0f;
    return std::format("{:.2f}", rounded == 0.0f ? 0.0f : rounded);
}

std::string placeText(const Point& p)
{
    return std::format("({}, {}, {})", metres(p[0]), metres(p[1]), metres(p[2]));
}

/// How far something reaches along x, y and z.
struct Box {
    Point low = filled(std::numeric_limits<float>::max());
    Point high = filled(std::numeric_limits<float>::lowest());

    static Point filled(float value) noexcept { return {value, value, value}; }
    bool empty() const noexcept { return low[0] > high[0]; }
    float size(std::size_t axis) const noexcept { return empty() ? 0.0f : high[axis] - low[axis]; }
    void add(const Point& p) noexcept
    {
        for (std::size_t axis = 0; axis < 3; ++axis) {
            low[axis] = std::min(low[axis], p[axis]);
            high[axis] = std::max(high[axis], p[axis]);
        }
    }
    void add(const Box& other) noexcept
    {
        if (!other.empty()) {
            add(other.low);
            add(other.high);
        }
    }
    std::string text() const
    {
        return empty() ? "nothing"
                       : std::format("x {}..{}, y {}..{}, z {}..{}", metres(low[0]), metres(high[0]), metres(low[1]),
                                     metres(high[1]), metres(low[2]), metres(high[2]));
    }
};

/// A place with x to the right, for games that have it to the left as well.
Point turned(const Mesh& mesh, float x, float y, float z) noexcept
{
    return {mesh.leftHanded ? x : -x, y, z};
}

Point placeOf(const Mesh& mesh, const Mesh::Node& node) noexcept
{
    return turned(mesh, node.transform[9], node.transform[10], node.transform[11]);
}

/// The part's most detailed level that is drawn (an empty range when none is).
Mesh::Range mostDetailed(const Mesh::Part& part) noexcept
{
    const auto drawn = std::ranges::find_if(part.lods, [](const Mesh::Range& r) { return r.indexCount > 0; });
    return drawn == part.lods.end() ? Mesh::Range{} : *drawn;
}

Box boxOf(const Mesh& mesh, const Mesh::Range& range)
{
    Box box;
    const std::size_t end = std::min(std::size_t{range.firstIndex} + range.indexCount, mesh.indices.size());
    for (std::size_t i = range.firstIndex; i < end; ++i)
        if (const std::size_t at = 3 * std::size_t{mesh.indices[i]}; at + 2 < mesh.positions.size())
            box.add(turned(mesh, mesh.positions[at], mesh.positions[at + 1], mesh.positions[at + 2]));
    return box;
}

/// The box the file itself gives a node, put where the node sits. Empty when there is none, or
/// when the node is turned by an angle that would make it larger.
Box reachOf(const Mesh& mesh, const Mesh::Node& node)
{
    const auto& t = node.transform;
    const bool straight = std::all_of(t.begin(), t.begin() + 9, [](float v) {
        return std::abs(v) < 0.001f || std::abs(std::abs(v) - 1.0f) < 0.001f;
    });
    Box box;
    if (!node.reach || !straight)
        return box;
    for (const std::size_t end : {std::size_t{0}, std::size_t{3}}) {
        const float x = (*node.reach)[end], y = (*node.reach)[end + 1], z = (*node.reach)[end + 2];
        box.add(turned(mesh, x * t[0] + y * t[3] + z * t[6] + t[9], x * t[1] + y * t[4] + z * t[7] + t[10],
                       x * t[2] + y * t[5] + z * t[8] + t[11]));
    }
    return box;
}

/// How far apart the sides of two boxes are, at most.
float difference(const Box& one, const Box& other) noexcept
{
    float most = 0;
    for (std::size_t axis = 0; axis < 3; ++axis)
        most = std::max({most, std::abs(one.low[axis] - other.low[axis]), std::abs(one.high[axis] - other.high[axis])});
    return most;
}

/// The name of the node a part hangs on, or its own.
const std::string& elementOf(const Mesh& mesh, const Mesh::Part& part)
{
    const bool hasNode = part.node >= 0 && static_cast<std::size_t>(part.node) < mesh.nodes.size();
    return hasNode ? mesh.nodes[static_cast<std::size_t>(part.node)].name : part.name;
}

std::pair<std::uint32_t, std::uint32_t> sizeOf(const Mesh::Texture& texture) noexcept
{
    const bool stored = !texture.stored.data.empty();
    return stored ? std::pair(texture.stored.width, texture.stored.height)
                  : std::pair(texture.image.width, texture.image.height);
}

std::string_view formatOf(const Mesh::Texture& texture) noexcept
{
    return texture.stored.data.empty() ? std::string_view(texture.image.format)
                                       : image::pixelFormatName(texture.stored.format);
}

std::string joined(const std::vector<std::string>& names, std::size_t most = 30)
{
    std::string out;
    for (std::size_t i = 0; i < names.size() && i < most; ++i)
        out += (i ? ", " : "") + names[i];
    return names.size() > most ? std::format("{} and {} more", out, names.size() - most) : out;
}

// ---- comparing ----------------------------------------------------------------------------

/// What a comparison looks at.
struct Summary {
    std::map<std::string, Point> elements;    ///< Every node, and where it sits.
    std::map<std::string, Box> drawn;         ///< The elements with something to draw.
    std::map<std::string, Box> shapes;        ///< The elements with collision shapes.
    std::map<std::string, Box> carried;       ///< What is drawn on each of those and below it in the tree.
    std::map<std::string, Box> filled;        ///< All that is on an element: drawn at any distance, and its shapes.
    std::map<std::string, Box> reach;         ///< The box the file itself gives an element.
    std::map<std::string, float> furthest;    ///< From how far away an element is drawn at most.
    struct Nearby {
        std::string element;
        float within = 0;
        Box box;
    };
    std::vector<Nearby> nearby;               ///< The parts that are drawn only from nearby.
    std::set<std::string> holding;            ///< The elements with something on them or below them.
    std::set<std::string> effects;            ///< What its parts are drawn with.
    std::vector<std::size_t> triangles;       ///< At each detail level.
    std::vector<std::string> oddTextures;     ///< Whose sides aren't powers of two.
    std::size_t parts = 0, shapeCount = 0;
    std::uint32_t largestTexture = 0;         ///< Its longer side.
    Box body, shadow;

    explicit Summary(const Mesh& mesh)
    {
        for (const Mesh::Node& node : mesh.nodes) {
            elements.emplace(node.name, placeOf(mesh, node));
            if (const Box box = reachOf(mesh, node); !box.empty())
                reach.emplace(node.name, box);
        }
        for (const Mesh::Part& part : mesh.parts) {
            const Box box = boxOf(mesh, mostDetailed(part));
            if (box.empty())
                continue;
            if (part.shadow) {
                shadow.add(box);
            } else if (part.collision) {
                shapes[elementOf(mesh, part)].add(box);
                ++shapeCount;
            } else {
                const std::string& element = elementOf(mesh, part);
                drawn[element].add(box);
                float& most = furthest[element];
                most = std::max(most, part.drawnWithin.value_or(std::numeric_limits<float>::max()));
                if (part.drawnWithin)
                    nearby.push_back({element, *part.drawnWithin, box});
                if (const std::string& effect = part.shader.empty() ? part.material : part.shader; !effect.empty())
                    effects.insert(effect);
                body.add(box);
                ++parts;
            }
        }
        for (const Mesh::Part& part : mesh.parts) {
            if (part.shadow || boxOf(mesh, mostDetailed(part)).empty())
                continue;
            for (const Mesh::Range& range : part.lods)
                filled[elementOf(mesh, part)].add(boxOf(mesh, range));
            for (int at = part.node; at >= 0 && static_cast<std::size_t>(at) < mesh.nodes.size();
                 at = mesh.nodes[static_cast<std::size_t>(at)].parent)
                if (!holding.insert(mesh.nodes[static_cast<std::size_t>(at)].name).second)
                    break; // (the ones above are in it already)
        }
        // What moves with a shape: its element's own parts, and those of the elements below it that
        // have no shape themselves (a door's window, a wheel's tyre).
        for (const Mesh::Part& part : mesh.parts) {
            const Box box = part.shadow || part.collision ? Box{} : boxOf(mesh, mostDetailed(part));
            if (box.empty())
                continue;
            std::size_t steps = 0; // (a damaged file's parents could go round in circles)
            for (int at = part.node; at >= 0 && static_cast<std::size_t>(at) < mesh.nodes.size()
                                     && steps < mesh.nodes.size(); ++steps) {
                const Mesh::Node& node = mesh.nodes[static_cast<std::size_t>(at)];
                if (shapes.contains(node.name)) {
                    carried[node.name].add(box);
                    break;
                }
                at = node.parent;
            }
        }
        for (std::size_t level = 0; level < mesh.lodCount(); ++level)
            triangles.push_back(mesh.triangleCount(level));
        for (const Mesh::Texture& texture : mesh.textures) {
            const auto [width, height] = sizeOf(texture);
            largestTexture = std::max({largestTexture, width, height});
            if (!std::has_single_bit(width) || !std::has_single_bit(height))
                oddTextures.push_back(std::format("{} ({}x{})", texture.name, width, height));
        }
    }
};

/// The names in `has` that `other` lacks.
template <typename Names>
std::vector<std::string> missingFrom(const Names& other, const Names& has)
{
    std::vector<std::string> out;
    for (const auto& entry : has) {
        if constexpr (requires { entry.first; }) {
            if (!other.contains(entry.first))
                out.push_back(entry.first);
        } else if (!other.contains(entry)) {
            out.push_back(entry);
        }
    }
    return out;
}

/// Tells of the sides where `madeShape` fits `madeBody` worse than the original's
/// shape fitted its body (e.g. "back 0.31 m short"), or empty. A shape that only
/// has to stay `inside` may be anywhere in the body.
std::string misfit(const Box& madeShape, const Box& madeBody, const Box& shape, const Box& body, bool inside = false)
{
    constexpr float kMost = 0.12f; // (stock shapes themselves are a few centimetres off)
    if (madeShape.empty() || madeBody.empty() || shape.empty() || body.empty())
        return {};
    static constexpr std::array<std::array<std::string_view, 2>, 3> kSides{
        {{"left", "right"}, {"bottom", "top"}, {"back", "front"}}};
    std::string out;
    const auto look = [&](std::string_view side, float beyondNow, float beyondThen) {
        const float change = inside ? std::max(beyondNow, 0.0f) - std::max(beyondThen, 0.0f) : beyondNow - beyondThen;
        if (std::abs(change) > kMost)
            out += std::format("{}{} {} m {}", out.empty() ? "" : ", ", side, metres(std::abs(change)),
                               change < 0 ? "short" : "too far");
    };
    for (std::size_t axis = 0; axis < 3; ++axis) {
        look(kSides[axis][0], madeBody.low[axis] - madeShape.low[axis], body.low[axis] - shape.low[axis]);
        look(kSides[axis][1], madeShape.high[axis] - madeBody.high[axis], shape.high[axis] - body.high[axis]);
    }
    return out;
}

class Comparison {
public:
    Comparison(const ModelFile& made, const ModelFile& original)
        : m_madeFile(made), m_originalFile(original), m_made(made.mesh), m_original(original.mesh)
    {
    }

    std::string report()
    {
        lookAtBuffers();
        lookAtElements();
        lookAtReach();
        lookAtDistances();
        lookAtTriangles();
        lookAtTextures();
        lookAtSize();
        lookAtShapes();
        std::string out = table();
        const auto list = [&](std::string_view title, const std::vector<std::string>& lines) {
            if (lines.empty())
                return;
            out += std::format("\n{}\n", title);
            for (const std::string& line : lines)
                out += std::format("  - {}\n", line);
        };
        list("Problems (put these right first):", m_problems);
        list("Worth a look (fine when it is on purpose):", m_notes);
        out += std::format("\nResult: {}{}.\n",
                           m_problems.empty() ? "no problems found" : std::format("{} problem(s)", m_problems.size()),
                           m_notes.empty() ? "" : std::format(", {} thing(s) worth a look", m_notes.size()));
        return out;
    }

private:
    std::string table() const
    {
        std::string out;
        const auto row = [&](std::string_view what, const auto& made, const auto& original) {
            out += std::format("{:<22}{:<14}{}\n", what, made, original);
        };
        row("", "new", "original");
        row("File size", formatSize(m_madeFile.bytes), formatSize(m_originalFile.bytes));
        row("Elements", m_made.elements.size(), m_original.elements.size());
        row("Drawn parts", m_made.parts, m_original.parts);
        row("Vertices", m_madeFile.mesh.vertexCount(), m_originalFile.mesh.vertexCount());
        for (std::size_t level = 0; level < std::max(m_made.triangles.size(), m_original.triangles.size()); ++level)
            row(std::format("Triangles, level {}", level), trianglesAt(m_made, level), trianglesAt(m_original, level));
        row("Textures", m_madeFile.mesh.textures.size(), m_originalFile.mesh.textures.size());
        row("Largest texture", m_made.largestTexture, m_original.largestTexture);
        row("Collision shapes", m_made.shapeCount, m_original.shapeCount);
        static constexpr std::array<std::string_view, 3> kSizes{"Width", "Height", "Length"};
        for (std::size_t axis = 0; axis < 3; ++axis)
            row(kSizes[axis], metres(m_made.body.size(axis)), metres(m_original.body.size(axis)));
        return out;
    }

    static std::size_t trianglesAt(const Summary& summary, std::size_t level) noexcept
    {
        return level < summary.triangles.size() ? summary.triangles[level] : 0;
    }

    template <typename... Args>
    void problem(std::format_string<Args...> text, Args&&... args)
    {
        m_problems.push_back(std::format(text, std::forward<Args>(args)...));
    }
    template <typename... Args>
    void note(std::format_string<Args...> text, Args&&... args)
    {
        m_notes.push_back(std::format(text, std::forward<Args>(args)...));
    }

    /// What the game can't even load.
    void lookAtBuffers()
    {
        if (const std::size_t empty = m_madeFile.mesh.emptyBuffers; empty > m_originalFile.mesh.emptyBuffers)
            problem("{} vertex or index buffer(s) in it have nothing in them: the game can't make one of size zero "
                    "and stops as soon as the model is to be shown",
                    empty);
    }

    void lookAtElements()
    {
        if (const auto gone = missingFrom(m_made.elements, m_original.elements); !gone.empty())
            problem("elements that are gone: {}. The game looks for them by name.", joined(gone));
        if (const auto added = missingFrom(m_original.elements, m_made.elements); !added.empty())
            note("elements the original doesn't have: {}", joined(added));
        std::vector<std::string> moved, points;
        for (const auto& [name, place] : m_original.elements) {
            const auto now = m_made.elements.find(name);
            if (now == m_made.elements.end())
                continue;
            float distance = 0;
            for (std::size_t axis = 0; axis < 3; ++axis)
                distance = std::max(distance, std::abs(now->second[axis] - place[axis]));
            if (distance <= 0.002f)
                continue;
            if (m_made.holding.contains(name) || m_original.holding.contains(name))
                moved.push_back(std::format("{} {} -> {}", name, placeText(place), placeText(now->second)));
            else
                points.push_back(name);
        }
        if (!moved.empty())
            note("elements that sit somewhere else: {}. Values in the game's data may have to follow (e.g. where the "
                 "wheels are).",
                 joined(moved, 12));
        if (!points.empty())
            note("{} element(s) with nothing on them sit somewhere else: {}. Right for the points a panel bends at, "
                 "when the panel has a new shape.",
                 points.size(), joined(points, 6));
        if (const auto emptied = missingFrom(m_made.drawn, m_original.drawn); !emptied.empty())
            note("nothing is drawn on these any more: {}", joined(emptied));
        if (const auto filled = missingFrom(m_original.drawn, m_made.drawn); !filled.empty())
            note("something is drawn on these now, unlike before: {}", joined(filled));
        if (const auto effects = missingFrom(m_original.effects, m_made.effects); !effects.empty())
            note("effects the original doesn't use: {}", joined(effects));
        if (m_made.parts > m_original.parts + m_original.parts / 2)
            note("{} drawn parts instead of {}: each one costs time to draw, so join those with the same material",
                 m_made.parts, m_original.parts);
    }

    /// The boxes the file gives its elements have to go with what is on them.
    void lookAtReach()
    {
        constexpr float kMost = 0.05f; // (the game's own files are a few centimetres off here and there)
        std::vector<std::string> wrong;
        for (const auto& [name, box] : m_made.reach) {
            const auto now = m_made.filled.find(name), then = m_original.filled.find(name);
            const auto was = m_original.reach.find(name);
            if (then == m_original.filled.end() || was == m_original.reach.end()
                || difference(was->second, then->second) > kMost)
                continue;
            if (now == m_made.filled.end()) {
                if (difference(box, was->second) < 0.002f)
                    wrong.push_back(name + " (nothing is on it any more)");
            } else if (const float off = difference(box, now->second); off > kMost) {
                wrong.push_back(std::format("{} {} m", name, metres(off)));
            }
        }
        if (!wrong.empty())
            note("the file has a box around each element, and {} of them don't fit what is there now: {}. Games "
                 "leave out what can't be seen by boxes like these, so a part can vanish while it is in view.",
                 wrong.size(), joined(wrong, 12));
    }

    /// A new or changed part mustn't vanish while the original's parts in that place are still drawn.
    void lookAtDistances()
    {
        std::vector<std::string> wrong;
        for (const Summary::Nearby& part : m_made.nearby) {
            const bool known = std::ranges::any_of(m_original.nearby, [&](const Summary::Nearby& other) {
                return other.element == part.element && difference(other.box, part.box) < 0.02f;
            });
            const auto then = m_original.furthest.find(part.element);
            if (!known && then != m_original.furthest.end() && then->second > part.within)
                wrong.push_back(std::format("{} ({}) within {:g} m", part.element, part.box.text(), part.within));
        }
        if (!wrong.empty())
            note("{} new or changed part(s) are drawn only when the camera is near, though the original shows its "
                 "parts there from further away: {}. Right for an engine or what is under the car, wrong for what "
                 "is seen from outside.",
                 wrong.size(), joined(wrong, 8));
    }

    void lookAtTriangles()
    {
        if (m_made.triangles.size() != m_original.triangles.size())
            problem("{} detail level(s) instead of {}", m_made.triangles.size(), m_original.triangles.size());
        for (std::size_t level = 0; level < std::min(m_made.triangles.size(), m_original.triangles.size()); ++level) {
            const std::size_t now = m_made.triangles[level], then = m_original.triangles[level];
            if (2 * now > 3 * then)
                note("level {} has {} triangles, {:.1f} times as many as the original", level, now,
                     static_cast<double>(now) / static_cast<double>(std::max<std::size_t>(then, 1)));
            if (level > 0 && now > 0 && 10 * now > 9 * m_made.triangles[level - 1]
                && 10 * then <= 9 * m_original.triangles[level - 1])
                note("level {} is hardly simpler than level {}: the lower levels are for cars further away, and there "
                     "are many of those",
                     level, level - 1);
        }
        const auto broken = [](const std::vector<float>& values) {
            return std::ranges::any_of(values, [](float v) { return !std::isfinite(v); });
        };
        if (broken(m_madeFile.mesh.positions) || broken(m_madeFile.mesh.normals) || broken(m_madeFile.mesh.uvs))
            problem("some of its vertices have places, normals or texture coordinates that aren't numbers");
    }

    void lookAtTextures()
    {
        if (!m_made.oddTextures.empty())
            problem("textures whose sides aren't powers of two (256, 512, 1024…): {}", joined(m_made.oddTextures));
        if (m_made.largestTexture > m_original.largestTexture)
            note("its largest texture is {} pixels wide or high; the original has none above {}", m_made.largestTexture,
                 m_original.largestTexture);
    }

    void lookAtSize()
    {
        if (m_made.body.empty()) {
            problem("nothing in it is drawn");
            return;
        }
        static constexpr std::array<std::string_view, 3> kSizes{"wide", "high", "long"};
        for (std::size_t axis = 0; axis < 3; ++axis) {
            const float now = m_made.body.size(axis), then = m_original.body.size(axis);
            if (then <= 0)
                continue;
            const float ratio = now / then;
            if (ratio > 1.5f || ratio < 0.67f)
                problem("it is {} m {} instead of {}: the scale is wrong, or it lies on its side", metres(now),
                        kSizes[axis], metres(then));
            else if (ratio > 1.05f || ratio < 0.95f)
                note("it is {} m {}, the original {}", metres(now), kSizes[axis], metres(then));
        }
    }

    void lookAtShapes()
    {
        if (const auto gone = missingFrom(m_made.shapes, m_original.shapes); !gone.empty())
            problem("elements without the collision shape they had: {}", joined(gone));
        if (m_made.shadow.empty() && !m_original.shadow.empty())
            problem("the shadow hull is gone: the car would have no shadow");
        for (const auto& [name, shape] : m_original.shapes) {
            const auto now = m_made.shapes.find(name);
            if (now == m_made.shapes.end())
                continue;
            // A moving part's shape goes with what is drawn on it, one round the whole car with the
            // whole body. Any other (of a number plate that isn't there) only has to stay inside.
            const auto carriedNow = m_made.carried.find(name), carriedThen = m_original.carried.find(name);
            const bool own = carriedNow != m_made.carried.end() && carriedThen != m_original.carried.end();
            const bool whole = 2 * shape.size(2) > m_original.body.size(2);
            const std::string sides = own ? misfit(now->second, carriedNow->second, shape, carriedThen->second)
                                          : misfit(now->second, m_made.body, shape, m_original.body, !whole);
            if (!sides.empty())
                note("the collision shape of {} doesn't fit {} as the original's did: {}", name,
                     own ? "what is drawn there" : "the body", sides);
        }
        if (!m_made.shadow.empty() && !m_original.shadow.empty())
            if (const auto sides = misfit(m_made.shadow, m_made.body, m_original.shadow, m_original.body); !sides.empty())
                note("the shadow hull doesn't fit the body as the original's did: {}", sides);
    }

    const ModelFile& m_madeFile;
    const ModelFile& m_originalFile;
    Summary m_made, m_original;
    std::vector<std::string> m_problems, m_notes;
};

} // namespace

std::string describeModel(const Mesh& mesh, std::string_view where)
{
    std::string out = std::format("{}: {} vertices, {} part(s), {} texture(s) stored in it\n", where, mesh.vertexCount(),
                                  mesh.parts.size(), mesh.textures.size());
    Box all;
    for (const Mesh::Part& part : mesh.parts)
        if (!mesh.isHelper(part))
            all.add(boxOf(mesh, mostDetailed(part)));
    out += std::format("Places are x to the right, y up, z forward.\nSize: {} wide, {} high, {} long ({})\n",
                       metres(all.size(0)), metres(all.size(1)), metres(all.size(2)), all.text());
    for (std::size_t level = 0; level < mesh.lodCount(); ++level)
        out += std::format("{}{}", level == 0 ? "Triangles at each detail level: " : ", ", mesh.triangleCount(level));
    out += "\n";
    if (!mesh.textures.empty()) {
        std::vector<std::string> names;
        for (const Mesh::Texture& texture : mesh.textures) {
            const auto [width, height] = sizeOf(texture);
            names.push_back(std::format("{} {}x{} {}", texture.name, width, height, formatOf(texture)));
        }
        out += std::format("Textures: {}\n", joined(names, 60));
    }

    if (!mesh.nodes.empty()) {
        out += "\nElements (hierarchy, and where each one sits unless that is the origin):\n";
        const std::function<void(int, int)> walk = [&](int parent, int depth) {
            for (std::size_t i = 0; i < mesh.nodes.size(); ++i) {
                const Mesh::Node& node = mesh.nodes[i];
                if (node.parent != parent || static_cast<int>(i) == parent)
                    continue;
                const Point place = placeOf(mesh, node);
                const bool atOrigin = std::ranges::all_of(place, [](float v) { return std::abs(v) < 0.0005f; });
                out += std::format("{}{}{}\n", std::string(2 + 2 * static_cast<std::size_t>(depth), ' '), node.name,
                                   atOrigin ? "" : " " + placeText(place));
                if (depth < 12)
                    walk(static_cast<int>(i), depth + 1);
            }
        };
        walk(-1, 0);
    }

    out += "\nParts (element — effect — triangles at the most detailed level — where it is — textures):\n";
    for (const Mesh::Part& part : mesh.parts) {
        const Mesh::Range range = mostDetailed(part);
        std::string textures;
        for (const Mesh::TextureSlot& slot : part.textures) {
            const bool inFile = slot.texture >= 0 && static_cast<std::size_t>(slot.texture) < mesh.textures.size();
            textures += std::format("{}{}={}", textures.empty() ? "" : ", ", slot.name,
                                    inFile ? mesh.textures[static_cast<std::size_t>(slot.texture)].name
                                           : std::string("(not in the file)"));
        }
        const std::string within = part.drawnWithin ? std::format(" — drawn within {:g} m", *part.drawnWithin) : "";
        // Which of the vehicle's colours paints it stands behind the material's name: "… [SECONDARY]".
        const std::size_t paint = part.material.find(" [");
        const std::string effect = (part.shader.empty() ? part.material : part.shader)
                                   + (part.shader.empty() || paint == std::string::npos ? "" : part.material.substr(paint));
        out += std::format("  {} — {} — {}{} — {}{}{}{}\n", part.name, effect,
                           range.indexCount / 3, part.shadow ? " (shadow hull)" : part.collision ? " (collision)" : "",
                           boxOf(mesh, range).text(), within, textures.empty() ? "" : " — ", textures);
    }
    return out;
}

Result<std::string> exportModel(const Mesh& mesh, const fs::path& folder, const std::string& name, bool everything)
{
    const auto glb = mesh::toGlb(mesh, {.everything = everything});
    if (!glb)
        return std::unexpected(glb.error());
    const fs::path file = folder / pathOf(name + ".glb");
    if (auto ok = writeFile(file, *glb); !ok)
        return std::unexpected(ok.error());
    std::string out = std::format("wrote {} ({}, {} triangles at the most detailed level{})\n", utf8(file),
                                  formatSize(glb->size()), mesh.triangleCount(),
                                  everything ? "; also the lower levels, shadow hull and collision shapes it has" : "");

    const fs::path pictures = folder / pathOf(name + "_textures");
    std::size_t written = 0;
    std::vector<DictionaryTexture> known; // (some have the same name)
    for (const Mesh::Texture& texture : mesh.textures)
        known.push_back({.name = texture.name});
    const auto names = exporting::fileNames(known);
    for (std::size_t i = 0; i < mesh.textures.size(); ++i) {
        const Mesh::Texture& texture = mesh.textures[i];
        const auto image = mesh::textureImage(texture);
        const auto png = image ? image::encodePng(*image) : Result<ByteBuffer>(std::unexpected(image.error()));
        const auto ok = png ? writeFile(pictures / pathOf(names[i] + ".png"), *png)
                            : Result<void>(std::unexpected(png.error()));
        if (ok)
            ++written;
        else
            out += std::format("note: texture {}: {}\n", texture.name, ok.error().message);
    }
    if (written > 0)
        out += std::format("wrote {} texture(s) as .png into {}\n", written, utf8(pictures));
    for (const std::string& line : mesh.notes)
        out += std::format("note: {}\n", line);
    if (!mesh.boneWeights.empty())
        out += "note: bone weights aren't written; the model is in its rest pose\n";
    out += "In Blender (bpy.ops.import_scene.gltf) it faces -Y with Z up. Each object is one of the model's nodes with "
           "its pivot; materials are named after the game's effects, with the effect, texture slots and settings as "
           "custom properties.\n";
    return out;
}

std::string compareModels(const ModelFile& made, const ModelFile& original)
{
    return Comparison(made, original).report();
}

} // namespace viewer::mcp
