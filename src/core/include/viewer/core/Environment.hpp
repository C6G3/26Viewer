#pragma once

#include "viewer/core/Bytes.hpp"
#include "viewer/core/Error.hpp"

#include <array>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <memory>
#include <span>
#include <vector>

namespace viewer {

/// What is around a model: shiny surfaces mirror it, and the light on all others comes from it. Seen from the model, y is
/// up, +x to the right and +z behind the one who looks at it from the front.
///
/// It is kept as the six sides of a cube, and again smaller and more blurred for surfaces that mirror less sharply. A third
/// time it is only smaller: a mirror that is far away shows as much in fewer pixels, and as sharply.
class Environment {
public:
    using Light = std::array<float, 3>;     ///< Red, green, blue, from 0 to any brightness.
    using Direction = std::array<float, 3>; ///< Of length 1.

    static constexpr std::size_t kSides = 6;  ///< +x, -x, +y, -y, +z, -z, each as Direct3D and OpenGL have it.
    static constexpr std::size_t kLevels = 8; ///< The last one is for a surface that is as rough as can be.
    static constexpr std::size_t kWidth = 512;

    /// `lightFrom` says what comes from a direction. All of it is made brighter or darker, so that white things look white.
    explicit Environment(const std::function<Light(const Direction&)>& lightFrom);

    /// Outdoors, on a street with trees on a cloudy day, and a photo studio.
    [[nodiscard]] static const Environment& street();
    [[nodiscard]] static const Environment& studio();
    /// From a .png, .jpg, .dds or .hdr file: a photo of a mirror ball if it is square, or else a panorama, which goes all
    /// the way around and is twice as wide as high.
    [[nodiscard]] static Result<Environment> fromPicture(ByteSpan file);
    /// The one that somebody asks for: "outdoors" (or nothing at all), "studio", or the path of such a picture.
    [[nodiscard]] static Result<std::shared_ptr<const Environment>> named(const std::filesystem::path& name);

    [[nodiscard]] static constexpr std::size_t widthOf(std::size_t level) noexcept { return kWidth >> level; }
    /// The rows of one side, from the top, as a surface mirrors it whose roughness is `level` in kLevels - 1.
    [[nodiscard]] std::span<const Light> side(std::size_t level, std::size_t side) const noexcept;
    /// The same without that blur.
    [[nodiscard]] std::span<const Light> clearSide(std::size_t level, std::size_t side) const noexcept;

    /// What a surface mirrors that sends one's look there. `roughness` from 0, a mirror, to 1.
    [[nodiscard]] Light mirrored(const Direction& to, float roughness) const noexcept;
    /// How bright a white matt surface is that faces there.
    [[nodiscard]] Light lightOn(const Direction& facing) const noexcept;
    /// That for a shader, as the factors of 1, y, z, x, xy, yz, 3z² - 1, xz and x² - y² of the direction.
    [[nodiscard]] const std::array<Light, 9>& lightWaves() const noexcept { return m_waves; }

private:
    using Level = std::array<std::vector<Light>, kSides>;

    std::array<Level, kLevels> m_levels;
    std::array<Level, kLevels> m_clear; ///< Without the first one, which is the same in both.
    std::array<Light, 9> m_waves{};
};

} // namespace viewer
