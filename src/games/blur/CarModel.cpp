// Making another car of the model of one of the game's. What is where in a .model file: docs/formats/blur.md; how the scene is
// kept: SceneStream.hpp. A new part is drawn like one the car has: with its effect, its kind of corners and its place in
// the order of drawing.

#include "CarModel.hpp"

#include "ChunkFile.hpp"

#include "viewer/core/Compression.hpp"
#include "viewer/core/FileTypes.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <format>
#include <set>
#include <tuple>

namespace viewer::games::blur {

namespace {

constexpr std::size_t kElementRow = 104, kGroupRow = 100, kHeaderSize = 40;
constexpr std::size_t kMostCorners = 65'000;     ///< Of one part: its triangles count them with 16 bits.
constexpr float kFarthest = 8.507059173023462e37f; ///< "Any distance", as the game writes it.
constexpr float kNoBox = 1e30f;                  ///< A box with numbers this large is none.
constexpr float kSmall = 0.05f;                  ///< Metres: the box of a part that draws nothing.
constexpr std::uint32_t kSeeThroughBucket = 3;   ///< Of the order of drawing.
constexpr std::string_view kNumbers = "g_vMtlParameters", kPicture = "g_MeshTexture";

constexpr std::array<std::string_view, 35> kKinds{
    "wheel", "wheellod", "tyre", "alloyrim", "alloy", "alloyblur", "brakedisc", "brakecaliper", "bonnet", "boot", "door",
    "wing", "bumper", "mirror", "exhaust", "licenseplate", "steeringwheel", "handbrake", "gearstick", "paddleshift",
    "signalstalk", "window", "windowinterior", "wiper", "headlight", "rearlight", "foglight", "brakelight",
    "reverselight", "runninglight", "signallight", "rearandbrakelight", "headlightcover", "foglightcover",
    "rearlightcover"};
constexpr std::size_t kKindsAtWheels = 8; ///< The first ones.
constexpr std::array<std::string_view, 16> kPlaces{"", "left", "right", "centre", "front", "frontleft", "frontright", "back",
                                                   "backleft", "backright", "top", "topleft", "topright", "bottom",
                                                   "bottomleft", "bottomright"};

std::uint16_t toHalf(float value) noexcept
{
    const auto bits = std::bit_cast<std::uint32_t>(value);
    const std::uint32_t sign = bits >> 16 & 0x8000;
    const float size = std::abs(value);
    if (!(size > 0))
        return static_cast<std::uint16_t>(sign);
    int exponent = 0;
    const float share = std::frexp(size, &exponent); // size = share * 2^exponent, share from 0.5
    if (exponent > 16)
        return static_cast<std::uint16_t>(sign | 0x7BFF); // the largest there is
    if (exponent < -13) // so small that it has fewer digits
        return static_cast<std::uint16_t>(sign | static_cast<std::uint32_t>(std::lround(size * 16777216.0f)));
    const auto digits = static_cast<std::uint32_t>(std::lround((share * 2 - 1) * 1024));
    return static_cast<std::uint16_t>(sign | ((static_cast<std::uint32_t>(exponent + 14) << 10) + digits));
}

/// p * R + t.
Point turned(const Point& p, std::span<const float, 9> r) noexcept
{
    Point out{};
    for (std::size_t axis = 0; axis < 3; ++axis)
        out[axis] = p[0] * r[axis] + p[1] * r[3 + axis] + p[2] * r[6 + axis];
    return out;
}
Point turnedBack(const Point& p, std::span<const float, 9> r) noexcept
{
    Point out{};
    for (std::size_t axis = 0; axis < 3; ++axis)
        out[axis] = p[0] * r[3 * axis] + p[1] * r[3 * axis + 1] + p[2] * r[3 * axis + 2];
    return out;
}
Point sum(const Point& a, const Point& b) noexcept { return {a[0] + b[0], a[1] + b[1], a[2] + b[2]}; }
Point difference(const Point& a, const Point& b) noexcept { return {a[0] - b[0], a[1] - b[1], a[2] - b[2]}; }

template <typename T, std::size_t N>
std::array<T, N> loadArray(ByteSpan data, std::size_t at) noexcept
{
    std::array<T, N> out;
    for (std::size_t i = 0; i < N; ++i)
        out[i] = loadScalar<T>(data, at + i * sizeof(T));
    return out;
}
template <typename T, std::size_t N>
void storeArray(std::span<std::byte> data, std::size_t at, const std::array<T, N>& values) noexcept
{
    for (std::size_t i = 0; i < N; ++i)
        storeScalar(data, at + i * sizeof(T), values[i]);
}

Box boxAt(ByteSpan data, std::size_t at) noexcept
{
    Box box;
    box.low = loadArray<float, 3>(data, at);
    box.high = loadArray<float, 3>(data, at + 12);
    return box;
}
void storeBox(std::span<std::byte> data, std::size_t at, const Box& box) noexcept
{
    storeArray(data, at, box.low);
    storeArray(data, at + 12, box.high);
}
bool isBox(const Box& box) noexcept
{
    return !box.empty() && std::ranges::all_of(box.low, [](float v) { return std::abs(v) < kNoBox; })
           && std::ranges::all_of(box.high, [](float v) { return std::abs(v) < kNoBox; });
}
void include(Box& box, const Box& other) noexcept
{
    box.include(other.low);
    box.include(other.high);
}

/// The names of the chunks on the way down to the first one called `name`, or nothing.
bool wayTo(const Chunk& from, std::string_view name, std::vector<std::string>& way)
{
    for (const Chunk& child : from.children) {
        way.push_back(child.name);
        if (child.name == name || wayTo(child, name, way))
            return true;
        way.pop_back();
    }
    return false;
}

/// The chunks from the outermost one down to root / names[0] / names[1]..., or nothing.
std::vector<const Chunk*> pathTo(const Chunk& root, std::span<const std::string> names)
{
    std::vector<const Chunk*> path{&root};
    for (const std::string& name : names) {
        path.push_back(path.back()->child(name));
        if (!path.back())
            return {};
    }
    return path;
}

ByteBuffer payloadOf(ByteSpan file, const Chunk& chunk)
{
    const ByteSpan payload = file.subspan(chunk.payloadOffset(), chunk.payloadSize());
    return {payload.begin(), payload.end()};
}

/// The file with other contents for one of its chunks. The sizes around it change by the difference: the game's own tools write
/// that of the outermost one 4 bytes too small, and so it stays.
Result<void> replacePayload(ByteBuffer& file, const std::vector<std::string>& names, ByteSpan payload)
{
    const auto root = parseChunkFile(file);
    const std::vector<const Chunk*> path = root ? pathTo(*root, names) : std::vector<const Chunk*>();
    if (path.empty())
        return fail(ErrorCode::InvalidFormat, "the model has no {}", names.back());
    const Chunk& target = *path.back();
    const auto more = static_cast<std::uint32_t>(payload.size() - target.payloadSize());
    for (const Chunk* chunk : path) {
        const std::size_t at = chunk->payloadOffset() - 8;
        storeScalar(file, at, loadScalar<std::uint32_t>(file, at) + more);
    }
    const auto begin = file.begin() + static_cast<std::ptrdiff_t>(target.payloadOffset());
    const auto place = file.erase(begin, begin + static_cast<std::ptrdiff_t>(target.payloadSize()));
    file.insert(place, payload.begin(), payload.end());
    return {};
}

std::size_t sizeOf(std::uint32_t type) noexcept
{
    switch (type) {
    case scene::VertexElement::kFloat3: return 12;
    case scene::VertexElement::kFloat4: return 16;
    case scene::VertexElement::kHalf4: return 8;
    default: return 4;
    }
}

const scene::VertexElement* positionOf(const scene::VertexBuffer& buffer, std::size_t& offset) noexcept
{
    for (std::size_t i = 0; i < buffer.elements.size() && i < buffer.offsets.size(); ++i)
        if (buffer.elements[i].usage == scene::VertexElement::kPosition) {
            offset = buffer.offsets[i];
            return offset + sizeOf(buffer.elements[i].type) <= buffer.stride ? &buffer.elements[i] : nullptr;
        }
    return nullptr;
}

/// A shadow has places and nothing else.
bool isShadow(const scene::VertexBuffer& buffer) noexcept
{
    return buffer.elements.size() == 1 && buffer.elements.front().usage == scene::VertexElement::kPosition;
}

/// How many corners a part uses, from its first one on.
std::uint32_t spanOf(const scene::Geometry& part) noexcept
{
    std::uint32_t span = 0;
    for (const scene::Range& range : part.ranges)
        if (range.count)
            span = std::max(span, range.least + range.corners);
    return span;
}

/// Which of the buckets a part is drawn in.
std::size_t bucketOf(const scene::RenderList& list, std::size_t part) noexcept
{
    const std::vector<scene::Bucket>& buckets = list.buckets.items;
    for (std::size_t i = 0; i < buckets.size(); ++i)
        if (buckets[i].first <= part && part < std::size_t{buckets[i].first} + buckets[i].count)
            return i;
    return 0;
}

/// Whether the corners in two buffers are laid out alike.
bool isLike(const scene::VertexBuffer& a, const scene::VertexBuffer& b) noexcept
{
    return a.stride == b.stride && a.offsets == b.offsets && std::ranges::equal(a.elements, b.elements, [](const auto& x, const auto& y) {
               return x.type == y.type && x.usage == y.usage && x.index == y.index;
           });
}

/// One corner the way a buffer has them.
void encode(const CarModel::Corner& corner, const scene::VertexBuffer& buffer, std::span<std::byte> row) noexcept
{
    constexpr std::array<std::uint8_t, 4> kStays{127, 127, 127, 0}; // it doesn't give way in a crash
    for (std::size_t i = 0; i < buffer.elements.size() && i < buffer.offsets.size(); ++i) {
        const scene::VertexElement& element = buffer.elements[i];
        const std::size_t at = buffer.offsets[i];
        if (at + sizeOf(element.type) > row.size())
            continue;
        std::array<float, 4> values{};
        std::array<std::uint8_t, 4> bytes{};
        if (element.usage == scene::VertexElement::kPosition) {
            std::ranges::copy(corner.position, values.begin());
        } else if (element.usage == scene::VertexElement::kNormal) {
            std::ranges::copy(corner.normal, values.begin());
            for (std::size_t axis = 0; axis < 3; ++axis)
                bytes[axis] = static_cast<std::uint8_t>(std::clamp(std::lround((corner.normal[axis] + 1) * 127.5f), 0l, 255l));
        } else if (element.usage == scene::VertexElement::kTexture && element.index < 2) {
            values = {corner.uv[0], corner.uv[1], 0, 0};
        } else if (element.usage == scene::VertexElement::kTexture && element.index < 4) {
            bytes = kStays;
        } else if (element.usage == scene::VertexElement::kColour || element.usage == scene::VertexElement::kColour + 1) {
            bytes = corner.light;
        }
        switch (element.type) {
        case scene::VertexElement::kFloat3: storeArray(row, at, std::array{values[0], values[1], values[2]}); break;
        case scene::VertexElement::kFloat4: storeArray(row, at, values); break;
        case scene::VertexElement::kHalf2: storeArray(row, at, std::array{toHalf(values[0]), toHalf(values[1])}); break;
        case scene::VertexElement::kHalf4:
            storeArray(row, at, std::array{toHalf(values[0]), toHalf(values[1]), toHalf(values[2]), toHalf(values[3])});
            break;
        default: storeArray(row, at, bytes); break;
        }
    }
}

/// A convex shape in the stream of what collides, with where its corners are.
struct Hull {
    std::uint32_t tag = 0; ///< Of the element it belongs to.
    std::size_t corners = 0, count = 0;
    std::array<float, 9> turn{}, bodyTurn{};
    Point place{}, bodyPlace{};

