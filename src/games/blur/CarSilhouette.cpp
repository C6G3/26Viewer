#include "CarSilhouette.hpp"

#include "CarModel.hpp"
#include "MeshBuilder.hpp"

#include "viewer/core/FileTypes.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

namespace viewer::games::blur {

namespace {

using Vec = std::array<float, 3>;

constexpr std::uint32_t kFiner = 4;               ///< It is drawn that many times as large.
constexpr float kWide = 0.97f, kHigh = 0.9f;      ///< How much of the picture the car may take.
/// Of its own ones the menus have the chosen one lighter and the others darker. The plugin BlurAddOns knows such a picture by its being
/// blue all over, and gives it the same colours.
constexpr std::array<std::uint8_t, 3> kBlue{0x2A, 0x9D, 0xFF};
// Sizes on the car, in lengths of it.
constexpr float kGap = 0.0125f;                   ///< Around the wheels.
constexpr float kDeep = 0.013f;                   ///< An opening is at least that much further in than what is around it,
constexpr float kAround = 0.045f;                 ///< at most twice that wide,
constexpr float kNarrow = 0.0045f;                ///< at least twice that wide,
constexpr float kAtSide = 0.04f;                  ///< and in the side of the car. (Bumpers curve away from there.)
constexpr float kFrame = 0.006f;                  ///< Windows never reach the outline of the car.
constexpr float kThin = 0.0022f;                  ///< Half the width of the finest line.
constexpr float kBar = 0.0032f;                   ///< The same for a bar across a window, such as a net.
constexpr float kSpeck = 0.00012f, kVent = 0.0004f; ///< Of the car's length squared: a piece that is smaller is left out.
constexpr float kSideways = 0.35f;                ///< How much a pane has to face the side. (Not the edges of a windscreen.)
constexpr float kCovered = 0.35f;                 ///< A wheel that the body hides more of is behind it.

bool isDrawn(const Mesh::Part& part)
{
    return !part.shadow && !part.collision && !part.startHidden && !part.lods.empty() && part.lods.front().indexCount != 0;
}

/// Goes from a part up to the root of the model.
template <typename Test>
bool isUnder(const Mesh& car, const Mesh::Part& part, const Test& test)
{
    for (int node = part.node, steps = 0; node >= 0 && static_cast<std::size_t>(node) < car.nodes.size() && steps < 64; ++steps) {
        const Mesh::Node& one = car.nodes[static_cast<std::size_t>(node)];
        if (test(one.name))
            return true;
        node = one.parent;
    }
    return false;
}

bool isAtWheel(const Mesh& car, const Mesh::Part& part)
{
    return isUnder(car, part, [](const std::string& name) { return PartName::of(name).isAtWheel() || name.starts_with("Wheels ("); });
}

bool isPane(const Mesh& car, const Mesh::Part& part)
{
    const PartName name = part.node >= 0 && static_cast<std::size_t>(part.node) < car.nodes.size() ? PartName::of(car.nodes[static_cast<std::size_t>(part.node)].name)
                                                                                                  : PartName{};
    if (name.kind.ends_with("cover")) // in front of a lamp
        return false;
    return name.isWindow() || toLower(part.shader).contains("glass") || (part.surface && part.surface->opacity < 0.95f && mesh::colourTexture(part) < 0);
}

/// Yes or no at each place of the picture.
class Mask {
public:
    Mask(std::uint32_t width, std::uint32_t height, bool all = false) : m_width(width), m_height(height), m_is(std::size_t{width} * height, all) {}

    [[nodiscard]] bool at(std::uint32_t x, std::uint32_t y) const noexcept { return m_is[std::size_t{y} * m_width + x] != 0; }
    void set(std::uint32_t x, std::uint32_t y, bool is) noexcept { m_is[std::size_t{y} * m_width + x] = is; }
    [[nodiscard]] std::size_t size() const noexcept { return m_is.size(); }
    [[nodiscard]] std::uint8_t& operator[](std::size_t i) noexcept { return m_is[i]; }
    [[nodiscard]] std::uint8_t operator[](std::size_t i) const noexcept { return m_is[i]; }

