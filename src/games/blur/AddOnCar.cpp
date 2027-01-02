// New add-on cars: a copy of one of the game's to start from, and what players made with Blur Map Builder. A .blurcar says which
// parts of the game go into the car and how well it shall drive; what the map builder makes of that when it puts the car into
// the game is made here, too, so that it drives and looks as its maker knows it. The arithmetic is its author's:
// csharp/src/Bmb.Core/Cars.cs, https://github.com/MdPro64/blur-map-builder.

#include "AddOns.hpp"

#include "CarBody.hpp"
#include "CarPicture.hpp"
#include "CarSound.hpp"
#include "CustomCar.hpp"
#include "EngineSound.hpp"
#include "MapBuilder.hpp"
#include "NewCar.hpp"

#include "viewer/core/ByteSource.hpp"
#include "viewer/core/FileTypes.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <map>
#include <numeric>

namespace viewer::games::blur {

namespace {

namespace fs = std::filesystem;

constexpr std::size_t kMostExhausts = 8;
constexpr double kUsualRevs = 3000; ///< At which an engine was recorded, if nobody says it.
constexpr double kDriverDown = 1.5; ///< Metres: under the road, because a body of one's own has no place for him.
constexpr std::string_view kBuiltOn = "Bowler_Nemesis_Stock"; ///< Whose size the map builder gives to every body.

constexpr std::array<std::string_view, 4> kClasses{"A", "B", "C", "D"};
/// The car of each class that one with a body of its own starts as.
constexpr std::array<std::string_view, 4> kStarts{"Opel_AstraExtreme_Stock", kBuiltOn, "Nissan_Navara_Rat", "Nissan_Navara_OffRoad"};
constexpr std::array<std::string_view, 4> kHealth{"Low", "Medium", "High", "VeryHigh"};
constexpr std::array<std::string_view, 3> kWeights{"Light", "Medium", "Heavy"};

/// Makers whose name is more than one word. (For all others it is the first one of a car's name.)
constexpr std::array<std::string_view, 7> kLongMakers{"Alfa Romeo", "Aston Martin", "De Tomaso", "Land Rover", "Mercedes Benz", "Range Rover", "Rolls Royce"};

/// The sound of an engine and of the tyres on the road, in AmaxVehicle.
constexpr std::array<std::string_view, 13> kSounds{
    "vehicleAudioEntity", "aiVehicleAudioEntity", "aiVehicleAudioEntity_PS3", "aiBossBattleVehicleAudioEntity_PS3", "dryWheelAudioEntity",
    "wetWheelAudioEntity", "aiDryWheelAudioEntity", "aiWetWheelAudioEntity", "AudioRPMLimit", "AudioGarageID", "AudioForcedInduction",
    "AudioEngineType", "AudioExhaustType"};

/// The bars in the menu, and what they stand for in the car's handling. More of the bar can be less of the value.
struct Bar {
    std::string_view name, field; ///< In car.json, and in AmaxVehicle.
    std::vector<std::string_view> handling;
};
const std::array<Bar, 4>& bars()
{
    static const std::array<Bar, 4> kBars{{{"speed", "UiSpeed", {"friction.airFriction", "gears.finalRatio"}},
                                           {"acceleration", "UiAcceleration", {"engine.engineTorque_Rpm.yScale"}},
                                           {"drift", "UiDrift", {"steering.slideRecovery", "steering.steerSpringDrift", "brakes.handbrakeForce",
                                                                "tyres.rearTyres.transverseGripScale", "tyres.rearTyres.combinedSlipForwards_Mph.y0",
                                                                "tyres.rearTyres.combinedSlipForwards_Mph.y1"}},
                                           {"grip", "UiGrip", {"tyres.frontTyres.grip.yScale", "tyres.rearTyres.grip.yScale",
                                                              "tyres.frontTyres.transverseGripScale", "friction.downforce"}}}};
    return kBars;
}

std::string text(const fs::path& path)
{
    const auto letters = path.u8string();
    return {reinterpret_cast<const char*>(letters.data()), letters.size()};
}

double numberAt(const json::Value& values, std::string_view path) { return valueAt(values, path).asNumber(); }

/// A car that the game's class has, to compare with.
struct Rival {
    std::string name;
    json::Value car, handling;
};

/// How a value goes with a bar in the cars of a class: from the least to the most of them, in a straight line.
class Trend {
public:
    explicit Trend(std::vector<Rival> cars) : m_cars(std::move(cars)) {}

