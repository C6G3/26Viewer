// A body from a .glb on one of the game's cars. How its materials look in the game follows what Blur Map Builder makes of them,
// so that a car looks as its maker knows it (csharp/src/Bmb.Core/Cars.cs, https://github.com/MdPro64/blur-map-builder).

#include "CarBody.hpp"

#include "ModelDecoder.hpp"

#include "viewer/core/FileTypes.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <format>
#include <map>
#include <numeric>
#include <set>
#include <tuple>

namespace viewer::games::blur {

namespace {

constexpr std::uint32_t kLargestPicture = 4096;
constexpr float kSamePlace = 0.001f; ///< Metres: corners this near to each other are one, when panes are told apart.

bool hasAny(std::string_view text, std::initializer_list<std::string_view> words)
{
    return std::ranges::any_of(words, [&](std::string_view word) { return text.contains(word); });
}

float toLight(float screen) noexcept
{
    return screen <= 0.04045f ? screen / 12.92f : std::pow((screen + 0.055f) / 1.055f, 2.4f);
}
std::uint8_t toScreen(float light) noexcept
{
    const float v = std::clamp(light, 0.0f, 1.0f);
    return static_cast<std::uint8_t>(std::lround(255 * (v <= 0.0031308f ? 12.92f * v : 1.055f * std::pow(v, 1 / 2.4f) - 0.055f)));
}

/// "e_door_left.001", as Blender calls the second one of a name, without the number.
std::string withoutNumber(std::string name)
{
    if (const std::size_t dot = name.rfind('.'); dot != std::string::npos && dot + 1 < name.size()
                                                  && std::ranges::all_of(name.substr(dot + 1), [](char c) { return c >= '0' && c <= '9'; }))
        name.resize(dot);
    return name;
}

struct Vec2 {
    float u = 0, v = 0;
};

/// A pane of the game's car. The cracks of broken glass are in one picture for all of them, each has its place there.
struct Pane {
    std::size_t element = 0;
    Point middle{}; ///< As a share of the car's box.
    Vec2 low{1e30f, 1e30f}, high{-1e30f, -1e30f};
};

/// What a surface of the body is.
struct Surface {
    CarModel::Look look;
    bool isGlass = false;
    bool isDull = false;
};

/// Everything that is drawn alike on one part.
struct Sheets {
    Surface surface;
    std::vector<CarModel::Corner> corners;
    std::vector<std::uint32_t> triangles;
    std::map<std::uint32_t, std::uint32_t> known; ///< The body's corner -> the number here.
};

class Fitter {
public:
    Fitter(CarModel& car, const Mesh& body, bool takesPaint) : m_car(car), m_body(body), m_takesPaint(takesPaint) {}