    [[nodiscard]] Point inCar(const Point& p) const noexcept { return sum(turned(sum(turned(p, turn), place), bodyTurn), bodyPlace); }
    [[nodiscard]] Point fromCar(const Point& p) const noexcept
    {
        return turnedBack(difference(turnedBack(difference(p, bodyPlace), bodyTurn), place), turn);
    }
};

/// A thing in that stream: where its mark and its place are.
struct Body {
    std::uint32_t tag = 0;
    std::size_t place = 0;
};

/// Goes through what collides. The same as in Physics.cpp, which gives triangles to look at; here it is about the places in the file.
class ShapeReader {
public:
    explicit ShapeReader(ByteSpan data) : m_data(data) {}

    Result<void> read()
    {
        constexpr std::uint32_t kEnd = 0x0FFFFFFF;
        if (m_data.size() < 12 || std::memcmp(m_data.data(), "Head", 4) != 0)
            return fail(ErrorCode::InvalidFormat, "the model's collision data is of an unknown kind");
        m_at = 4;
        m_version = word();
        while (m_good) {
            const std::uint32_t type = word();
            if (type == kEnd || !m_good)
                break;
            const std::size_t first = hulls.size();
            const Base base = shape(type, 0);
            const std::size_t placeAt = m_at;
            const Point position = floats<3>();
            const auto rotation = floats<9>();
            skip(36);
            bodies.push_back({base.tag, placeAt});
            for (std::size_t i = first; i < hulls.size(); ++i) {
                hulls[i].tag = base.tag;
                hulls[i].bodyTurn = rotation;
                hulls[i].bodyPlace = sum(position, base.centre);
            }
        }
        if (!m_good)
            return fail(ErrorCode::InvalidFormat, "the model's collision data can't be read");
        return {};
    }

    std::vector<Hull> hulls;
    std::vector<Body> bodies;

private:
    struct Base {
        std::uint32_t tag = 0;
        Point centre{};
    };

    void skip(std::size_t bytes)
    {
        m_good = m_good && bytes <= m_data.size() - m_at;
        if (m_good)
            m_at += bytes;
    }
    std::uint32_t word()
    {
        const std::size_t at = m_at;
        skip(4);
        return m_good ? loadScalar<std::uint32_t>(m_data, at) : 0;
    }
    template <std::size_t N>
    std::array<float, N> floats()
    {
        const std::size_t at = m_at;
        skip(4 * N);
        return m_good ? loadArray<float, N>(m_data, at) : std::array<float, N>{};
    }

    /// Of `count` things with `size` bytes each.
    void skipMany(std::uint64_t count, std::uint64_t size)
    {
        m_good = m_good && count * size <= m_data.size() - m_at;
        if (m_good)
            m_at += static_cast<std::size_t>(count * size);
    }

    void mesh()
    {
        const std::uint32_t points = word(), others = word();
        word();
        const std::uint32_t nodes = word();
        skip(24);
        skipMany(points, 12);
        skipMany(others, 4);
        std::vector<std::uint32_t> counts;
        for (std::uint32_t i = 0; i < nodes && m_good; ++i) {
            const std::size_t at = m_at;
            skip(28);
            if (m_good && loadScalar<std::uint32_t>(m_data, at + 12) != 0)
                counts.push_back(loadScalar<std::uint32_t>(m_data, at + 12));
        }
        for (std::uint32_t left : counts)
            while (left > 0 && m_good) {
                const std::size_t at = m_at;
                skip(15);
                const std::uint32_t here = m_good ? std::to_integer<std::uint32_t>(m_data[at + 14]) : 0;
                if (here == 0 || here > left) {
                    m_good = false;
                    return;
                }
                skipMany(here, 11);
                left -= here;
            }
        if (m_version >= 7)
            skipMany(word(), 12);
    }

    Base shape(std::uint32_t type, int depth)
    {
        Base base;
        skip(m_version >= 2 ? 16 : 12);
        skip(12);
        base.tag = word();
        base.centre = floats<3>();
        skip(m_version >= 7 ? 8 : 4);
        switch (type) {
        case 0:
        case 11: mesh(); break;
        case 17:
            skip(4);
            mesh();
            skip(m_version >= 5 ? 32 : 0);
            break;
        case 2: skip(12); break;
        case 3: {
            Hull hull;
            const std::uint32_t points = word(), triangles = word();
            hull.corners = m_at;
            hull.count = points;
            skipMany(points, 12);
            skipMany(triangles, 12);
            if (m_good)
                hulls.push_back(hull);
            break;
        }
        case 4: skip(m_version >= 4 ? 4 : 0); break;
        case 5:
        case 6:
        case 15: skip(m_version >= 4 ? 8 : 0); break;
        case 7: {
            const std::uint32_t count = word();
            if (m_version >= 6)
                word();
            m_good = m_good && depth == 0;
            for (std::uint32_t i = 0; i < count && m_good; ++i) {
                const std::size_t first = hulls.size();
                shape(word(), depth + 1);
                skip(4);
                const auto turn = floats<9>();
                const Point place = floats<3>();
                skip(36);
                for (std::size_t h = first; h < hulls.size(); ++h) {
                    hulls[h].turn = turn;
                    hulls[h].place = place;
                }
            }
            break;
        }
        case 10: skip(m_version >= 4 ? 4 : 0); break;
        default: m_good = false; break;
        }
        return base;
    }