    [[nodiscard]] const std::vector<Rival>& cars() const noexcept { return m_cars; }

    template <typename ValueOf>
    [[nodiscard]] double valueFor(double bar, std::string_view field, const ValueOf& valueOf) const
    {
        std::vector<double> xs, ys;
        for (const Rival& rival : m_cars) {
            xs.push_back(rival.car[field].asNumber());
            ys.push_back(valueOf(rival));
        }
        const double count = static_cast<double>(xs.size()), x = std::accumulate(xs.begin(), xs.end(), 0.0) / count,
                     y = std::accumulate(ys.begin(), ys.end(), 0.0) / count;
        double slope = 0;
        for (std::size_t i = 0; i < xs.size(); ++i)
            slope += (xs[i] - x) * (ys[i] - y);
        const auto [low, high] = std::ranges::minmax(xs);
        const auto [least, most] = std::ranges::minmax(ys);
        const double place = high > low ? (bar - low) / (high - low) : 0.5;
        return least + (slope >= 0 ? place : 1 - place) * (most - least);
    }

private:
    std::vector<Rival> m_cars;
};

class Converter {
public:
    Converter(const GameFiles& game, const MapBuilderFile& file, const PortraitStyle& inPicture, const AddOnTools::Progress& progress)
        : m_game(game), m_file(file), m_from(file.content), m_inPicture(inPicture), m_progress(progress)
    {
    }

    Result<NewCar> convert(const std::string& fileName)
    {
        const auto classNumber = static_cast<std::size_t>(std::clamp(m_from["class"].asNumber(), 0.0, 3.0));
        auto rivals = carsOf(kClasses[classNumber]);
        if (!rivals)
            return std::unexpected(rivals.error());
        const Trend trend(std::move(*rivals));
        const bool hasOwnBody = !m_from["body_glb"].asString().empty();
        std::string base = hasOwnBody ? std::string(kStarts[classNumber]) : m_from["base"].asString();
        const auto isOfClass = [&](const Rival& rival) { return toLower(rival.name) == toLower(base); };
        if (!std::ranges::any_of(trend.cars(), isOfClass))
            base = trend.cars().front().name;
        const std::string wheels = m_game.find("AmaxVehicle", m_from["wheels"].asString()) ? m_from["wheels"].asString() : base;

        say("reading the game's cars");
        auto started = startFrom(m_game, base, fileName);
        if (!started)
            return started;
        NewCar car = std::move(*started);
        if (const std::string name = m_from["name"].asString(); !name.empty())
            car.name = name;
        car.facts.origin = std::format("{}.blurcar, a car for Blur Map Builder,", fileName);
        car.facts.standIn = m_game.find("AmaxVehicle", m_from["replace"].asString()) ? m_from["replace"].asString() : base;
        setMaker(car);
        setStats(car, trend, kClasses[classNumber]);
        if (auto done = setSound(car); !done)
            return std::unexpected(done.error());
        say(hasOwnBody ? "putting the body on its wheels" : "putting it together");
        if (auto done = hasOwnBody ? setOwnBody(car, wheels) : setExhausts(car, nullptr, nullptr); !done)
            return std::unexpected(done.error());
        if (!hasOwnBody && toLower(wheels) != toLower(base))
            if (auto done = setOtherWheels(car, wheels); !done)
                return std::unexpected(done.error());
        setPaint(car, hasOwnBody);
        say("drawing its picture");
        const auto seen = customCar(m_file, m_game.context());
        car.picture = seen ? pictureOfCar(*seen, m_inPicture) : pictureOfStart(m_game, car, m_inPicture);
        return car;
    }

private:
    void say(const std::string& what) const
    {
        if (m_progress)
            m_progress(what);
    }

