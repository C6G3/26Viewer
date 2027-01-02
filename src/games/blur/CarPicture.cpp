#include "CarPicture.hpp"

#include "CarModel.hpp"
#include "CarSilhouette.hpp"
#include "MeshBuilder.hpp"

#include "viewer/core/FileTypes.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <tuple>
#include <vector>

namespace viewer::games::blur {

namespace {

using Vec = std::array<float, 3>;

constexpr std::uint32_t kFiner = 3;           ///< It is drawn that many times as large.
/// Where the camera of the game's own pictures stands and which way the car is from there, measured on the one of the
/// Koenigsegg: from the middle of the car, in lengths of it.
constexpr Vec kStand{-0.345f, 0.170f, 1.032f}, kToCar{0.620f, -0.049f, -0.783f};
constexpr float kWide = 0.90f, kHigh = 0.78f; ///< How much of the picture the car may take.
constexpr float kLampLight = 5;               ///< How much brighter a lamp is than its picture.
constexpr float kThroughWindow = 0.28f, kThroughCover = 0.85f; ///< How much one sees of what is behind the glass.
/// Thin things have a back of their own in the same place, which the game doesn't draw: here it is this much further away.
constexpr float kBehind = 1.0005f;
constexpr Vec kPlainPaint{0.05f, 0.23f, 0.62f}; ///< As light.
/// What is around the car is a little darker than in the 3D view: a bright sky in all of the glass and paint would leave no
/// colour in them.
constexpr float kDaylight = 0.8f, kMirrored = 0.7f;
/// How far it is turned, as cosine and sine: the trees of the street are in the windscreen then, and the lamps of the studio at its
/// edge. A picture that somebody brings along stands as in the 3D view.
constexpr std::array<float, 2> kStreetTurned{0.5f, -0.8660254f}, kStudioTurned{0, 1}, kNotTurned{1, 0};
/// Without anything around the car two lamps light it, and a soft light from above and below: as in the 3D view without reflections
/// (ModelCanvas.cpp). Chrome would be black then, so it gets this much of an even grey.
constexpr Vec kFromAbove{0.42f, 0.45f, 0.50f}, kFromBelow{0.20f, 0.19f, 0.18f};
constexpr float kEvenGrey = 0.5f;

Vec operator*(const Vec& a, float s) noexcept { return {a[0] * s, a[1] * s, a[2] * s}; }
Vec operator+(const Vec& a, const Vec& b) noexcept { return {a[0] + b[0], a[1] + b[1], a[2] + b[2]}; }
Vec operator-(const Vec& a, const Vec& b) noexcept { return {a[0] - b[0], a[1] - b[1], a[2] - b[2]}; }
float dot(const Vec& a, const Vec& b) noexcept { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
Vec unit(const Vec& a) noexcept
{
    const float length = std::sqrt(dot(a, a));
    return length > 1e-12f ? a * (1 / length) : Vec{0, 1, 0};
}

using image::toLight;
using image::toScreen;

float brightness(const Vec& light) noexcept { return dot(light, {0.2126f, 0.7152f, 0.0722f}); }

std::optional<Vec> lightOf(std::optional<std::uint32_t> colour)
{
    if (!colour)
        return std::nullopt;
    const auto part = [&](int shift) { return toLight(static_cast<float>(*colour >> shift & 255) / 255); };
    return Vec{part(16), part(8), part(0)};
}

bool isPaint(const Mesh::Part& part) { return toLower(part.shader).contains("_paint"); }

bool isDrawn(const Mesh::Part& part)
{
    return !part.shadow && !part.collision && !part.startHidden && !part.lods.empty() && part.lods.front().indexCount != 0;
}

PartName nameOf(const Mesh& car, const Mesh::Part& part)
{
    return part.node >= 0 && static_cast<std::size_t>(part.node) < car.nodes.size() ? PartName::of(car.nodes[static_cast<std::size_t>(part.node)].name) : PartName{};
}

/// How a part looks.
struct Look {
    Vec colour{};
    const Image* picture = nullptr;
    float usual = 0; ///< Not 0: the picture only makes `colour` brighter or darker, and this is how bright it is in general.
    bool isGlass = false, hasHoles = false, isLit = false;
    float through = 0; ///< Of glass.
    mesh::Shine shine{};
};

class Painter {
public:
    /// Without anything `around` it the car mirrors nothing.
    Painter(const Mesh& car, std::optional<std::uint32_t> paint, const Environment* around, std::uint32_t size)
        : m_car(car), m_paint(lightOf(paint)), m_around(around),
          m_turned(!around                              ? kNotTurned
                   : around == &Environment::street()   ? kStreetTurned
                   : around == &Environment::studio()   ? kStudioTurned
                                                        : kNotTurned),
          m_size(size * kFiner), m_depth(std::size_t{m_size} * m_size, 1e30f), m_light(m_depth.size()), m_solid(m_depth.size())
    {
        for (std::size_t i = 0; i < m_fromScreen.size(); ++i)
            m_fromScreen[i] = toLight(static_cast<float>(i) / 255);
    }

    Image draw(std::uint32_t size)
    {
        std::vector<const Mesh::Part*> parts;
        Box box;
        for (const Mesh::Part& part : m_car.parts)
            if (isDrawn(part)) {
                parts.push_back(&part);
                box.include(m_car, part);
            }
        Image image;
        image.width = image.height = size;
        image.rgba.resize(std::size_t{size} * size * 4);
        if (parts.empty() || box.empty())
            return image;
        aim(box, parts);
        if (m_paint)
            m_painted = paintedOf(parts);
        for (const Mesh::Part* part : parts)
            if (const Look look = lookOf(*part); !look.isGlass)
                drawPart(*part, look);
        for (const Mesh::Part* part : parts)
            if (const Look look = lookOf(*part); look.isGlass)
                drawPart(*part, look);
        for (std::uint32_t y = 0; y < size; ++y)
            for (std::uint32_t x = 0; x < size; ++x) {
                Vec light{};
                float solid = 0;
                for (std::uint32_t i = 0; i < kFiner * kFiner; ++i) {
                    const std::size_t at = std::size_t{y * kFiner + i / kFiner} * m_size + x * kFiner + i % kFiner;
                    light = light + m_light[at] * m_solid[at];
                    solid += m_solid[at];
                }
                std::uint8_t* pixel = image.rgba.data() + (std::size_t{y} * size + x) * 4;
                for (std::size_t c = 0; c < 3 && solid > 0; ++c)
                    pixel[c] = static_cast<std::uint8_t>(std::lround(255 * toScreen(light[c] / solid)));
                pixel[3] = static_cast<std::uint8_t>(std::lround(255 * solid / (kFiner * kFiner)));
            }
        return image;
    }

private:
    /// Looks at the car from its left front corner. (Blur's cars look along +z, and their right side is at +x.)
    void aim(const Box& box, const std::vector<const Mesh::Part*>& parts)
    {
        const float length = std::max(box.size(2), box.size(0)); // (what isn't a car can lie across)
        m_eye = Vec{box.middle(0), box.middle(1), box.middle(2)} + kStand * length;
        m_ahead = unit(kToCar);
        m_right = unit({m_ahead[2], 0, -m_ahead[0]});
        m_up = {m_ahead[1] * m_right[2] - m_ahead[2] * m_right[1], m_ahead[2] * m_right[0] - m_ahead[0] * m_right[2],
                m_ahead[0] * m_right[1] - m_ahead[1] * m_right[0]};
        m_scale = 1;
        std::array<float, 4> seen{1e30f, 1e30f, -1e30f, -1e30f};
        for (const Mesh::Part* part : parts)
            for (std::uint32_t i = 0; i < part->lods.front().indexCount; ++i) {
                const Vec p = onScreen(pointOf(m_car.positions, m_car.indices[part->lods.front().firstIndex + i]));
                seen = {std::min(seen[0], p[0]), std::min(seen[1], p[1]), std::max(seen[2], p[0]), std::max(seen[3], p[1])};
            }
        m_scale = static_cast<float>(m_size) * std::min(kWide / std::max(seen[2] - seen[0], 1e-6f), kHigh / std::max(seen[3] - seen[1], 1e-6f));
        m_shift = {static_cast<float>(m_size) / 2 - (seen[0] + seen[2]) / 2 * m_scale, static_cast<float>(m_size) / 2 - (seen[1] + seen[3]) / 2 * m_scale};
    }

    static Vec pointOf(const std::vector<float>& values, std::size_t index)
    {
        return 3 * index + 2 < values.size() ? Vec{values[3 * index], values[3 * index + 1], values[3 * index + 2]} : Vec{};
    }

    /// Right, down and how far away.
    Vec onScreen(const Vec& p) const noexcept
    {
        const Vec way = p - m_eye;
        const float distance = std::max(dot(way, m_ahead), 0.01f);
        return {m_shift[0] + dot(way, m_right) / distance * m_scale, m_shift[1] - dot(way, m_up) / distance * m_scale, distance};
    }

    /// The parts that the car's paint is on.
    std::set<const Mesh::Part*> paintedOf(const std::vector<const Mesh::Part*>& parts)
    {
        const auto those = [&](const auto& isOne) {
            std::set<const Mesh::Part*> out;
            std::ranges::copy_if(parts, std::inserter(out, out.end()), [&](const Mesh::Part* part) { return isOne(*part); });
            return out;
        };
        // A body that somebody has made says it with the names of its materials. (The wheels under it can be the game's.)
        const bool isOwn = std::ranges::any_of(parts, [](const Mesh::Part* part) { return part->surface.has_value(); });
        const auto isBody = [&](const Mesh::Part& part) { return isOwn ? part.surface.has_value() : !nameOf(m_car, part).isAtWheel(); };
        auto found = those([&](const Mesh::Part& part) {
            const std::string name = toLower(part.material);
            return isBody(part) && (isOwn ? std::ranges::any_of(kPaintNames, [&](std::string_view word) { return name.contains(word); }) : isPaint(part));
        });
        if (!found.empty())
            return found;
        // Nobody says it: then it is what one sees most of.
        const auto kindOf = [](const Mesh::Part& part) { return std::tuple(part.color, mesh::colourTexture(part), part.shader); };
        m_owners.assign(m_depth.size(), nullptr);
        for (const Mesh::Part* part : parts)
            if (const Look look = lookOf(*part); !look.isGlass)
                drawPart(*part, look);
        std::map<decltype(kindOf(*parts.front())), std::size_t> seen;
        for (const Mesh::Part* owner : m_owners)
            if (owner && isBody(*owner))
                ++seen[kindOf(*owner)];
        m_owners.clear();
        std::ranges::fill(m_depth, 1e30f);
        std::ranges::fill(m_light, Vec{});
        std::ranges::fill(m_solid, 0.0f);
        const auto most = std::ranges::max_element(seen, {}, [](const auto& one) { return one.second; });
        return most == seen.end() ? found : those([&](const Mesh::Part& part) { return isBody(part) && kindOf(part) == most->first; });
    }

    /// How bright a picture is in general.
    [[nodiscard]] float brightnessOf(const Image& picture) const
    {
        double sum = 0, count = 0;
        for (std::size_t i = 0; i + 3 < picture.rgba.size(); i += 4) {
            const double share = picture.rgba[i + 3] / 255.0;
            sum += share * brightness({m_fromScreen[picture.rgba[i]], m_fromScreen[picture.rgba[i + 1]], m_fromScreen[picture.rgba[i + 2]]});
            count += share;
        }
        return count > 0 ? std::max(static_cast<float>(sum / count), 0.02f) : 1.0f;
    }

    Look lookOf(const Mesh::Part& part)
    {
        Look look;
        const std::string effect = toLower(part.shader);
        const int texture = mesh::colourTexture(part);
        const bool isRepainted = m_painted.contains(&part);
        look.colour = lightOf(part.color ? std::optional(part.color) : std::nullopt).value_or(isPaint(part) ? kPlainPaint : Vec{0.02f, 0.02f, 0.022f});
        if (effect.contains("alloy"))
            look.colour = {0.45f, 0.46f, 0.49f};
        look.shine = mesh::shineOf(part);
        look.isGlass = effect.contains("glass") || (part.surface && part.surface->opacity < 0.95f && texture < 0);
        look.hasHoles = mesh::alphaUse(part, true) == mesh::AlphaUse::CutOut || part.alpha == Mesh::Part::Alpha::Blend || part.alpha == Mesh::Part::Alpha::CutOut;
        if (!look.isGlass && texture >= 0 && static_cast<std::size_t>(texture) < m_car.textures.size()) {
            const auto [known, isNew] = m_pictures.try_emplace(texture);
            if (isNew)
                if (auto image = mesh::textureImage(m_car.textures[static_cast<std::size_t>(texture)]))
                    known->second = std::move(*image);
            if (known->second.width) {
                look.picture = &known->second;
                if (!part.color || part.tint != Mesh::Part::Tint::Fixed)
                    look.colour = isPaint(part) ? look.colour : Vec{1, 1, 1};
                if (isRepainted && !isPaint(part))
                    look.usual = brightnessOf(known->second);
            }
        }
        if (isRepainted)
            look.colour = *m_paint;
        const PartName name = nameOf(m_car, part);
        look.isLit = effect.contains("_light") && !name.place.starts_with("back") && (name.kind == "headlight" || name.kind == "foglight" || name.kind == "runninglight");
        if (look.isGlass)
            look = {.colour = {0.004f, 0.005f, 0.007f}, .isGlass = true, .through = name.kind.ends_with("cover") ? kThroughCover : kThroughWindow,
                    .shine = {.straight = 0.06f, .flat = 0.8f, .falloff = 4, .roughness = 0}};
        return look;
    }

    /// The colour of a picture at a place, and how solid it is there.
    std::array<float, 4> sample(const Image& picture, float u, float v) const noexcept
    {
        const auto place = [](float share, std::uint32_t size) {
            const float whole = share - std::floor(share);
            return std::min(static_cast<std::uint32_t>(whole * static_cast<float>(size)), size - 1);
        };
        const std::uint8_t* p = picture.rgba.data() + (std::size_t{place(v, picture.height)} * picture.width + place(u, picture.width)) * 4;
        return {m_fromScreen[p[0]], m_fromScreen[p[1]], m_fromScreen[p[2]], static_cast<float>(p[3]) / 255};
    }

    void drawPart(const Mesh::Part& part, const Look& look)
    {
        const Mesh::Range& range = part.lods.front();
        for (std::uint32_t i = 0; i + 2 < range.indexCount; i += 3) {
            std::array<Vec, 3> place, normal, screen;
            std::array<std::array<float, 2>, 3> uv{};
            for (std::size_t k = 0; k < 3; ++k) {
                const std::size_t v = m_car.indices[range.firstIndex + i + k];
                place[k] = pointOf(m_car.positions, v);
                normal[k] = pointOf(m_car.normals, v);
                screen[k] = onScreen(place[k]);
                if (2 * v + 1 < m_car.uvs.size())
                    uv[k] = {m_car.uvs[2 * v], m_car.uvs[2 * v + 1]};
            }
            const Vec one = place[1] - place[0], other = place[2] - place[0];
            const Vec flat = unit({one[1] * other[2] - one[2] * other[1], one[2] * other[0] - one[0] * other[2], one[0] * other[1] - one[1] * other[0]});
            const float area = (screen[1][0] - screen[0][0]) * (screen[2][1] - screen[0][1]) - (screen[2][0] - screen[0][0]) * (screen[1][1] - screen[0][1]);
            if (std::abs(area) < 1e-9f)
                continue;
            const bool isBack = dot(flat, m_eye - place[0]) < 0;
            if (isBack && look.isGlass)
                continue; // (the game doesn't draw it, and two layers mirror twice)
            const float further = isBack ? kBehind : 1.0f;
            const auto [left, right] = std::minmax({screen[0][0], screen[1][0], screen[2][0]});
            const auto [top, bottom] = std::minmax({screen[0][1], screen[1][1], screen[2][1]});
            const auto edge = [&](float value) { return static_cast<std::uint32_t>(std::clamp(value, 0.0f, static_cast<float>(m_size))); };
            for (std::uint32_t y = edge(std::floor(top)); y < edge(std::ceil(bottom)); ++y)
                for (std::uint32_t x = edge(std::floor(left)); x < edge(std::ceil(right)); ++x) {
                    const float px = static_cast<float>(x) + 0.5f, py = static_cast<float>(y) + 0.5f;
                    std::array<float, 3> share;
                    share[1] = ((px - screen[0][0]) * (screen[2][1] - screen[0][1]) - (screen[2][0] - screen[0][0]) * (py - screen[0][1])) / area;
                    share[2] = ((screen[1][0] - screen[0][0]) * (py - screen[0][1]) - (px - screen[0][0]) * (screen[1][1] - screen[0][1])) / area;
                    share[0] = 1 - share[1] - share[2];
                    if (share[0] < 0 || share[1] < 0 || share[2] < 0)
                        continue;
                    // (Shares of the triangle itself, not of its picture on the screen: the far end counts less.)
                    float sum = 0;
                    for (std::size_t k = 0; k < 3; ++k)
                        sum += share[k] /= screen[k][2];
                    const float distance = 1 / sum;
                    const std::size_t at = std::size_t{y} * m_size + x;
                    if (distance * further >= m_depth[at])
                        continue;
                    Vec point{}, facing{};
                    float u = 0, v = 0;
                    for (std::size_t k = 0; k < 3; ++k) {
                        const float own = share[k] * distance;
                        point = point + place[k] * own;
                        facing = facing + normal[k] * own;
                        u += uv[k][0] * own;
                        v += uv[k][1] * own;
                    }
                    Vec colour = look.colour;
                    if (look.picture) {
                        const auto texel = sample(*look.picture, u, v);
                        if (look.hasHoles && texel[3] < 0.5f)
                            continue;
                        colour = look.usual > 0 ? colour * std::min(brightness({texel[0], texel[1], texel[2]}) / look.usual, 1.5f)
                                                : Vec{colour[0] * texel[0], colour[1] * texel[1], colour[2] * texel[2]};
                    }
                    facing = dot(facing, facing) > 0.01f ? unit(facing) : flat;
                    float open = 0;
                    for (std::size_t k = 0; k < 3; ++k) {
                        const std::size_t corner = m_car.indices[range.firstIndex + i + k];
                        open += share[k] * distance * (corner < m_car.openness.size() ? static_cast<float>(m_car.openness[corner]) / 255 : 1.0f);
                    }
                    const Vec lit = look.isLit ? colour * kLampLight : shaded(point, facing, colour, look.shine, open);
                    m_light[at] = look.isGlass ? m_light[at] * look.through + lit : lit;
                    m_solid[at] = 1;
                    m_depth[at] = distance * further;
                    if (!m_owners.empty())
                        m_owners[at] = &part;
                }
        }
    }

    /// What one sees of a surface: nearly as in the 3D view (ModelView.cpp, "litBySurroundings").
    Vec shaded(const Vec& point, Vec facing, const Vec& colour, const mesh::Shine& shine, float open) const noexcept
    {
        const Vec back = unit(m_eye - point);
        if (dot(facing, back) < 0)
            facing = facing * -1;
        if (!m_around)
            return matt(facing, colour, shine, open);
        const float straight = std::clamp(dot(facing, back), 0.0f, 1.0f);
        const Vec there = facing * (2 * straight) - back;
        const auto around = [turned = m_turned](const Vec& d) { // (Blur has its x the other way)
            return Environment::Direction{-d[0] * turned[0] + d[2] * turned[1], d[1], d[0] * turned[1] + d[2] * turned[0]};
        };
        const float reach = (0.1f + 0.9f * std::min(straight * 10, 1.0f)) * open;
        const float share = shine.straight + (shine.flat - shine.straight) * std::pow(1 - straight, shine.falloff);
        const float coat = shine.lacquer * (0.055f + 0.6f * std::pow(1 - straight, 4.0f));
        const Vec daylight = Vec(m_around->lightOn(around(facing))) * kDaylight,
                  blurred = Vec(m_around->mirrored(around(there), shine.roughness)) * kMirrored,
                  sharp = shine.lacquer > 0 ? Vec(m_around->mirrored(around(there), 0)) * kMirrored : Vec{};
        Vec light;
        for (std::size_t c = 0; c < 3; ++c) {
            light[c] = colour[c] * daylight[c] * (0.3f + 0.7f * open) * (1 - share) * (1 - shine.metal);
            light[c] += blurred[c] * (share + colour[c] * shine.metal * (1 - share)) * reach;
            light[c] = light[c] * (1 - coat) + sharp[c] * coat * reach;
        }
        return light;
    }

    Vec matt(const Vec& facing, const Vec& colour, const mesh::Shine& shine, float open) const noexcept
    {
        static const Vec kKey = unit({-0.45f, 0.65f, 0.62f}), kFill = unit({0.7f, 0.05f, 0.7f});
        static const Vec kKeyGlint = unit(kKey + Vec{0, 0, 1}), kFillGlint = unit(kFill + Vec{0, 0, 1});
        const Vec n{dot(facing, m_right), dot(facing, m_up), -dot(facing, m_ahead)}; // as the camera sees it: z comes towards it
        const float smooth = shine.lacquer > 0 ? 1 : 1 - shine.roughness, gloss = smooth * smooth, above = facing[1] * 0.5f + 0.5f;
        const auto glint = [&](const Vec& way) { return std::pow(std::max(dot(n, way), 0.0f), 8 + 90 * gloss); };
        const float lamps = 0.6f * std::max(dot(n, kKey), 0.0f) + 0.18f * std::max(dot(n, kFill), 0.0f);
        const float glints = (0.05f + 0.55f * gloss) * (glint(kKeyGlint) + 0.35f * glint(kFillGlint)) * open;
        Vec light;
        for (std::size_t c = 0; c < 3; ++c) {
            const float base = toScreen(std::min(colour[c] + shine.straight * kEvenGrey, 1.0f));
            light[c] = toLight(std::min(base * (std::lerp(kFromBelow[c], kFromAbove[c], above) + lamps) * (0.3f + 0.7f * open) + glints, 1.0f));
        }
        return light;
    }

    /// In the names of materials, and Blur Map Builder looks for the same ones.
    static constexpr std::array<std::string_view, 4> kPaintNames{"carskin", "paint", "bodycolo", "bodywork"};

    const Mesh& m_car;
    std::optional<Vec> m_paint;
    const Environment* m_around;
    std::array<float, 2> m_turned;
    std::set<const Mesh::Part*> m_painted;
    std::vector<const Mesh::Part*> m_owners; ///< What one sees at each place, while that is asked.
    std::uint32_t m_size;
    std::vector<float> m_depth;
    std::vector<Vec> m_light;
    std::vector<float> m_solid;
    std::map<int, Image> m_pictures;
    std::array<float, 256> m_fromScreen{};
    Vec m_eye{}, m_ahead{}, m_right{}, m_up{};
    std::array<float, 2> m_shift{};
    float m_scale = 1;
};

} // namespace

Image pictureOfCar(const Mesh& car, std::optional<std::uint32_t> paint, const Environment* around, std::uint32_t size)
{
    return Painter(car, paint, around ? around : &Environment::street(), size).draw(size);
}

Image pictureOfCar(const Mesh& car, const PortraitStyle& style)
{
    if (style.kind == PortraitKind::Silhouette)
        return silhouetteOfCar(car, kCarPictureSize);
    return style.isMatt ? Painter(car, style.paint, nullptr, kCarPictureSize).draw(kCarPictureSize) : pictureOfCar(car, style.paint, style.around.get());
}

bool isPaintable(const Mesh& car)
{
    return std::ranges::any_of(car.parts, [&](const Mesh::Part& part) { return isDrawn(part) && isPaint(part) && !nameOf(car, part).isAtWheel(); });
}

} // namespace viewer::games::blur