    ByteSpan m_data;
    std::size_t m_at = 0;
    std::uint32_t m_version = 0;
    bool m_good = true;
};

} // namespace

// ---- names ---------------------------------------------------------------------------------------------------------

PartName PartName::of(std::string_view element)
{
    const std::string name = toLower(element);
    if (!name.starts_with("e_"))
        return {};
    const std::size_t end = name.find('_', 2);
    PartName part{name.substr(2, end == std::string::npos ? end : end - 2), end == std::string::npos ? "" : name.substr(end + 1)};
    if (part.place.starts_with("rear") && part.isAtWheel()) // (one tyre of the Lotus is called so)
        part.place.replace(0, 4, "back");
    const bool isKnown = std::ranges::contains(kKinds, part.kind) && std::ranges::contains(kPlaces, part.place);
    return isKnown ? part : PartName{};
}

bool PartName::isAtWheel() const noexcept
{
    return !kind.empty() && std::ranges::contains(std::span(kKinds).first(kKindsAtWheels), kind);
}

// ---- opening -------------------------------------------------------------------------------------------------------

Point CarModel::Element::inCar(const Point& p) const noexcept { return sum(turned(p, rotation), position); }

Result<CarModel> CarModel::open(ByteSpan file)
{
    CarModel car;
    car.m_file.assign(file.begin(), file.end());
    const auto root = parseChunkFile(car.m_file);
    if (!root)
        return std::unexpected(root.error());
    const Chunk* tables = root->child("MdlDat");
    const auto table = [&](std::string_view name) {
        const Chunk* chunk = tables ? tables->child(name) : nullptr;
        return chunk ? payloadOf(car.m_file, *chunk) : ByteBuffer();
    };
    car.m_header = table("Header");
    car.m_rows = table("Element");
    car.m_groups = table("Models");
    const ByteBuffer names = table("StrTab");
    if (car.m_header.size() < kHeaderSize || car.m_rows.empty() || car.m_rows.size() % kElementRow != 0
        || car.m_groups.size() % kGroupRow != 0 || names.size() < 8 || !wayTo(*root, "Scene", car.m_wayToScene))
        return fail(ErrorCode::InvalidFormat, "this is no 3D model of a car");
    if (const Chunk* shapes = root->child("Coll"))
        car.m_shapes = payloadOf(car.m_file, *shapes);

    const std::size_t count = loadScalar<std::uint32_t>(names, 0), pool = 8 + 4 * count;
    if (count > names.size() / 4 || pool > names.size())
        return fail(ErrorCode::InvalidFormat, "the model's list of names is damaged");
    for (std::size_t i = 0; i < count; ++i)
        car.m_names.emplace_back(cstringAt(names, pool + loadScalar<std::uint32_t>(names, 4 + 4 * i)));
    for (std::size_t at = 0; at < car.m_rows.size(); at += kElementRow) {
        Element element;
        const std::size_t name = loadScalar<std::uint32_t>(car.m_rows, at + 76);
        element.name = name < car.m_names.size() ? car.m_names[name] : "";
        element.meaning = PartName::of(element.name);
        element.rotation = loadArray<float, 9>(car.m_rows, at + 4);
        element.position = loadArray<float, 3>(car.m_rows, at + 40);
        element.box = boxAt(car.m_rows, at + 52);
        element.tag = loadScalar<std::uint32_t>(car.m_rows, at + 100);
        car.m_elements.push_back(std::move(element));
    }

    auto scene = scene::read(payloadOf(car.m_file, *pathTo(*root, car.m_wayToScene).back()));
    if (!scene)
        return std::unexpected(scene.error());
    car.m_scene = std::make_unique<scene::Scene>(std::move(*scene));
    for (std::size_t package = 0; package < car.m_scene->packages.size(); ++package) {
        if (car.m_scene->packages[package].levels.empty())
            return fail(ErrorCode::InvalidFormat, "the model's scene has an empty package");
        for (scene::Object& object : car.m_scene->packages[package].levels[0].objects.items)
            if (object.list)
                car.m_lists.push_back({package, &object});
    }
    if (car.m_lists.empty())
        return fail(ErrorCode::InvalidFormat, "nothing is drawn of this model");
    return car;
}

std::optional<std::size_t> CarModel::find(std::string_view name) const
{
    const std::string wanted = toLower(name);
    const auto found = std::ranges::find_if(m_elements, [&](const Element& element) { return toLower(element.name) == wanted; });
    return found != m_elements.end() ? std::optional(static_cast<std::size_t>(found - m_elements.begin())) : std::nullopt;
}

// ---- the scene -----------------------------------------------------------------------------------------------------

scene::ValueTable& CarModel::valuesOf(std::size_t index) const
{
    scene::RenderList& list = listOf(index);
    return m_lists[index].object->version >= 2 ? list.values : list.materials.values;
}

std::string CarModel::effectOf(const PartAt& at) const
{
    const scene::RenderList& list = listOf(at.list);
    const scene::Geometry& part = list.parts.items[at.part];
    const auto& sets = valuesOf(at.list).sets;
    if (part.streams.empty() || part.streams[0].values.first >= sets.size())
        return "";
    std::string effect = toLower(list.materials.types[sets[part.streams[0].values.first].type].effect);
    return effect.ends_with(".fx") ? effect.substr(0, effect.size() - 3) : effect;
}

namespace {

/// The row of another list's table that says the same in this list: a wheel's light, for example. It goes by the name of what
/// is in the row.
std::optional<scene::Pair> rowLike(const scene::RenderList& list, const scene::RenderList& other, const scene::Pair& row)
{
    const auto nameOf = [](const scene::MaterialList& table, const scene::ValueSet& set) {
        const scene::MaterialType& type = table.types[set.type];
        return type.inputs.empty() ? type.effect : type.inputs.front().name;
    };
    if (row.second == 0 || row.second > other.extra.items.size() || row.first >= other.extra.items[row.second - 1].values.sets.size())
        return std::nullopt;
    const scene::MaterialList& from = other.extra.items[row.second - 1];
    const std::string wanted = nameOf(from, from.values.sets[row.first]);
    for (std::size_t t = 0; t < list.extra.items.size(); ++t) {
        const std::vector<scene::ValueSet>& sets = list.extra.items[t].values.sets;
        for (std::size_t i = 0; i < sets.size(); ++i)
            if (nameOf(list.extra.items[t], sets[i]) == wanted)
                return scene::Pair{row.version, static_cast<std::uint32_t>(i), static_cast<std::uint32_t>(t + 1)};
    }
    return std::nullopt;
}

/// The buffer that an entry of a list's resources means.
template <typename Buffers>
auto* bufferOf(scene::Scene& scene, const std::vector<scene::Index>& resources, std::uint32_t slot, Buffers buffers)
{
    using Pointer = decltype(&(scene.packages[0].levels[0].*buffers).items[0]);
    if (slot >= resources.size() || resources[slot].package >= scene.packages.size())
        return Pointer{nullptr};
    auto& items = (scene.packages[resources[slot].package].levels[0].*buffers).items;
    return resources[slot].item < items.size() ? &items[resources[slot].item] : Pointer{nullptr};
}

} // namespace

scene::VertexBuffer* CarModel::cornersOf(const scene::RenderList& list, const scene::Geometry& part) const
{
    if (part.streams.empty())
        return nullptr;
    return bufferOf(*m_scene, list.vertexBuffers.items, part.streams[0].buffer, &scene::PackageLevel::vertexBuffers);
}

scene::IndexBuffer* CarModel::indicesOf(const scene::RenderList& list, const scene::Geometry& part) const
{
    return bufferOf(*m_scene, list.indexBuffers.items, part.indexBuffer, &scene::PackageLevel::indexBuffers);
}

void CarModel::eachDrawn(const std::function<void(std::size_t, std::span<const Point>)>& visit) const
{
    for (std::size_t l = 0; l < m_lists.size(); ++l)
        for (const scene::Geometry& part : listOf(l).parts.items) {
            const scene::VertexBuffer* buffer = cornersOf(listOf(l), part);
            const std::size_t element = part.element & 0xFFFF, span = spanOf(part);
            std::size_t offset = 0;
            if (!buffer || isShadow(*buffer) || span == 0 || element >= m_elements.size() || buffer->stride == 0)
                continue;
            const scene::VertexElement* position = positionOf(*buffer, offset);
            const std::size_t first = part.streams[0].offset / buffer->stride;
            if (!position || (first + span) * buffer->stride > buffer->blob.data.size())
                continue;
            std::vector<Point> points;
            for (const scene::Range& range : part.ranges)
                for (std::size_t i = 0; range.count && i < range.corners; ++i) {
                    const std::size_t at = (first + range.least + i) * buffer->stride + offset;
                    if (position->type == scene::VertexElement::kHalf4) {
                        const auto halves = loadArray<std::uint16_t, 3>(buffer->blob.data, at);
                        points.push_back({mesh::halfToFloat(halves[0]), mesh::halfToFloat(halves[1]), mesh::halfToFloat(halves[2])});
                    } else {
                        points.push_back(loadArray<float, 3>(buffer->blob.data, at));
                    }
                }
            visit(element, points);
        }
}

Box CarModel::boxOf(const Which& which) const
{
    Box box;
    eachDrawn([&](std::size_t element, std::span<const Point> points) {
        if (which(m_elements[element]))
            for (const Point& point : points)
                box.include(m_elements[element].inCar(point));
    });
    return box;
}

void CarModel::stopDrawing(const Which& which)
{
    for (std::size_t l = 0; l < m_lists.size(); ++l)
        for (scene::Geometry& part : listOf(l).parts.items) {
            const scene::VertexBuffer* buffer = cornersOf(listOf(l), part);
            const std::size_t element = part.element & 0xFFFF;
            if (!buffer || isShadow(*buffer) || element >= m_elements.size() || !which(m_elements[element]))
                continue;
            for (scene::Range& range : part.ranges)
                range = {range.version, range.start, 0, scene::Range::kEmpty, 0};
        }
}

std::size_t CarModel::retireEmpty()
{
    std::set<std::size_t> drawn;
    eachDrawn([&](std::size_t element, std::span<const Point>) { drawn.insert(element); });
    std::size_t count = 0;
    for (std::size_t i = 0; i < m_elements.size(); ++i) {
        Element& element = m_elements[i];
        if (element.meaning.kind.empty() || element.meaning.isAtWheel() || drawn.contains(i))
            continue;
        element.name = std::format("unused_{}", ++count);
        element.meaning = {};
        element.box = {{-kSmall, -kSmall, -kSmall}, {kSmall, kSmall, kSmall}};
        storeScalar(m_rows, i * kElementRow + 76, static_cast<std::uint32_t>(m_names.size()));
        m_names.push_back(element.name);
    }
    return count;
}

// ---- new parts -----------------------------------------------------------------------------------------------------

int CarModel::addPicture(const std::string& name, const image::Surfaces& surfaces)
{
    std::vector<scene::Texture>& textures = m_scene->object.textures;
    scene::Texture texture;
    if (!textures.empty()) {
        const scene::Texture& like = textures.front();
        texture.versionOfWrapper = like.versionOfWrapper;
        texture.version = like.version;
        texture.sampler = like.sampler;
    } else {
        texture.sampler = {1, {0, 0, 0, 1, 1, 1, 0, 0, 0, 1}};
    }
    texture.kind = 2;
    texture.name = texture.sameName = name;
    if (texture.sampler.version)
        texture.sampler.words[9] = 1; // a picture to look at, no bumps
    texture.key = compression::crc32(asBytes(std::format("{} {}", name, compression::crc32(surfaces.data))));
    while (texture.key == 0 || texture.key == 0xFFFFFFFF || std::ranges::contains(textures, texture.key, &scene::Texture::key))
        texture.key = texture.key * 1103515245 + 12345;
    texture.hash = texture.key;
    const std::array<std::uint32_t, 7> head{surfaces.width, surfaces.height, 1, surfaces.mipCount, image::toD3DFormat(surfaces.format), 0, 3};
    texture.data.resize(sizeof(head));
    storeArray(texture.data, 0, head);
    texture.data.append_range(surfaces.data);
    textures.push_back(std::move(texture));
    return static_cast<int>(textures.size() - 1);
}

int CarModel::clearPicture()
{
    if (m_clearPicture < 0) {
        Image nothing;
        nothing.width = nothing.height = 4;
        nothing.rgba.resize(4 * 4 * 4);
        if (const auto surfaces = image::encodeSurfaces(nothing, image::PixelFormat::BC3, 3))
            m_clearPicture = addPicture("see_through", *surfaces);
    }
    return m_clearPicture;
}

std::optional<CarModel::PartAt> CarModel::patternFor(std::span<const std::string_view> effects) const
{
    for (const std::string_view effect : effects) {
        std::optional<PartAt> found;
        bool foundNear = false;
        for (std::size_t l = 0; l < m_lists.size(); ++l) {
            const scene::RenderList& list = listOf(l);
            for (std::size_t p = 0; p < list.parts.items.size(); ++p) {
                const scene::Geometry& part = list.parts.items[p];
                const scene::VertexBuffer* buffer = cornersOf(list, part);
                if (!buffer || !indicesOf(list, part) || effectOf({l, p}) != effect)
                    continue;
                const bool isNear = p >= list.bounds.items.size() || list.bounds.items[p].box[6] <= 1;
                if (!found || (isNear && !foundNear)) {
                    found = PartAt{l, p};
                    foundNear = isNear;
                }
            }
        }
        if (found)
            return found;
    }
    return std::nullopt;
}

Result<void> CarModel::draw(std::size_t element, const Look& look, std::span<const Corner> corners,
                            std::span<const std::uint32_t> triangles)
{
    using Names = std::vector<std::string_view>;
    static const Names kWithPicture{"veh_default_b_c_f", "veh_default_b_c_f_h", "veh_default_b_c", "veh_default_b_c_h", "veh_default_b_f"};
    static const Names kPlain{"veh_default_a_b_c_f", "veh_default_a_b_c_f_h", "veh_default_a_b_c", "veh_default_a_b_c_h"};
    static const Names kCutOut{"veh_alpha_c", "veh_alpha_c_h"};
    static const Names kPaint{"veh_paint_a_b_c", "veh_paint_a_b_c_h", "veh_paint_b_c", "veh_paint_b_c_h", "veh_paint_a_b", "veh_paint_b"};
    static const Names kGlass{"veh_glass_a_c", "veh_glass_a_c_d", "veh_glass_a_c_h", "veh_glass_a_c_d_h",
                              "veh_glass_c", "veh_glass_c_d", "veh_glass_c_h", "veh_glass_c_d_h", "veh_glass_d"};
    if (element >= m_elements.size() || triangles.size() % 3 != 0)
        return fail(ErrorCode::NotFound, "there is no such part");

    // The first of these the car has. One without a picture can also be drawn as one with a see-through picture.
    std::string effect;
    const auto pattern = [&]() -> std::optional<PartAt> {
        effect.clear();
        switch (look.kind) {
        case Look::Kind::Glass:
            if (const auto glass = patternFor(kGlass))
                return glass;
            break;
        case Look::Kind::Paint:
            if (const auto paint = patternFor(kPaint))
                return paint;
            break;
        case Look::Kind::CutOut:
            if (const auto holes = patternFor(kCutOut))
                return holes;
            if (const auto solid = patternFor(kWithPicture)) { // the same but for the holes
                effect = effectOf(*solid).ends_with("_h") ? "veh_Alpha_c_h.fx" : "veh_Alpha_c.fx";
                return solid;
            }
            break;
        case Look::Kind::Solid: break;
        }
        if (look.picture < 0)
            if (const auto plain = patternFor(kPlain))
                return plain;
        return patternFor(kWithPicture);
    };

    // One part has room for 65,535 corners.
    std::map<std::uint32_t, std::uint32_t> number; // of a corner in this piece
    std::vector<Corner> some;
    std::vector<std::uint32_t> faces;
    const auto finish = [&]() -> Result<void> {
        if (faces.empty())
            return {};
        const auto like = pattern();
        if (!like)
            return fail(ErrorCode::Unsupported, "this car of the game has nothing that is drawn in such a way");
        auto done = add(*like, effect, element, look, some, faces);
        number.clear();
        some.clear();
        faces.clear();
        return done;
    };
    for (std::size_t t = 0; t < triangles.size(); t += 3) {
        if (some.size() + 3 > kMostCorners)
            if (auto done = finish(); !done)
                return done;
        for (const std::uint32_t corner : triangles.subspan(t, 3)) {
            if (corner >= corners.size())
                return fail(ErrorCode::OutOfBounds, "a triangle uses a corner that isn't there");
            const auto [known, isNew] = number.try_emplace(corner, static_cast<std::uint32_t>(some.size()));
            if (isNew)
                some.push_back(corners[corner]);
            faces.push_back(known->second);
        }
    }
    return finish();
}

std::uint32_t CarModel::effectNamed(const std::string& name)
{
    std::vector<scene::EffectName>& names = m_scene->object.effects.items;
    auto named = std::ranges::find(names, name, &scene::EffectName::name);
    if (named == names.end()) {
        scene::EffectName made = names.empty() ? scene::EffectName{} : names.front();
        made.name = name;
        named = names.insert(names.end(), std::move(made));
    }
    return static_cast<std::uint32_t>(named - names.begin());
}

/// The number of a material type like this one, but for another effect.
std::uint32_t CarModel::typeLike(std::size_t index, std::uint32_t type, const std::string& effect)
{
    std::vector<scene::MaterialType>& types = listOf(index).materials.types;
    for (std::size_t i = 0; i < types.size(); ++i)
        if (types[i].effect == effect && types[i].inputs.size() == types[type].inputs.size() && types[i].size == types[type].size)
            return static_cast<std::uint32_t>(i);
    scene::MaterialType made = types[type];
    made.effect = effect;
    made.list = effectNamed(effect);
    types.push_back(std::move(made));
    return static_cast<std::uint32_t>(types.size() - 1);
}

/// The row that names this element in the scene's own table of elements. The game goes by it to put the part where the element is.
std::uint32_t CarModel::elementRow(scene::RenderList& list, std::uint32_t table, std::uint32_t element)
{
    if (table == 0 || table > list.extra.items.size())
        return 0;
    scene::MaterialList& elements = list.extra.items[table - 1];
    const auto type = std::ranges::find(elements.types, "Element", &scene::MaterialType::effect);
    if (type == elements.types.end())
        return 0;
    const auto number = static_cast<std::uint32_t>(type - elements.types.begin());
    std::vector<scene::ValueSet>& sets = elements.values.sets;
    for (std::size_t i = 0; i < sets.size(); ++i)
        if (sets[i].type == number && !sets[i].values.empty() && loadScalar<std::uint32_t>(sets[i].values[0].raw, 0) == element)
            return static_cast<std::uint32_t>(i);
    scene::MaterialValue value;
    value.size = 4;
    storeScalar(std::span(value.raw), 0, element);
    sets.push_back({number, {value}});
    elements.values.bytes += type->size;
    return static_cast<std::uint32_t>(sets.size() - 1);
}

Result<void> CarModel::add(const PartAt& pattern, const std::string& effect, std::size_t element, const Look& look,
                           std::span<const Corner> corners, std::span<const std::uint32_t> triangles)
{
    scene::RenderList& list = listOf(pattern.list);
    scene::Geometry part = list.parts.items[pattern.part];
    scene::VertexBuffer* const cornerBuffer = cornersOf(list, part);
    scene::IndexBuffer* const indexBuffer = indicesOf(list, part);
    if (!cornerBuffer || !indexBuffer || indexBuffer->format != 0 || part.ranges.empty() || cornerBuffer->stride == 0)
        return fail(ErrorCode::Unsupported, "this car of the game keeps its triangles in an unusual way");
    scene::VertexBuffer& buffer = *cornerBuffer;
    scene::IndexBuffer& indices = *indexBuffer;

    // Its corners and triangles come after all others.
    part.streams[0].offset = buffer.count * buffer.stride;
    buffer.blob.data.resize((std::size_t{buffer.count} + corners.size()) * buffer.stride);
    for (std::size_t i = 0; i < corners.size(); ++i)
        encode(corners[i], buffer, std::span(buffer.blob.data).subspan((buffer.count + i) * buffer.stride, buffer.stride));
    buffer.count += static_cast<std::uint32_t>(corners.size());
    for (scene::Range& range : part.ranges)
        range = {range.version, indices.count, static_cast<std::uint32_t>(triangles.size()), 0, static_cast<std::uint32_t>(corners.size())};
    part.primitive = scene::Geometry::kList;
    indices.blob.data.resize((std::size_t{indices.count} + triangles.size()) * 2);
    for (std::size_t i = 0; i < triangles.size(); ++i)
        storeScalar(indices.blob.data, (indices.count + i) * 2, static_cast<std::uint16_t>(triangles[i]));
    indices.count += static_cast<std::uint32_t>(triangles.size());

    // Values of its own, for each pass that is drawn with the effect.
    scene::ValueTable& values = valuesOf(pattern.list);
    const std::string own = list.materials.types[values.sets[part.streams[0].values.first].type].effect;
    for (std::size_t pass = 0; pass < part.streams.size(); ++pass) {
        scene::Pair& link = part.streams[pass].values;
        if (link.first >= values.sets.size() || (pass > 0 && (effect.empty() || list.materials.types[values.sets[link.first].type].effect != own)))
            continue;
        scene::ValueSet set = values.sets[link.first];
        if (!effect.empty())
            set.type = typeLike(pattern.list, set.type, effect);
        const scene::MaterialType& type = list.materials.types[set.type];
        std::size_t next = 0;
        for (const scene::MaterialInput& input : type.inputs) {
            for (std::uint32_t k = 0; k < input.count && next < set.values.size(); ++k, ++next) {
                scene::MaterialValue& value = set.values[next];
                const auto number = [&](float wanted) { storeScalar(std::span(value.raw), 0, wanted); };
                if (input.type == scene::MaterialInput::kTexture && input.name == kPicture) {
                    const int picture = look.picture >= 0 && look.kind != Look::Kind::Glass && look.kind != Look::Kind::Paint ? look.picture : clearPicture();
                    const scene::Index wanted{scene::Index::kNone, static_cast<std::uint32_t>(picture)};
                    std::vector<scene::Index>& textures = list.textures.items;
                    auto found = std::ranges::find_if(textures, [&](const scene::Index& i) { return i.package == wanted.package && i.item == wanted.item; });
                    if (found == textures.end())
                        found = textures.insert(textures.end(), wanted);
                    storeScalar(std::span(value.raw), 0, static_cast<std::uint32_t>(found - textures.begin()));
                } else if (input.type == scene::MaterialInput::kFloat && input.name == kNumbers && look.kind != Look::Kind::Glass
                           && look.kind != Look::Kind::Paint) {
                    if (k < 2)
                        number(look.mirror[k]);
                    else if (k >= 4 && k < 7)
                        number(look.picture < 0 ? look.colour[k - 4] : 0.0f);
                }
            }
        }
        values.bytes += type.size;
        link.first = static_cast<std::uint32_t>(values.sets.size());
        values.sets.push_back(std::move(set));
    }
    if (!effect.empty()) {
        part.effect = list.materials.types[values.sets[part.streams[0].values.first].type].list;
        part.stateBytes = {std::byte{1}, std::byte{1}, std::byte{0}, std::byte{0}}; // it lets what is behind it through
    }
    part.element = static_cast<std::uint32_t>(element) | (part.element & 0xFFFF0000);
    part.elementRow.first = elementRow(list, part.elementRow.second, static_cast<std::uint32_t>(element));

    // At the end of those that are drawn with its pattern.
    const std::size_t bucket = !effect.empty() && list.buckets.items.size() > kSeeThroughBucket ? kSeeThroughBucket : bucketOf(list, pattern.part);
    scene::Bounds bounds = pattern.part < list.bounds.items.size() ? list.bounds.items[pattern.part] : scene::Bounds{};
    Box box;
    for (const Corner& corner : corners)
        box.include(corner.position);
    std::ranges::copy(box.low, bounds.box.begin());
    std::ranges::copy(box.high, bounds.box.begin() + 3);
    bounds.box[6] = -kFarthest;
    bounds.box[7] = kFarthest;
    insert(pattern.list, bucket, std::move(part), bounds);
    return {};
}

void CarModel::insert(std::size_t index, std::size_t bucket, scene::Geometry part, const scene::Bounds& bounds)
{
    scene::RenderList& list = listOf(index);
    std::vector<scene::Bucket>& buckets = list.buckets.items;
    std::size_t place = list.parts.items.size();
    if (!buckets.empty()) {
        bucket = std::min(bucket, buckets.size() - 1);
        place = std::size_t{buckets[bucket].first} + buckets[bucket].count;
        ++buckets[bucket].count;
        for (std::size_t i = bucket + 1; i < buckets.size(); ++i)
            if (buckets[i].first >= place)
                ++buckets[i].first;
    }
    const auto at = [&](auto& items) { return items.begin() + static_cast<std::ptrdiff_t>(std::min(place, items.size())); };
    list.bounds.items.insert(at(list.bounds.items), bounds);
    list.parts.items.insert(at(list.parts.items), std::move(part));

    scene::Visibility& seen = list.visibility[0];
    if (m_lists[index].object->version >= 2 && seen.version && !seen.rowOf.items.empty() && seen.rowSize
        && seen.rows.data.size() % seen.rowSize == 0) {
        const std::size_t rows = seen.rows.data.size() / seen.rowSize, count = list.parts.items.size();
        const std::size_t size = (count + 7) / 8;
        ByteBuffer wider(rows * size);
        for (std::size_t row = 0; row < rows; ++row)
            for (std::size_t i = 0; i < count; ++i) {
                const std::size_t before = i < place ? i : i - 1;
                const bool isSeen = i == place
                                    || (before / 8 < seen.rowSize
                                        && std::to_integer<unsigned>(seen.rows.data[row * seen.rowSize + before / 8] >> (before % 8) & std::byte{1}));
                if (isSeen)
                    wider[row * size + i / 8] |= std::byte{1} << (i % 8);
            }
        seen.rowSize = static_cast<std::uint32_t>(size);
        seen.rows.data = std::move(wider);
    }
}

std::array<std::uint8_t, 4> CarModel::lightAt(const Point& normal, float shiny) noexcept
{
    // As Blur Map Builder has it (CarGlb.LightBytes, https://github.com/MdPro64/blur-map-builder): the usual light in the open.
    const auto byte = [](float value) { return static_cast<std::uint8_t>(std::clamp(std::lround(value), 0l, 255l)); };
    const float open = 71 + 15 * normal[1];
    return {byte(std::max(6.0f, 10 + (open - 10) * std::clamp(shiny, 0.0f, 1.0f))), byte(119 - 37 * normal[1]), byte(127 + 45 * normal[2]),
            byte(127 - 47 * normal[0])};
}

// ---- wheels and what collides --------------------------------------------------------------------------------------

std::uint32_t CarModel::typeFrom(std::size_t index, const scene::MaterialType& type)
{
    std::vector<scene::MaterialType>& types = listOf(index).materials.types;
    for (std::size_t i = 0; i < types.size(); ++i)
        if (types[i].effect == type.effect && types[i].size == type.size
            && std::ranges::equal(types[i].inputs, type.inputs, [](const auto& a, const auto& b) { return a.name == b.name && a.type == b.type && a.count == b.count; }))
            return static_cast<std::uint32_t>(i);
    types.push_back(type);
    types.back().list = effectNamed(type.effect);
    return static_cast<std::uint32_t>(types.size() - 1);
}

namespace {

/// A picture whose levels lie in several places of the file, in one piece.
std::optional<image::Surfaces> inOnePiece(const scene::Package& package, std::size_t number)
{
    std::optional<image::Surfaces> out;
    for (auto level = package.levels.rbegin(); level != package.levels.rend(); ++level) { // from the largest to the small ones
        if (number >= level->textures.size() || !level->textures[number].levels)
            continue;
        const scene::TextureLevels& part = *level->textures[number].levels;
        if (!out) {
            const auto format = image::fromD3DFormat(part.head[5]);
            if (!format)
                return std::nullopt;
            out = image::Surfaces{*format, part.head[1], part.head[2], part.head[4], 1, {}};
        }
        out->data.append_range(part.blob.data);
    }
    return out && out->data.size() == image::chainSize(out->format, out->width, out->height, out->mipCount) ? out : std::nullopt;
}

} // namespace

Result<std::uint32_t> CarModel::pictureFrom(const CarModel& from, const scene::Index& index)
{
    std::vector<scene::Texture>& textures = m_scene->object.textures;
    if (index.package != scene::Index::kNone) {
        const bool isThere = index.package < from.m_scene->packages.size() && index.item < from.m_scene->packages[index.package].levels[0].textures.size();
        const auto surfaces = isThere ? inOnePiece(from.m_scene->packages[index.package], index.item) : std::nullopt;
        if (!surfaces)
            return fail(ErrorCode::OutOfBounds, "a wheel has a picture that can't be read");
        const scene::StreamedTexture& streamed = from.m_scene->packages[index.package].levels[0].textures[index.item];
        const int added = addPicture(streamed.name.empty() ? std::format("wheel_{}", textures.size()) : streamed.name, *surfaces);
        textures.back().sampler = streamed.sampler;
        return static_cast<std::uint32_t>(added);
    }
    if (index.item >= from.m_scene->object.textures.size())
        return fail(ErrorCode::OutOfBounds, "a wheel has a picture that isn't there");
    scene::Texture texture = from.m_scene->object.textures[index.item];
    for (std::size_t i = 0; i < textures.size(); ++i)
        if (textures[i].name == texture.name && textures[i].data == texture.data)
            return static_cast<std::uint32_t>(i);
    while (texture.key == 0 || texture.key == 0xFFFFFFFF || std::ranges::contains(textures, texture.key, &scene::Texture::key))
        texture.key = texture.key * 1103515245 + 12345;
    textures.push_back(std::move(texture));
    return static_cast<std::uint32_t>(textures.size() - 1);
}

/// The number of the buffer in a list that has corners like these. There is one after this.
std::uint32_t CarModel::cornersLike(std::size_t index, const scene::VertexBuffer& corners)
{
    std::vector<scene::Index>& slots = listOf(index).vertexBuffers.items;
    for (std::uint32_t i = 0; i < slots.size(); ++i)
        if (const auto* buffer = bufferOf(*m_scene, slots, i, &scene::PackageLevel::vertexBuffers); buffer && isLike(*buffer, corners))
            return i;
    scene::VertexBuffer buffer = corners;
    buffer.count = 0;
    buffer.blob.data.clear();
    auto& buffers = m_scene->packages[m_lists[index].package].levels[0].vertexBuffers.items;
    buffers.push_back(std::move(buffer));
    slots.push_back({static_cast<std::uint32_t>(m_lists[index].package), static_cast<std::uint32_t>(buffers.size() - 1)});
    return static_cast<std::uint32_t>(slots.size() - 1);
}

std::uint32_t CarModel::declarationFrom(const CarModel& from, std::uint32_t number)
{
    const auto isSame = [](const auto& a, const auto& b) {
        return std::ranges::equal(a.items, b.items, [](const scene::DeclarationElement& x, const scene::DeclarationElement& y) {
            return x.stream == y.stream && x.offset == y.offset && x.type == y.type && x.method == y.method && x.usage == y.usage && x.index == y.index;
        });
    };
    auto& ours = m_scene->object.declarations.items;
    const auto& theirs = from.m_scene->object.declarations.items;
    if (number >= theirs.size())
        return 0;
    const auto found = std::ranges::find_if(ours, [&](const auto& declaration) { return isSame(declaration, theirs[number]); });
    if (found != ours.end())
        return static_cast<std::uint32_t>(found - ours.begin());
    ours.push_back(theirs[number]);
    return static_cast<std::uint32_t>(ours.size() - 1);
}

Result<std::vector<std::string>> CarModel::takeWheels(const CarModel& from)
{
    // One of its own parts shows how this car draws things: in which list, with which triangles, and where the passes after the
    // first one have their corners.
    std::optional<PartAt> like;
    for (std::size_t l = 0; l < m_lists.size(); ++l)
        for (std::size_t p = 0; p < listOf(l).parts.items.size(); ++p) {
            const scene::Geometry& part = listOf(l).parts.items[p];
            const scene::VertexBuffer* corners = cornersOf(listOf(l), part);
            const scene::IndexBuffer* indices = indicesOf(listOf(l), part);
            const std::size_t element = part.element & 0xFFFF;
            if (!corners || isShadow(*corners) || !indices || indices->format != 0 || element >= m_elements.size() || !m_elements[element].meaning.isAtWheel())
                continue;
            if (!like || part.streams.size() > listOf(like->list).parts.items[like->part].streams.size())
                like = PartAt{l, p};
        }
    if (!like)
        return fail(ErrorCode::Unsupported, "this car of the game has no wheels");
    const std::size_t home = like->list;
    const scene::Geometry pattern = listOf(home).parts.items[like->part];
    stopDrawing([](const Element& e) { return e.meaning.isAtWheel(); });

    std::set<std::string> homeless;
    std::map<std::pair<std::uint32_t, std::uint32_t>, std::uint32_t> pictures; // theirs -> its number in our list
    for (std::size_t l = 0; l < from.m_lists.size(); ++l) {
        const scene::RenderList& source = from.listOf(l);
        const std::vector<scene::ValueSet>& sourceSets = from.valuesOf(l).sets;
        for (std::size_t p = 0; p < source.parts.items.size(); ++p) {
            scene::Geometry part = source.parts.items[p];
            const scene::VertexBuffer* corners = from.cornersOf(source, part);
            const scene::IndexBuffer* indices = from.indicesOf(source, part);
            const std::size_t number = part.element & 0xFFFF, span = spanOf(part);
            if (!corners || !indices || isShadow(*corners) || span == 0 || number >= from.m_elements.size() || !from.m_elements[number].meaning.isAtWheel())
                continue;
            const Element& theirs = from.m_elements[number];
            const auto ours = std::ranges::find_if(m_elements, [&](const Element& e) { return e.meaning.kind == theirs.meaning.kind && e.meaning.place == theirs.meaning.place; });
            if (ours == m_elements.end()) {
                homeless.insert(theirs.name);
                continue;
            }
            const std::size_t first = part.streams[0].offset, size = span * corners->stride;
            if (indices->format != 0 || first + size > corners->blob.data.size() || part.streams.size() > pattern.streams.size())
                return fail(ErrorCode::Unsupported, "the wheels of this car are kept in an unusual way");
            scene::RenderList& list = listOf(home);

            // What it is drawn with, in each pass.
            scene::ValueTable& values = valuesOf(home);
            for (std::size_t pass = 0; pass < part.streams.size(); ++pass) {
                scene::Stream& stream = part.streams[pass];
                if (stream.values.first >= sourceSets.size())
                    return fail(ErrorCode::OutOfBounds, "a wheel has values that aren't there");
                scene::ValueSet set = sourceSets[stream.values.first];
                const scene::MaterialType& type = source.materials.types[set.type];
                std::size_t next = 0;
                for (const scene::MaterialInput& input : type.inputs)
                    for (std::uint32_t k = 0; k < input.count && next < set.values.size(); ++k, ++next) {
                        scene::MaterialValue& value = set.values[next];
                        if (input.type == scene::MaterialInput::kTexture) {
                            const auto slot = loadScalar<std::uint32_t>(value.raw, 0);
                            if (slot >= source.textures.items.size())
                                return fail(ErrorCode::OutOfBounds, "a wheel has a picture that isn't there");
                            const auto [known, isNew] = pictures.try_emplace({source.textures.items[slot].package, source.textures.items[slot].item});
                            if (isNew) {
                                const auto picture = pictureFrom(from, source.textures.items[slot]);
                                if (!picture)
                                    return std::unexpected(picture.error());
                                known->second = static_cast<std::uint32_t>(list.textures.items.size());
                                list.textures.items.push_back({scene::Index::kNone, *picture});
                            }
                            storeScalar(std::span(value.raw), 0, known->second);
                        } else if (value.size == 0) { // a row in a table: that of the light at this wheel, for example
                            const auto row = rowLike(list, source, value.pair);
                            if (!row)
                                return fail(ErrorCode::Unsupported, "this car of the game knows nothing of {}", input.name);
                            value.pair = *row;
                        }
                    }
                set.type = typeFrom(home, type);
                values.bytes += type.size;
                stream.values.first = static_cast<std::uint32_t>(values.sets.size());
                values.sets.push_back(std::move(set));
                if (pass > 0) {
                    stream.buffer = pattern.streams[pass].buffer;
                    stream.offset = pattern.streams[pass].offset;
                }
            }
            if (part.effect < from.m_scene->object.effects.items.size())
                part.effect = effectNamed(from.m_scene->object.effects.items[part.effect].name);
            part.declaration = declarationFrom(from, part.declaration);
            part.element = static_cast<std::uint32_t>(ours - m_elements.begin()) | (part.element & 0xFFFF0000);
            part.elementRow = {part.elementRow.version, elementRow(list, pattern.elementRow.second, static_cast<std::uint32_t>(ours - m_elements.begin())), pattern.elementRow.second};

            // Its corners and triangles.
            part.streams[0].buffer = cornersLike(home, *corners);
            scene::VertexBuffer& cornerBuffer = *cornersOf(list, part);
            part.streams[0].offset = cornerBuffer.count * cornerBuffer.stride;
            cornerBuffer.blob.data.resize(part.streams[0].offset);
            cornerBuffer.blob.data.append_range(ByteSpan(corners->blob.data).subspan(first, size));
            cornerBuffer.count += static_cast<std::uint32_t>(span);
            part.indexBuffer = pattern.indexBuffer;
            scene::IndexBuffer& indexBuffer = *indicesOf(list, part);
            indexBuffer.blob.data.resize(std::size_t{indexBuffer.count} * 2);
            std::map<std::pair<std::uint32_t, std::uint32_t>, std::uint32_t> places; // (its levels can share them)
            for (scene::Range& range : part.ranges) {
                if (range.count == 0)
                    continue;
                if ((std::size_t{range.start} + range.count) * 2 > indices->blob.data.size())
                    return fail(ErrorCode::OutOfBounds, "a wheel has triangles that aren't there");
                const auto [known, isNew] = places.try_emplace({range.start, range.count}, indexBuffer.count);
                if (isNew) {
                    indexBuffer.blob.data.append_range(ByteSpan(indices->blob.data).subspan(std::size_t{range.start} * 2, std::size_t{range.count} * 2));
                    indexBuffer.count += range.count;
                }
                range.start = known->second;
            }
            scene::Bounds bounds = p < source.bounds.items.size() ? source.bounds.items[p] : scene::Bounds{};
            for (std::size_t axis = 0; axis < 6; ++axis)
                bounds.box[axis] += ours->position[axis % 3] - theirs.position[axis % 3];
            insert(home, bucketOf(source, p), std::move(part), bounds);
        }
    }
    return std::vector<std::string>(homeless.begin(), homeless.end());
}

void CarModel::moveWheels(const std::array<Point, 2>& hubs)
{
    std::map<std::uint32_t, Point> moved; // mark -> new place
    const auto isCorner = [](const PartName& name) { return name.isAtWheel() && (name.place.starts_with("front") || name.place.starts_with("back")); };
    const auto hubOf = [&](const PartName& name) {
        const auto hub = std::ranges::find_if(m_elements, [&](const Element& e) { return e.meaning.kind == "wheel" && e.meaning.place == name.place; });
        return hub != m_elements.end() ? hub->position : Point{};
    };
    std::map<std::string, Point> before;
    for (const Element& element : m_elements)
        if (isCorner(element.meaning))
            before.try_emplace(element.meaning.place, hubOf(element.meaning));
    for (std::size_t i = 0; i < m_elements.size(); ++i) {
        Element& element = m_elements[i];
        if (!isCorner(element.meaning) || !before.contains(element.meaning.place))
            continue;
        Point hub = hubs[element.meaning.place.starts_with("front") ? 0 : 1];
        if (element.meaning.place.ends_with("left"))
            hub[0] = -hub[0];
        element.position = sum(element.position, difference(hub, before.at(element.meaning.place)));
        storeArray(m_rows, i * kElementRow + 40, element.position);
        moved.emplace(element.tag, element.position);
    }
    ShapeReader shapes(m_shapes);
    if (!shapes.read())
        return;
    for (const Body& body : shapes.bodies)
        if (const auto place = moved.find(body.tag); place != moved.end())
            storeArray(m_shapes, body.place, place->second);
}

Result<void> CarModel::stretchShapes(const Box& before, const Box& now)
{
    const auto stretched = [&](Point p) {
        for (std::size_t axis = 0; axis < 3; ++axis)
            p[axis] = now.low[axis] + (p[axis] - before.low[axis]) / std::max(before.size(axis), 1e-3f) * now.size(axis);
        return p;
    };
    ShapeReader shapes(m_shapes);
    if (auto read = shapes.read(); !read)
        return read;
    std::set<std::uint32_t> wheels;
    for (const Element& element : m_elements)
        if (element.meaning.isAtWheel())
            wheels.insert(element.tag);
    for (const Hull& hull : shapes.hulls)
        for (std::size_t i = 0; i < hull.count && !wheels.contains(hull.tag); ++i) {
            const std::size_t at = hull.corners + 12 * i;
            storeArray(m_shapes, at, hull.fromCar(stretched(hull.inCar(loadArray<float, 3>(m_shapes, at)))));
        }
    for (std::size_t l = 0; l < m_lists.size(); ++l)
        for (const scene::Geometry& part : listOf(l).parts.items) {
            scene::VertexBuffer* buffer = cornersOf(listOf(l), part);
            if (!buffer || !isShadow(*buffer) || buffer->elements.front().type != scene::VertexElement::kFloat3)
                continue;
            for (std::size_t i = 0; i < spanOf(part); ++i) {
                const std::size_t at = part.streams[0].offset + i * buffer->stride;
                if (at + 12 <= buffer->blob.data.size())
                    storeArray(buffer->blob.data, at, stretched(loadArray<float, 3>(buffer->blob.data, at)));
            }
        }
    return {};
}

// ---- saving --------------------------------------------------------------------------------------------------------

/// Takes out of the buffers what nothing draws any more.
void CarModel::compact()
{
    std::map<scene::VertexBuffer*, std::vector<scene::Geometry*>> byCorners;
    std::map<scene::IndexBuffer*, std::vector<scene::Geometry*>> byIndices;
    for (std::size_t l = 0; l < m_lists.size(); ++l)
        for (auto* parts : {&listOf(l).parts, &listOf(l).geometry})
            for (scene::Geometry& part : parts->items) {
                if (scene::VertexBuffer* buffer = cornersOf(listOf(l), part); buffer && buffer->stride)
                    byCorners[buffer].push_back(&part);
                if (scene::IndexBuffer* buffer = indicesOf(listOf(l), part))
                    byIndices[buffer].push_back(&part);
            }
    for (auto& [buffer, parts] : byCorners) {
        std::ranges::stable_sort(parts, {}, [](const scene::Geometry* part) { return part->streams[0].offset; });
        ByteBuffer kept;
        std::map<std::size_t, std::size_t> sizes, places; // by their first corner, which parts can share
        for (const scene::Geometry* part : parts) {
            std::size_t& size = sizes[part->streams[0].offset];
            size = std::max(size, std::size_t{spanOf(*part)} * buffer->stride);
        }
        for (const auto& [from, size] : sizes) {
            if (from + size > buffer->blob.data.size() && size)
                return; // (not understood: better leave it alone)
            places[from] = kept.size();
            if (size)
                kept.append_range(ByteSpan(buffer->blob.data).subspan(from, size));
        }
        for (scene::Geometry* part : parts)
            part->streams[0].offset = static_cast<std::uint32_t>(places.at(part->streams[0].offset));
        buffer->count = static_cast<std::uint32_t>(kept.size() / buffer->stride);
        buffer->blob.data = std::move(kept);
    }
    for (auto& [buffer, parts] : byIndices) {
        const std::size_t width = buffer->format ? 4 : 2;
        const auto first = [](const scene::Geometry* part) {
            std::uint32_t start = 0xFFFFFFFF;
            for (const scene::Range& range : part->ranges)
                if (range.count)
                    start = std::min(start, range.start);
            return start;
        };
        std::ranges::stable_sort(parts, {}, first);
        ByteBuffer kept;
        std::map<std::pair<std::size_t, std::size_t>, std::size_t> places;
        for (scene::Geometry* part : parts)
            for (scene::Range& range : part->ranges) {
                const std::size_t from = range.start * width, size = range.count * width;
                if (size == 0) {
                    range.start = static_cast<std::uint32_t>(kept.size() / width);
                    continue;
                }
                if (from + size > buffer->blob.data.size())
                    return;
                const auto [place, isNew] = places.try_emplace({from, size}, kept.size());
                if (isNew)
                    kept.append_range(ByteSpan(buffer->blob.data).subspan(from, size));
                range.start = static_cast<std::uint32_t>(place->second / width);
            }
        buffer->count = static_cast<std::uint32_t>(kept.size() / width);
        buffer->blob.data = std::move(kept);
    }
}

/// Blur asks Direct3D for a buffer of the size in the file, Direct3D refuses a size of zero, and the game stops. So every buffer
/// gets the room for one triangle at least.
void CarModel::fillEmptyBuffers()
{
    constexpr std::uint32_t kLeast = 3;
    for (scene::Package& package : m_scene->packages)
        for (scene::PackageLevel& level : package.levels) {
            for (scene::VertexBuffer& buffer : level.vertexBuffers.items)
                if (buffer.count == 0) {
                    buffer.count = kLeast;
                    buffer.blob.data.assign(std::size_t{kLeast} * buffer.stride, std::byte{0});
                }
            for (scene::IndexBuffer& buffer : level.indexBuffers.items)
                if (buffer.count == 0) {
                    buffer.count = kLeast;
                    buffer.blob.data.assign(std::size_t{kLeast} * (buffer.format ? 4 : 2), std::byte{0});
                }
        }
}

/// Pictures that only the parts had that are gone: a few pixels are left of them, because everything goes by their number.
void CarModel::shrinkUnusedPictures()
{
    std::set<std::uint32_t> used;
    for (std::size_t l = 0; l < m_lists.size(); ++l) {
        const scene::RenderList& list = listOf(l);
        const std::vector<scene::ValueSet>& sets = valuesOf(l).sets;
        for (const auto* parts : {&list.parts, &list.geometry})
            for (const scene::Geometry& part : parts->items)
                for (const scene::Stream& stream : part.streams) {
                    if (spanOf(part) == 0 || stream.values.first >= sets.size())
                        continue;
                    const scene::ValueSet& set = sets[stream.values.first];
                    std::size_t next = 0;
                    for (const scene::MaterialInput& input : list.materials.types[set.type].inputs)
                        for (std::uint32_t k = 0; k < input.count && next < set.values.size(); ++k, ++next)
                            if (input.type == scene::MaterialInput::kTexture)
                                if (const auto slot = loadScalar<std::uint32_t>(set.values[next].raw, 0);
                                    slot < list.textures.items.size() && list.textures.items[slot].package == scene::Index::kNone)
                                    used.insert(list.textures.items[slot].item);
                }
        if (!list.draws.items.empty() || !list.instanced.items.empty())
            return; // (these have pictures, too)
    }
    std::vector<scene::Texture>& textures = m_scene->object.textures;
    for (std::uint32_t i = 0; i < textures.size(); ++i) {
        if (used.contains(i) || textures[i].data.size() <= 64)
            continue;
        const std::array<std::uint32_t, 7> head{4, 4, 1, 1, image::toD3DFormat(image::PixelFormat::BC1), 0, 3};
        textures[i].data.assign(sizeof(head) + image::surfaceSize(image::PixelFormat::BC1, 4, 4), std::byte{0});
        storeArray(textures[i].data, 0, head);
    }
}

/// The file says with boxes where everything is. The game goes by them to leave out what can't be seen.
Result<void> CarModel::refreshBoxes()
{
    std::vector<Box> boxes(m_elements.size());
    eachDrawn([&](std::size_t element, std::span<const Point> points) {
        for (const Point& point : points)
            boxes[element].include(point);
    });
    ShapeReader shapes(m_shapes);
    if (auto read = shapes.read(); !read)
        return read;
    for (const Hull& hull : shapes.hulls)
        for (std::size_t e = 0; e < m_elements.size(); ++e)
            if (m_elements[e].tag == hull.tag && !m_elements[e].name.starts_with("unused_"))
                for (std::size_t i = 0; i < hull.count; ++i) {
                    const Point p = hull.inCar(loadArray<float, 3>(m_shapes, hull.corners + 12 * i));
                    boxes[e].include(turnedBack(difference(p, m_elements[e].position), m_elements[e].rotation));
                }
    for (std::size_t i = 0; i < m_elements.size(); ++i) {
        if (!boxes[i].empty())
            m_elements[i].box = boxes[i];
        storeBox(m_rows, i * kElementRow + 52, m_elements[i].box);
    }

    // The groups that the elements are in, and the whole file.
    Box whole;
    for (std::size_t at = 0; at < m_groups.size(); at += kGroupRow) {
        const std::size_t count = loadScalar<std::uint32_t>(m_groups, at + 80), first = loadScalar<std::uint32_t>(m_groups, at + 84);
        Box group;
        for (std::size_t i = first; i < first + count && i < m_elements.size(); ++i) {
            const Box& own = m_elements[i].box;
            if (!isBox(own))
                continue;
            for (int corner = 0; corner < 8; ++corner)
                group.include(m_elements[i].inCar({corner & 1 ? own.high[0] : own.low[0], corner & 2 ? own.high[1] : own.low[1],
                                                   corner & 4 ? own.high[2] : own.low[2]}));
        }
        if (isBox(group))
            storeBox(m_groups, at + 48, group);
        if (const Box now = boxAt(m_groups, at + 48); isBox(now))
            include(whole, now);
    }
    if (isBox(whole))
        storeBox(m_header, 16, whole);

    // What is drawn: every part, the lists they are in, what holds the lists, and all of it.
    const auto set = [](scene::Bounds& bounds, const Box& box) {
        if (!isBox(box))
            return;
        std::ranges::copy(box.low, bounds.box.begin());
        std::ranges::copy(box.high, bounds.box.begin() + 3);
    };
    const auto boxIn = [](const scene::Bounds& bounds) {
        return Box{{bounds.box[0], bounds.box[1], bounds.box[2]}, {bounds.box[3], bounds.box[4], bounds.box[5]}};
    };
    for (std::size_t l = 0; l < m_lists.size(); ++l) {
        scene::RenderList& list = listOf(l);
        Box all;
        for (std::size_t p = 0; p < list.parts.items.size() && p < list.bounds.items.size(); ++p) {
            const scene::Geometry& part = list.parts.items[p];
            const std::size_t element = part.element & 0xFFFF;
            if (spanOf(part) == 0 && element < m_elements.size())
                set(list.bounds.items[p], m_elements[element].box);
            if (const Box box = boxIn(list.bounds.items[p]); isBox(box))
                include(all, box);
        }
        set(list.node.bounds, all);
    }
    Box everything;
    for (scene::Package& package : m_scene->packages)
        for (scene::Object& object : package.levels[0].objects.items) {
            if (!object.cull)
                continue;
            Box below;
            for (const scene::Index& child : object.cull->node.nodes)
                if (child.package < m_scene->packages.size() && child.item < m_scene->packages[child.package].levels[0].objects.items.size())
                    if (const auto& held = m_scene->packages[child.package].levels[0].objects.items[child.item]; held.list)
                        include(below, boxIn(held.list->node.bounds));
            set(object.cull->bounds, below);
            if (const Box box = boxIn(object.cull->bounds); isBox(box))
                include(everything, box);
        }
    set(m_scene->object.root.bounds, everything);
    return {};
}

Result<ByteBuffer> CarModel::save()
{
    compact();
    shrinkUnusedPictures();
    fillEmptyBuffers();
    if (auto done = refreshBoxes(); !done)
        return std::unexpected(done.error());

    ByteBuffer names, pool;
    const auto put = [](ByteBuffer& out, std::size_t value) {
        out.resize(out.size() + 4);
        storeScalar(out, out.size() - 4, static_cast<std::uint32_t>(value));
    };
    put(names, m_names.size());
    for (const std::string& name : m_names) {
        put(names, pool.size());
        pool.append_range(asBytes(name));
        pool.push_back(std::byte{0});
    }
    put(names, pool.size());
    names.append_range(pool);

    ByteBuffer file = m_file;
    auto done = replacePayload(file, m_wayToScene, scene::write(*m_scene));
    if (done && !m_shapes.empty())
        done = replacePayload(file, {"Coll"}, m_shapes);
    for (const auto& [name, table] : {std::pair("Element", &m_rows), std::pair("Models", &m_groups), std::pair("StrTab", &names),
                                      std::pair("Header", &m_header)})
        if (done)
            done = replacePayload(file, {"MdlDat", name}, *table);
    if (!done)
        return std::unexpected(done.error());
    return file;
}

Result<ByteBuffer> withPicturesNamed(ByteSpan file, const std::map<std::string, std::string>& names)
{
    ByteBuffer out(file.begin(), file.end());
    const auto root = parseChunkFile(out);
    std::vector<std::string> way;
    if (!root || !wayTo(*root, "Scene", way))
        return root ? fail(ErrorCode::InvalidFormat, "this is no 3D model") : std::unexpected(root.error());
    auto scene = scene::read(payloadOf(out, *pathTo(*root, way).back()));
    if (!scene)
        return std::unexpected(scene.error());
    bool isChanged = false;
    const auto rename = [&](std::string& name) {
        if (const auto now = names.find(toLower(name)); now != names.end()) {
            name = now->second;
            isChanged = true;
        }
    };
    for (scene::Texture& texture : scene->object.textures) {
        rename(texture.name);
        rename(texture.sameName);
    }
    for (scene::Package& package : scene->packages)
        for (scene::PackageLevel& level : package.levels)
            for (scene::StreamedTexture& texture : level.textures)
                rename(texture.name);
    if (!isChanged)
        return out;
    if (auto done = replacePayload(out, way, scene::write(*scene)); !done)
        return std::unexpected(done.error());
    return out;
}

} // namespace viewer::games::blur
