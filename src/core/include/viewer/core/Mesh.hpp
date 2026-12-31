#pragma once

#include "viewer/core/Bytes.hpp"
#include "viewer/core/Error.hpp"
#include "viewer/core/FileContext.hpp"
#include "viewer/core/Image.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace viewer {

/// Geometry ready for display: positions plus triangle lists, split into
/// parts that can be shown/hidden, each with its levels of detail (LODs).
struct Mesh {
    /// A run of `indexCount` indices (triangles) in `indices`.
    struct Range {
        std::uint32_t firstIndex = 0;
        std::uint32_t indexCount = 0;
    };
    /// A texture input of a part's material ("g_MeshTexture" → Mesh::textures[3]).
    struct TextureSlot {
        std::string name;  ///< The effect's parameter: "g_MeshTexture", "tAlbedo", "g_BumpTexture"...
        int texture = -1;  ///< Index into Mesh::textures, or -1 when the file doesn't hold it.
    };
    /// A number (or several) the material sets in its effect ("g_vMtlParameters").
    struct Constant {
        std::string name;
        std::vector<float> values;
    };
    /// One piece of the model (one draw call / material in the game).
    struct Part {
        std::string name;        ///< "e_door_left", or "Part 12" when the file has no names
        std::string group;       ///< Folder in the parts tree when there are no nodes ("Buffer 2").
        std::string material;    ///< "Material 10" (several parts of one node differ by material)
        std::string shader;      ///< Effect the game draws it with ("veh_Paint_a_b_c.fx"), if known.
        int node = -1;           ///< Index into Mesh::nodes, or -1.
        std::vector<Range> lods; ///< [0] = most detailed. An empty range: not drawn at that level.
        bool shadow = false;     ///< A shadow hull (used for the game's shadows; hidden by default).
        bool collision = false;  ///< A collision shape (what the game's physics touches; never drawn by the game).
        bool startHidden = false; ///< Unticked when the model opens (e.g. a level's other route layouts).
        std::uint32_t color = 0; ///< 0xRRGGBB to draw it in, or 0 for the viewer's own colours.
        /// Whether the game mixes the part's picture with a colour the player picks: the paint
        /// (the viewer lets you pick one, too), or another one that is shown as `color`.
        enum class Tint { None, Paint, Fixed };
        Tint tint = Tint::None;
        /// How its texture's alpha is used, when the file says so (Blur levels'
        /// render states); Unknown: the viewer judges by the effect's name.
        enum class Alpha { Unknown, Opaque, CutOut, Blend };
        Alpha alpha = Alpha::Unknown;
        std::vector<TextureSlot> textures; ///< The material's textures, as the game binds them.
        std::vector<Constant> constants;   ///< The material's other settings.
        /// Skinned parts: the bone each of its vertices' bone slots means (slot i →
        /// the skeleton bone named bones[i]). Empty for rigid parts.
        std::vector<std::string> bones;
        /// The game draws it only while the camera is this near (metres); none: from anywhere.
        std::optional<float> drawnWithin{};
        /// How it takes the light, when the file says so in numbers (glTF) instead of by naming an effect.
        struct Surface {
            float metallic = 0;  ///< 1: reflects in its own colour, like chrome.
            float roughness = 1; ///< From 0, a mirror, to 1, chalk.
            float opacity = 1;   ///< Below 1 it is see-through all over, like glass.
            float glow = 0;      ///< 1: it shines by itself and has its colour whatever the light, like a lamp.
        };
        std::optional<Surface> surface{};
        /// How much of what is around it a part mirrors, from 0 to 1, when the file says that: seen straight on, and at a flat angle.
        struct Mirror {
            float straight = 0;
            float flat = 0;
        };
        std::optional<Mirror> mirror{};
    };
    /// A named node of the model's hierarchy ("e_exterior" > "e_door_left" > "e_mirror_left").
    struct Node {
        std::string name;
        int parent = -1; ///< Index into nodes, or -1 for a root.
        /// Where the node sits in model space (row vectors: p' = p * R + t; R's rows then t).
        std::array<float, 12> transform{1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};
        /// How far the file says what is on this node reaches: from x, y, z to x, y, z in the
        /// node's own space. A game goes by it to leave out what can't be seen.
        std::optional<std::array<float, 6>> reach{};
    };