    [[nodiscard]] std::string nameOf(const std::string& engineName) const
    {
        const GameFiles::Record* record = m_game.find("AmaxVehicle", engineName);
        const auto values = record ? m_game.values(*record) : Result<json::Value>(json::Value());
        return values && !values->isNull() ? nameOfCar(m_game, *values) : engineName;
    }

    /// The cars of a class that one can race against others with.
    Result<std::vector<Rival>> carsOf(std::string_view name) const
    {
        std::vector<Rival> out;
        for (const GameFiles::Record* list : m_game.ofType("MultiplayerConfig")) {
            const auto values = m_game.values(*list);
            if (!values)
                return std::unexpected(values.error());
            for (const json::Value& entry : (*values)["vehicles"].asArray()) {
                const GameFiles::Record* record = m_game.linked(entry);
                auto car = record ? m_game.values(*record) : Result<json::Value>(json::Value());
                if (!car || (*car)["class"].asString() != name)
                    continue;
                const GameFiles::Record* drives = m_game.linked((*car)["dynamics"]);
                if (auto handling = drives ? m_game.values(*drives) : Result<json::Value>(json::Value()); handling && !handling->isNull())
                    out.push_back({record->name, std::move(*car), std::move(*handling)});
            }
        }
        if (out.empty())
            return fail(ErrorCode::NotFound, "the game has no cars of class {}", name);
        std::ranges::sort(out, {}, &Rival::name);
        return out;
    }

    void setMaker(NewCar& car) const
    {
        // "Nissan GT-R" is a Nissan. If the game knows the maker, it has the logo, too.
        const GameFiles::Record* known = nullptr;
        for (const GameFiles::Record* maker : m_game.ofType("AmaxManufacturer"))
            if (!maker->name.empty() && toLower(car.name + " ").starts_with(toLower(maker->name) + " ") && (!known || maker->name.size() > known->name.size()))
                known = maker;
        if (known)
            car.maker = known->name;
        else if (const auto two = std::ranges::find_if(kLongMakers, [&](std::string_view m) { return toLower(car.name).starts_with(toLower(m)); }); two != kLongMakers.end())
            car.maker = *two;
        else
            car.maker = car.name.substr(0, car.name.find(' '));
        if (const auto logo = m_file.readNamed("logo", m_from["logo"].asString()); logo && !m_from["logo"].asString().empty()) {
            if (auto image = image::decodePicture(*logo)) {
                car.badge = std::move(*image);
                return;
            }
            car.facts.notes.push_back("The program cannot read the logo of this car. The car has the logo of the base model");
        }
        if (known)
            if (const auto values = m_game.values(*known))
                if (Image badge = menuPicture(m_game, (*values)["UiTexture"].asString()); badge.width)
                    car.badge = std::move(badge);
    }