    /// Where there is one within a square of `reach` around.
    [[nodiscard]] Mask grown(std::uint32_t reach) const { return counted(reach, [](std::uint32_t count, std::uint32_t) { return count > 0; }); }
    /// Where all of that square is.
    [[nodiscard]] Mask shrunk(std::uint32_t reach) const { return counted(reach, [](std::uint32_t count, std::uint32_t all) { return count == all; }); }
    /// Where most of it is: corners get round, and steps smooth.
    [[nodiscard]] Mask smooth(std::uint32_t reach) const { return counted(reach, [](std::uint32_t count, std::uint32_t all) { return 2 * count > all; }); }

    /// Without the pieces that are smaller than `least`.
    void dropSpecks(std::size_t least)
    {
        std::vector<std::uint8_t> seen(m_is.size());
        std::vector<std::size_t> piece;
        for (std::size_t start = 0; start < m_is.size(); ++start) {
            if (!m_is[start] || seen[start])
                continue;
            piece.assign(1, start);
            seen[start] = 1;
            for (std::size_t next = 0; next < piece.size(); ++next) {
                const std::size_t at = piece[next], x = at % m_width, y = at / m_width;
                const auto visit = [&](std::size_t other) {
                    if (m_is[other] && !seen[other]) {
                        seen[other] = 1;
                        piece.push_back(other);
                    }
                };
                if (x > 0)
                    visit(at - 1);
                if (x + 1 < m_width)
                    visit(at + 1);
                if (y > 0)
                    visit(at - m_width);
                if (y + 1 < m_height)
                    visit(at + m_width);
            }
            if (piece.size() < least)
                for (const std::size_t at : piece)
                    m_is[at] = 0;
        }
    }

private:
    template <typename Test>
    Mask counted(std::uint32_t reach, const Test& test) const
    {
        // How many there are above and to the left of each place.
        std::vector<std::uint32_t> sum((std::size_t{m_width} + 1) * (m_height + 1));
        const auto of = [&](std::uint32_t x, std::uint32_t y) -> std::uint32_t& { return sum[std::size_t{y} * (m_width + 1) + x]; };
        for (std::uint32_t y = 0; y < m_height; ++y)
            for (std::uint32_t x = 0; x < m_width; ++x)
                of(x + 1, y + 1) = of(x, y + 1) + of(x + 1, y) - of(x, y) + (at(x, y) ? 1 : 0);
        Mask out(m_width, m_height);
        for (std::uint32_t y = 0; y < m_height; ++y)
            for (std::uint32_t x = 0; x < m_width; ++x) {
                const std::uint32_t left = x > reach ? x - reach : 0, right = std::min(m_width, x + reach + 1), top = y > reach ? y - reach : 0,
                                    bottom = std::min(m_height, y + reach + 1);
                out.set(x, y, test(of(right, bottom) + of(left, top) - of(left, bottom) - of(right, top), (right - left) * (bottom - top)));
            }
        return out;
    }

    std::uint32_t m_width, m_height;
    std::vector<std::uint8_t> m_is;
};

class Outliner {
public:
    Outliner(const Mesh& car, std::uint32_t size) : m_car(car), m_size(size), m_all(size * kFiner) {}