    Result<NewBody> fit(ByteSpan donor, const std::array<Point, 2>& hubs)
    {
        const auto exterior = m_car.find("e_exterior");
        if (!exterior)
            return fail(ErrorCode::Unsupported, "this car of the game has no body");
        m_exterior = *exterior;
        const auto isAtWheel = [](const CarModel::Element& e) { return e.meaning.isAtWheel(); };
        const Box before = m_car.boxOf([&](const CarModel::Element& e) { return !isAtWheel(e); });
        findPanes(donor, before);

        NewBody out;
        for (const Mesh::Part& part : m_body.parts)
            if (!part.shadow && !part.collision && !part.lods.empty())
                out.box.include(m_body, part);
        if (out.box.empty())
            return fail(ErrorCode::InvalidFormat, "there are no triangles in the body");
        m_box = out.box;
        std::set<std::size_t> own;
        std::map<std::tuple<std::size_t, int, int, std::array<float, 3>, std::array<float, 2>, bool>, Sheets> sheets;
        std::vector<std::uint32_t> glass; // corners of the body, three per triangle
        for (const Mesh::Part& part : m_body.parts) {
            if (part.shadow || part.collision || part.lods.empty() || part.lods.front().indexCount == 0)
                continue;
            const Surface surface = surfaceOf(part);
            const Mesh::Range range = part.lods.front();
            if (surface.isGlass) {
                glass.insert(glass.end(), m_body.indices.begin() + range.firstIndex, m_body.indices.begin() + range.firstIndex + range.indexCount);
                continue;
            }
            const std::size_t element = elementOf(part);
            own.insert(element);
            Sheets& sheet = sheets[{element, static_cast<int>(surface.look.kind), surface.look.picture, surface.look.colour, surface.look.mirror, surface.isDull}];
            sheet.surface = surface;
            for (std::uint32_t i = range.firstIndex; i + 2 < range.firstIndex + range.indexCount; i += 3)
                addTriangle(sheet, {m_body.indices[i], m_body.indices[i + 1], m_body.indices[i + 2]});
        }

        // Its wheels stay, unless the body has some itself.
        m_car.stopDrawing([&](const CarModel::Element& e) { return !isAtWheel(e) || own.contains(static_cast<std::size_t>(&e - m_car.elements().data())); });
        for (const auto& [key, sheet] : sheets)
            if (auto done = m_car.draw(std::get<0>(key), sheet.surface.look, sheet.corners, sheet.triangles); !done)
                return std::unexpected(done.error());
        out.glassTop = out.box.high[1] - 0.09f; // (as far below the roof as in the game's cars)
        if (!glass.empty())
            if (auto done = drawGlass(glass, out); !done)
                return std::unexpected(done.error());
        m_car.retireEmpty();
        m_car.moveWheels(hubs);
        if (auto done = m_car.stretchShapes(before, out.box); !done)
            return std::unexpected(done.error());
        auto model = m_car.save();
        if (!model)
            return std::unexpected(model.error());
        const auto check = ModelDecoder().decode(*model);
        if (!check)
            return fail(check.error().code, "the new model can't be read: {}", check.error().message);
        if (check->emptyBuffers)
            return fail(ErrorCode::InvalidFormat, "the new model has empty buffers, which the game doesn't take");
        out.model = std::move(*model);
        for (const std::string& name : m_missing)
            out.notes.push_back(std::format("{} is a fixed part of the body, because the car that lent its wheels has no such part", name));
        return out;
    }

private:
    [[nodiscard]] Point positionOf(std::uint32_t corner) const
    {
        const std::size_t v = std::size_t{corner} * 3;
        return {m_body.positions[v], m_body.positions[v + 1], m_body.positions[v + 2]};
    }

    [[nodiscard]] Point shareOf(const Point& p, const Box& box) const
    {
        Point out{};
        for (std::size_t axis = 0; axis < 3; ++axis)
            out[axis] = (p[axis] - box.low[axis]) / std::max(box.size(axis), 1e-3f);
        return out;
    }

    // ---- what goes where ----

    std::size_t elementOf(const Mesh::Part& part)
    {
        for (int node = part.node; node >= 0 && static_cast<std::size_t>(node) < m_body.nodes.size(); node = m_body.nodes[static_cast<std::size_t>(node)].parent) {
            const std::string name = withoutNumber(m_body.nodes[static_cast<std::size_t>(node)].name), small = toLower(name);
            if (PartName::of(name).kind.empty() && small != "e_exterior" && small != "e_interior")
                continue;
            if (const auto found = m_car.find(name))
                return *found;
            m_missing.insert(name);
        }
        return m_exterior;
    }