    void setStats(NewCar& car, const Trend& trend, std::string_view className) const
    {
        const json::Value& stats = m_from["stats"];
        car.car.set("class", className);
        for (const Bar& bar : bars()) {
            const double wanted = stats[bar.name].asNumber(car.car[bar.field].asNumber());
            car.car.set(bar.field, wanted);
            for (const std::string_view path : bar.handling) {
                // The force of an engine goes by what it has to move.
                const bool isForce = path.starts_with("engine.");
                const double value = trend.valueFor(wanted, bar.field, [&](const Rival& rival) {
                    return numberAt(rival.handling, path) / (isForce ? std::max(numberAt(rival.handling, "mass.mass"), 1.0) : 1.0);
                });
                setValueAt(car.handling, path, value * (isForce ? numberAt(car.handling, "mass.mass") : 1.0));
            }
        }
        const double strength = stats["strength"].asNumber(car.car["UiStrength"].asNumber());
        car.car.set("UiStrength", strength);
        const auto setLevel = [&](std::string_view field, std::span<const std::string_view> levels) {
            const double level = trend.valueFor(strength, "UiStrength", [&](const Rival& rival) {
                const auto found = std::ranges::find(levels, rival.car[field].asString());
                return found != levels.end() ? static_cast<double>(found - levels.begin()) : 0.0;
            });
            car.car.set(field, levels[static_cast<std::size_t>(std::clamp(std::nearbyint(level), 0.0, static_cast<double>(levels.size() - 1)))]);
        };
        setLevel("HealthGroup", kHealth);
        setLevel("weightClass", kWeights);
        // The bar goes from the slowest to the fastest of the class.
        const auto [slow, fast] = std::ranges::minmax(trend.cars(), {}, [](const Rival& rival) { return rival.car["UiMaxSpeed"].asNumber(); });
        const auto [little, much] = std::ranges::minmax(trend.cars(), {}, [](const Rival& rival) { return rival.car["UiSpeed"].asNumber(); });
        const double low = little.car["UiSpeed"].asNumber(), high = much.car["UiSpeed"].asNumber();
        const double share = high > low ? (car.car["UiSpeed"].asNumber() - low) / (high - low) : 0.5;
        const double speed = std::nearbyint(std::lerp(slow.car["UiMaxSpeed"].asNumber(), fast.car["UiMaxSpeed"].asNumber(), share));
        car.car.set("UiMaxSpeed", speed);
        car.car.set("GameplayTopSpeed", speed);
        car.car.set("BossAbilitySlot", "None");
    }

    /// The front of its rims, how large they are and how far out. It stands on the road with tyres as large as those of that car,
    /// and the gears follow, so that it drives as before.
    Result<void> setWheels(NewCar& car, const std::string& from) const
    {
        const auto values = m_game.values(*m_game.find("AmaxVehicle", from));
        if (!values)
            return std::unexpected(values.error());
        const GameFiles::Record* record = m_game.linked((*values)["wheelModel"]);
        const GameFiles::Record* drives = m_game.linked((*values)["dynamics"]);
        auto wheel = record ? m_game.values(*record) : Result<json::Value>(json::Value());
        const auto handling = drives ? m_game.values(*drives) : Result<json::Value>(json::Value());
        if (!wheel || wheel->isNull() || !handling || handling->isNull())
            return fail(ErrorCode::NotFound, "the game's data about the wheels of the {} is missing", from);
        auto rims = m_game.read(std::format("models/vehicles/wheels/{}.model", (*wheel)["fileName"].asString()));
        if (!rims)
            return std::unexpected(rims.error());
        car.wheel = std::move(*wheel);
        car.rims = std::move(*rims);
        for (const char* field : {"wheelScaleFront", "wheelScaleRear", "wheelDepthFront", "wheelDepthRear"})
            car.car.set(field, (*values)[field]);
        double larger = 0;
        for (const char* path : {"tyres.frontTyres.radius", "tyres.rearTyres.radius"}) {
            const double before = numberAt(car.handling, path), now = numberAt(*handling, path);
            if (before <= 0 || now <= 0)
                return {};
            larger += now / before / 2;
            setValueAt(car.handling, path, now);
        }
        setValueAt(car.handling, "gears.finalRatio", numberAt(car.handling, "gears.finalRatio") * larger);
        return {};
    }

    /// One of the game's bodies on the wheels of another car: rims, tyres and brakes.
    Result<void> setOtherWheels(NewCar& car, const std::string& from) const
    {
        const auto file = m_game.read(std::format("models/vehicles/{}.model", from));
        const auto lender = file ? CarModel::open(*file) : Result<CarModel>(std::unexpected(file.error()));
        auto model = CarModel::open(car.model);
        if (!lender || !model)
            return std::unexpected(lender ? model.error() : lender.error());
        const auto homeless = model->takeWheels(*lender);
        const bool isWhole = homeless && std::ranges::none_of(*homeless, [](const std::string& name) { return PartName::of(name).kind == "tyre"; });
        if (!isWhole) {
            car.facts.notes.push_back(std::format("This car has wheels of its own, because the wheels of the {} do not fit", nameOf(from)));
            return {};
        }
        for (const std::string& name : *homeless)
            car.facts.notes.push_back(std::format("{} of the {} is not in this car, because the 3D model has no position for it", name, nameOf(from)));
        auto saved = model->save();
        if (!saved)
            return std::unexpected(saved.error());
        car.model = std::move(*saved);
        return setWheels(car, from);
    }