    Image draw()
    {
        Image image;
        image.width = image.height = m_size;
        image.rgba.resize(std::size_t{m_size} * m_size * 4);
        Box box;
        for (const Mesh::Part& part : m_car.parts)
            if (isDrawn(part))
                box.include(m_car, part);
        if (box.empty() || box.size(2) <= 0)
            return image;
        m_length = std::max(box.size(2), 1e-3f);
        m_scale = static_cast<float>(m_all) * std::min(kWide / m_length, kHigh / std::max(box.size(1), 1e-3f));
        m_left = static_cast<float>(m_all) / 2 + box.middle(2) * m_scale;
        m_top = static_cast<float>(m_all) / 2 + box.middle(1) * m_scale;

        Depths body(std::size_t{m_all} * m_all, kNothing), wheels(body.size(), kNothing);
        Mask pane(m_all, m_all);
        for (const Mesh::Part& part : m_car.parts)
            if (isDrawn(part)) {
                if (isAtWheel(m_car, part))
                    drawPart(part, wheels, nullptr, false);
                else
                    drawPart(part, body, &pane, isPane(m_car, part));
            }

        Mask solid(m_all, m_all), whole(m_all, m_all);
        for (std::size_t i = 0; i < body.size(); ++i)
            whole[i] = solid[i] = body[i] < kNothing;
        // Gaps between panels aren't openings.
        const std::uint32_t thin = pixels(kThin);
        whole = whole.grown(2 * thin).shrunk(2 * thin);
        const Mask inside = whole.shrunk(pixels(kFrame));
        const std::uint32_t narrow = pixels(kNarrow), bar = pixels(kBar);
        Mask vents = openings(body).shrunk(narrow).grown(narrow);
        vents.dropSpecks(area(kVent));
        Mask open(m_all, m_all);
        for (std::size_t i = 0; i < open.size(); ++i)
            open[i] = (pane[i] && solid[i]) || !solid[i];
        open = open.grown(bar).shrunk(bar + thin).grown(thin);
        for (std::size_t i = 0; i < open.size(); ++i)
            open[i] = inside[i] && (open[i] || vents[i]);
        open.dropSpecks(area(kSpeck));
        for (std::size_t i = 0; i < open.size(); ++i)
            whole[i] = whole[i] && !open[i];
        for (const Wheel& wheel : wheelsOf())
            cutOut(wheel, whole, body, wheels);
        whole = whole.smooth(thin);
        whole.dropSpecks(area(kSpeck));

        for (std::uint32_t y = 0; y < m_size; ++y)
            for (std::uint32_t x = 0; x < m_size; ++x) {
                std::uint32_t count = 0;
                for (std::uint32_t i = 0; i < kFiner * kFiner; ++i)
                    count += whole.at(x * kFiner + i % kFiner, y * kFiner + i / kFiner);
                std::uint8_t* pixel = image.rgba.data() + (std::size_t{y} * m_size + x) * 4;
                std::ranges::copy(kBlue, pixel);
                pixel[3] = static_cast<std::uint8_t>((255 * count + kFiner * kFiner / 2) / (kFiner * kFiner));
            }
        return image;
    }

private:
    using Depths = std::vector<float>; ///< How far to the right of the car the first thing is that one sees at each place.
    static constexpr float kNothing = 1e30f;

    struct Wheel {
        float x = 0, y = 0, radius = 0; ///< In the picture.
    };

    [[nodiscard]] std::uint32_t pixels(float lengths) const noexcept
    {
        return std::max(1u, static_cast<std::uint32_t>(std::lround(lengths * m_length * m_scale)));
    }

    [[nodiscard]] std::size_t area(float share) const noexcept { return static_cast<std::size_t>(share * m_length * m_length * m_scale * m_scale); }

    /// Right, down and how far away. The car looks along +z, and that is to the left.
    [[nodiscard]] Vec onScreen(std::size_t vertex) const noexcept
    {
        if (3 * vertex + 2 >= m_car.positions.size())
            return {};
        const float* p = &m_car.positions[3 * vertex];
        return {m_left - p[2] * m_scale, m_top - p[1] * m_scale, p[0]};
    }