    /// A texture stored in the model file itself.
    struct Texture {
        std::string name; ///< "audis3_1"
        Image image;      ///< Most detailed level (empty when `stored` holds the pixels).
        /// The game's own compressed pixels, every mip level, for files with
        /// thousands of textures (a level): uploaded as they are instead of
        /// being decoded. Empty when `image` is set. See mesh::textureImage.
        image::Surfaces stored;
    };
    /// A file the model takes textures from, or asks for: "vehshare.ytd", or the model file itself.
    struct TextureFile {
        std::string name;
        std::string path;       ///< Where it is in the open game; empty for the model itself and for one that isn't there.
        bool found = false;
        std::size_t taken = 0;  ///< How many of the model's textures come from it.
    };

    std::vector<float> positions;       ///< x, y, z per vertex.
    std::vector<float> normals;         ///< x, y, z per vertex (unit length), or empty.
    std::vector<float> uvs;             ///< u, v per vertex (first UV set; v down, as in Direct3D), or empty.
    /// A second u, v per vertex, or empty: where a part's lightmap (a texture
    /// slot named "…Lightmap") is read (Blur levels).
    std::vector<float> uvs2;
    /// r, g, b, a per vertex (0-255), or empty. Blur levels: alpha fades
    /// blended decals (painted lines) out at their edges.
    std::vector<std::uint8_t> colors;
    /// How open each vertex is to what is around the model, from 0 to 255, or empty: the makers of a game work that out
    /// for its cars, so that they mirror nothing under the seats.
    std::vector<std::uint8_t> openness;
    /// Skinning, or empty: four bone slots per vertex (into its part's palette)
    /// and their four weights (adding up to 1).
    std::vector<std::uint8_t> boneSlots;
    std::vector<float> boneWeights;
    std::vector<std::uint32_t> indices; ///< Three per triangle (every part at every level).
    std::vector<Part> parts;
    std::vector<Node> nodes; ///< Empty when the format has no hierarchy.
    std::vector<Texture> textures; ///< Textures of the file, and those found for it in `textureFiles`.
    /// For games that keep textures in files of their own: where they were looked for, in the game's order.
    std::vector<TextureFile> textureFiles;
    std::vector<std::string> missingTextures; ///< Named by the materials, but in none of these files.
    /// True when positions are left-handed (Direct3D: x right, y up, z forward);
    /// right-handed viewers mirror x so the model isn't shown back to front.
    bool leftHanded = false;
    /// Vertex and index buffers the file holds with nothing in them. Nothing is drawn from one, but
    /// Blur asks Direct3D for room for each, is refused a size of zero and stops.
    std::size_t emptyBuffers = 0;
    std::vector<std::string> notes; ///< Shown in Properties (buffer counts, skipped data...).

    [[nodiscard]] std::size_t vertexCount() const noexcept { return positions.size() / 3; }
    /// Number of detail levels (the most any part has).
    [[nodiscard]] std::size_t lodCount() const noexcept;
    /// Triangles drawn at `lod`, helper parts not counted.
    [[nodiscard]] std::size_t triangleCount(std::size_t lod = 0) const noexcept;
    /// Is the part a helper rather than the model itself: a shadow hull, or a
    /// collision shape when the mesh also has visible geometry (a car with its
    /// collision; a level's collision on its own is the model). Helpers start
    /// hidden and are left out of counts and exports.
    [[nodiscard]] bool isHelper(const Part& part) const noexcept;
};

/// Converts a file's bytes into a Mesh (game model formats).
class MeshDecoder {
public:
    virtual ~MeshDecoder() = default;
    [[nodiscard]] virtual std::string_view name() const noexcept = 0;
    [[nodiscard]] virtual bool canDecode(std::string_view extension, ByteSpan data) const = 0;
    [[nodiscard]] virtual Result<Mesh> decode(ByteSpan data) const = 0;
    /// The same, reading the files around it where the format needs them.
    /// `data` may be only the start of a big file; decoders that need all of
    /// it read it again through the context.
    [[nodiscard]] virtual Result<Mesh> decodeWith(ByteSpan data, const DecompileContext& context) const
    {
        (void)context;
        return decode(data);
    }
    /// The name of the file beside `fileName` that makes the same model, when it takes both of them to show it. An export of the two
    /// makes the model once, from that one.
    [[nodiscard]] virtual std::string sameAs(std::string_view fileName) const
    {
        (void)fileName;
        return {};
    }
    /// A decoder may keep what it read in other files (which textures the game's cars use, say). Those have
    /// changed: it reads them again the next time.
    virtual void forgetGameFiles() const {}
};