    Result<void> setSound(NewCar& car) const
    {
        const std::string from = m_from["sound"].asString();
        if (const GameFiles::Record* record = from.empty() ? nullptr : m_game.find("AmaxVehicle", from)) {
            const auto values = m_game.values(*record);
            if (!values)
                return std::unexpected(values.error());
            for (const std::string_view field : kSounds)
                car.car.set(field, (*values)[field]);
            car.facts.engine = engineOf(m_game, *values);
            if (auto rev = showroomRev(m_game, *values)) {
                car.showroom = std::move(*rev);
                car.facts.rev = "the game's sounds for the engine " + car.facts.engine;
            }
        }
        addRecordings(car);
        return {};
    }

    /// Sounds that its maker recorded. They take the places of the game's, and the engine is how it revs in the showroom, too.
    void addRecordings(NewCar& car) const
    {
        Recordings recordings;
        recordings.revs = std::clamp(m_from["sound_rpm"].asNumber(kUsualRevs), 200.0, 20'000.0);
        std::map<std::string, std::string> files; // by kind
        const auto add = [&](const std::string& kind, const std::string& name) {
            const auto data = name.empty() ? std::nullopt : m_file.readNamed("sounds", name);
            if (!data)
                return;
            const std::string file = plainAddOnName(text(fs::path(name).filename()));
            if (std::ranges::none_of(car.sounds, [&](const auto& sound) { return sound.first == file; }))
                car.sounds.emplace_back(file, *data);
            if (auto clip = audio::decodeWav(*data)) {
                recordings.clips.emplace(kind, std::move(*clip));
                files.emplace(kind, file);
            } else {
                car.facts.notes.push_back(std::format("The program cannot use {}: {}", file, clip.error().message));
            }
        };
        add("engine", m_from["sound_own"].asString());
        for (const auto& [kind, name] : m_from["sounds"].asObject())
            add(kind, name.asString());
        if (recordings.clips.empty())
            return;
        say("making its sounds");
        if (const auto engine = recordings.clips.find("engine"); engine != recordings.clips.end()) {
            car.showroom = asLoudAsInShowroom(shortRev(engine->second));
            car.facts.rev = "the start of " + files.at("engine");
        }
        auto own = ownSounds(m_game, car.car, recordings, car.key);
        if (!own) {
            car.facts.notes.push_back(std::format("In a race, this car has the engine sound of the game. The program cannot make its own sounds: {}", own.error().message));
            return;
        }
        std::string used, unused;
        for (const auto& [kind, file] : files) {
            std::string& names = own->used.contains(kind) ? used : unused;
            names += (names.empty() ? "" : ", ") + file;
        }
        if (own->used.contains("engine"))
            car.facts.engine.clear();
        if (!used.empty())
            car.facts.notes.push_back(std::format("The engine sounds were made from these recordings in the folder audio: {}. The game does not use the recordings", used));
        if (!unused.empty())
            car.facts.notes.push_back(std::format("The engine in the game has no sound of this type: {}", unused));
        car.own = std::move(*own);
    }

    /// The box of a car of the game without its wheels.
    Result<Box> boxOf(const std::string& engineName) const
    {
        const auto file = m_game.read(std::format("models/vehicles/{}.model", engineName));
        const auto model = file ? CarModel::open(*file) : Result<CarModel>(std::unexpected(file.error()));
        if (!model)
            return std::unexpected(model.error());
        return model->boxOf([](const CarModel::Element& e) { return !e.meaning.isAtWheel(); });
    }

    Result<void> setOwnBody(NewCar& car, const std::string& wheels) const
    {
        const json::Value& fit = m_from["glb_fit"];
        const auto metres = [&](const char* name) { return std::clamp(fit[name].asNumber(), -100.0, 100.0); };
        const GameFiles::Record* container = m_game.find("AmaxVehicle", kBuiltOn);
        const auto containerCar = container ? m_game.values(*container) : Result<json::Value>(json::Value());
        const GameFiles::Record* drives = containerCar ? m_game.linked((*containerCar)["dynamics"]) : nullptr;
        const auto containerHandling = drives ? m_game.values(*drives) : Result<json::Value>(json::Value());
        if (!containerHandling || containerHandling->isNull())
            return fail(ErrorCode::NotFound, "the game's data about the {} is missing", kBuiltOn);

        // Its wheels are where the Bowler has them, further apart or closer together as its maker wants it.
        const double front = metres("track"), back = fit["track_r"].isNull() ? front : metres("track_r");
        const double wheelBase = numberAt(*containerHandling, "geometry.wheelBase") + metres("wb");
        const double trackFront = numberAt(*containerHandling, "geometry.trackWidthFront") + front;
        const double trackBack = numberAt(*containerHandling, "geometry.trackWidthRear") + back;
        setValueAt(car.handling, "geometry.wheelBase", wheelBase);
        setValueAt(car.handling, "geometry.trackWidthFront", trackFront);
        setValueAt(car.handling, "geometry.trackWidthRear", trackBack);
        if (auto done = setWheels(car, wheels); !done)
            return done;

        const auto body = customCarBody(m_file);
        if (!body)
            return std::unexpected(body.error());
        const auto lenderModel = m_game.read(std::format("models/vehicles/{}.model", wheels));
        if (!lenderModel)
            return std::unexpected(lenderModel.error());
        const auto half = [](double value) { return static_cast<float>(value / 2); };
        auto made = withBody(*lenderModel, *body, {Point{half(trackFront), 0, half(wheelBase)}, Point{half(trackBack), 0, -half(wheelBase)}},
                             m_from["paint_body"].asBool());
        if (!made)
            return std::unexpected(made.error());
        car.model = std::move(made->model);
        car.facts.notes.append_range(made->notes);

        // The cameras on its front, and the exhausts, stay where they are on the body.
        const auto before = boxOf(car.donor);
        if (!before)
            return std::unexpected(before.error());
        for (const char* camera : {"CameraParam.Bonnet.Position", "CameraParam.Bumper.Position"})
            setValueAt(car.car, camera, moved(valueAt(car.car, camera), *before, made->box));
        if (auto done = setExhausts(car, &*before, &made->box); !done)
            return done;

        // Nobody sits in it. His eyes stay where they would be: in the game's cars that goes with how high the windows are.
        const double seat = numberAt(*containerCar, "DriverOffset.vy"), eyes = 0.9 * made->glassTop - 0.9;
        setValueAt(car.car, "DriverOffset.vy", seat - kDriverDown);
        car.facts.eyes = std::format("0, {:.2f}, 0", eyes - (seat - kDriverDown));
        car.facts.notes.push_back("The body has no seat for the driver, thus the driver is below the road: DriverOffset in " + car.key
                                  + ".bin. \"eyes\" in BlurAdvancedCamera.json moves the eyes to the correct height");
        if (m_from["clear_glass"].asBool(true))
            for (NewCar::Material& material : car.materials) {
                if (material.type != "VEH_MaterialGlass")
                    continue;
                material.values.set("minAlpha", 0.0);
                material.values.set("maxAlpha", 0.10);
                material.values.set("minReflectivity", 0.02);
                material.values.set("maxReflectivity", 0.15);
            }
        return {};
    }

    static json::Value moved(json::Value place, const Box& before, const Box& now)
    {
        std::size_t axis = 0;
        for (const char* name : {"vx", "vy", "vz"}) {
            const double share = (place[name].asNumber() - before.low[axis]) / std::max(before.size(axis), 1e-3f);
            place.set(name, std::round((now.low[axis] + share * now.size(axis)) * 1000) / 1000);
            ++axis;
        }
        return place;
    }

    /// Where its flames come out: where its maker put them, or where the car it started as has them.
    Result<void> setExhausts(NewCar& car, const Box* before, const Box* now) const
    {
        const json::Array had = car.car["exhaustEmitters"].asArray();
        json::Array out;
        if (m_from["exhaust"].isArray()) {
            int left = 0, right = 0;
            for (const json::Value& place : m_from["exhaust"].asArray()) {
                if (place.asArray().size() < 3 || out.size() == kMostExhausts)
                    continue;
                json::Value emitter = had.empty() ? json::Value() : had[std::min(out.size(), had.size() - 1)];
                const bool isLeft = place.asArray()[0].asNumber() < 0;
                int& number = isLeft ? left : right;
                number = std::min(number + 1, 2);
                emitter.set("exhaust", std::format("{}{}", isLeft ? "Left" : "Right", number));
                json::Value position;
                for (const auto& [axis, name] : std::initializer_list<std::pair<std::size_t, const char*>>{{0, "vx"}, {1, "vy"}, {2, "vz"}})
                    position.set(name, place.asArray()[axis].asNumber());
                emitter.set("position", std::move(position));
                if (emitter["direction"].isNull())
                    emitter.set("direction", json::Object{{"vx", 0}, {"vy", 0}, {"vz", 0}});
                out.push_back(std::move(emitter));
            }
        } else {
            out = had;
            for (json::Value& emitter : out)
                if (before && now)
                    emitter.set("position", moved(emitter["position"], *before, *now));
        }
        car.car.set("exhaustEmitters", std::move(out));
        return {};
    }

    /// The colour it comes in. A body with colours of its own has white: the paint would change them.
    void setPaint(NewCar& car, bool hasOwnBody) const
    {
        const bool isWhite = hasOwnBody && !m_from["paint_body"].asBool();
        const json::Array& wanted = m_from["paint"].asArray();
        json::Array colours = car.paint["colours"].asArray();
        for (std::size_t i = 0; i < colours.size(); ++i) {
            const auto colour = wanted.empty() ? std::nullopt : colorFrom(wanted[std::min(i, wanted.size() - 1)].asString());
            if (!isWhite && !colour)
                continue;
            for (const auto& [shift, name] : std::initializer_list<std::pair<int, const char*>>{{16, "r"}, {8, "g"}, {0, "b"}})
                colours[i].set(name, isWhite ? 1.0 : static_cast<double>(*colour >> shift & 255) / 255);
        }
        if (!colours.empty())
            car.paint.set("colours", std::move(colours));
    }

    const GameFiles& m_game;
    const MapBuilderFile& m_file;
    const json::Value& m_from;
    const PortraitStyle& m_inPicture;
    const AddOnTools::Progress& m_progress;
};

Result<AddOnResult> converted(const fs::path& install, const fs::path& from, const AddOnTarget& to, const PortraitStyle& style, const AddOnTools::Progress& progress)
{
    const auto source = fileSource(from);
    if (!source)
        return std::unexpected(source.error());
    const auto file = MapBuilderFile::open(*source, "blurcar");
    if (!file)
        return std::unexpected(file.error());
    const std::string name = plainAddOnName(text(from.stem()));
    if (auto room = hasRoom(name, to); !room)
        return std::unexpected(room.error());
    if (progress)
        progress("opening the game");
    const auto game = GameFiles::open(install);
    if (!game)
        return std::unexpected(game.error());
    const auto car = Converter(*game, *file, style, progress).convert(name);
    if (!car)
        return std::unexpected(car.error());
    const auto files = filesOf(*car, *game);
    if (!files)
        return std::unexpected(files.error());
    if (progress)
        progress("writing it");
    return writeAddOn(*files, name, to);
}

/// A new add-on that starts as another one.
Result<AddOnFiles> copyOf(const fs::path& addOn, const GameFiles& game, const std::string& name)
{
    auto files = guarded([&]() -> Result<AddOnFiles> {
        auto read = readAddOn(addOn);
        return read ? renamedAddOn(game, std::move(*read), name) : read;
    });
    if (!files)
        return fail(files.error().code, "{} can't be used as a base model: {}", text(addOn.filename()), files.error().message);
    return files;
}

Result<AddOnFiles> newAddOn(const fs::path& install, const std::string& start, const std::string& name, const PortraitStyle& style,
                            const AddOnTools::Progress& progress)
{
    const auto say = [&](const char* what) {
        if (progress)
            progress(what);
    };
    say("opening the game");
    const auto game = GameFiles::open(install);
    if (!game)
        return std::unexpected(game.error());
    say("copying the car");
    if (const fs::path base(std::u8string(start.begin(), start.end())); base.is_absolute())
        return copyOf(base, *game, name);
    auto car = startFrom(*game, start, name);
    if (!car)
        return std::unexpected(car.error());
    say("drawing its picture");
    car->picture = pictureOfStart(*game, *car, style);
    return filesOf(*car, *game);
}

} // namespace

Result<AddOnResult> BlurAddOnTools::convert(const fs::path& install, const fs::path& from, const AddOnTarget& to, const PortraitStyle& style,
                                            const Progress& progress) const
{
    return guarded([&] { return converted(install, from, to, style, progress); });
}

Result<AddOnStart> BlurAddOnTools::asStart(const fs::path& place) const
{
    const auto addOn = look(place);
    if (!addOn)
        return fail(ErrorCode::NotFound, "{} is no add-on for Blur, or it is damaged", text(place.filename()));
    if (addOn->about.empty())
        return fail(ErrorCode::NotFound, "There is no car in {}", text(place.filename()));
    const bool isSame = toLower(addOn->about) == toLower(addOn->name);
    return AddOnStart{text(place), isSame ? addOn->name : std::format("{} ({})", addOn->about, text(place.filename())), "Add-ons"};
}

Result<std::vector<AddOnStart>> BlurAddOnTools::starts(const fs::path& install) const
{
    return guarded([&]() -> Result<std::vector<AddOnStart>> {
        const auto game = GameFiles::open(install);
        if (!game)
            return std::unexpected(game.error());
        std::map<std::string, AddOnStart> byName; // (one of them is there twice, in another paint)
        for (const GameFiles::Record* record : game->ofType("AmaxVehicle")) {
            const auto car = game->values(*record);
            if (!car || !game->has(std::format("models/vehicles/{}.model", record->name)))
                continue;
            byName.insert_or_assign(toLower(record->name), AddOnStart{record->name, nameOfCar(*game, *car), "Class " + (*car)["class"].asString()});
        }
        std::vector<AddOnStart> out;
        std::map<std::string, int> count;
        for (auto& [name, start] : byName) {
            ++count[start.name];
            out.push_back(std::move(start));
        }
        for (AddOnStart& start : out)
            if (count[start.name] > 1) // several versions of one car
                start.name += " (" + start.id + ")";
        for (const AddOn& addOn : list(install))
            if (auto start = asStart(addOn.path))
                out.push_back(std::move(*start));
        std::ranges::sort(out, {}, [](const AddOnStart& start) { return std::pair(start.group, toLower(start.name)); });
        return out;
    });
}

Result<AddOnResult> BlurAddOnTools::create(const fs::path& install, const std::string& start, const std::string& name, const AddOnTarget& to,
                                           const PortraitStyle& style, const Progress& progress) const
{
    const std::string plain = plainAddOnName(name);
    if (plain.empty())
        return fail(ErrorCode::InvalidFormat, "give the car a name first");
    if (auto room = hasRoom(plain, to); !room)
        return std::unexpected(room.error());
    return guarded([&]() -> Result<AddOnResult> {
        const auto files = newAddOn(install, start, name, style, progress);
        if (!files)
            return std::unexpected(files.error());
        if (progress)
            progress("writing it");
        return writeAddOn(*files, plain, to);
    });
}

} // namespace viewer::games::blur