    void drawPart(const Mesh::Part& part, Depths& nearest, Mask* pane, bool isGlass) const
    {
        const Mesh::Range& range = part.lods.front();
        for (std::uint32_t i = 0; i + 2 < range.indexCount; i += 3) {
            std::array<Vec, 3> p;
            for (std::size_t k = 0; k < 3; ++k)
                p[k] = onScreen(m_car.indices[range.firstIndex + i + k]);
            const float area = (p[1][0] - p[0][0]) * (p[2][1] - p[0][1]) - (p[2][0] - p[0][0]) * (p[1][1] - p[0][1]);
            if (std::abs(area) < 1e-9f)
                continue;
            bool isOpen = isGlass;
            if (isGlass) { // how much of it one sees from the side
                const Vec a{p[1][0] - p[0][0], p[1][1] - p[0][1], (p[1][2] - p[0][2]) * m_scale}, b{p[2][0] - p[0][0], p[2][1] - p[0][1], (p[2][2] - p[0][2]) * m_scale};
                const float over = a[1] * b[2] - a[2] * b[1], ahead = a[2] * b[0] - a[0] * b[2];
                isOpen = std::abs(area) > kSideways * std::sqrt(over * over + ahead * ahead + area * area);
            }
            const auto [left, right] = std::minmax({p[0][0], p[1][0], p[2][0]});
            const auto [top, bottom] = std::minmax({p[0][1], p[1][1], p[2][1]});
            const auto edge = [&](float value) { return static_cast<std::uint32_t>(std::clamp(value, 0.0f, static_cast<float>(m_all))); };
            for (std::uint32_t y = edge(std::floor(top)); y < edge(std::ceil(bottom)); ++y)
                for (std::uint32_t x = edge(std::floor(left)); x < edge(std::ceil(right)); ++x) {
                    const float px = static_cast<float>(x) + 0.5f, py = static_cast<float>(y) + 0.5f;
                    const float one = ((px - p[0][0]) * (p[2][1] - p[0][1]) - (p[2][0] - p[0][0]) * (py - p[0][1])) / area;
                    const float two = ((p[1][0] - p[0][0]) * (py - p[0][1]) - (px - p[0][0]) * (p[1][1] - p[0][1])) / area;
                    if (one < 0 || two < 0 || one + two > 1)
                        continue;
                    const float depth = p[0][2] + one * (p[1][2] - p[0][2]) + two * (p[2][2] - p[0][2]);
                    const std::size_t at = std::size_t{y} * m_all + x;
                    if (depth >= nearest[at])
                        continue;
                    nearest[at] = depth;
                    if (pane)
                        (*pane)[at] = isOpen;
                }
        }
    }

    /// Where one looks into the car: an intake, or the space behind a missing panel. That is where the body is much further in than
    /// everything around it.
    [[nodiscard]] Mask openings(const Depths& body) const
    {
        const std::uint32_t small = m_size;
        Depths near(std::size_t{small} * small, kNothing);
        for (std::uint32_t y = 0; y < m_all; ++y)
            for (std::uint32_t x = 0; x < m_all; ++x) {
                float& one = near[std::size_t{y / kFiner} * small + x / kFiner];
                one = std::min(one, body[std::size_t{y} * m_all + x]);
            }
        const auto reach = static_cast<std::int64_t>(std::max(1u, pixels(kAround) / kFiner));
        const auto pass = [&](const Depths& from, bool isDown, const auto& choose, float start) {
            Depths out(from.size());
            for (std::int64_t y = 0; y < small; ++y)
                for (std::int64_t x = 0; x < small; ++x) {
                    const std::int64_t here = isDown ? y : x, step = isDown ? small : 1, at = y * small + x;
                    float value = start;
                    for (std::int64_t i = std::max<std::int64_t>(0, here - reach); i <= std::min<std::int64_t>(small - 1, here + reach); ++i)
                        value = choose(value, from[static_cast<std::size_t>(at + (i - here) * step)]);
                    out[static_cast<std::size_t>(at)] = value;
                }
            return out;
        };
        const auto least = [](float a, float b) { return std::min(a, b); };
        const auto most = [](float a, float b) { return std::max(a, b); };
        const Depths skin = pass(pass(pass(pass(near, false, least, kNothing), true, least, kNothing), false, most, -kNothing), true, most, -kNothing);
        // Where the side of the car is: only the mirrors and the like stick out further.
        Depths all;
        std::ranges::copy_if(near, std::back_inserter(all), [](float depth) { return depth < kNothing; });
        Mask out(m_all, m_all);
        if (all.empty())
            return out;
        const auto tenth = all.begin() + static_cast<std::ptrdiff_t>(all.size() / 10);
        std::ranges::nth_element(all, tenth);
        const float side = *tenth;
        for (std::uint32_t y = 0; y < m_all; ++y)
            for (std::uint32_t x = 0; x < m_all; ++x) {
                const float depth = body[std::size_t{y} * m_all + x], around = skin[std::size_t{y / kFiner} * small + x / kFiner];
                out.set(x, y, depth < kNothing && depth - around > kDeep * m_length && around - side < kAtSide * m_length);
            }
        return out;
    }

