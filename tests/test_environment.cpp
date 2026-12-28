// What models mirror in the 3D view.

#include "TestUtil.hpp"

#include "viewer/core/Environment.hpp"
#include "viewer/core/Image.hpp"
#include "viewer/core/Mesh.hpp"
#include "viewer/core/RandomAccessFile.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <span>

using namespace viewer;
using Catch::Approx;

namespace {

using Light = Environment::Light;
using Direction = Environment::Direction;

constexpr Direction kRight{1, 0, 0}, kLeft{-1, 0, 0}, kUp{0, 1, 0}, kDown{0, -1, 0}, kFront{0, 0, 1}, kBehind{0, 0, -1};

ByteBuffer pictureOf(std::uint32_t width, std::uint32_t height, const std::function<std::array<std::uint8_t, 3>(std::uint32_t, std::uint32_t)>& colour)
{
    Image image;
    image.width = width;
    image.height = height;
    for (std::uint32_t y = 0; y < height; ++y)
        for (std::uint32_t x = 0; x < width; ++x) {
            const auto c = colour(x, y);
            image.rgba.insert(image.rgba.end(), {c[0], c[1], c[2], 255});
        }
    return image::encodePng(image).value();
}

/// Which of the three is the brightest by far: 0 red, 1 green, 2 blue, or -1.
int mainColour(const Light& light)
{
    for (std::size_t i = 0; i < 3; ++i)
        if (light[i] > 3 * std::max(light[(i + 1) % 3], light[(i + 2) % 3]))
            return static_cast<int>(i);
    return -1;
}

} // namespace

TEST_CASE("Surroundings that are the same everywhere light everything the same way")
{
    const Environment even([](const Direction&) { return Light{5, 5, 5}; });
    const float light = even.lightOn(kUp)[0];
    CHECK(light == Approx(0.72).margin(0.01)); // however bright they are: white things look white
    for (const Direction& d : {kRight, kLeft, kUp, kDown, kFront, kBehind, Direction{0.6f, 0, 0.8f}, Direction{0.577f, 0.577f, -0.577f}}) {
        CHECK(even.lightOn(d)[1] == Approx(light).margin(0.01));
        for (const float roughness : {0.0f, 0.1f, 0.5f, 1.0f})
            CHECK(even.mirrored(d, roughness)[2] == Approx(light).margin(0.01));
    }
    for (std::size_t level = 0; level < Environment::kLevels; ++level)
        CHECK(even.side(level, 5).size() == Environment::widthOf(level) * Environment::widthOf(level));
}

TEST_CASE("A lamp lights what faces it, and rough surfaces mirror it as a wide glow")
{
    const Environment lamp([](const Direction& d) { return d[0] > 0.9f ? Light{8, 8, 8} : Light{0.05f, 0.05f, 0.05f}; });
    CHECK(lamp.lightOn(kRight)[0] > 2 * lamp.lightOn(kLeft)[0]);
    CHECK(lamp.lightOn(kUp)[0] < lamp.lightOn(kRight)[0]);
    const Direction beside{std::cos(0.6f), 0, std::sin(0.6f)}; // 34 degrees away from its middle
    CHECK(lamp.mirrored(kRight, 0)[0] > 10 * lamp.mirrored(beside, 0)[0]);
    CHECK(lamp.mirrored(kRight, 0.6f)[0] < lamp.mirrored(kRight, 0)[0]);
    CHECK(lamp.mirrored(beside, 0.6f)[0] > 1.2f * lamp.mirrored(beside, 0)[0]);
}

