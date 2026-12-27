#include "CarPicture.hpp"

#include "MeshBuilder.hpp"

#include "viewer/core/Environment.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <numbers>
#include <vector>

namespace viewer::games::blur {

namespace {

using Vec = std::array<float, 3>;

constexpr std::uint32_t kFiner = 3;           ///< It is drawn that many times as large.
constexpr float kFromTheSide = 38, kFromAbove = 11, kViewAngle = 24; ///< Degrees.
constexpr float kMargin = 0.03f;              ///< Of the picture, on each side.
constexpr Vec kPlainPaint{0.05f, 0.23f, 0.62f}; ///< As light.
constexpr float kSharpest = 0.12f;              ///< How rough even the smoothest surface is: a model's corners are too few for a perfect mirror.

Vec operator*(const Vec& a, float s) noexcept { return {a[0] * s, a[1] * s, a[2] * s}; }
Vec operator+(const Vec& a, const Vec& b) noexcept { return {a[0] + b[0], a[1] + b[1], a[2] + b[2]}; }
Vec operator-(const Vec& a, const Vec& b) noexcept { return {a[0] - b[0], a[1] - b[1], a[2] - b[2]}; }
float dot(const Vec& a, const Vec& b) noexcept { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
Vec unit(const Vec& a) noexcept
{
    const float length = std::sqrt(dot(a, a));
    return length > 1e-12f ? a * (1 / length) : Vec{0, 1, 0};
}
Vec mixed(const Vec& a, const Vec& b, float share) noexcept { return a * (1 - share) + b * share; }

using image::toLight;
using image::toScreen;

/// How a part looks.
struct Look {
    Vec colour{};
    const Image* picture = nullptr;
    bool isGlass = false, hasHoles = false;
    mesh::Shine shine{};
};

class Painter {
public:
    Painter(const Mesh& car, std::uint32_t size) : m_car(car), m_size(size * kFiner), m_depth(std::size_t{m_size} * m_size, 1e30f), m_light(m_depth.size()), m_solid(m_depth.size())
    {
        for (std::size_t i = 0; i < m_fromScreen.size(); ++i)
            m_fromScreen[i] = toLight(static_cast<float>(i) / 255);
    }

    Image draw(std::uint32_t size)
    {
        std::vector<const Mesh::Part*> parts;
        Box box;
        for (const Mesh::Part& part : m_car.parts)
            if (!part.shadow && !part.collision && !part.startHidden && !part.lods.empty() && part.lods.front().indexCount) {
                parts.push_back(&part);
                box.include(m_car, part);
            }
        Image image;
        image.width = image.height = size;
        image.rgba.resize(std::size_t{size} * size * 4);
        if (parts.empty() || box.empty())
            return image;
        aim(box, parts);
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
    /// Looks at the car from the front, from its left side and a little from above, so that it fills the picture.
    void aim(const Box& box, const std::vector<const Mesh::Part*>& parts)
    {
        const float side = kFromTheSide * std::numbers::pi_v<float> / 180, above = kFromAbove * std::numbers::pi_v<float> / 180;
        // Blur's cars look along +z, and their right side is at +x.
        const Vec to = unit({-std::sin(side) * std::cos(above), std::sin(above), std::cos(side) * std::cos(above)});
        m_middle = {box.middle(0), box.middle(1), box.middle(2)};
        m_ahead = to * -1;
        m_right = unit({m_ahead[2], 0, -m_ahead[0]});
        m_up = {m_ahead[1] * m_right[2] - m_ahead[2] * m_right[1], m_ahead[2] * m_right[0] - m_ahead[0] * m_right[2],
                m_ahead[0] * m_right[1] - m_ahead[1] * m_right[0]};
        const float length = std::hypot(box.size(0), box.size(1), box.size(2));
        m_away = length / 2 / std::tan(kViewAngle / 2 * std::numbers::pi_v<float> / 180);
        m_scale = 1;
        std::array<float, 4> seen{1e30f, 1e30f, -1e30f, -1e30f};
        for (const Mesh::Part* part : parts)
            for (std::uint32_t i = 0; i < part->lods.front().indexCount; ++i) {
                const Vec p = onScreen(pointOf(m_car.positions, m_car.indices[part->lods.front().firstIndex + i]));
                seen = {std::min(seen[0], p[0]), std::min(seen[1], p[1]), std::max(seen[2], p[0]), std::max(seen[3], p[1])};
            }
        const float wide = std::max({seen[2] - seen[0], seen[3] - seen[1], 1e-6f});
        m_scale = static_cast<float>(m_size) * (1 - 2 * kMargin) / wide;
        m_shift = {static_cast<float>(m_size) / 2 - (seen[0] + seen[2]) / 2 * m_scale, static_cast<float>(m_size) / 2 - (seen[1] + seen[3]) / 2 * m_scale};
    }

    static Vec pointOf(const std::vector<float>& values, std::size_t index)
    {
        return 3 * index + 2 < values.size() ? Vec{values[3 * index], values[3 * index + 1], values[3 * index + 2]} : Vec{};
    }

    /// Right, down and how far away.
    Vec onScreen(const Vec& p) const noexcept
    {
        const Vec way = p - m_middle;
        const float distance = std::max(m_away + dot(way, m_ahead), 0.01f);
        return {m_shift[0] + dot(way, m_right) / distance * m_scale, m_shift[1] - dot(way, m_up) / distance * m_scale, distance};
    }

    Look lookOf(const Mesh::Part& part)
    {
        Look look;
        std::string effect = part.shader;
        std::ranges::transform(effect, effect.begin(), [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; });
        const int texture = mesh::colourTexture(part);
        const bool isPaint = effect.contains("_paint");
        look.colour = {0.02f, 0.02f, 0.022f};
        if (part.color)
            look.colour = {toLight(static_cast<float>(part.color >> 16 & 255) / 255), toLight(static_cast<float>(part.color >> 8 & 255) / 255),
                           toLight(static_cast<float>(part.color & 255) / 255)};
        else if (isPaint)
            look.colour = kPlainPaint;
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
                    look.colour = isPaint ? look.colour : Vec{1, 1, 1};
            }
        }
        if (look.isGlass)
            look = {{0.004f, 0.005f, 0.007f}, nullptr, true, false, {.straight = 0.06f, .flat = 0.8f, .falloff = 4, .roughness = 0}};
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
                    if (distance >= m_depth[at])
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
                        colour = {colour[0] * texel[0], colour[1] * texel[1], colour[2] * texel[2]};
                    }
                    facing = dot(facing, facing) > 0.01f ? unit(facing) : flat;
                    float open = 0;
                    for (std::size_t k = 0; k < 3; ++k) {
                        const std::size_t corner = m_car.indices[range.firstIndex + i + k];
                        open += share[k] * distance * (corner < m_car.openness.size() ? static_cast<float>(m_car.openness[corner]) / 255 : 1.0f);
                    }
                    const Vec lit = shaded(point, facing, colour, look.shine, open);
                    if (look.isGlass) { // one sees a little of what is behind it
                        m_light[at] = mixed(m_light[at], lit, m_solid[at] > 0 ? 0.72f : 1.0f);
                    } else {
                        m_light[at] = lit;
                    }
                    m_solid[at] = 1;
                    m_depth[at] = distance;
                }
        }
    }

    /// What one sees of a surface with the street around it: the same as in the 3D view (ModelView.cpp, "litBySurroundings").
    Vec shaded(const Vec& point, Vec facing, const Vec& colour, const mesh::Shine& shine, float open) const noexcept
    {
        const Vec back = unit(m_middle - m_ahead * m_away - point);
        if (dot(facing, back) < 0)
            facing = facing * -1;
        const float straight = std::clamp(dot(facing, back), 0.0f, 1.0f);
        const Vec there = facing * (2 * straight) - back;
        const auto around = [](const Vec& d) { return Environment::Direction{-d[0], d[1], d[2]}; }; // (Blur has its x the other way)
        const float reach = (0.1f + 0.9f * std::min(straight * 10, 1.0f)) * open;
        const float share = shine.straight + (shine.flat - shine.straight) * std::pow(1 - straight, shine.falloff);
        const float coat = shine.lacquer * (0.055f + 0.6f * std::pow(1 - straight, 4.0f));
        const Vec daylight = m_around.lightOn(around(facing)), blurred = m_around.mirrored(around(there), std::max(shine.roughness, kSharpest)),
                  sharp = shine.lacquer > 0 ? m_around.mirrored(around(there), kSharpest) : Vec{};
        Vec light;
        for (std::size_t c = 0; c < 3; ++c) {
            light[c] = colour[c] * daylight[c] * (0.3f + 0.7f * open) * (1 - share) * (1 - shine.metal);
            light[c] += blurred[c] * (share + colour[c] * shine.metal * (1 - share)) * reach;
            light[c] = light[c] * (1 - coat) + sharp[c] * coat * reach;
        }
        return light;
    }

    const Mesh& m_car;
    const Environment& m_around = Environment::street();
    std::uint32_t m_size;
    std::vector<float> m_depth;
    std::vector<Vec> m_light;
    std::vector<float> m_solid;
    std::map<int, Image> m_pictures;
    std::array<float, 256> m_fromScreen{};
    Vec m_middle{}, m_ahead{}, m_right{}, m_up{};
    std::array<float, 2> m_shift{};
    float m_away = 1, m_scale = 1;
};

} // namespace

Image pictureOfCar(const Mesh& car, std::uint32_t size) { return Painter(car, size).draw(size); }

} // namespace viewer::games::blur