    /// Those on the left side, each by its largest part: the tyre.
    [[nodiscard]] std::vector<Wheel> wheelsOf() const
    {
        std::vector<Box> parts, found;
        for (const Mesh::Part& part : m_car.parts)
            if (isDrawn(part) && isAtWheel(m_car, part)) {
                Box box;
                box.include(m_car, part);
                if (!box.empty() && box.middle(0) < 0)
                    parts.push_back(box);
            }
        const auto sizeOf = [](const Box& box) { return std::max(box.size(1), box.size(2)); };
        std::ranges::stable_sort(parts, std::greater(), sizeOf);
        for (const Box& box : parts)
            if (std::ranges::none_of(found, [&](const Box& other) { return box.low[2] < other.high[2] && box.high[2] > other.low[2]; }))
                found.push_back(box);
        std::vector<Wheel> out;
        for (const Box& box : found)
            out.push_back({m_left - box.middle(2) * m_scale, m_top - box.middle(1) * m_scale, sizeOf(box) / 2 * m_scale});
        return out;
    }

    /// Puts a disc there with a gap around it.
    void cutOut(const Wheel& wheel, Mask& whole, const Depths& body, const Depths& wheels) const
    {
        const float gap = static_cast<float>(pixels(kGap)), far = wheel.radius + gap;
        const auto edge = [&](float value) { return static_cast<std::uint32_t>(std::clamp(value, 0.0f, static_cast<float>(m_all))); };
        const auto each = [&](const auto& what) {
            for (std::uint32_t y = edge(wheel.y - far); y < edge(wheel.y + far + 1); ++y)
                for (std::uint32_t x = edge(wheel.x - far); x < edge(wheel.x + far + 1); ++x)
                    if (const float distance = std::hypot(static_cast<float>(x) + 0.5f - wheel.x, static_cast<float>(y) + 0.5f - wheel.y); distance < far)
                        what(x, y, distance < wheel.radius);
        };
        const auto isHidden = [&](std::uint32_t x, std::uint32_t y) {
            const std::size_t at = std::size_t{y} * m_all + x;
            return body[at] < wheels[at];
        };
        std::size_t all = 0, hidden = 0;
        each([&](std::uint32_t x, std::uint32_t y, bool isDisc) {
            all += isDisc;
            hidden += isDisc && isHidden(x, y);
        });
        const bool isBehind = static_cast<float>(hidden) > kCovered * static_cast<float>(all);
        const auto step = static_cast<std::uint32_t>(gap);
        each([&](std::uint32_t x, std::uint32_t y, bool isDisc) {
            if (!isBehind)
                whole.set(x, y, isDisc);
            else if (!isHidden(x, y))
                whole.set(x, y, isDisc && !(y >= step && isHidden(x, y - step)));
        });
    }

    const Mesh& m_car;
    std::uint32_t m_size, m_all;
    float m_length = 1, m_scale = 1, m_left = 0, m_top = 0;
};

} // namespace

Image silhouetteOfCar(const Mesh& car, std::uint32_t size) { return Outliner(car, size).draw(); }

} // namespace viewer::games::blur
