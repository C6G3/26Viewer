#pragma once

#include "viewer/core/Bytes.hpp"
#include "viewer/core/Error.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

/// The scene of a Blur model (chunk Render/Scene) as the game keeps it: what is drawn, with which corners, effects and
/// pictures. It can be changed and written back; one that wasn't changed comes out byte for byte the same.
///
/// The stream is a list of objects. Each begins with "RA" and the version of its kind (the members called `version…`
/// here). The names are those of the game's own types where they are known ("RenderingData::CullNode"). See
/// docs/formats/blur.md.
namespace viewer::games::blur::scene {

using Version = std::uint16_t;

/// A list with a version of its own.
template <typename T>
struct List {
    Version version = 0;
    std::vector<T> items;
};

/// A thing in a package, or none.
struct Index {
    static constexpr std::uint32_t kNone = 0xFFFFFFFF;
    std::uint32_t package = 0;
    std::uint32_t item = 0;
};

struct Node {
    Version version = 0;
    std::string name;
    Version versionOfNodes = 0;
    std::vector<Index> nodes;
    Index parent, location;
};

/// From x, y, z to x, y, z, then how near and how far the camera may be for it to be drawn.
struct Bounds {
    Version version = 0;
    std::array<float, 8> box{};
};

struct ByteList {
    Version version = 0;
    ByteBuffer data;
};

struct Bits {
    Version version = 0;
    std::uint32_t count = 0;
    ByteList bytes;
};

struct CullNode {
    Node node;
    Bounds bounds;
    Bits visible;
    std::uint32_t group = 0; ///< From version 1 on.
    Bits portals;            ///< From version 2 on.
};

/// Two numbers that name something: a set of values and the list it is in, for example.
struct Pair {
    Version version = 0;
    std::uint32_t first = 0, second = 0;
};

struct MaterialInput {
    enum Type : std::uint32_t { kFloat = 6, kTexture = 7, kMaterial = 8, kData = 9 };
    Version version = 0;
    std::string name; ///< "g_MeshTexture"
    std::uint32_t type = 0, count = 0;
};

/// An effect with everything it wants to know.
struct MaterialType {
    Version version = 0;
    std::string effect;
    Version versionOfInputs = 0;
    std::vector<MaterialInput> inputs;
    std::uint32_t size = 0, alignment = 0;
    Version versionOfOffsets = 0;
    std::vector<std::uint16_t> offsets;
    std::uint32_t list = 0, unknown = 0;
};

/// One value of a material.
struct MaterialValue {
    std::uint8_t size = 0; ///< Of `raw`. 0: it is `pair`.
    std::array<std::byte, 4> raw{};
    Pair pair;
};

/// What an effect is drawn with: its values in the order of the inputs.
struct ValueSet {
    std::uint32_t type = 0; ///< Which MaterialType.
    std::vector<MaterialValue> values;
};

struct ValueTable {
    std::uint32_t bytes = 0; ///< The size of all of them.
    std::vector<ValueSet> sets;
};

struct MaterialList {
    Version version = 0, versionOfTypes = 0;
    std::vector<MaterialType> types;
    ValueTable values;
};

/// A piece of an index buffer: one level of detail of a part.
struct Range {
    static constexpr std::uint32_t kEmpty = 0x7FFFFFFF; ///< `least` of a level that isn't used.
    Version version = 0;
    std::uint32_t start = 0, count = 0;
    std::uint32_t least = kEmpty; ///< The lowest corner it uses, and how many from there on.
    std::uint32_t corners = 0;
};

/// Where a pass of a part has its corners and its values.
struct Stream {
    Version version = 0;
    std::uint32_t buffer = 0; ///< Which entry of RenderList::vertexBuffers.
    std::uint32_t unknown1 = 0;
    std::uint32_t offset = 0; ///< Bytes to its first corner.
    std::uint32_t unknown3 = 0;
    Pair values; ///< Which ValueSet.
};

/// A drawn part: one effect on one element.
struct Geometry {
    enum Primitive : std::uint32_t { kList = 0, kStrip = 1, kPoints = 2 };
    Version version = 0;
    std::uint32_t effect = 0, declaration = 0, primitive = kStrip;
    std::uint32_t indexBuffer = 0; ///< Which entry of RenderList::indexBuffers.
    std::uint32_t element = 0;     ///< Its number in the table of elements, and flags in the upper half.
    Pair elementRow;               ///< Its row in a table of elements of the scene's own.
    Pair declarationPair;          ///< From version 1 on.
    Version versionOfStates = 0;
    std::array<std::uint32_t, 3> states{};
    std::array<std::byte, 4> stateBytes{};
    std::array<std::uint32_t, 2> moreStates{};
    Version versionOfRanges = 0;
    std::vector<Range> ranges; ///< One per level of detail.
    Version versionOfStreams = 0;
    std::vector<Stream> streams; ///< One per pass.
};

/// A mesh put somewhere, in the way of a level's props.
struct Draw {
    Version version = 0;
    std::uint32_t geometry = 0; ///< Which entry of RenderList::geometry.
    Pair instance;              ///< The ValueSet that places it.
    List<Stream> streams;       ///< None: the mesh's own.
    std::uint32_t unknown = 0;
};

struct Instanced {
    Version version = 0;
    Draw draw;
    Stream instance;
};

/// How many parts are drawn together, and the number of the first: the order of drawing.
struct Bucket {
    Version version = 0;
    std::uint32_t count = 0, first = 0;
    std::array<std::uint32_t, 4> unknown{};
};

struct TaggedBytes {
    std::uint32_t tag = 0;
    ByteList bytes;
};

/// Which parts can be seen from which direction: for each of 512 the row of bits that holds for it.
struct Visibility {
    Version version = 0;
    std::uint32_t directions = 0;
    List<std::uint16_t> rowOf; ///< From version 1 on.
    std::uint32_t rowSize = 0; ///< Bytes.
    ByteList rows;
};

struct BitPair {
    Version version = 0;
    std::array<Bits, 2> bits;
};

struct GroupEntry {
    Version version = 0;
    Index resource;
    std::uint32_t unknown = 0;
};

struct ResourceGroup {
    Version version = 0;
    std::uint32_t kind = 0;
    std::array<List<GroupEntry>, 3> lists;
};

/// "RenderingData::RenderListNode_Common": everything that is drawn together.
struct RenderList {
    Version versionOfNode = 0;
    CullNode node;
    MaterialList materials;
    List<Geometry> parts;    ///< The ones that belong to an element.
    List<Draw> draws;
    List<Instanced> instanced;
    List<Geometry> geometry; ///< For `draws`.
    ValueTable values;       ///< From version 2 on. Before, they are in `materials`.
    List<Bucket> buckets;
    List<Bounds> bounds, drawBounds, instancedBounds; ///< Of `parts`, `draws` and `instanced`.
    std::array<Visibility, 3> visibility;             ///< The same. From version 2 on.
    std::array<List<TaggedBytes>, 3> tagged;          ///< The same, before version 2.
    std::uint32_t unknown = 0;                        ///< In version 1.
    List<std::uint32_t> numbers;
    List<BitPair> bitPairs;
    List<MaterialList> extra; ///< The table of elements is in here.
    List<Index> indexBuffers, vertexBuffers, textures;
    List<ResourceGroup> groups;
};

/// Something in the scene: a node, or a render list.
struct Object {
    enum Kind : std::uint8_t { kNothing = 0, kMaterials = 2, kNamed = 3 };
    static constexpr std::string_view kCull = "RenderingData::CullNode";
    static constexpr std::string_view kRenderList = "RenderingData::RenderListNode_Common";

