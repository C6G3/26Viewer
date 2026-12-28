// Custom cars. car.json names a body (its own .glb, or one of the game's cars) and the car whose wheels it has, and
// says how the two go together ("glb_fit"). Blur Map Builder writes every own body into the model of one car of the
// game, the Bowler Nemesis: a body is made as long as that car and stands where it does, on its wheels' places.
// (csharp/src/Bmb.Core/Cars.cs: CarModel.FitGlb and CarParts, https://github.com/MdPro64/blur-map-builder.)
//
// The game puts every wheel where the car's handling says, not where its model has it (that is up to 14 cm elsewhere).

#include "CustomCar.hpp"

#include "FlaskTable.hpp"
#include "FlaskValues.hpp"
#include "MapBuilder.hpp"
#include "MeshBuilder.hpp"
#include "ModelDecoder.hpp"

#include "viewer/core/FileTypes.hpp"
#include "viewer/core/Gltf.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <map>
#include <numbers>

namespace viewer::games::blur {

namespace {

using Point = std::array<float, 3>;

/// Where the hubs of a car's wheels are, in metres from its middle. They are as high as that.
struct Stance {
    float front = 0, back = 0; ///< To the side, of each pair.
    float axle = 0;            ///< Forwards and backwards.
};

/// Of the Bowler Nemesis in the game (metres): the painted part of its body, measured in its model, and its wheels.
constexpr Point kBodyLow{-1.0791f, -0.29858f, -2.29102f}, kBodyHigh{1.0791f, 1.34277f, 2.15039f};
constexpr Stance kBowlerStance{1.743f / 2, 1.821f / 2, 2.729f / 2};

struct Corner {
    std::string_view element; ///< In the names of the game's elements, without the "_" they may have.
    std::string_view name;
    bool left;
    bool front;
};
constexpr std::array<Corner, 4> kCorners{{{"frontleft", "Front left", true, true},
                                          {"frontright", "Front right", false, true},
                                          {"backleft", "Back left", true, false},
                                          {"backright", "Back right", false, false}}};

std::string elementOf(const Mesh& mesh, const Mesh::Part& part)
{
    return part.node >= 0 && static_cast<std::size_t>(part.node) < mesh.nodes.size()
               ? toLower(mesh.nodes[static_cast<std::size_t>(part.node)].name)
               : toLower(part.name);
}

/// The wheel a part of one of the game's cars belongs to, as an index into kCorners; nothing for the rest of the car.
std::optional<std::size_t> cornerOf(const Mesh& mesh, const Mesh::Part& part, bool* isTyre = nullptr)
{
    if (part.shadow || part.collision)
        return std::nullopt;
    std::string element = elementOf(mesh, part);
    const auto has = [&](std::string_view what) { return element.contains(what); };
    const bool tyre = has("tyre");
    if (!tyre && (has("light") || !(has("rim") || has("brake") || has("hubcap"))))
        return std::nullopt;
    if (has("dam") || has("debris") || has("broken") || has("smash")) // what is left of it after an accident
        return std::nullopt;
    std::erase(element, '_');
    for (std::size_t corner = 0; corner < kCorners.size(); ++corner)
        if (element.contains(kCorners[corner].element)) {
            if (isTyre)
                *isTyre = tyre;
            return corner;
        }
    return std::nullopt;
}

using Hubs = std::array<std::optional<Point>, 4>;

/// Where the model of one of the game's cars has its wheels.
Hubs hubsOf(const Mesh& car)
{
    Hubs out;
    for (const Mesh::Part& part : car.parts) {
        bool isTyre = false;
        if (const auto corner = cornerOf(car, part, &isTyre); corner && isTyre && part.node >= 0) {
            const Matrix43& at = car.nodes[static_cast<std::size_t>(part.node)].transform;
            out[*corner] = Point{at[9], at[10], at[11]};
        }
    }
    return out;
}

Hubs hubsOf(const Stance& stance)
{
    Hubs out;
    for (std::size_t i = 0; i < kCorners.size(); ++i) {
        const float aside = kCorners[i].front ? stance.front : stance.back;
        out[i] = Point{kCorners[i].left ? -aside : aside, 0, kCorners[i].front ? stance.axle : -stance.axle};
    }
    return out;
}

/// Where an own body goes: turned to face forward, as long as the Bowler (times "size"), standing where that does.
Matrix43 fitBody(const Mesh& body, const json::Value& fit)
{
    // glTF's z points the other way. The turn is about the upright axis.
    const double angle = fit["turn"].asNumber() * std::numbers::pi / 180;
    const auto c = static_cast<float>(std::cos(angle)), s = static_cast<float>(std::sin(angle));
    const Matrix43 turned{c, 0, s, 0, 1, 0, s, 0, -c, 0, 0, 0};
    Box box;
    for (const Mesh::Part& part : body.parts)
        for (std::size_t i = part.lods.front().firstIndex;
             i < std::size_t{part.lods.front().firstIndex} + part.lods.front().indexCount; ++i) {
            const std::size_t v = body.indices[i];
            box.include(anim::apply(turned, {body.positions[3 * v], body.positions[3 * v + 1], body.positions[3 * v + 2]}));
        }
    const float size = (kBodyHigh[2] - kBodyLow[2]) / std::max(box.size(2), 1e-6f)
                       * static_cast<float>(std::clamp(fit["size"].asNumber(1.0), 0.01, 100.0));
    const auto metres = [&](std::string_view name) {
        return static_cast<float>(std::clamp(fit[name].asNumber(), -100.0, 100.0));
    };
    const Matrix43 moved{size, 0, 0, 0, size, 0, 0, 0, size,
                         (kBodyLow[0] + kBodyHigh[0]) / 2 - box.middle(0) * size,
                         kBodyLow[1] + metres("up") - box.low[1] * size,
                         (kBodyLow[2] + kBodyHigh[2]) / 2 + metres("fwd") - box.middle(2) * size};
    return anim::multiply(turned, moved);
}

/// One of the game's cars ("Dodge_ViperACR_Stock"), from the open game.
std::optional<Mesh> gameCar(const std::string& name, const DecompileContext& context)
{
    if (name.empty() || !context.findFiles)
        return std::nullopt;
    // Its wheels alone are in a file of the same name, in a folder of their own.
    for (const DecompileContext::File& file : context.findFiles(name + ".model"))
        if (!toLower(file.path).contains("/wheels/"))
            if (auto mesh = ModelDecoder().decode(file.data))
                return std::move(*mesh);
    return std::nullopt;
}

/// The front of a car's wheels: the rims with their spokes. A car's own file only has what is behind them.
struct Rims {
    Mesh mesh; ///< One rim, a left one: its outside looks to -x. It is 1 high.
    struct Axle {
        float size = 1;
        float out = 0; ///< How far it is from the hub.
    };
    Axle front, back;
};

/// Data tables of the game that have the same name: one of its own, and those of an add-on that is open.
class Tables {
public:
    Tables(std::string_view name, const DecompileContext& context)
    {
        if (context.findFiles)
            for (DecompileContext::File& file : context.findFiles(name)) {
                m_files.push_back(std::move(file));
                if (auto pack = readFlask(m_files.back().data)) // (it points into the file, whose bytes stay where they are)
                    m_packs.push_back(std::move(*pack));
            }
    }
    Tables(const Tables&) = delete;
    Tables& operator=(const Tables&) = delete;