TEST_CASE("A mirror far away shows as much and as sharply")
{
    // Stripes of light and dark. For rough surfaces they run into each other, in the smaller sides they only get smaller.
    const Environment stripes([](const Direction& d) { return std::sin(24 * d[1]) > 0 ? Light{2, 2, 2} : Light{0, 0, 0}; });
    const auto contrast = [](std::span<const Light> side) {
        const auto [least, most] = std::ranges::minmax(side, {}, [](const Light& light) { return light[1]; });
        return most[1] - least[1];
    };
    CHECK(stripes.clearSide(0, 4).data() == stripes.side(0, 4).data());
    CHECK(contrast(stripes.clearSide(3, 4)) > 0.9f * contrast(stripes.side(0, 4)));
    CHECK(contrast(stripes.side(3, 4)) < 0.6f * contrast(stripes.side(0, 4)));
    for (std::size_t level = 1; level < Environment::kLevels; ++level) {
        const auto from = stripes.clearSide(level - 1, 2), to = stripes.clearSide(level, 2);
        const std::size_t width = Environment::widthOf(level);
        REQUIRE(to.size() == width * width);
        CHECK(to[width + 1][0] == Approx((from[4 * width + 2][0] + from[4 * width + 3][0] + from[6 * width + 2][0] + from[6 * width + 3][0]) / 4).margin(1e-4));
    }
}

TEST_CASE("Pictures become surroundings")
{
    // A panorama goes all the way around: its middle is in front, its top above.
    const auto panorama = Environment::fromPicture(pictureOf(128, 64, [](std::uint32_t x, std::uint32_t y) -> std::array<std::uint8_t, 3> {
        if (y < 12)
            return {10, 10, 250};
        return x >= 48 && x < 80 ? std::array<std::uint8_t, 3>{250, 10, 10} : x >= 80 && x < 112 ? std::array<std::uint8_t, 3>{10, 250, 10} : std::array<std::uint8_t, 3>{60, 60, 60};
    }));
    REQUIRE(panorama);
    CHECK(mainColour(panorama->mirrored(kFront, 0)) == 0);
    CHECK(mainColour(panorama->mirrored(kUp, 0)) == 2);
    CHECK(mainColour(panorama->mirrored(kLeft, 0)) == 1); // (who looks to the front has it on his right)
    CHECK(mainColour(panorama->mirrored(kBehind, 0)) == -1);

    // A square one is a mirror ball. The top of the ball shows what is above, its middle the one who took the photo.
    const auto ball = Environment::fromPicture(pictureOf(128, 128, [](std::uint32_t, std::uint32_t y) {
        return y < 44 ? std::array<std::uint8_t, 3>{10, 10, 250} : y < 84 ? std::array<std::uint8_t, 3>{250, 10, 10} : std::array<std::uint8_t, 3>{10, 250, 10};
    }));
    REQUIRE(ball);
    CHECK(mainColour(ball->mirrored(kUp, 0)) == 2);
    CHECK(mainColour(ball->mirrored(kFront, 0)) == 0);
    CHECK(mainColour(ball->mirrored(kDown, 0)) == 1);
    CHECK(ball->lightOn(kUp)[2] > ball->lightOn(kDown)[2]);

    CHECK_FALSE(Environment::fromPicture({}));
    CHECK_FALSE(Environment::fromPicture(asBytes("no picture at all")));
}

