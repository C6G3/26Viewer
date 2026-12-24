// Collision ("bounds") of GTA V. Offsets after CodeWalker's Bounds.cs; see docs/formats/gta5.md.

#include "Bounds.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <numbers>
#include <optional>

namespace viewer::games::gta5 {

namespace {

using Vector = std::array<float, 3>;

/// The surfaces of the game, in the order of common.rpf/data/materials/materials.dat.
constexpr std::string_view kSurfaces[] = {
    "DEFAULT", "CONCRETE", "CONCRETE_POTHOLE", "CONCRETE_DUSTY", "TARMAC",
    "TARMAC_PAINTED", "TARMAC_POTHOLE", "RUMBLE_STRIP", "BREEZE_BLOCK", "ROCK",
    "ROCK_MOSSY", "STONE", "COBBLESTONE", "BRICK", "MARBLE",
    "PAVING_SLAB", "SANDSTONE_SOLID", "SANDSTONE_BRITTLE", "SAND_LOOSE", "SAND_COMPACT",
    "SAND_WET", "SAND_TRACK", "SAND_UNDERWATER", "SAND_DRY_DEEP", "SAND_WET_DEEP",
    "ICE", "ICE_TARMAC", "SNOW_LOOSE", "SNOW_COMPACT", "SNOW_DEEP",
    "SNOW_TARMAC", "GRAVEL_SMALL", "GRAVEL_LARGE", "GRAVEL_DEEP", "GRAVEL_TRAIN_TRACK",
    "DIRT_TRACK", "MUD_HARD", "MUD_POTHOLE", "MUD_SOFT", "MUD_UNDERWATER",
    "MUD_DEEP", "MARSH", "MARSH_DEEP", "SOIL", "CLAY_HARD",
    "CLAY_SOFT", "GRASS_LONG", "GRASS", "GRASS_SHORT", "HAY",
    "BUSHES", "TWIGS", "LEAVES", "WOODCHIPS", "TREE_BARK",
    "METAL_SOLID_SMALL", "METAL_SOLID_MEDIUM", "METAL_SOLID_LARGE", "METAL_HOLLOW_SMALL", "METAL_HOLLOW_MEDIUM",
    "METAL_HOLLOW_LARGE", "METAL_CHAINLINK_SMALL", "METAL_CHAINLINK_LARGE", "METAL_CORRUGATED_IRON", "METAL_GRILLE",
    "METAL_RAILING", "METAL_DUCT", "METAL_GARAGE_DOOR", "METAL_MANHOLE", "WOOD_SOLID_SMALL",
    "WOOD_SOLID_MEDIUM", "WOOD_SOLID_LARGE", "WOOD_SOLID_POLISHED", "WOOD_FLOOR_DUSTY", "WOOD_HOLLOW_SMALL",
    "WOOD_HOLLOW_MEDIUM", "WOOD_HOLLOW_LARGE", "WOOD_CHIPBOARD", "WOOD_OLD_CREAKY", "WOOD_HIGH_DENSITY",
    "WOOD_LATTICE", "CERAMIC", "ROOF_TILE", "ROOF_FELT", "FIBREGLASS",
    "TARPAULIN", "PLASTIC", "PLASTIC_HOLLOW", "PLASTIC_HIGH_DENSITY", "PLASTIC_CLEAR",
    "PLASTIC_HOLLOW_CLEAR", "PLASTIC_HIGH_DENSITY_CLEAR", "FIBREGLASS_HOLLOW", "RUBBER", "RUBBER_HOLLOW",
    "LINOLEUM", "LAMINATE", "CARPET_SOLID", "CARPET_SOLID_DUSTY", "CARPET_FLOORBOARD",
    "CLOTH", "PLASTER_SOLID", "PLASTER_BRITTLE", "CARDBOARD_SHEET", "CARDBOARD_BOX",
    "PAPER", "FOAM", "FEATHER_PILLOW", "POLYSTYRENE", "LEATHER",
    "TVSCREEN", "SLATTED_BLINDS", "GLASS_SHOOT_THROUGH", "GLASS_BULLETPROOF", "GLASS_OPAQUE",
    "PERSPEX", "CAR_METAL", "CAR_PLASTIC", "CAR_SOFTTOP", "CAR_SOFTTOP_CLEAR",
    "CAR_GLASS_WEAK", "CAR_GLASS_MEDIUM", "CAR_GLASS_STRONG", "CAR_GLASS_BULLETPROOF", "CAR_GLASS_OPAQUE",
    "WATER", "BLOOD", "OIL", "PETROL", "FRESH_MEAT",
    "DRIED_MEAT", "EMISSIVE_GLASS", "EMISSIVE_PLASTIC", "VFX_METAL_ELECTRIFIED", "VFX_METAL_WATER_TOWER",
    "VFX_METAL_STEAM", "VFX_METAL_FLAME", "PHYS_NO_FRICTION", "PHYS_GOLF_BALL", "PHYS_TENNIS_BALL",
    "PHYS_CASTER", "PHYS_CASTER_RUSTY", "PHYS_CAR_VOID", "PHYS_PED_CAPSULE", "PHYS_ELECTRIC_FENCE",
    "PHYS_ELECTRIC_METAL", "PHYS_BARBED_WIRE", "PHYS_POOLTABLE_SURFACE", "PHYS_POOLTABLE_CUSHION", "PHYS_POOLTABLE_BALL",
    "BUTTOCKS", "THIGH_LEFT", "SHIN_LEFT", "FOOT_LEFT", "THIGH_RIGHT",
    "SHIN_RIGHT", "FOOT_RIGHT", "SPINE0", "SPINE1", "SPINE2",
    "SPINE3", "CLAVICLE_LEFT", "UPPER_ARM_LEFT", "LOWER_ARM_LEFT", "HAND_LEFT",
    "CLAVICLE_RIGHT", "UPPER_ARM_RIGHT", "LOWER_ARM_RIGHT", "HAND_RIGHT", "NECK",
    "HEAD", "ANIMAL_DEFAULT", "CAR_ENGINE", "PUDDLE", "CONCRETE_PAVEMENT",
    "BRICK_PAVEMENT", "PHYS_DYNAMIC_COVER_BOUND", "VFX_WOOD_BEER_BARREL", "WOOD_HIGH_FRICTION", "ROCK_NOINST",
    "BUSHES_NOINST", "METAL_SOLID_ROAD_SURFACE", "TEMP_01", "TEMP_02", "TEMP_03",
    "TEMP_04", "TEMP_05", "TEMP_06", "TEMP_07", "TEMP_08",
    "TEMP_09", "TEMP_10", "TEMP_11", "TEMP_12", "TEMP_13",
    "TEMP_14", "TEMP_15", "TEMP_16", "TEMP_17", "TEMP_18",
    "TEMP_19", "TEMP_20", "TEMP_21", "TEMP_22", "TEMP_23",
    "TEMP_24", "TEMP_25", "TEMP_26", "TEMP_27", "TEMP_28",
    "TEMP_29", "TEMP_30",
};

Vector add(const Vector& a, const Vector& b) noexcept { return {a[0] + b[0], a[1] + b[1], a[2] + b[2]}; }
Vector sub(const Vector& a, const Vector& b) noexcept { return {a[0] - b[0], a[1] - b[1], a[2] - b[2]}; }
Vector scale(const Vector& a, float f) noexcept { return {a[0] * f, a[1] * f, a[2] * f}; }
Vector cross(const Vector& a, const Vector& b) noexcept
{
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}
float length(const Vector& a) noexcept { return std::hypot(a[0], a[1], a[2]); }
Vector unit(const Vector& a) noexcept
{
    const float l = length(a);
    return l > 0 ? scale(a, 1 / l) : Vector{0, 0, 1};
}

/// Draws the simple shapes with triangles.
class Shaper {
public:
    explicit Shaper(CollisionPiece& piece) noexcept : m_piece(piece) {}

