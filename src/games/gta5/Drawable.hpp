#pragma once

#include "Resource.hpp"

#include "viewer/core/Animation.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace viewer::games::gta5 {

/// A picture a material uses.
struct ShaderTexture {
    std::uint32_t parameter = 0; ///< Hash of the setting: "DiffuseSampler".
    std::string name;            ///< The picture's name, or empty for none.
    std::size_t at = Resource::kNowhere; ///< The picture's record, when the file itself holds it.
};
/// A number (or several rows of four) of a material.
struct ShaderValue {
    std::uint32_t parameter = 0;
    std::vector<std::array<float, 4>> rows;
};

/// One material: a shader with its pictures and numbers.
struct Shader {
    std::uint32_t name = 0;   ///< "vehicle_paint1"
    std::uint32_t preset = 0; ///< "vehicle_paint1.sps"
    std::uint8_t bucket = 0;  ///< When it is drawn: 0 solid, 1 see-through, 2 decal, 3 with holes, 6 water…
    std::vector<ShaderTexture> textures;
    std::vector<ShaderValue> values;

    [[nodiscard]] std::string label() const;
    /// The picture of the setting called `parameter`, or empty.
    [[nodiscard]] std::string texture(std::string_view parameter) const;
    [[nodiscard]] const ShaderValue* value(std::string_view parameter) const;
};

/// Which of a vehicle's colours paints a material (its setting matDiffuseColor).
enum class PaintLayer { None, Custom, Primary, Secondary, Pearlescent, Wheel, Default, InteriorTrim, InteriorDash };
[[nodiscard]] PaintLayer paintLayer(const Shader& shader);
/// "PRIMARY", "INTERIOR TRIM"…, as Sollumz writes it behind a material's name; empty for the first two and Default.
[[nodiscard]] std::string_view paintLayerName(PaintLayer layer) noexcept;

/// Which way and how far a bone turns.
struct TurnLimit {
    std::array<float, 3> lowest{}; ///< Radians about x, y, z.
    std::array<float, 3> highest{};
};

struct Bone {
    std::string name;
    int parent = -1;
    std::uint16_t tag = 0; ///< The game's number for it: a hash of the name.
    std::uint16_t flags = 0;
    Transform rest;    ///< Relative to the parent.
    Matrix43 place{1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0}; ///< In the model.
    std::optional<TurnLimit> turns;
};
/// The game's number for a bone called `name`.
[[nodiscard]] std::uint16_t boneTag(std::string_view name) noexcept;

/// Triangles with one material.
struct GeometryRef {
    std::size_t at = 0;
    std::uint16_t shader = 0;
    std::uint32_t vertices = 0;
    std::uint32_t triangles = 0;
};
/// A list of geometries.
struct ModelRef {
    std::size_t at = 0;
    std::uint8_t bone = 0;    ///< What it hangs on, unless it is skinned.
    bool skinned = false;     ///< Each vertex says which bones move it.
    std::vector<GeometryRef> geometries;
};

struct Lamp {
    std::array<float, 3> position{};
    std::array<std::uint8_t, 3> colour{};
    float intensity = 0;
    float reach = 0;
    std::uint16_t bone = 0; ///< A bone's tag.
    std::uint8_t kind = 0;  ///< 1 point, 2 spot, 4 capsule.
};

/// A model with its materials, bones and up to four levels of detail.
struct Drawable {
    std::size_t at = 0;
    std::string name;
    std::array<float, 3> boxMin{};
    std::array<float, 3> boxMax{};
    float radius = 0;
    std::array<float, 4> lodDistances{};
    std::vector<Shader> shaders;
    std::vector<Bone> bones; ///< Parents come before their children.
    std::array<std::vector<ModelRef>, 4> lods; ///< High, medium, low, very low.
    std::vector<Lamp> lamps;
    std::size_t collision = Resource::kNowhere;

    [[nodiscard]] int findBone(std::uint16_t tag) const noexcept;
};
/// `inFragment`: the longer record used in .yft files.
[[nodiscard]] Drawable readDrawable(const Resource& resource, std::size_t at, bool inFragment);

/// A piece of a fragment that can come off, break or move.
struct FragmentGroup {
    std::string name;
    int parent = -1; ///< Index of a group.
    float strength = 0; ///< -1: never comes off.
    float latchStrength = 0;
    float mass = 0;
    float damageHealth = 0;
    float minDamageForce = 0;
    std::uint8_t glassWindow = 255;
    std::uint8_t glassFlags = 0;
    std::uint8_t firstChild = 0;
    std::uint8_t childCount = 0;
};
/// A collision shape of a fragment, with its weight and the bone it is on.
struct FragmentChild {
    int group = -1;
    std::uint16_t boneTag = 0;
    float mass = 0;
    float damagedMass = 0;
    std::size_t drawable = Resource::kNowhere; ///< Wheels have their model here.
    bool breakableWindow = false;              ///< The game has a pattern for it to crack in.
};
/// An object with parts (.yft): every vehicle.
struct Fragment {
    std::string name;
    Drawable drawable;
    std::vector<Drawable> others; ///< Models beside the first (a damaged version…).
    std::vector<FragmentGroup> groups;
    std::vector<FragmentChild> children;
    std::size_t collision = Resource::kNowhere; ///< A composite with one shape per child.
    std::size_t glassWindows = 0; ///< Panes of props that shatter.
    std::size_t vehicleWindows = 0;
    std::vector<Lamp> lamps;
};
[[nodiscard]] Fragment readFragment(const Resource& resource);

/// What a resource with models holds.
struct ModelFile {
    std::optional<Fragment> fragment; ///< .yft
    std::vector<Drawable> drawables;  ///< .ydr (one), .ydd (several, named)
};
[[nodiscard]] Result<ModelFile> readModelFile(const Resource& resource);

/// A geometry's vertices and triangles, in the game's coordinates: metres, x to the right, y forwards, z up.
struct GeometryData {
    std::vector<float> positions; ///< x, y, z per vertex.
    std::vector<float> normals;   ///< The same, or empty.
    std::vector<float> uvs;       ///< u, v per vertex, or empty.
    std::vector<std::uint8_t> colours;  ///< r, g, b, a per vertex ("Color 1"), or empty.
    std::vector<std::uint8_t> colours2; ///< The second set, or empty.
    std::vector<std::uint8_t> weights;  ///< Four per vertex, or empty.
    std::vector<std::uint16_t> bones;   ///< Four per vertex: numbers of bones in the skeleton.
    std::vector<std::uint32_t> indices; ///< Three per triangle.
};
[[nodiscard]] Result<GeometryData> readGeometry(const Resource& resource, const GeometryRef& geometry);

} // namespace viewer::games::gta5
