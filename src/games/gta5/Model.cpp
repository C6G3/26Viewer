#include "Model.hpp"

#include "Bounds.hpp"
#include "Drawable.hpp"
#include "Names.hpp"
#include "Textures.hpp"

#include "rage/Space.hpp"
#include "viewer/core/FileTypes.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <future>
#include <iterator>
#include <map>
#include <numbers>
#include <ranges>
#include <set>
#include <tuple>

namespace viewer::games::gta5 {

using rage::toViewer;

namespace {

constexpr std::array<std::string_view, 4> kWheels{"wheel_lf", "wheel_rf", "wheel_lr", "wheel_rr"};

/// "a, b, c and 12 more".
std::string listed(const std::vector<std::string>& names, std::size_t most)
{
    std::string out;
    std::size_t shown = 0;
    for (const std::string& name : names) {
        if (shown == most)
            break;
        out += (shown++ > 0 ? ", " : "") + name;
    }
    if (names.size() > shown)
        out += std::format(" and {} more", names.size() - shown);
    return out;
}

Mesh::Part::Alpha alphaOf(std::uint8_t bucket) noexcept
{
    switch (bucket) {
    case 0: return Mesh::Part::Alpha::Opaque;
    case 1:
    case 2: return Mesh::Part::Alpha::Blend;
    case 3: return Mesh::Part::Alpha::CutOut;
    default: return Mesh::Part::Alpha::Unknown;
    }
}

/// The colours the viewer shows for a vehicle's cabin and rims. In the game the player picks them.
constexpr std::uint32_t kTrimColour = 0x3A3734;
constexpr std::uint32_t kDashColour = 0x8A3B2E;
constexpr std::uint32_t kWheelColour = 0xA9ADB3;

/// The texture dictionaries a model's pictures are in, found by their names. Unpacking them takes longer than the rest
/// of the work on a model, so each is unpacked on a thread of its own from the moment it is asked for.
class PictureFiles {
public:
    struct File {
        Mesh::TextureFile about;
        bool wanted = false;                    ///< The model can't do without it: worth a word when it isn't there.
        std::future<Result<Resource>> contents; ///< Only when it was found.
    };

    explicit PictureFiles(const DecompileContext& context) noexcept : m_context(context) {}

    /// Asks for a dictionary: the one in the model's folder, else the one the game uses.
    void ask(const std::string& name, bool wanted)
    {
        if (const auto known = std::ranges::find(m_files, name, [](const File& f) { return f.about.name; });
            known != m_files.end()) {
            known->wanted = known->wanted || wanted;
            return;
        }
        auto file = m_context.readSibling ? m_context.readSibling(name) : std::nullopt;
        if (!file && m_context.findFile)
            file = m_context.findFile(name);
        add(name, wanted, std::move(file));
    }
    /// Clothes keep every picture in a file of its own, beside them.
    void askBeside(const std::string& name)
    {
        if (std::ranges::contains(m_files, name, [](const File& f) { return f.about.name; }))
            return;
        if (auto file = m_context.readSibling ? m_context.readSibling(name) : std::nullopt)
            add(name, false, std::move(file));
    }
    [[nodiscard]] std::vector<File>& all() noexcept { return m_files; }

private:
    void add(const std::string& name, bool wanted, std::optional<DecompileContext::File> file)
    {
        File& added = m_files.emplace_back(File{{name, {}, file.has_value(), 0}, wanted, {}});
        if (!file)
            return;
        added.about.path = std::move(file->path);
        added.contents = std::async(std::launch::async, [data = std::move(file->data)] { return Resource::open(data); });
    }

    const DecompileContext& m_context;
    std::vector<File> m_files;
};

/// Turns models into one Mesh.
class MeshBuilder {
public:
    explicit MeshBuilder(const Resource& resource) noexcept : m_resource(resource) {}