    void box(const std::array<Vector, 8>& corners)
    {
        // Corner i has the high x with bit 0, the high y with bit 1, the high z with bit 2.
        static constexpr std::array<std::array<std::uint32_t, 4>, 6> kSides{
            {{0, 2, 3, 1}, {4, 5, 7, 6}, {0, 1, 5, 4}, {2, 6, 7, 3}, {0, 4, 6, 2}, {1, 3, 7, 5}}};
        const std::uint32_t base = begin();
        for (const Vector& corner : corners)
            point(corner);
        for (const auto& side : kSides)
            quad(base + side[0], base + side[1], base + side[2], base + side[3]);
    }
    /// A round body from `from` to `to`: a cylinder, or with round ends (a ball when both are the same).
    void round(const Vector& from, const Vector& to, float radius, bool roundEnds)
    {
        const Vector axis = unit(sub(to, from));
        const Vector side = unit(cross(axis, std::abs(axis[2]) < 0.9f ? Vector{0, 0, 1} : Vector{1, 0, 0}));
        const Vector other = cross(axis, side);
        struct Ring {
            Vector centre;
            float radius;
        };
        std::vector<Ring> rings;
        const int steps = roundEnds ? 5 : 1;
        for (int i = 0; i <= steps; ++i) {
            const float angle = roundEnds ? std::numbers::pi_v<float> / 2 * static_cast<float>(i) / steps : static_cast<float>(i);
            rings.push_back(roundEnds ? Ring{sub(from, scale(axis, radius * std::cos(angle))), radius * std::sin(angle)}
                                      : Ring{from, i == 0 ? 0 : radius});
        }
        for (int i = steps; i >= 0; --i) {
            const float angle = roundEnds ? std::numbers::pi_v<float> / 2 * static_cast<float>(i) / steps : static_cast<float>(i);
            rings.push_back(roundEnds ? Ring{add(to, scale(axis, radius * std::cos(angle))), radius * std::sin(angle)}
                                      : Ring{to, i == 0 ? 0 : radius});
        }
        constexpr std::uint32_t kAround = 20;
        const std::uint32_t base = begin();
        for (const Ring& ring : rings)
            for (std::uint32_t i = 0; i < kAround; ++i) {
                const float angle = 2 * std::numbers::pi_v<float> * static_cast<float>(i) / kAround;
                point(add(ring.centre, add(scale(side, ring.radius * std::cos(angle)), scale(other, ring.radius * std::sin(angle)))));
            }
        for (std::uint32_t r = 0; r + 1 < rings.size(); ++r)
            for (std::uint32_t i = 0; i < kAround; ++i) {
                const std::uint32_t next = (i + 1) % kAround;
                quad(base + r * kAround + i, base + r * kAround + next, base + (r + 1) * kAround + next,
                     base + (r + 1) * kAround + i);
            }
    }
    void triangle(const Vector& a, const Vector& b, const Vector& c)
    {
        const std::uint32_t base = begin();
        point(a);
        point(b);
        point(c);
        m_piece.indices.insert(m_piece.indices.end(), {base, base + 1, base + 2});
    }

private:
    [[nodiscard]] std::uint32_t begin() const noexcept
    {
        return static_cast<std::uint32_t>(m_piece.positions.size() / 3);
    }
    void point(const Vector& p) { m_piece.positions.insert(m_piece.positions.end(), p.begin(), p.end()); }
    void quad(std::uint32_t a, std::uint32_t b, std::uint32_t c, std::uint32_t d)
    {
        m_piece.indices.insert(m_piece.indices.end(), {a, b, c, a, c, d});
    }
    CollisionPiece& m_piece;
};

/// A mesh of triangles and simple shapes between numbered points ("Geometry", with or without a tree).
void readGeometry(const Resource& r, std::size_t at, CollisionShape& shape)
{
    const Vector quantum = r.vector(at + 0x90);
    const Vector centre = r.vector(at + 0xA0);
    const std::size_t points = r.follow(at + 0xB0);
    const std::size_t pointCount = r.get<std::uint32_t>(at + 0xD0);
    const std::size_t polygons = r.follow(at + 0x88);
    const std::size_t polygonCount = r.get<std::uint32_t>(at + 0xD4);
    const std::size_t materials = r.follow(at + 0xF0);
    const std::size_t materialCount = r.get<std::uint8_t>(at + 0x120);
    const std::size_t materialOf = r.follow(at + 0x118);
    if (!r.inside(points, 6 * pointCount) || !r.inside(polygons, 16 * polygonCount))
        return;
    const auto pointAt = [&](std::size_t i) -> Vector {
        i = std::min(i, pointCount - 1);
        Vector out;
        for (std::size_t c = 0; c < 3; ++c)
            out[c] = static_cast<float>(r.get<std::int16_t>(points + 6 * i + 2 * c)) * quantum[c] + centre[c];
        return out;
    };
    std::map<std::uint8_t, CollisionPiece> byMaterial;
    for (std::size_t i = 0; i < polygonCount && pointCount != 0; ++i) {
        const std::size_t p = polygons + 16 * i;
        const std::size_t slot = r.get<std::uint8_t>(materialOf + i);
        const auto material = slot < materialCount ? r.get<std::uint8_t>(materials + 8 * slot) : std::uint8_t{0};
        CollisionPiece& piece = byMaterial.try_emplace(material).first->second;
        piece.material = material;
        Shaper shaper(piece);
        const auto number = [&](std::size_t offset) -> std::size_t { return r.get<std::uint16_t>(p + offset); };
        switch (r.get<std::uint8_t>(p) & 7) {
        case 0: // triangle (the top bit of a point's number has another use)
            shaper.triangle(pointAt(number(4) & 0x7FFF), pointAt(number(6) & 0x7FFF), pointAt(number(8) & 0x7FFF));
            break;
        case 1: { // ball
            const Vector middle = pointAt(number(2));
            shaper.round(middle, add(middle, {0, 0, 1e-5f}), r.get<float>(p + 4), true);
            break;
        }
        case 2: shaper.round(pointAt(number(2)), pointAt(number(8)), r.get<float>(p + 4), true); break;
        case 3: { // box: four of its corners, no two on one edge
            const Vector a = pointAt(number(4)), b = pointAt(number(6)), c = pointAt(number(8)), d = pointAt(number(10));
            const Vector middle = scale(add(add(a, b), add(c, d)), 0.25f);
            const auto opposite = [&](const Vector& v) { return sub(scale(middle, 2), v); };
            shaper.box({a, opposite(d), opposite(c), b, opposite(b), c, d, opposite(a)});
            break;
        }
        case 4: shaper.round(pointAt(number(2)), pointAt(number(8)), r.get<float>(p + 4), false); break;
        default: break;
        }
    }
    for (auto& [material, piece] : byMaterial)
        shape.pieces.push_back(std::move(piece));
}

std::optional<CollisionShape> readShape(const Resource& r, std::size_t at)
{
    if (!r.inside(at, 0x70))
        return std::nullopt;
    CollisionShape shape;
    shape.boxMax = r.vector(at + 0x20);
    shape.margin = r.get<float>(at + 0x2C);
    shape.boxMin = r.vector(at + 0x30);
    const Vector centre = r.vector(at + 0x50);
    const float radius = r.get<float>(at + 0x14);
    CollisionPiece piece;
    piece.material = r.get<std::uint8_t>(at + 0x4C);
    Shaper shaper(piece);
    const Vector half = scale(sub(shape.boxMax, shape.boxMin), 0.5f);
    switch (r.get<std::uint8_t>(at + 0x10)) {
    case 0:
        shape.kind = "Sphere";
        shaper.round(centre, add(centre, {0, 0, 1e-5f}), radius, true);
        break;
    case 1: { // stands along y
        shape.kind = "Capsule";
        const float straight = std::max(radius - shape.margin, 1e-5f);
        shaper.round(sub(centre, {0, straight, 0}), add(centre, {0, straight, 0}), shape.margin, true);
        break;
    }
    case 3: {
        shape.kind = "Box";
        std::array<Vector, 8> corners;
        for (std::size_t i = 0; i < 8; ++i)
            corners[i] = {(i & 1) != 0 ? shape.boxMax[0] : shape.boxMin[0], (i & 2) != 0 ? shape.boxMax[1] : shape.boxMin[1],
                          (i & 4) != 0 ? shape.boxMax[2] : shape.boxMin[2]};
        shaper.box(corners);
        break;
    }
    case 4:
        shape.kind = "Geometry";
        readGeometry(r, at, shape);
        break;
    case 8:
        shape.kind = "GeometryBVH";
        readGeometry(r, at, shape);
        break;
    case 12: // a wheel: turns about x
        shape.kind = "Disc";
        shaper.round(sub(centre, {std::max(shape.margin, 1e-4f), 0, 0}), add(centre, {std::max(shape.margin, 1e-4f), 0, 0}),
                     radius, false);
        break;
    case 13: // stands along y
        shape.kind = "Cylinder";
        shaper.round(sub(centre, {0, half[1], 0}), add(centre, {0, half[1], 0}), half[0], false);
        break;
    case 15: shape.kind = "Cloth"; break;
    default: shape.kind = "Unknown"; break;
    }
    if (!piece.indices.empty())
        shape.pieces.push_back(std::move(piece));
    return shape;
}

} // namespace

std::vector<CollisionShape> readCollision(const Resource& r, std::size_t at)
{
    std::vector<CollisionShape> out;
    if (!r.inside(at, 0x70))
        return out;
    if (r.get<std::uint8_t>(at + 0x10) != 10) {
        if (auto shape = readShape(r, at))
            out.push_back(std::move(*shape));
        return out;
    }
    // A composite: a list of shapes, each with its place and two sets of flags.
    const std::size_t shapes = r.follow(at + 0x70);
    const std::size_t places = r.follow(at + 0x78);
    const std::size_t flags = r.follow(at + 0x90);
    const std::size_t count = r.get<std::uint16_t>(at + 0xA0);
    for (std::size_t i = 0; i < count; ++i) {
        CollisionShape shape = readShape(r, r.follow(shapes + 8 * i)).value_or(CollisionShape{});
        shape.flags = r.get<std::uint32_t>(flags + 8 * i);
        shape.touches = r.get<std::uint32_t>(flags + 8 * i + 4);
        if (places != Resource::kNowhere) {
            Matrix43 place;
            for (std::size_t row = 0; row < 4; ++row)
                std::ranges::copy(r.vector(places + 64 * i + 16 * row), place.begin() + static_cast<std::ptrdiff_t>(3 * row));
            for (CollisionPiece& piece : shape.pieces)
                for (std::size_t v = 0; v + 2 < piece.positions.size(); v += 3) {
                    const auto moved = anim::apply(place, {piece.positions[v], piece.positions[v + 1], piece.positions[v + 2]});
                    std::ranges::copy(moved, piece.positions.begin() + static_cast<std::ptrdiff_t>(v));
                }
        }
        out.push_back(std::move(shape));
    }
    return out;
}

std::string_view surfaceName(std::uint8_t material) noexcept
{
    return material < std::size(kSurfaces) ? kSurfaces[material] : "UNKNOWN";
}

std::uint32_t surfaceColour(std::uint8_t material) noexcept
{
    const std::string_view name = surfaceName(material);
    const auto has = [&](std::string_view part) { return name.find(part) != std::string_view::npos; };
    if (has("GLASS"))
        return 0x7FC4DD;
    if (has("GRASS") || has("BUSH") || has("LEAVES") || has("TREE"))
        return 0x5E9A4B;
    if (has("SAND") || has("DIRT") || has("MUD") || has("CLAY") || has("SOIL"))
        return 0xB49363;
    if (has("WATER"))
        return 0x3E7FB8;
    if (has("TARMAC") || has("RUBBER"))
        return 0x5C5F66;
    if (has("CONCRETE") || has("STONE") || has("ROCK") || has("BRICK") || has("PAVING"))
        return 0x9A9A94;
    if (has("METAL") || has("CAR_"))
        return 0x7C8DA6;
    if (has("WOOD"))
        return 0x9C6B43;
    // The others get a colour of their own, always the same one.
    const std::uint32_t mixed = (material + 1u) * 2654435761u;
    return 0x606060 | (mixed >> 8 & 0x9F9F9F);
}

} // namespace viewer::games::gta5