    Surface surfaceOf(const Mesh::Part& part)
    {
        const std::string name = toLower(part.material);
        const int texture = mesh::colourTexture(part);
        const Mesh::Part::Surface light = part.surface.value_or(Mesh::Part::Surface{.metallic = 0, .roughness = 0.6f});
        Surface out;
        const bool isSticker = texture >= 0 && hasAny(name, {"badge", "decal", "logo"});
        out.isGlass = (name.contains("glass") && !name.contains("mask") && !isSticker) || (light.opacity < 0.95f && texture < 0);
        if (out.isGlass)
            return out;
        const bool isShiny = hasAny(name, {"chrome", "mirror", "alloy"});
        out.isDull = !isShiny
                     && (hasAny(name, {"interior", "dashboard", "seat", "dull", "plastic", "rubber", "carpet", "fabric", "leather", "cloth", "matt",
                                       "mask", "alcantara", "trim"})
                         || (light.roughness >= 0.6f && light.metallic < 0.5f));
        if (m_takesPaint && texture < 0 && hasAny(name, {"carskin", "paint", "bodycolo", "bodywork"})) {
            out.look.kind = CarModel::Look::Kind::Paint;
            return out;
        }
        const float smooth = 1 - std::clamp(light.roughness, 0.0f, 1.0f), metal = std::clamp(light.metallic, 0.0f, 1.0f);
        out.look.mirror = {std::lerp(0.06f * smooth, 0.15f + 0.5f * smooth, metal), std::lerp(0.5f * smooth, 0.3f + 0.7f * smooth, metal)};
        std::array<float, 3> colour{};
        for (std::size_t i = 0; i < 3; ++i)
            colour[i] = toLight(static_cast<float>(part.color >> (16 - 8 * i) & 255) / 255);
        if (texture >= 0) {
            const bool hasHoles = part.alpha == Mesh::Part::Alpha::CutOut || part.alpha == Mesh::Part::Alpha::Blend;
            out.look.picture = pictureOf(texture, part.color, colour, hasHoles);
            if (hasHoles && out.look.picture >= 0)
                out.look.kind = CarModel::Look::Kind::CutOut;
        }
        if (out.look.picture < 0)
            out.look.colour = colour;
        return out;
    }

    /// A picture of the body in the car, in the colour that its material gives it. -1: it can't be read.
    int pictureOf(int texture, std::uint32_t colour, const std::array<float, 3>& light, bool hasHoles)
    {
        const auto [known, isNew] = m_pictures.try_emplace({texture, colour, hasHoles}, -1);
        if (!isNew)
            return known->second;
        auto image = mesh::textureImage(m_body.textures[static_cast<std::size_t>(texture)]);
        if (!image || image->width == 0 || image->height == 0)
            return -1;
        if (colour != 0xFFFFFF) {
            std::array<std::array<std::uint8_t, 256>, 3> mixed{};
            for (std::size_t c = 0; c < 3; ++c)
                for (std::size_t i = 0; i < 256; ++i)
                    mixed[c][i] = toScreen(toLight(static_cast<float>(i) / 255) * light[c]);
            for (std::size_t at = 0; at < image->rgba.size(); ++at)
                if (at % 4 != 3)
                    image->rgba[at] = mixed[at % 4][image->rgba[at]];
        }
        // The game's textures have sides of 4, 8, 16... pixels.
        const auto side = [](std::uint32_t size) { return std::clamp(std::bit_ceil(size), 4u, kLargestPicture); };
        if (side(image->width) != image->width || side(image->height) != image->height)
            *image = image::resized(*image, side(image->width), side(image->height));
        const auto surfaces = image::encodeSurfaces(*image, hasHoles ? image::PixelFormat::BC3 : image::PixelFormat::BC1,
                                                    image::fullMipCount(image->width, image->height));
        if (surfaces)
            known->second = m_car.addPicture(std::format("body_{}", m_pictures.size()), *surfaces);
        return known->second;
    }

    // ---- triangles ----