TEST_CASE("Radiance pictures keep how bright lamps are")
{
    // 16 x 8, the upper half ten times as bright as the lower one, which is 0.5.
    const auto header = std::string("#?RADIANCE\n# a comment\nFORMAT=32-bit_rle_rgbe\n\n-Y 8 +X 16\n");
    const std::array<std::uint8_t, 4> bright{160, 160, 160, 131}, dim{128, 128, 128, 128}; // 160 / 256 * 2^3 = 5 and 0.5
    test::Writer flat, packed;
    flat.put(header);
    packed.put(header);
    for (int y = 0; y < 8; ++y) {
        const auto& colour = y < 4 ? bright : dim;
        for (int x = 0; x < 16; ++x)
            for (const std::uint8_t value : colour)
                flat.put(value);
        for (const std::uint8_t value : {2, 2, 0, 16})
            packed.put(value);
        for (const std::uint8_t value : colour) { // ten equal ones, then six one by one
            packed.put(std::uint8_t{128 + 10});
            packed.put(value);
            packed.put(std::uint8_t{6});
            for (int i = 0; i < 6; ++i)
                packed.put(value);
        }
    }
    for (const ByteBuffer& file : {flat.bytes, packed.bytes}) {
        const auto made = Environment::fromPicture(file);
        REQUIRE(made);
        CHECK(made->mirrored(kUp, 0)[0] == Approx(10 * made->mirrored(kDown, 0)[0]).epsilon(0.25)); // (lamps are cut off at eight times the mean)
        CHECK(made->mirrored(kUp, 0)[0] > 5 * made->mirrored(kDown, 0)[0]);
    }
    // Whatever is missing, it is an error and nothing worse.
    for (std::size_t size = 0; size < packed.bytes.size(); size += 7)
        CHECK_FALSE(Environment::fromPicture(ByteSpan(packed.bytes).first(size)));
}

TEST_CASE("The street and the studio are built in")
{
    for (const Environment* environment : {&Environment::street(), &Environment::studio()}) {
        CHECK(environment->lightOn(kUp)[1] > 0.4f);
        CHECK(environment->lightOn(kUp)[1] < 2.5f);
        float least = 1e9f, most = 0;
        for (const Light& light : environment->side(0, 4)) {
            least = std::min(least, light[1]);
            most = std::max(most, light[1]);
        }
        CHECK(most > 5 * least); // there is something to be seen in it
    }
    CHECK(Environment::street().lightOn(kUp)[1] > Environment::street().lightOn(kDown)[1]);

    CHECK(Environment::named({}).value().get() == &Environment::street());
    CHECK(Environment::named("outdoors").value().get() == &Environment::street());
    CHECK(Environment::named("studio").value().get() == &Environment::studio());
    CHECK_FALSE(Environment::named("no such picture.hdr"));
    const test::TempDir folder("viewer surroundings");
    const auto file = folder.path / "red.png";
    REQUIRE(writeFile(file, pictureOf(64, 32, [](std::uint32_t, std::uint32_t) { return std::array<std::uint8_t, 3>{250, 10, 10}; })));
    CHECK(mainColour(Environment::named(file).value()->mirrored(kFront, 0)) == 0);
}

TEST_CASE("How a part shines is told by its numbers, or else by its effect's name")
{
    const auto shine = [](std::string shader, std::optional<Mesh::Part::Mirror> mirror = {}, std::uint32_t color = 0) {
        Mesh::Part part;
        part.shader = std::move(shader);
        part.mirror = mirror;
        part.color = color;
        return mesh::shineOf(part);
    };
    CHECK(shine("veh_Paint_a_b_c.fx").lacquer == 1);
    CHECK(shine("veh_matt_c_f.fx").roughness > 0.5f);
    CHECK(shine("veh_matt_c_f.fx", Mesh::Part::Mirror{0, 0}).flat < 0.1f);
    CHECK(shine("veh_default_a_b.fx", Mesh::Part::Mirror{0.05f, 0.35f}, 0x202020).flat == 0.35f);
    CHECK(shine("veh_default_a_b.fx", Mesh::Part::Mirror{1, 1}, 0x010101).straight == 1); // chrome is a black mirror
    const mesh::Shine orange = shine("veh_default_a_b.fx", Mesh::Part::Mirror{0.4f, 0.7f}, 0xD66B24);
    CHECK(orange.metal == Approx(0.4));
    CHECK(orange.lacquer > 0.5f);
    Mesh::Part chrome, plastic;
    chrome.surface = {.metallic = 1, .roughness = 0.05f};
    plastic.surface = {.metallic = 0, .roughness = 0.7f};
    CHECK(mesh::shineOf(chrome).metal > 0.9f);
    CHECK(mesh::shineOf(plastic).metal == 0);
    CHECK(mesh::shineOf(plastic).straight == Approx(0.04));
}