    struct Entry {
        const FlaskPack* pack = nullptr;
        const FlaskPack::Record* record = nullptr;
        explicit operator bool() const noexcept { return record != nullptr; }
    };

    [[nodiscard]] Entry car(std::string_view name) const
    {
        return find([&](const FlaskPack& pack, const FlaskPack::Record& record) {
            return pack.types[record.type].name == "AmaxVehicle" && toLower(flaskText(pack, record, "Name").value_or("")) == toLower(name);
        });
    }
    /// The record that `field` of another one refers to.
    [[nodiscard]] Entry behind(const Entry& entry, std::string_view field) const
    {
        return entry ? numbered(flaskReference(*entry.pack, *entry.record, field).value_or(0)) : Entry{};
    }
    [[nodiscard]] Entry numbered(std::uint32_t id) const
    {
        return find([&](const FlaskPack&, const FlaskPack::Record& record) { return record.id == id; });
    }

private:
    template <typename Is>
    [[nodiscard]] Entry find(const Is& is) const
    {
        constexpr std::uint16_t kDefinedElsewhere = 0xFFFF;
        for (const FlaskPack& pack : m_packs)
            for (const FlaskPack::Record& record : pack.records)
                if (record.block != kDefinedElsewhere && is(pack, record))
                    return {&pack, &record};
        return {};
    }