    void addTriangle(Sheets& sheet, const std::array<std::uint32_t, 3>& corners)
    {
        const Point a = positionOf(corners[0]), b = positionOf(corners[1]), c = positionOf(corners[2]);
        const Point ab{b[0] - a[0], b[1] - a[1], b[2] - a[2]}, ac{c[0] - a[0], c[1] - a[1], c[2] - a[2]};
        Point flat{ab[1] * ac[2] - ab[2] * ac[1], ab[2] * ac[0] - ab[0] * ac[2], ab[0] * ac[1] - ab[1] * ac[0]};
        const float size = std::hypot(flat[0], flat[1], flat[2]);
        if (!(size > 1e-12f))
            return; // (nothing to see of it)
        for (float& value : flat)
            value /= size;
        for (const std::uint32_t corner : corners) {
            Point normal{};
            if (std::size_t{corner} * 3 + 2 < m_body.normals.size())
                normal = {m_body.normals[std::size_t{corner} * 3], m_body.normals[std::size_t{corner} * 3 + 1], m_body.normals[std::size_t{corner} * 3 + 2]};
            const bool hasNormal = std::hypot(normal[0], normal[1], normal[2]) > 0.5f; // else it is a flat facet, as the format has it
            if (hasNormal)
                if (const auto known = sheet.known.find(corner); known != sheet.known.end()) {
                    sheet.triangles.push_back(known->second);
                    continue;
                }
            CarModel::Corner made{.position = positionOf(corner), .normal = hasNormal ? normal : flat};
            if (std::size_t{corner} * 2 + 1 < m_body.uvs.size())
                made.uv = {m_body.uvs[std::size_t{corner} * 2], m_body.uvs[std::size_t{corner} * 2 + 1]};
            made.light = CarModel::lightAt(made.normal, sheet.surface.isDull ? 0.0f : 1.0f);
            const auto number = static_cast<std::uint32_t>(sheet.corners.size());
            sheet.corners.push_back(made);
            sheet.triangles.push_back(number);
            if (hasNormal)
                sheet.known.emplace(corner, number);
        }
    }

    // ---- glass ----

    /// The windows and lamp covers of the game's car: only they can be seen through.
    void findPanes(ByteSpan donor, const Box& before)
    {
        const auto mesh = ModelDecoder().decode(donor);
        std::map<std::size_t, std::pair<Pane, Box>> found;
        for (const Mesh::Part& part : mesh ? mesh->parts : std::vector<Mesh::Part>()) {
            if (part.shadow || part.collision || part.node < 0 || part.lods.empty() || part.lods.front().indexCount == 0)
                continue;
            const auto element = m_car.find(mesh->nodes[static_cast<std::size_t>(part.node)].name);
            if (!element || !m_car.elements()[*element].meaning.isGlass())
                continue;
            auto& [pane, box] = found[*element];
            pane.element = *element;
            box.include(*mesh, part);
            for (std::uint32_t i = 0; i < part.lods.front().indexCount; ++i) {
                const std::size_t v = std::size_t{mesh->indices[part.lods.front().firstIndex + i]} * 2;
                if (v + 1 >= mesh->uvs.size())
                    break;
                pane.low = {std::min(pane.low.u, mesh->uvs[v]), std::min(pane.low.v, mesh->uvs[v + 1])};
                pane.high = {std::max(pane.high.u, mesh->uvs[v]), std::max(pane.high.v, mesh->uvs[v + 1])};
            }
        }
        for (auto& [element, both] : found) {
            both.first.middle = shareOf({both.second.middle(0), both.second.middle(1), both.second.middle(2)}, before);
            m_panes.push_back(both.first);
        }
    }