namespace mesh {

/// IEEE 754 half precision → float.
[[nodiscard]] float halfToFloat(std::uint16_t h) noexcept;

/// A model as Wavefront .obj: the shape, the materials (.mtl), and which of its textures they show.
struct ObjModel {
    struct Picture {
        std::size_t texture = 0; ///< Index into Mesh::textures.
        std::string file;        ///< Where the .mtl looks for it, from where it is itself: "car_textures/audis3_1.png".
    };
    std::string obj;
    std::string mtl;
    std::vector<Picture> pictures; ///< Every texture that can be read, also those that no material shows by itself (dents).
};
/// The most detailed level (helper parts left out): one object per node, one group and material per part, with texture
/// coordinates and normals when the mesh has them. Left-handed models are mirrored so they open the right way round in Blender
/// and other right-handed tools. `name` is what the files are called: "car" for car.obj, car.mtl and the folder car_textures.
[[nodiscard]] ObjModel toObj(const Mesh& mesh, std::string_view name);

/// What a material is called in other programs: "veh_Paint_a_b_c.fx" and "Material 10" -> "veh_Paint_a_b_c_10".
[[nodiscard]] std::string materialName(const Mesh::Part& part);

/// A plain colour (r, g, b, opacity), metal and roughness for an effect, so that
/// the parts can be told apart before anyone sets up materials.
struct Look {
    std::array<double, 4> color{0.5, 0.5, 0.52, 1.0};
    double metal = 0.0;
    double rough = 0.6;
};
[[nodiscard]] Look lookFor(const Mesh::Part& part);

/// The texture with a part's bumps (a normal map), as an index into Mesh::textures, or -1. (Not that of its dents.)
[[nodiscard]] int bumpTexture(const Mesh::Part& part);
/// Whether a picture is a normal map as other programs know them: mostly (128, 128, 255). Some games store them otherwise.
[[nodiscard]] bool looksLikeNormalMap(const Image& picture) noexcept;

/// A texture's picture: its image, or its stored pixels' largest level decoded.
[[nodiscard]] Result<Image> textureImage(const Mesh::Texture& texture);

/// The texture that gives a part its colour, as an index into Mesh::textures:
/// the material's diffuse map ("g_MeshTexture", "tAlbedo", "tColour", a light's
/// "off" picture), not its dent, scratch, bump or material maps. -1 when it has
/// none.
[[nodiscard]] int colourTexture(const Mesh::Part& part);

/// How a textured part uses its texture's alpha.
enum class AlphaUse {
    Opaque, ///< Not at all.
    CutOut, ///< Holes.
    Blend,  ///< See-through.
    Glow,   ///< The part is added light, and alpha its strength.
};
/// As the file says (Mesh::Part::alpha), or judged by the effect's name.
[[nodiscard]] AlphaUse alphaUse(const Mesh::Part& part, bool textureHasAlpha);

/// How a part takes the light of what is around it (Environment).
struct Shine {
    float straight = 0.04f, flat = 0.5f, falloff = 5; ///< How much it mirrors seen straight on and at a flat angle, and how soon that changes.
    float roughness = 0.5f;                           ///< From 0, a perfect mirror, to 1.
    float metal = 0;                                  ///< How much more it mirrors in its own colour.
    float lacquer = 0;                                ///< A clear, smooth coat over it.
};
/// By the numbers in the file (Part::surface, Part::mirror), or judged by the effect's name.
[[nodiscard]] Shine shineOf(const Mesh::Part& part);

/// Where a decoded 3D file is exported: "car.model" → "car.obj"; other formats
/// keep their extension ("Level.levelphysics.obj"), as one folder can hold
/// several of them with the same name (a level's render and collision).
[[nodiscard]] std::filesystem::path objPath(const std::filesystem::path& source);

} // namespace mesh
} // namespace viewer