    /// Notes which pictures the models name and takes those the file itself holds.
    void collectPictures(const std::vector<const Drawable*>& drawables, const std::string& fileName);
    [[nodiscard]] bool isVehicle() const noexcept { return m_vehicle; }
    [[nodiscard]] const std::set<std::string>& missing() const noexcept { return m_missing; }
    /// Looks for the missing ones in more files, from the first on.
    void takePictures(PictureFiles& files);
    /// `ownRoot`: keep it apart from other models of the file.
    void add(const Drawable& drawable, bool ownRoot);
    void addWheels(const Fragment& fragment);
    void addCollision(const std::vector<CollisionShape>& shapes, const Fragment* fragment);
    Result<Mesh> finish();
    [[nodiscard]] Mesh& mesh() noexcept { return m_mesh; }

private:
    /// What becomes one part: the triangles one bone moves, of one material.
    struct Piece {
        int node = 0;
        std::size_t shader = 0;
        auto operator<=>(const Piece&) const = default;
    };
    using Levels = std::array<std::vector<std::uint32_t>, 4>;

    /// Where a part names a picture. It is looked up at the end, when all files are unpacked.
    struct Slot {
        std::size_t part = 0;
        std::size_t texture = 0;
        std::string picture;
    };

    int addNode(std::string name, int parent, const Matrix43& place);
    /// Takes the missing pictures that a dictionary holds; returns how many.
    std::size_t takeFrom(const Resource& resource, std::size_t dictionary);
    /// Reads a list of models. `place` moves them in the game's coordinates; those that aren't skinned hang on
    /// their bone, or on `node` when that is given.
    void readLevel(const Drawable& drawable, const std::vector<ModelRef>& models, std::size_t level, int node,
                   const Matrix43* place, std::map<Piece, Levels>& pieces);
    void addParts(const std::vector<Shader>& shaders, const std::map<Piece, Levels>& pieces, std::size_t levelCount);