    std::uint8_t kind = kNothing;
    std::string className;
    Version versionOfPointer = 0, version = 0;
    std::unique_ptr<CullNode> cull;
    std::unique_ptr<RenderList> list;
    std::unique_ptr<MaterialList> materials;
};

/// D3DVERTEXELEMENT9.
struct DeclarationElement {
    Version version = 0;
    std::uint16_t stream = 0, offset = 0;
    std::uint32_t type = 0, method = 0, usage = 0;
    std::uint8_t index = 0;
};

struct Sampler {
    Version version = 0;
    std::array<std::uint32_t, 10> words{}; ///< The last one only from version 1 on.
};

/// A picture that is in the scene as a whole.
struct Texture {
    std::string name;
    std::uint32_t key = 0;
    Version versionOfWrapper = 0, version = 0;
    std::uint32_t kind = 0;
    std::string sameName;
    Sampler sampler;
    std::uint32_t hash = 0;
    ByteBuffer data; ///< u32 width, height, 1, levels, format, 0, 3, then every level.
};

struct EffectName {
    Version version = 0, versionOfName = 0;
    std::string name;
};

struct Content {
    Version versionOfWrapper = 0, version = 0;
    Version versionOfSections = 0, versionOfBlobs = 0, versionOfBlobs2 = 0, versionOfBlobs3 = 0;
    List<Bounds> bounds;
    std::uint32_t tail = 0;
};

struct SceneObject {
    Version version = 0, versionOfHead = 0;
    std::uint32_t head = 0;
    Version versionOfClass = 0;
    std::string rootClass;
    Version versionOfRootWrapper = 0, versionOfRoot = 0;
    CullNode root;
    List<List<DeclarationElement>> declarations;
    List<EffectName> effects;
    std::uint32_t packages = 0;
    Version versionOfTextures = 0, versionOfTextureHead = 0;
    std::uint32_t textureHead = 0;
    std::vector<Texture> textures;
    Content content;
    List<Object> objects; ///< From version 1 on.
};

/// Data that begins at a multiple of 16 bytes.
struct Blob {
    Version version = 0;
    std::uint32_t alignment = 16;
    ByteBuffer data;
};

struct VertexElement {
    enum Type : std::uint32_t { kFloat3 = 6, kFloat4 = 7, kHalf2 = 8, kHalf4 = 9, kBytes = 10, kShares = 11 };
    enum Usage : std::uint32_t { kPosition = 0, kNormal = 3, kTexture = 5, kColour = 9 };
    Version version = 0;
    std::uint32_t type = 0, unknown = 0, usage = 0, index = 0;
};

struct VertexBuffer {
    std::uint8_t tag = 0;
    Version versionOfWrapper = 0, version = 0;
    std::uint32_t stride = 0;
    Version versionOfElements = 0;
    std::vector<VertexElement> elements;
    Version versionOfOffsets = 0;
    std::vector<std::uint16_t> offsets;
    std::uint32_t count = 0;
    Blob blob;
};

struct IndexBuffer {
    std::uint8_t tag = 0;
    Version version = 0;
    std::uint32_t count = 0;
    std::uint32_t format = 0; ///< 0: 16 bits, 1: 32 bits.
    Blob blob;
};

/// Some levels of a picture that isn't in the scene as a whole.
struct TextureLevels {
    std::array<std::uint32_t, 8> head{};
    Blob blob;
};

struct StreamedTexture {
    Version versionOfWrapper = 0, version = 0;
    std::uint32_t two = 0;
    std::string name; ///< These three only at level 0.
    Sampler sampler;
    std::uint32_t hash = 0;
    std::unique_ptr<TextureLevels> levels;
};

struct PackageLevel {
    Version versionOfWrapper = 0, version = 0;
    std::uint32_t two = 0, level = 0;
    List<VertexBuffer> vertexBuffers; ///< These three only at level 0.
    List<IndexBuffer> indexBuffers;
    List<Object> objects;
    std::vector<StreamedTexture> textures;
};

struct Package {
    Version version = 0, versionOfHead = 0;
    std::uint32_t head = 0;
    std::vector<PackageLevel> levels;
};

struct Scene {
    std::uint32_t order = 1, unknown = 0, archiveVersion = 0, hasScene = 0;
    SceneObject object;
    std::vector<Package> packages;
};

/// Reads the stream that starts with "ARCH". `end` gets the place after it.
[[nodiscard]] Result<Scene> read(ByteSpan stream, std::size_t* end = nullptr);
[[nodiscard]] ByteBuffer write(const Scene& scene);

} // namespace viewer::games::blur::scene