    std::vector<DecompileContext::File> m_files;
    std::vector<FlaskPack> m_packs;
};

constexpr std::string_view kCars = "amax.bin", kHandling = "racingphysics.bin"; ///< In gamedata/xt.

/// The list of cars says which file they are in, and where they go.
std::optional<Rims> rimsOf(const std::string& car, const DecompileContext& context)
{
    const Tables tables(kCars, context);
    const Tables::Entry entry = tables.car(car), wheels = tables.behind(entry, "wheelModel");
    const auto file = wheels ? flaskText(*wheels.pack, *wheels.record, "fileName") : std::nullopt;
    if (!file)
        return std::nullopt;
    const auto axle = [&](std::string_view which) {
        return Rims::Axle{flaskNumber(*entry.pack, *entry.record, std::format("wheelScale{}", which)).value_or(1),
                          flaskNumber(*entry.pack, *entry.record, std::format("wheelDepth{}", which)).value_or(0)};
    };
    for (const DecompileContext::File& model : context.findFiles(*file + ".model"))
        if (toLower(model.path).contains("/wheels/"))
            if (auto mesh = ModelDecoder().decode(model.data))
                return Rims{std::move(*mesh), axle("Front"), axle("Rear")};
    return std::nullopt;
}

/// Where a car of the game has its wheels, from its handling.
std::optional<Stance> stanceOf(const std::string& car, const DecompileContext& context)
{
    const Tables cars(kCars, context), all(kHandling, context);
    const Tables::Entry entry = cars.car(car);
    const Tables::Entry handling = entry ? all.numbered(flaskReference(*entry.pack, *entry.record, "dynamics").value_or(0)) : Tables::Entry{};
    const auto values = handling ? flaskValues(*handling.pack, *handling.record) : Result<json::Value>(json::Value());
    if (!values)
        return std::nullopt;
    const auto half = [&](std::string_view path) { return static_cast<float>(valueAt(*values, path).asNumber() / 2); };
    const Stance stance{half("geometry.trackWidthFront"), half("geometry.trackWidthRear"), half("geometry.wheelBase")};
    return stance.front > 0 && stance.back > 0 && stance.axle > 0 ? std::optional(stance) : std::nullopt;
}

/// The colour the player's paint has: the car's own, instead of the one that is set in the viewer.
void paint(Mesh::Part& part, std::uint32_t color)
{
    if (!toLower(part.shader).contains("_paint") || mesh::colourTexture(part) >= 0)
        return;
    part.color = color ? color : 0x010101;
}

class CarBuilder {
public:
    CarBuilder(const MapBuilderFile& file, const DecompileContext& context) : m_file(file), m_car(file.content), m_context(context) {}

