#include "viewer/core/Environment.hpp"

#include "viewer/core/Image.hpp"
#include "viewer/core/RandomAccessFile.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <string_view>
#include <thread>

namespace viewer {

namespace {

using Light = Environment::Light;
using Direction = Environment::Direction;

constexpr float kPi = std::numbers::pi_v<float>;

Light operator*(const Light& a, float s) noexcept { return {a[0] * s, a[1] * s, a[2] * s}; }
Light operator+(const Light& a, const Light& b) noexcept { return {a[0] + b[0], a[1] + b[1], a[2] + b[2]}; }
float dot(const Direction& a, const Direction& b) noexcept { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
Direction unit(const Direction& a) noexcept
{
    const float length = std::sqrt(dot(a, a));
    return {a[0] / length, a[1] / length, a[2] / length};
}
float brightness(const Light& light) noexcept { return 0.2126f * light[0] + 0.7152f * light[1] + 0.0722f * light[2]; }

// ---- The cube ----

using Sides = std::array<std::vector<Light>, Environment::kSides>;

/// Where a place on a side is: `right` and `down` from -1 to 1.
Direction directionOf(std::size_t side, float right, float down) noexcept
{
    switch (side) {
    case 0: return unit({1, -down, -right});
    case 1: return unit({-1, -down, right});
    case 2: return unit({right, 1, down});
    case 3: return unit({right, -1, -down});
    case 4: return unit({right, -down, 1});
    default: return unit({-right, -down, -1});
    }
}

Direction directionOf(std::size_t side, std::size_t x, std::size_t y, std::size_t width) noexcept
{
    const float size = 2.0f / static_cast<float>(width);
    return directionOf(side, (static_cast<float>(x) + 0.5f) * size - 1, (static_cast<float>(y) + 0.5f) * size - 1);
}

/// What the sides show in a direction, mixed from the four nearest values of the side.
Light seen(const Sides& sides, std::size_t width, const Direction& d) noexcept
{
    const float x = std::abs(d[0]), y = std::abs(d[1]), z = std::abs(d[2]);
    std::size_t side = 0;
    float right = 0, down = 0, ahead = 1;
    if (x >= y && x >= z) {
        side = d[0] > 0 ? 0 : 1;
        right = d[0] > 0 ? -d[2] : d[2];
        down = -d[1];
        ahead = x;
    } else if (y >= z) {
        side = d[1] > 0 ? 2 : 3;
        right = d[0];
        down = d[1] > 0 ? d[2] : -d[2];
        ahead = y;
    } else {
        side = d[2] > 0 ? 4 : 5;
        right = d[2] > 0 ? d[0] : -d[0];
        down = -d[1];
        ahead = z;
    }
    const float last = static_cast<float>(width - 1);
    const float u = std::clamp((right / ahead + 1) / 2 * static_cast<float>(width) - 0.5f, 0.0f, last);
    const float v = std::clamp((down / ahead + 1) / 2 * static_cast<float>(width) - 0.5f, 0.0f, last);
    const auto left = static_cast<std::size_t>(u), top = static_cast<std::size_t>(v);
    const std::size_t next = std::min(left + 1, width - 1), below = std::min(top + 1, width - 1);
    const float du = u - static_cast<float>(left), dv = v - static_cast<float>(top);
    const std::vector<Light>& from = sides[side];
    return (from[top * width + left] * (1 - du) + from[top * width + next] * du) * (1 - dv)
           + (from[below * width + left] * (1 - du) + from[below * width + next] * du) * dv;
}

/// Does `work` for 0 to `count` - 1, six at a time.
void inParallel(std::size_t count, const std::function<void(std::size_t)>& work)
{
    constexpr std::size_t kWorkers = 6;
    std::vector<std::jthread> workers;
    for (std::size_t w = 0; w < kWorkers; ++w)
        workers.emplace_back([&, w] {
            for (std::size_t i = w; i < count; i += kWorkers)
                work(i);
        });
}

/// Fills six sides. `lightFrom` gets a direction.
template <typename LightFrom>
Sides filled(std::size_t width, const LightFrom& lightFrom)
{
    Sides sides;
    inParallel(sides.size(), [&](std::size_t side) {
        sides[side].resize(width * width);
        for (std::size_t y = 0; y < width; ++y)
            for (std::size_t x = 0; x < width; ++x)
                sides[side][y * width + x] = lightFrom(directionOf(side, x, y, width));
    });
    return sides;
}

/// Each value the mean of four.
Sides halved(const Sides& from, std::size_t width)
{
    Sides out;
    for (std::size_t side = 0; side < from.size(); ++side) {
        out[side].resize(width / 2 * (width / 2));
        for (std::size_t y = 0; y < width / 2; ++y)
            for (std::size_t x = 0; x < width / 2; ++x) {
                const Light* a = &from[side][2 * y * width + 2 * x];
                out[side][y * (width / 2) + x] = (a[0] + a[1] + a[width] + a[width + 1]) * 0.25f;
            }
    }
    return out;
}

/// The bits of a number the other way round, as a share of 1: they fill the space between 0 and 1 evenly.
float scattered(std::uint32_t i) noexcept
{
    std::uint32_t bits = 0;
    for (int b = 0; b < 32; ++b)
        bits |= (i >> b & 1u) << (31 - b);
    return static_cast<float>(bits) * 2.3283064365386963e-10f;
}

/// One of the ways a rough surface throws light that comes straight at it, by how often (GGX).
struct Bounce {
    Direction to; ///< The surface faces +z.
    float size;   ///< How large a piece of the surroundings it stands for (steradian).
};

std::vector<Bounce> bouncesOf(float roughness, std::uint32_t count)
{
    std::vector<Bounce> out;
    const float a = roughness * roughness;
    for (std::uint32_t i = 0; i < count; ++i) {
        const float around = 2 * kPi * (static_cast<float>(i) + 0.5f) / static_cast<float>(count), share = scattered(i);
        const float cosine = std::sqrt((1 - share) / (1 + (a * a - 1) * share)), sine = std::sqrt(1 - cosine * cosine);
        const Direction half{sine * std::cos(around), sine * std::sin(around), cosine};
        const Direction to{2 * cosine * half[0], 2 * cosine * half[1], 2 * cosine * half[2] - 1};
        if (to[2] <= 0)
            continue;
        const float spread = cosine * cosine * (a * a - 1) + 1, density = a * a / (kPi * spread * spread) / 4;
        out.push_back({to, 1 / (static_cast<float>(count) * density)});
    }
    return out;
}

// ---- Pictures ----

/// A picture as light.
struct Plate {
    std::size_t width = 0, height = 0;
    std::vector<Light> light;

    /// `across` and `down` from 0 to 1. A panorama goes on at the other end.
    [[nodiscard]] Light at(float across, float down, bool isPanorama) const noexcept
    {
        const float x = across * static_cast<float>(width) - 0.5f, y = std::clamp(down * static_cast<float>(height) - 0.5f, 0.0f, static_cast<float>(height - 1));
        const float left = std::floor(x);
        const auto column = [&](float c) {
            const auto wide = static_cast<long>(width);
            const long i = static_cast<long>(c);
            return static_cast<std::size_t>(isPanorama ? ((i % wide) + wide) % wide : std::clamp(i, 0l, wide - 1));
        };
        const auto top = static_cast<std::size_t>(y);
        const std::size_t below = std::min(top + 1, height - 1), a = column(left), b = column(left + 1);
        const float dx = x - left, dy = y - static_cast<float>(top);
        return (light[top * width + a] * (1 - dx) + light[top * width + b] * dx) * (1 - dy)
               + (light[below * width + a] * (1 - dx) + light[below * width + b] * dx) * dy;
    }
};

Plate halved(const Plate& from)
{
    Plate out{std::max<std::size_t>(from.width / 2, 1), std::max<std::size_t>(from.height / 2, 1), {}};
    out.light.resize(out.width * out.height);
    for (std::size_t y = 0; y < out.height; ++y)
        for (std::size_t x = 0; x < out.width; ++x) {
            const std::size_t right = std::min(2 * x + 1, from.width - 1), below = std::min(2 * y + 1, from.height - 1);
            out.light[y * out.width + x] = (from.light[2 * y * from.width + 2 * x] + from.light[2 * y * from.width + right] + from.light[below * from.width + 2 * x]
                                            + from.light[below * from.width + right]) * 0.25f;
        }
    return out;
}

/// Radiance's .hdr: three numbers with one exponent for each point, the rows packed by runs of equal bytes.
Result<Plate> readHdr(ByteSpan file)
{
    const auto damaged = [] { return fail(ErrorCode::InvalidFormat, "this .hdr picture is damaged, or of a kind that isn't known"); };
    const std::string_view all(reinterpret_cast<const char*>(file.data()), file.size());
    const std::size_t end = all.find("\n\n");
    if (end == std::string_view::npos || !all.substr(0, end).contains("FORMAT=32-bit_rle_rgbe"))
        return damaged();
    std::size_t at = end + 2;
    const std::size_t line = all.find('\n', at);
    Plate out;
    if (line == std::string_view::npos || std::sscanf(std::string(all.substr(at, line - at)).c_str(), "-Y %zu +X %zu", &out.height, &out.width) != 2
        || out.width == 0 || out.height == 0 || out.width > 32'768 || out.height > 32'768 || out.width * out.height > 100'000'000)
        return damaged();
    at = line + 1;
    const auto byte = [&](std::size_t i) { return std::to_integer<std::uint8_t>(file[i]); };
    out.light.resize(out.width * out.height);
    std::vector<std::uint8_t> row(out.width * 4);
    for (std::size_t y = 0; y < out.height; ++y) {
        const bool isPacked = at + 4 <= file.size() && byte(at) == 2 && byte(at + 1) == 2 && (std::size_t{byte(at + 2)} << 8 | byte(at + 3)) == out.width;
        if (isPacked) {
            at += 4;
            for (std::size_t channel = 0; channel < 4; ++channel)
                for (std::size_t x = 0; x < out.width;) {
                    if (at + 2 > file.size())
                        return damaged();
                    std::size_t count = byte(at++);
                    const bool isRun = count > 128;
                    count -= isRun ? 128 : 0;
                    if (count == 0 || x + count > out.width || at + (isRun ? 1 : count) > file.size())
                        return damaged();
                    for (std::size_t i = 0; i < count; ++i)
                        row[(x + i) * 4 + channel] = byte(at + (isRun ? 0 : i));
                    at += isRun ? 1 : count;
                    x += count;
                }
        } else {
            if (at + row.size() > file.size())
                return damaged();
            for (std::size_t i = 0; i < row.size(); ++i)
                row[i] = byte(at + i);
            at += row.size();
        }
        for (std::size_t x = 0; x < out.width; ++x) {
            const std::uint8_t* p = &row[4 * x];
            const float scale = p[3] ? std::ldexp(1.0f, int{p[3]} - 136) : 0.0f;
            out.light[y * out.width + x] = {static_cast<float>(p[0]) * scale, static_cast<float>(p[1]) * scale, static_cast<float>(p[2]) * scale};
        }
    }
    return out;
}

/// Lamps are as bright as paper in an ordinary picture. Here they get back some of what the camera cut off.
Plate plateOf(const Image& image)
{
    Plate out{image.width, image.height, {}};
    if (out.width == 0 || out.height == 0 || image.rgba.size() < out.width * out.height * 4)
        return {};
    out.light.reserve(out.width * out.height);
    std::array<float, 256> light;
    for (std::size_t i = 0; i < light.size(); ++i)
        light[i] = image::toLight(static_cast<float>(i) / 255);
    for (std::size_t i = 0; i < out.width * out.height; ++i) {
        const Light c{light[image.rgba[4 * i]], light[image.rgba[4 * i + 1]], light[image.rgba[4 * i + 2]]};
        const float most = std::max({c[0], c[1], c[2]});
        out.light.push_back(c * (1 + 1.5f * most * most * most * most));
    }
    return out;
}

/// The panoramas that are built in. See surroundings/README.md.
constexpr std::uint8_t kStreet[]{
#include "surroundings/street.inc"
};
constexpr std::uint8_t kStudio[]{
#include "surroundings/studio.inc"
};

Plate builtIn(std::span<const std::uint8_t> file)
{
    const auto image = image::decodeJpeg(std::as_bytes(file));
    Plate out{1, 1, {{1, 1, 1}}};
    if (!image)
        return out;
    out = {image->width, image->height, {}};
    out.light.reserve(out.width * out.height);
    for (std::size_t i = 0; i < out.width * out.height; ++i) {
        Light& light = out.light.emplace_back();
        for (std::size_t c = 0; c < 3; ++c) {
            const float root = static_cast<float>(image->rgba[4 * i + c]) / 255;
            light[c] = root * root * root;
        }
    }
    return out;
}

/// What a picture shows of a place, all around.
Environment aroundIn(const Plate& plate)
{
    const bool isBall = std::abs(static_cast<float>(plate.width) / static_cast<float>(plate.height) - 1) < 0.1f;
    return Environment([&](const Direction& d) {
        if (!isBall)
            return plate.at(0.5f - std::atan2(d[0], d[2]) / (2 * kPi), std::acos(std::clamp(d[1], -1.0f, 1.0f)) / kPi, true);
        // The ball is seen from +z: this is where on it one sees what lies in that direction. Its edge is left out.
        constexpr float kBall = 0.975f;
        const float length = std::max(std::sqrt(d[0] * d[0] + d[1] * d[1] + (d[2] + 1) * (d[2] + 1)), 1e-6f);
        return plate.at(0.5f + 0.5f * kBall * d[0] / length, 0.5f - 0.5f * kBall * d[1] / length, false);
    });
}

} // namespace

Environment::Environment(const std::function<Light(const Direction&)>& lightFrom)
{
    std::array<Sides, kLevels> plain;
    plain[0] = filled(kWidth, [&](const Direction& d) {
        Light light = lightFrom(d);
        for (float& c : light)
            c = std::isfinite(c) ? std::clamp(c, 0.0f, 1e4f) : 0.0f;
        return light;
    });

    // How bright it is. No lamp is more than so many times as bright as all of it: a sun would only make white spots.
    for (int pass = 0; pass < 2; ++pass) {
        double sum = 0;
        for (const std::vector<Light>& side : plain[0])
            for (const Light& light : side)
                sum += brightness(light);
        const auto mean = static_cast<float>(sum / static_cast<double>(kSides * kWidth * kWidth));
        const float most = std::max(mean * 8, 1e-6f);
        for (std::vector<Light>& side : plain[0])
            for (Light& light : side)
                if (const float highest = std::max({light[0], light[1], light[2]}); highest > most)
                    light = light * (most / highest);
    }
    for (std::size_t level = 1; level < kLevels; ++level)
        plain[level] = halved(plain[level - 1], widthOf(level - 1));

    // The light on a matt surface changes so slowly with where it faces that nine numbers say it all.
    constexpr std::size_t kCoarse = 4;
    const std::size_t width = widthOf(kCoarse);
    std::array<Light, 9> sums{};
    for (std::size_t side = 0; side < kSides; ++side)
        for (std::size_t y = 0; y < width; ++y)
            for (std::size_t x = 0; x < width; ++x) {
                const Direction d = directionOf(side, x, y, width);
                const float ahead = std::max({std::abs(d[0]), std::abs(d[1]), std::abs(d[2])});
                const float size = 4 / static_cast<float>(width * width) * ahead * ahead * ahead; // steradian
                const Light light = plain[kCoarse][side][y * width + x] * size;
                const std::array<float, 9> wave{1, d[1], d[2], d[0], d[0] * d[1], d[1] * d[2], 3 * d[2] * d[2] - 1, d[0] * d[2], d[0] * d[0] - d[1] * d[1]};
                for (std::size_t i = 0; i < wave.size(); ++i)
                    sums[i] = sums[i] + light * wave[i];
            }
    // (The squares of the waves' own factors, times what a matt surface makes of each: 1, 2/3 and 1/4.)
    constexpr std::array<float, 9> kShare{0.0795775f, 0.1591549f, 0.1591549f, 0.1591549f, 0.2984155f, 0.2984155f, 0.0248680f, 0.2984155f, 0.0746039f};
    for (std::size_t i = 0; i < sums.size(); ++i)
        m_waves[i] = sums[i] * kShare[i];

    // White paper in it is white.
    constexpr std::array<Direction, 5> kUsual{{{0, 1, 0}, {1, 0, 0}, {-1, 0, 0}, {0, 0, 1}, {0, 0, -1}}};
    float mean = 0;
    for (const Direction& d : kUsual)
        mean += brightness(lightOn(d)) / static_cast<float>(kUsual.size());
    const float scale = 0.72f / std::max(mean, 1e-6f);
    for (Light& wave : m_waves)
        wave = wave * scale;
    for (Sides& sides : plain)
        for (std::vector<Light>& side : sides)
            for (Light& light : side)
                light = light * scale;

    // Rough surfaces mirror a piece of it for each point, wider the rougher they are.
    for (std::size_t level = 1; level < kLevels; ++level) {
        const std::vector<Bounce> bounces = bouncesOf(static_cast<float>(level) / static_cast<float>(kLevels - 1), level == 1 ? 12 : level == 2 ? 24 : 40);
        m_levels[level] = filled(widthOf(level), [&](const Direction& facing) {
            const Direction side = unit(std::abs(facing[1]) < 0.9f ? Direction{facing[2], 0, -facing[0]} : Direction{0, -facing[2], facing[1]});
            const Direction up{facing[1] * side[2] - facing[2] * side[1], facing[2] * side[0] - facing[0] * side[2], facing[0] * side[1] - facing[1] * side[0]};
            Light sum{};
            float weight = 0;
            for (const Bounce& bounce : bounces) {
                Direction to;
                for (std::size_t i = 0; i < 3; ++i)
                    to[i] = side[i] * bounce.to[0] + up[i] * bounce.to[1] + facing[i] * bounce.to[2];
                // The level whose values are about as large as the piece.
                const float smallest = 4 * kPi / static_cast<float>(kSides * kWidth * kWidth);
                const float finer = std::clamp(0.5f * std::log2(bounce.size / smallest) + 0.5f, 0.0f, static_cast<float>(kLevels - 1));
                const auto from = static_cast<std::size_t>(finer);
                const std::size_t next = std::min(from + 1, kLevels - 1);
                const float share = finer - static_cast<float>(from);
                sum = sum + (seen(plain[from], widthOf(from), to) * (1 - share) + seen(plain[next], widthOf(next), to) * share) * bounce.to[2];
                weight += bounce.to[2];
            }
            return sum * (1 / std::max(weight, 1e-6f));
        });
    }
    m_levels[0] = std::move(plain[0]);
    m_clear = std::move(plain);
}

const Environment& Environment::street()
{
    static const Environment made = aroundIn(builtIn(kStreet));
    return made;
}

const Environment& Environment::studio()
{
    static const Environment made = aroundIn(builtIn(kStudio));
    return made;
}

Result<Environment> Environment::fromPicture(ByteSpan file)
{
    const std::string_view start(reinterpret_cast<const char*>(file.data()), std::min<std::size_t>(file.size(), 11));
    if (start.starts_with("DDS ")) // it may be the sides of a cube itself
        if (const auto stored = image::readDds(file); stored && stored->layers == kSides && stored->width == stored->height) {
            Sides sides;
            for (std::uint32_t side = 0; side < kSides; ++side) {
                const auto image = image::decodeLevel(*stored, side, 0);
                if (!image)
                    return std::unexpected(image.error());
                sides[side] = plateOf(*image).light;
                if (sides[side].size() != std::size_t{stored->width} * stored->width)
                    return fail(ErrorCode::InvalidFormat, "the picture is damaged");
            }
            return Environment([&](const Direction& d) { return seen(sides, stored->width, d); });
        }
    Plate plate;
    if (start.starts_with("#?RADIANCE") || start.starts_with("#?RGBE")) {
        auto read = readHdr(file);
        if (!read)
            return std::unexpected(read.error());
        plate = std::move(*read);
    } else {
        const auto image = start.starts_with("DDS ") ? image::decodeDds(file) : image::decodePicture(file);
        if (!image)
            return std::unexpected(image.error());
        plate = plateOf(*image);
    }
    if (plate.light.empty())
        return fail(ErrorCode::InvalidFormat, "the picture is empty");
    while (plate.width > 2400) // (finer than the sides of the cube)
        plate = halved(plate);
    return aroundIn(plate);
}

Result<std::shared_ptr<const Environment>> Environment::named(const std::filesystem::path& name)
{
    const auto builtIn = [](const Environment& one) { return std::shared_ptr<const Environment>(&one, [](const Environment*) {}); };
    if (name.empty() || name == "outdoors")
        return builtIn(street());
    if (name == "studio")
        return builtIn(studio());
    const auto file = readFile(name);
    if (!file)
        return std::unexpected(file.error());
    auto made = fromPicture(*file);
    if (!made)
        return std::unexpected(made.error());
    return std::make_shared<const Environment>(std::move(*made));
}

std::span<const Light> Environment::side(std::size_t level, std::size_t side) const noexcept { return m_levels[level][side]; }

std::span<const Light> Environment::clearSide(std::size_t level, std::size_t side) const noexcept
{
    return (level == 0 ? m_levels : m_clear)[level][side];
}

Light Environment::mirrored(const Direction& to, float roughness) const noexcept
{
    const float level = std::clamp(roughness, 0.0f, 1.0f) * static_cast<float>(kLevels - 1);
    const auto from = static_cast<std::size_t>(level);
    const std::size_t next = std::min(from + 1, kLevels - 1);
    const float share = level - static_cast<float>(from);
    return seen(m_levels[from], widthOf(from), to) * (1 - share) + seen(m_levels[next], widthOf(next), to) * share;
}

Light Environment::lightOn(const Direction& d) const noexcept
{
    const std::array<float, 9> wave{1, d[1], d[2], d[0], d[0] * d[1], d[1] * d[2], 3 * d[2] * d[2] - 1, d[0] * d[2], d[0] * d[0] - d[1] * d[1]};
    Light out{};
    for (std::size_t i = 0; i < wave.size(); ++i)
        out = out + m_waves[i] * wave[i];
    for (float& c : out)
        c = std::max(c, 0.0f);
    return out;
}

} // namespace viewer