    /// Every piece of glass becomes the pane that is nearest to its place in the game's car. It breaks with that one.
    Result<void> drawGlass(const std::vector<std::uint32_t>& corners, NewBody& out)
    {
        if (m_panes.empty())
            return fail(ErrorCode::Unsupported, "the car that lends its wheels has no windows");
        // Pieces: triangles that touch.
        std::map<std::array<long, 3>, std::size_t> places;
        std::vector<std::size_t> placeOf, parent;
        for (const std::uint32_t corner : corners) {
            const Point p = positionOf(corner);
            const auto [known, isNew] = places.try_emplace({std::lround(p[0] / kSamePlace), std::lround(p[1] / kSamePlace), std::lround(p[2] / kSamePlace)}, parent.size());
            if (isNew)
                parent.push_back(parent.size());
            placeOf.push_back(known->second);
        }
        const auto rootOf = [&](std::size_t place) {
            while (parent[place] != place)
                place = parent[place] = parent[parent[place]];
            return place;
        };
        for (std::size_t i = 0; i + 2 < placeOf.size(); i += 3)
            for (std::size_t k = 1; k < 3; ++k)
                parent[rootOf(placeOf[i + k])] = rootOf(placeOf[i]);
        std::map<std::size_t, std::vector<std::uint32_t>> pieces;
        for (std::size_t i = 0; i + 2 < corners.size(); i += 3)
            pieces[rootOf(placeOf[i])].insert(pieces[rootOf(placeOf[i])].end(), corners.begin() + static_cast<std::ptrdiff_t>(i), corners.begin() + static_cast<std::ptrdiff_t>(i) + 3);

        std::map<std::size_t, Sheets> sheets; // by element
        out.glassTop = -1e30f;
        for (const auto& [root, piece] : pieces) {
            Box box;
            for (const std::uint32_t corner : piece)
                box.include(positionOf(corner));
            const Point middle = shareOf({box.middle(0), box.middle(1), box.middle(2)}, m_box);
            const Pane& pane = *std::ranges::min_element(m_panes, {}, [&](const Pane& other) {
                return std::hypot(middle[0] - other.middle[0], middle[1] - other.middle[1], middle[2] - other.middle[2]);
            });
            if (m_car.elements()[pane.element].meaning.isWindow())
                out.glassTop = std::max(out.glassTop, box.high[1]);
            Sheets& sheet = sheets[pane.element];
            sheet.surface.look.kind = CarModel::Look::Kind::Glass;
            sheet.known.clear(); // (its corners get places of their own in the picture of the cracks)
            const std::size_t first = sheet.corners.size();
            for (std::size_t i = 0; i + 2 < piece.size(); i += 3)
                addTriangle(sheet, {piece[i], piece[i + 1], piece[i + 2]});
            spread(std::span(sheet.corners).subspan(first), box, pane);
        }
        if (out.glassTop < -1e29f)
            out.glassTop = out.box.high[1] - 0.09f;
        for (const auto& [element, sheet] : sheets)
            if (auto done = m_car.draw(element, sheet.surface.look, sheet.corners, sheet.triangles); !done)
                return done;
        return {};
    }

    /// Lays a pane flat into the place that the game's pane has in the picture of the cracks.
    static void spread(std::span<CarModel::Corner> corners, const Box& box, const Pane& pane)
    {
        Point facing{};
        for (const CarModel::Corner& corner : corners)
            for (std::size_t axis = 0; axis < 3; ++axis)
                facing[axis] += std::abs(corner.normal[axis]);
        const auto flat = static_cast<std::size_t>(std::ranges::max_element(facing) - facing.begin());
        const std::size_t across = flat == 0 ? 2 : 0, down = flat == 1 ? 2 : 1;
        for (CarModel::Corner& corner : corners) {
            const auto share = [&](std::size_t axis) { return (corner.position[axis] - box.low[axis]) / std::max(box.size(axis), 1e-3f); };
            corner.uv = {std::lerp(pane.low.u, pane.high.u, share(across)), std::lerp(pane.high.v, pane.low.v, share(down))};
        }
    }

    CarModel& m_car;
    const Mesh& m_body;
    const bool m_takesPaint;
    Box m_box;
    std::size_t m_exterior = 0;
    std::vector<Pane> m_panes;
    std::map<std::tuple<int, std::uint32_t, bool>, int> m_pictures;
    std::set<std::string> m_missing;
};

} // namespace

Result<NewBody> withBody(ByteSpan car, const Mesh& body, const std::array<Point, 2>& hubs, bool takesPaint)
{
    auto model = CarModel::open(car);
    if (!model)
        return std::unexpected(model.error());
    return Fitter(*model, body, takesPaint).fit(car, hubs);
}

} // namespace viewer::games::blur