    Result<Mesh> build()
    {
        const std::string base = m_car["base"].asString();
        const std::string body = m_car["body_glb"].asString();
        const std::string wheels = m_car["wheels"].asString().empty() ? base : m_car["wheels"].asString();
        if (!m_car["wheel_glb"].asString().empty())
            note("This car has wheels of its own, but they aren't in the file: it is shown with the game's");
        if (!body.empty()) {
            if (auto ok = addOwnBody(body); !ok)
                return std::unexpected(ok.error());
            // They stand as far apart as the Bowler's, and the fit moves them further out or in.
            const json::Value& fit = m_car["glb_fit"];
            const auto metres = [&](std::string_view name) {
                return static_cast<float>(std::clamp(fit[name].asNumber(), -100.0, 100.0));
            };
            const float front = metres("track"), back = fit["track_r"].isNull() ? front : metres("track_r");
            if (const auto car = gameCar(wheels, m_context))
                addWheels(*car, wheels,
                          hubsOf(Stance{kBowlerStance.front + front / 2, kBowlerStance.back + back / 2, kBowlerStance.axle + metres("wb") / 2}));
            else
                note("Its wheels are those of the " + carName(wheels) + ". Open Blur to see them, too");
        } else {
            const auto car = gameCar(base, m_context);
            if (!car)
                return fail(ErrorCode::NotFound, "this car has the body of the {}, which is in the game. Open Blur to see it",
                            carName(base));
            const bool ownWheels = toLower(wheels) == toLower(base);
            const auto other = ownWheels ? std::nullopt : gameCar(wheels, m_context);
            if (!ownWheels && !other)
                note("The wheels of the " + carName(wheels) + " aren't in the open game");
            const Hubs own = hubsOf(*car);
            addGameBody(*car, carName(base), own);
            const auto stance = stanceOf(base, m_context);
            Hubs places = stance ? hubsOf(*stance) : own;
            for (std::size_t i = 0; i < places.size(); ++i)
                if (!own[i])
                    places[i].reset(); // (it is still on the body)
            if (ownWheels || other)
                addWheels(ownWheels ? *car : *other, wheels, places);
        }
        m_builder.mesh().notes.insert(m_builder.mesh().notes.begin(), m_notes.begin(), m_notes.end());
        return std::move(m_builder.mesh());
    }

    /// Only the body that is in the file.
    Result<Mesh> buildBody()
    {
        if (auto ok = addOwnBody(m_car["body_glb"].asString()); !ok)
            return std::unexpected(ok.error());
        return std::move(m_builder.mesh());
    }

private:
    void note(std::string text) { m_notes.push_back(std::move(text)); }

    Result<void> addOwnBody(const std::string& name)
    {
        const auto bytes = m_file.readNamed("body", name);
        if (!bytes)
            return fail(ErrorCode::NotFound, "its body, {}, isn't in the file", name);
        auto body = mesh::fromGlb(*bytes, /*ignoresBones=*/true); // (as Blur Map Builder does)
        if (!body)
            return fail(body.error().code, "{}: {}", name, body.error().message);
        const Matrix43 place = fitBody(*body, m_car["glb_fit"]);
        const int root = m_builder.addNode("Body");
        std::vector<int> nodes;
        for (const Mesh::Node& node : body->nodes) {
            const Point at = anim::apply(place, {node.transform[9], node.transform[10], node.transform[11]});
            nodes.push_back(m_builder.addNode(
                node.name, node.parent < 0 ? root : nodes[static_cast<std::size_t>(node.parent)], at));
        }
        m_builder.add(*body, place, [&](const Mesh::Part& part) {
            return std::optional(part.node < 0 ? root : nodes[static_cast<std::size_t>(part.node)]);
        });
        m_builder.mesh().notes = std::move(body->notes);
        return {};
    }

    /// Without its wheels, as far as they were found.
    void addGameBody(const Mesh& car, const std::string& name, const Hubs& wheels)
    {
        const int root = m_builder.addNode(name);
        std::map<int, int> nodes; // of the car → here; only those that have something
        const auto nodeFor = [&](const Mesh::Part& part) -> std::optional<int> {
            const auto corner = cornerOf(car, part);
            if (part.shadow || part.collision || (corner && wheels[*corner]))
                return std::nullopt;
            if (part.node < 0)
                return root;
            const auto [known, isNew] = nodes.try_emplace(part.node, 0);
            if (isNew) {
                const Mesh::Node& node = car.nodes[static_cast<std::size_t>(part.node)];
                known->second = m_builder.addNode(node.name, root,
                                                  {node.transform[9], node.transform[10], node.transform[11]});
            }
            return known->second;
        };
        const std::size_t first = m_builder.mesh().parts.size();
        m_builder.add(car, kInPlace, nodeFor);
        paintFrom(first);
    }