    const Resource& m_resource;
    Mesh m_mesh;
    std::size_t m_firstBone = 0;             ///< Node of the first bone of the model added last.
    std::map<std::string, int> m_pictures;   ///< Name → Mesh::textures.
    std::set<std::string> m_missing;         ///< Pictures that are only named.
    std::vector<Slot> m_slots;
    bool m_vehicle = false;
    std::size_t m_unread = 0;
    std::optional<Error> m_firstError;
};

std::size_t MeshBuilder::takeFrom(const Resource& resource, std::size_t dictionary)
{
    std::size_t taken = 0;
    for (const TextureRecord& record : readTextures(resource, dictionary)) {
        const std::string name = toLower(record.name);
        if (!m_missing.contains(name))
            continue;
        auto surfaces = textureSurfaces(resource, record);
        if (!surfaces)
            continue;
        m_pictures.emplace(name, static_cast<int>(m_mesh.textures.size()));
        m_mesh.textures.push_back({record.name, {}, std::move(*surfaces)});
        m_missing.erase(name);
        ++taken;
    }
    return taken;
}

void MeshBuilder::collectPictures(const std::vector<const Drawable*>& drawables, const std::string& fileName)
{
    for (const Drawable* drawable : drawables)
        for (const Shader& shader : drawable->shaders) {
            m_vehicle = m_vehicle || shader.label().starts_with("vehicle_");
            for (const ShaderTexture& texture : shader.textures)
                if (!texture.name.empty())
                    m_missing.insert(toLower(texture.name));
        }
    std::size_t own = 0;
    for (const Drawable* drawable : drawables)
        if (const std::size_t dictionary = m_resource.follow(m_resource.follow(drawable->at + 0x10) + 0x08);
            dictionary != Resource::kNowhere)
            own += takeFrom(m_resource, dictionary);
    if (own > 0)
        m_mesh.textureFiles.push_back({fileName.empty() ? "this file" : fileName, {}, true, own});
}

void MeshBuilder::takePictures(PictureFiles& files)
{
    for (PictureFiles::File& file : files.all()) {
        if (file.about.found && !m_missing.empty())
            if (const auto resource = file.contents.get())
                for (const std::size_t dictionary : textureDictionaries(*resource, "ytd"))
                    file.about.taken += takeFrom(*resource, dictionary);
        if (file.about.taken > 0 || file.wanted)
            m_mesh.textureFiles.push_back(file.about);
    }
    for (const Slot& slot : m_slots)
        if (const auto picture = m_pictures.find(slot.picture); picture != m_pictures.end())
            m_mesh.parts[slot.part].textures[slot.texture].texture = picture->second;
}

int MeshBuilder::addNode(std::string name, int parent, const Matrix43& place)
{
    m_mesh.nodes.push_back({std::move(name), parent, place, std::nullopt});
    return static_cast<int>(m_mesh.nodes.size()) - 1;
}

void MeshBuilder::readLevel(const Drawable& drawable, const std::vector<ModelRef>& models, std::size_t level, int node,
                            const Matrix43* place, std::map<Piece, Levels>& pieces)
{
    for (const ModelRef& model : models) {
        // What isn't skinned is stored as seen from its bone.
        Matrix43 move{1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};
        const bool onBone = !model.skinned && model.bone < drawable.bones.size();
        if (place)
            move = *place;
        else if (onBone)
            move = drawable.bones[model.bone].place;
        for (const GeometryRef& geometry : model.geometries) {
            auto data = readGeometry(m_resource, geometry);
            if (!data) {
                ++m_unread;
                if (!m_firstError)
                    m_firstError = data.error();
                continue;
            }
            const std::size_t count = data->positions.size() / 3;
            const std::size_t base = m_mesh.vertexCount();
            data->normals.resize(3 * count);
            data->uvs.resize(2 * count);
            m_mesh.positions.resize(3 * (base + count));
            m_mesh.normals.resize(3 * (base + count));
            for (std::size_t v = 0; v < count; ++v) {
                const std::array<float, 3> position{data->positions[3 * v], data->positions[3 * v + 1], data->positions[3 * v + 2]};
                std::array<float, 3> normal{data->normals[3 * v], data->normals[3 * v + 1], data->normals[3 * v + 2]};
                std::ranges::copy(toViewer(anim::apply(move, position)), &m_mesh.positions[3 * (base + v)]);
                normal = toViewer(anim::rotate(move, normal));
                const float length = std::sqrt(normal[0] * normal[0] + normal[1] * normal[1] + normal[2] * normal[2]);
                for (std::size_t axis = 0; axis < 3; ++axis)
                    m_mesh.normals[3 * (base + v) + axis] = length > 0 && std::isfinite(length) ? normal[axis] / length : 0;
            }
            m_mesh.uvs.append_range(data->uvs);

            // The bone that moves each vertex the most.
            std::vector<std::uint16_t> bones(count, model.bone);
            if (model.skinned && data->bones.size() == 4 * count)
                for (std::size_t v = 0; v < count; ++v) {
                    const auto weights = std::span(data->weights).subspan(4 * v, 4);
                    bones[v] = data->bones[4 * v + static_cast<std::size_t>(std::ranges::max_element(weights) - weights.begin())];
                }
            std::vector<std::uint32_t>* indices = nullptr; // of the piece the last triangle went to: mostly the next one's, too
            int last = -1;
            for (std::size_t i = 0; i + 2 < data->indices.size(); i += 3) {
                int target = node;
                if (target < 0) {
                    const std::size_t bone = bones[data->indices[i]];
                    target = static_cast<int>(m_firstBone + (bone < drawable.bones.size() ? bone : 0));
                }
                if (!indices || target != last) {
                    indices = &pieces[{target, geometry.shader}][level];
                    last = target;
                }
                for (std::size_t corner = 0; corner < 3; ++corner)
                    indices->push_back(static_cast<std::uint32_t>(base) + data->indices[i + corner]);
            }
        }
    }
}

void MeshBuilder::addParts(const std::vector<Shader>& shaders, const std::map<Piece, Levels>& pieces,
                           std::size_t levelCount)
{
    std::map<std::pair<int, std::string>, int> used; // equal materials on one node get a number
    for (const auto& [piece, levels] : pieces) {
        Mesh::Part part;
        part.node = piece.node;
        part.name = m_mesh.nodes[static_cast<std::size_t>(piece.node)].name;
        part.material = std::format("material {}", piece.shader);
        if (piece.shader < shaders.size()) {
            const Shader& shader = shaders[piece.shader];
            part.shader = shader.label();
            part.alpha = alphaOf(shader.bucket);
            for (const ShaderTexture& texture : shader.textures) {
                if (!texture.name.empty())
                    m_slots.push_back({m_mesh.parts.size(), part.textures.size(), toLower(texture.name)});
                part.textures.push_back({names::label(texture.parameter), -1});
            }
            for (const ShaderValue& value : shader.values) {
                Mesh::Constant constant{names::label(value.parameter), {}};
                for (const auto& row : value.rows)
                    constant.values.append_range(row);
                part.constants.push_back(std::move(constant));
            }
            part.material = part.shader;
            if (const std::string picture = shader.texture("DiffuseSampler"); !picture.empty())
                part.material += " · " + picture;
            const PaintLayer layer = paintLayer(shader);
            if (const std::string_view name = paintLayerName(layer); !name.empty())
                part.material += std::format(" [{}]", name);
            using Tint = Mesh::Part::Tint;
            switch (layer) {
            case PaintLayer::Primary:
            case PaintLayer::Secondary:
            case PaintLayer::Pearlescent: part.tint = Tint::Paint; break;
            case PaintLayer::Wheel: part.tint = Tint::Fixed, part.color = kWheelColour; break;
            case PaintLayer::InteriorTrim: part.tint = Tint::Fixed, part.color = kTrimColour; break;
            case PaintLayer::InteriorDash: part.tint = Tint::Fixed, part.color = kDashColour; break;
            default: break;
            }
        }
        if (const int number = ++used[{piece.node, part.material}]; number > 1)
            part.material += std::format(" ({})", number);
        for (std::size_t level = 0; level < levelCount; ++level) {
            part.lods.push_back({static_cast<std::uint32_t>(m_mesh.indices.size()),
                                 static_cast<std::uint32_t>(levels[level].size())});
            m_mesh.indices.append_range(levels[level]);
        }
        m_mesh.parts.push_back(std::move(part));
    }
}

void MeshBuilder::add(const Drawable& drawable, bool ownRoot)
{
    static constexpr Matrix43 kHere{1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};
    int root = -1;
    if (ownRoot || drawable.bones.empty())
        root = addNode(drawable.name.empty() ? "Model" : drawable.name, -1, kHere);
    m_firstBone = m_mesh.nodes.size();
    for (const Bone& bone : drawable.bones) {
        Matrix43 place = rage::boneToViewer(bone.rest);
        int parent = root;
        if (bone.parent >= 0) {
            parent = static_cast<int>(m_firstBone) + bone.parent;
            place = anim::multiply(place, m_mesh.nodes[static_cast<std::size_t>(parent)].transform);
        }
        addNode(bone.name.empty() ? std::format("bone {}", bone.tag) : bone.name, parent, place);
    }

    std::map<Piece, Levels> pieces;
    std::size_t levelCount = 0;
    std::string distances;
    for (std::size_t level = 0; level < drawable.lods.size(); ++level) {
        if (drawable.lods[level].empty())
            continue;
        readLevel(drawable, drawable.lods[level], levelCount++, drawable.bones.empty() ? root : -1, nullptr, pieces);
        distances += std::format("{}{:g} m", distances.empty() ? "" : ", ", drawable.lodDistances[level]);
    }
    addParts(drawable.shaders, pieces, levelCount);
    if (levelCount > 0)
        m_mesh.notes.push_back(std::format("{}: {} bone(s), {} material(s), {} detail level(s) used up to {}",
                                           drawable.name.empty() ? "Model" : drawable.name, drawable.bones.size(),
                                           drawable.shaders.size(), levelCount, distances));
}

void MeshBuilder::addWheels(const Fragment& fragment)
{
    // Wheels are models of their own, one for the front and sometimes one for the back. The game puts them on
    // every wheel's bone and turns them round on the right side.
    const Drawable& body = fragment.drawable;
    std::map<std::string, Drawable> own;
    for (const FragmentChild& child : fragment.children) {
        const int bone = body.findBone(child.boneTag);
        if (bone < 0 || child.drawable == Resource::kNowhere)
            continue;
        Drawable drawable = readDrawable(m_resource, child.drawable, true);
        const auto hasGeometry = [](const std::vector<ModelRef>& models) {
            return std::ranges::any_of(models, [](const ModelRef& m) { return !m.geometries.empty(); });
        };
        if (std::ranges::any_of(drawable.lods, hasGeometry))
            own.emplace(body.bones[static_cast<std::size_t>(bone)].name, std::move(drawable));
    }
    if (own.empty())
        return;
    std::map<Piece, Levels> pieces;
    std::size_t levelCount = 0;
    const auto put = [&](const Drawable& model, std::size_t bone, bool turned) {
        Matrix43 place = body.bones[bone].place;
        if (turned) // half a turn about z
            place = anim::multiply({-1, 0, 0, 0, -1, 0, 0, 0, 1, 0, 0, 0}, place);
        std::size_t level = 0;
        for (const auto& models : model.lods)
            if (!models.empty())
                readLevel(model, models, level++, static_cast<int>(m_firstBone + bone), &place, pieces);
        levelCount = std::max(levelCount, level);
    };
    for (std::size_t bone = 0; bone < body.bones.size(); ++bone) {
        const std::string& name = body.bones[bone].name;
        if (const auto it = own.find(name); it != own.end()) {
            put(it->second, bone, false);
            continue;
        }
        if (!name.starts_with("wheel_") || name.size() < 8)
            continue;
        // wheel_lf, wheel_rf, wheel_lm1…: the letter behind the first says left or right, the rest where.
        const bool right = name[6] == 'r';
        const bool front = name.substr(7) == "f";
        auto model = own.find(front ? "wheel_lf" : "wheel_lr");
        if (model == own.end())
            model = own.find("wheel_lf");
        if (model != own.end())
            put(model->second, bone, right);
    }
    addParts(body.shaders, pieces, levelCount);
}

void MeshBuilder::addCollision(const std::vector<CollisionShape>& shapes, const Fragment* fragment)
{
    static constexpr Matrix43 kHere{1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};
    for (std::size_t i = 0; i < shapes.size(); ++i) {
        const CollisionShape& shape = shapes[i];
        // A fragment's shapes belong to its children: they are on their bones, and drawn from there.
        std::string name = std::format("{} {}", shape.kind, i + 1);
        Matrix43 place = kHere;
        int node = -1;
        if (fragment && i < fragment->children.size()) {
            const int bone = fragment->drawable.findBone(fragment->children[i].boneTag);
            if (bone >= 0) {
                name = fragment->drawable.bones[static_cast<std::size_t>(bone)].name;
                node = static_cast<int>(m_firstBone) + bone;
            }
        }
        if (node < 0 && m_mesh.nodes.empty())
            addNode("Collision", -1, kHere);
        for (const CollisionPiece& piece : shape.pieces) {
            Mesh::Part part;
            part.name = name;
            part.node = std::max(node, 0);
            part.material = std::format("Collision · {}", surfaceName(piece.material));
            part.collision = true;
            part.color = surfaceColour(piece.material);
            const auto base = static_cast<std::uint32_t>(m_mesh.vertexCount());
            for (std::size_t v = 0; v + 2 < piece.positions.size(); v += 3)
                m_mesh.positions.append_range(toViewer(anim::apply(place, {piece.positions[v], piece.positions[v + 1], piece.positions[v + 2]})));
            part.lods.push_back({static_cast<std::uint32_t>(m_mesh.indices.size()), static_cast<std::uint32_t>(piece.indices.size())});
            for (const std::uint32_t index : piece.indices)
                m_mesh.indices.push_back(base + index);
            m_mesh.parts.push_back(std::move(part));
        }
    }
}

Result<Mesh> MeshBuilder::finish()
{
    if (m_mesh.parts.empty()) {
        if (m_firstError)
            return std::unexpected(*m_firstError);
        return fail(ErrorCode::Unsupported, "there is no 3D model in this file");
    }
    // Collision has no normals or texture coordinates: the lists still need a value for every vertex.
    if (!m_mesh.normals.empty())
        m_mesh.normals.resize(m_mesh.positions.size());
    if (!m_mesh.uvs.empty())
        m_mesh.uvs.resize(2 * m_mesh.vertexCount());
    std::vector<std::string> used, absent;
    for (const Mesh::TextureFile& file : m_mesh.textureFiles) {
        if (file.taken > 0 && !file.path.empty())
            used.push_back(file.name);
        else if (!file.found)
            absent.push_back(file.name);
    }
    if (!used.empty())
        m_mesh.notes.push_back(std::format("Pictures from {}", listed(used, 8)));
    if (!absent.empty())
        m_mesh.notes.push_back(std::format("Not in the game: {}", listed(absent, 8)));
    std::erase_if(m_missing, [](const std::string& name) { return name == "none" || name == "blank" || name == "givemechecker"; });
    m_mesh.missingTextures.assign(m_missing.begin(), m_missing.end());
    if (!m_missing.empty())
        m_mesh.notes.push_back(std::format("{} picture(s) not found: {}", m_missing.size(), listed(m_mesh.missingTextures, 6)));
    if (m_unread > 0)
        m_mesh.notes.push_back(std::format("{} piece(s) not read: {}", m_unread, m_firstError ? m_firstError->message : ""));
    return std::move(m_mesh);
}

} // namespace

void VehicleTextures::Lists::add(std::string_view xml)
{
    // <modelName>adder</modelName> <txdName>adder</txdName>, and further down
    // <Item><parent>vehshare</parent><child>adder</child></Item>, with spaces and line breaks in between.
    const auto next = [&](std::string_view tag, std::size_t& at) {
        const std::string open = std::format("<{}>", tag);
        const std::size_t start = xml.find(open, at);
        const std::size_t end = start == std::string_view::npos ? start : xml.find('<', start + open.size());
        if (end == std::string_view::npos) {
            at = xml.size();
            return std::string{};
        }
        at = end;
        std::string text = toLower(xml.substr(start + open.size(), end - start - open.size()));
        std::erase_if(text, [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; });
        return text;
    };
    const auto pairs = [&](std::size_t at, std::string_view first, std::string_view second, const auto& take) {
        while (at < xml.size()) {
            const std::string one = next(first, at);
            const std::string other = next(second, at);
            if (!one.empty() && !other.empty())
                take(one, other);
        }
    };
    pairs(0, "modelName", "txdName", [&](const auto& model, const auto& name) { own.insert_or_assign(model, name); });
    pairs(std::min(xml.find("<txdRelationships"), xml.size()), "parent", "child",
          [&](const auto& parent, const auto& child) { parents.insert_or_assign(child, parent); });
}

std::vector<std::string> VehicleTextures::Lists::of(std::string model) const
{
    const std::string whole = model;
    while (!own.contains(model) && !parents.contains(model) && model.contains('_'))
        model.resize(model.rfind('_'));
    const auto known = own.find(model);
    std::vector<std::string> out{known != own.end() ? known->second : parents.contains(model) ? model : whole};
    for (auto it = parents.find(out.front()); it != parents.end() && out.size() < 8; it = parents.find(it->second)) {
        if (std::ranges::contains(out, it->second))
            break; // a mod's list that runs in circles
        out.push_back(it->second);
    }
    if (!std::ranges::contains(out, "vehshare")) // the game keeps this one loaded for all of them
        out.push_back("vehshare");
    return out;
}

std::vector<std::string> VehicleTextures::of(const std::string& model, const DecompileContext& context) const
{
    const std::scoped_lock lock(m_mutex);
    if (!m_lists) {
        m_lists.emplace();
        if (context.findFiles)
            for (const DecompileContext::File& file : context.findFiles("vehicles.meta"))
                m_lists->add({reinterpret_cast<const char*>(file.data.data()), file.data.size()});
    }
    return m_lists->of(model);
}

void VehicleTextures::forget() const
{
    const std::scoped_lock lock(m_mutex);
    m_lists.reset();
}

bool ModelDecoder::canDecode(std::string_view extension, ByteSpan data) const
{
    return (extension == "yft" || extension == "ydr" || extension == "ydd" || extension == "ybn")
           && ResourceHeader::startsLikeOne(data);
}

Result<Mesh> ModelDecoder::decodeWith(ByteSpan data, const DecompileContext& context) const
{
    const auto header = ResourceHeader::read(data);
    const bool collisionOnly = header && header->version == 43; // .ybn
    // The pictures beside it: "adder.ytd", with bigger versions in "adder+hi.ytd". adder_hi.yft uses the same ones.
    std::string stem = toLower(context.fileName.substr(0, context.fileName.rfind('.')));
    if (stem.ends_with("_hi"))
        stem.resize(stem.size() - 3);
    PictureFiles pictures(context);
    const auto askFor = [&](const std::string& name, bool wanted) {
        for (const char* ending : {"+hi.ytd", "+hifr.ytd", "+hidr.ytd", "+hidd.ytd"})
            pictures.ask(name + ending, false);
        pictures.ask(name + ".ytd", wanted);
    };
    if (!stem.empty() && !collisionOnly)
        askFor(stem, false);

    const auto resource = Resource::open(data);
    if (!resource)
        return std::unexpected(resource.error());
    MeshBuilder builder(*resource);
    if (collisionOnly) {
        builder.addCollision(readCollision(*resource, 0), nullptr);
        return builder.finish();
    }
    const auto file = readModelFile(*resource);
    if (!file)
        return std::unexpected(file.error());

    std::vector<const Drawable*> drawables;
    if (file->fragment) {
        drawables.push_back(&file->fragment->drawable);
        for (const Drawable& other : file->fragment->others)
            drawables.push_back(&other);
    }
    for (const Drawable& drawable : file->drawables)
        drawables.push_back(&drawable);
    builder.collectPictures(drawables, context.fileName);
    if (builder.isVehicle() && !stem.empty() && !builder.missing().empty()) {
        const auto dictionaries = m_vehicleTextures.of(stem, context);
        askFor(dictionaries.front(), true);
        for (const std::string& name : dictionaries | std::views::drop(1))
            pictures.ask(name + ".ytd", true);
    }
    for (const std::string& name : builder.missing())
        pictures.askBeside(name + ".ytd");

    if (const auto& fragment = file->fragment) {
        builder.add(fragment->drawable, false);
        builder.addWheels(*fragment);
        builder.addCollision(readCollision(*resource, fragment->collision), &*fragment);
        for (const Drawable& other : fragment->others) {
            const std::size_t first = builder.mesh().parts.size();
            builder.add(other, true);
            for (std::size_t p = first; p < builder.mesh().parts.size(); ++p)
                builder.mesh().parts[p].startHidden = true; // the damaged version, say
        }
        builder.mesh().notes.push_back(std::format("{} moving part(s), {} breakable vehicle window(s), {} lamp(s)",
                                                   fragment->groups.size(), fragment->vehicleWindows,
                                                   fragment->lamps.size()));
    } else {
        for (const Drawable& drawable : file->drawables) {
            builder.add(drawable, file->drawables.size() > 1);
            builder.addCollision(readCollision(*resource, drawable.collision), nullptr);
        }
    }
    builder.takePictures(pictures);
    return builder.finish();
}

} // namespace viewer::games::gta5