    /// The wheels of a car of the game with their hubs at `places`.
    void addWheels(const Mesh& car, const std::string& engineName, const Hubs& places)
    {
        const Hubs from = hubsOf(car);
        std::array<std::optional<Hub>, 4> hubs;
        const int root = m_builder.addNode("Wheels (" + carName(engineName) + ")");
        const std::size_t first = m_builder.mesh().parts.size();
        for (std::size_t corner = 0; corner < kCorners.size(); ++corner) {
            if (!from[corner] || !places[corner])
                continue;
            const Point &hub = *from[corner], &to = *places[corner];
            const int wheel = m_builder.addNode(std::string(kCorners[corner].name), root, to);
            hubs[corner] = Hub{to, wheel};
            std::map<int, int> nodes;
            const Matrix43 place{1, 0, 0, 0, 1, 0, 0, 0, 1, to[0] - hub[0], to[1] - hub[1], to[2] - hub[2]};
            m_builder.add(car, place, [&](const Mesh::Part& part) -> std::optional<int> {
                if (cornerOf(car, part) != corner)
                    return std::nullopt;
                const auto [known, isNew] = nodes.try_emplace(part.node, 0);
                if (isNew)
                    known->second = m_builder.addNode(
                        part.node < 0 ? part.name : car.nodes[static_cast<std::size_t>(part.node)].name, wheel, to);
                return known->second;
            });
        }
        paintFrom(first);
        addRims(engineName, hubs);
    }

    struct Hub {
        Point at;
        int node;
    };

    /// The rims of one of the game's cars, each on a hub.
    void addRims(const std::string& engineName, const std::array<std::optional<Hub>, 4>& hubs)
    {
        m_rims = rimsOf(engineName, m_context);
        if (!m_rims)
            note("The front of its rims is missing. Open the folder of the game to see it, too");
        for (std::size_t corner = 0; m_rims && corner < kCorners.size(); ++corner) {
            if (!hubs[corner])
                continue;
            const Rims::Axle& axle = kCorners[corner].front ? m_rims->front : m_rims->back;
            const float side = kCorners[corner].left ? 1.0f : -1.0f; // on the right it stands turned round
            const Point at{hubs[corner]->at[0] - side * axle.out, hubs[corner]->at[1], hubs[corner]->at[2]};
            const int node = m_builder.addNode(std::string(kCorners[corner].name) + " rim", hubs[corner]->node, at);
            m_builder.add(m_rims->mesh,
                          {side * axle.size, 0, 0, 0, axle.size, 0, 0, 0, side * axle.size, at[0], at[1], at[2]},
                          [&](const Mesh::Part& part) {
                              // The other element is a blurred picture, for a wheel that turns fast.
                              return elementOf(m_rims->mesh, part).contains("blur") ? std::nullopt : std::optional(node);
                          });
        }
    }

    void paintFrom(std::size_t part)
    {
        const auto& paints = m_car["paint"].asArray();
        const auto color = paints.empty() ? std::nullopt : colorFrom(paints[0].asString());
        for (auto& parts = m_builder.mesh().parts; color && part < parts.size(); ++part)
            paint(parts[part], *color);
    }

    static constexpr Matrix43 kInPlace{1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};
    const MapBuilderFile& m_file;
    const json::Value& m_car;
    const DecompileContext& m_context;
    MeshBuilder m_builder;
    std::optional<Rims> m_rims;
    std::vector<std::string> m_notes;
};

} // namespace

bool CustomCarDecoder::canDecode(std::string_view extension, ByteSpan data) const
{
    return extension == "blurcar" && isMapBuilderFile(extension, data);
}

Result<Mesh> CustomCarDecoder::decodeWith(ByteSpan data, const DecompileContext& context) const
{
    const auto file = MapBuilderFile::open(data, "blurcar");
    if (!file)
        return std::unexpected(file.error());
    return customCar(*file, context);
}

Result<Mesh> customCar(const MapBuilderFile& car, const DecompileContext& context) { return CarBuilder(car, context).build(); }

Result<Mesh> customCarBody(const MapBuilderFile& car) { return CarBuilder(car, {}).buildBody(); }

Result<Mesh> gameCarOnWheels(const std::string& engineName, std::uint32_t paint, const DecompileContext& context)
{
    // A custom car that changes nothing.
    const MapBuilderFile same{.kind = MapBuilderFile::Kind::Car,
                              .zip = {},
                              .content = json::Object{{"base", engineName}, {"paint", json::Array{std::format("#{:06x}", paint)}}},
                              .info = {}};
    return CarBuilder(same, context).build();
}

} // namespace viewer::games::blur
