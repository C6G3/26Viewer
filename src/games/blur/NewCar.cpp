// A new car for the game, made of the records of one it has. They are the ones that tools/make_car.py of the plugin's project
// writes: https://github.com/C6G3/BlurAddOns

#include "NewCar.hpp"

#include "CarPicture.hpp"
#include "CarSound.hpp"
#include "CustomCar.hpp"
#include "UiPack.hpp"

#include "viewer/core/FileTypes.hpp"

#include <algorithm>
#include <array>
#include <format>

namespace viewer::games::blur {

namespace {

constexpr std::size_t kLongestKey = 32;
constexpr std::uint32_t kBadgeWidth = 256, kBadgeHeight = 128;
constexpr std::uint32_t kPaintInPictures = 0xB8BCC4; ///< A light grey, on which the shape of a car can be seen.

/// The parts of a car that are glass, as the game's materials call them.
constexpr std::array<std::string_view, 5> kGlassParts{"Window", "WindowInterior", "HeadLightCover", "FogLightCover", "RearLightCover"};

/// The values of the record that a field of another one refers to. Null: it refers to none.
Result<json::Value> valuesBehind(const GameFiles& game, const json::Value& from, std::string_view field)
{
    const GameFiles::Record* record = game.linked(valueAt(from, field));
    return record ? game.values(*record) : json::Value();
}

/// What a kind of part is made of in every car that doesn't say so itself.
Result<std::vector<NewCar::Material>> glassOf(const GameFiles& game, const json::Value& car)
{
    std::vector<NewCar::Material> out;
    const auto add = [&](const json::Value& set, bool all) -> Result<void> {
        for (const json::Value& entry : set["defaults"].asArray()) {
            const GameFiles::Record* record = game.linked(entry);
            if (!record)
                continue;
            const auto values = game.values(*record);
            if (!values)
                return std::unexpected(values.error());
            const json::Value& part = (*values)["part"];
            const bool isGlass = std::ranges::contains(kGlassParts, part["partCode"].asString());
            const bool isKnown = std::ranges::any_of(out, [&](const NewCar::Material& m) { return json::write(m.part) == json::write(part); });
            const GameFiles::Record* material = game.linked((*values)["material"]);
            if (!material || isKnown || !(all || isGlass))
                continue;
            auto made = game.values(*material);
            if (!made)
                return std::unexpected(made.error());
            out.push_back({part, material->type, std::move(*made)});
        }
        return {};
    };
    const auto own = valuesBehind(game, car, "baseVehicle.materialOverrides");
    if (!own)
        return std::unexpected(own.error());
    if (auto done = add(*own, true); !done)
        return std::unexpected(done.error());
    // The one of all cars has no name. It is the largest.
    json::Value common;
    for (const GameFiles::Record* record : game.ofType("VEH_MaterialDefaults"))
        if (auto values = game.values(*record); values && (*values)["defaults"].asArray().size() > common["defaults"].asArray().size())
            common = std::move(*values);
    if (auto done = add(common, false); !done)
        return std::unexpected(done.error());
    return out;
}

} // namespace

std::string keyFor(const GameFiles& game, std::string_view name)
{
    std::string key;
    for (const char c : toLower(name)) {
        const bool isPlain = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
        if (isPlain)
            key += c;
        else if (!key.empty() && key.back() != '_')
            key += '_';
    }
    key.resize(std::min(key.size(), kLongestKey));
    while (!key.empty() && key.back() == '_')
        key.pop_back();
    if (key.empty())
        return key;
    std::string free = key;
    for (int number = 2; game.has(std::format("models/vehicles/{}.model", free)); ++number)
        free = std::format("{}_{}", key, number);
    return free;
}

std::string nameOfCar(const GameFiles& game, const json::Value& car)
{
    const auto builder = valuesBehind(game, car, "Manufacturer");
    const auto textOf = [&](const json::Value& record) { return game.text(static_cast<std::uint32_t>(record["LocString"].asNumber())); };
    const std::string maker = builder ? textOf(*builder) : "";
    std::string model = textOf(car);
    while (model.ends_with(' ')) // (two of them have one)
        model.pop_back();
    if (model.empty())
        return car["Name"].asString();
    return maker.empty() || toLower(model).starts_with(toLower(maker)) ? model : maker + " " + model;
}

Image menuPicture(const GameFiles& game, std::string_view name)
{
    for (const std::string& path : game.ending(".bpr")) {
        const auto pack = game.read(path);
        const auto pictures = pack ? UiPackTextures().list(*pack) : Result<std::vector<DictionaryTexture>>(fail(ErrorCode::NotFound, ""));
        for (std::size_t i = 0; pictures && i < pictures->size(); ++i)
            if (toLower((*pictures)[i].name) == toLower(name))
                if (const auto stored = UiPackTextures().surfaces(*pack, i))
                    if (auto image = image::decodeLevel(*stored, 0, 0))
                        return std::move(*image);
    }
    return {};
}

Result<NewCar> startFrom(const GameFiles& game, std::string_view donor, const std::string& name)
{
    const GameFiles::Record* record = game.find("AmaxVehicle", donor);
    if (!record)
        return fail(ErrorCode::NotFound, "the game has no car {}", donor);
    NewCar car;
    car.name = name;
    car.donor = record->name;
    car.key = keyFor(game, name);
    if (car.key.empty())
        return fail(ErrorCode::InvalidFormat, "a car needs a name with letters or digits in it");

    auto values = game.values(*record);
    if (!values)
        return std::unexpected(values.error());
    car.car = std::move(*values);
    car.facts.origin = "the game's " + nameOfCar(game, car.car);
    car.facts.standIn = car.donor;
    car.facts.engine = engineOf(game, car.car);
    for (const auto& [field, target] : std::initializer_list<std::pair<const char*, json::Value*>>{{"dynamics", &car.handling},
                                                                                                    {"baseVehicle.constraints", &car.hinges},
                                                                                                    {"baseVehicle.damagedParts", &car.damage},
                                                                                                    {"CameraParam.Chase", &car.chase},
                                                                                                    {"wheelModel", &car.wheel},
                                                                                                    {"Manufacturer", &car.builder},
                                                                                                    {"baseVehicle.lightFlares", &car.lamps}}) {
        auto behind = valuesBehind(game, car.car, field);
        if (!behind)
            return std::unexpected(behind.error());
        *target = std::move(*behind);
    }
    if (car.handling.isNull() || car.wheel.isNull())
        return fail(ErrorCode::NotFound, "the game doesn't say how the {} drives", donor);
    if (const auto& paints = valueAt(car.car, "baseVehicle.paintJobs").asArray(); !paints.empty())
        if (const GameFiles::Record* paint = game.linked(paints.front()))
            if (auto colours = game.values(*paint))
                car.paint = std::move(*colours);
    for (const auto& [lamp, flare] : json::Object(car.lamps.asObject())) {
        const GameFiles::Record* light = game.linked(flare);
        auto look = light ? game.values(*light) : Result<json::Value>(json::Value());
        car.lamps.set(lamp, look ? std::move(*look) : json::Value());
    }
    auto materials = glassOf(game, car.car);
    if (!materials)
        return std::unexpected(materials.error());
    car.materials = std::move(*materials);
    car.maker = game.text(static_cast<std::uint32_t>(car.builder["LocString"].asNumber()));

    // It is a car of its own, for everybody from the start.
    car.car.set("parentVehicle", nullptr);
    car.car.set("locStringFull", 0);
    car.car.set("DoNotShowInGame", false);
    car.car.set("Locked", false);

    auto model = game.read(std::format("models/vehicles/{}.model", car.donor));
    if (!model)
        return std::unexpected(model.error());
    car.model = std::move(*model);
    auto rims = game.read(std::format("models/vehicles/wheels/{}.model", car.wheel["fileName"].asString()));
    if (!rims)
        return std::unexpected(rims.error());
    car.rims = std::move(*rims);
    car.badge = menuPicture(game, car.builder["UiTexture"].asString());
    if (auto rev = showroomRev(game, car.car)) {
        car.showroom = std::move(*rev);
        car.facts.rev = "the game's sounds for the engine " + car.facts.engine;
    }
    return car;
}

Image pictureOfStart(const GameFiles& game, const NewCar& car, const PortraitStyle& style)
{
    const auto seen = gameCarOnWheels(car.donor, kPaintInPictures, game.context());
    return seen ? pictureOfCar(*seen, style) : Image();
}

Result<AddOnFiles> filesOf(const NewCar& car, const GameFiles& game)
{
    std::set<std::uint32_t> records = game.recordIds(), texts = game.textIds();
    records.insert(car.own.records.begin(), car.own.records.end());
    const auto numberFor = [&](const std::string& what, std::set<std::uint32_t>& taken) {
        const std::uint32_t id = newRecordId(what.empty() ? car.key : car.key + " " + what, taken);
        taken.insert(id);
        return id;
    };
    const auto add = [&](std::vector<FlaskRecord>& table, std::string_view type, const std::string& what, json::Value values) {
        table.push_back({numberFor(what, records), std::string(type), std::move(values)});
        return json::Value(flaskLink(table.back().id));
    };
    LocTable names{{"en", "fr", "de", "it", "es"}, {}};
    const auto addText = [&](const std::string& what, const std::string& text) {
        std::string key = "ADDON_" + what + "_" + car.key;
        std::ranges::transform(key, key.begin(), [](char c) { return c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c; });
        names.strings.push_back({numberFor(what + " text", texts), key, std::vector<std::string>(names.languages.size(), text)});
        return json::Value(std::int64_t{names.strings.back().id});
    };

    json::Value values = car.car;
    std::vector<FlaskRecord> list, handling, look, flares;
    std::vector<UiPicture> pictures;
    values.set("Name", car.key); // the game looks for models/vehicles/<Name>.model
    for (const auto& [field, link] : car.own.fields.asObject())
        values.set(field, link);
    values.set("LocString", addText("MODEL", car.name));
    if (car.picture.width) {
        values.set("UiIconName", car.key);
        pictures.push_back({car.key, image::fitted(car.picture, kCarPictureSize, kCarPictureSize), true});
    }
    json::Value handlingValues = car.handling;
    handlingValues.set("name", car.key);
    values.set("dynamics", add(handling, "RP_CarDynamics", "handling", std::move(handlingValues)));
    if (!car.hinges.isNull())
        setValueAt(values, "baseVehicle.constraints", add(list, "VEH_Constraints", "hinges", car.hinges));
    if (!car.damage.isNull())
        setValueAt(values, "baseVehicle.damagedParts", add(list, "VEH_DamageSetup", "damage", car.damage));
    if (!car.chase.isNull())
        setValueAt(values, "CameraParam.Chase", add(list, "AmaxChaseParam", "camera", car.chase));
    if (!car.paint.isNull()) {
        json::Value paint = car.paint;
        paint.set("name", car.key);
        setValueAt(values, "baseVehicle.paintJobs", json::Array{add(look, "VEH_PaintJob", "paint", std::move(paint))});
    }
    if (!car.lamps.isNull()) {
        json::Value lamps = car.lamps;
        for (const auto& [lamp, flare] : car.lamps.asObject()) {
            if (flare.isNull())
                continue;
            json::Value own = flare;
            own.set("name", car.key + " " + lamp);
            lamps.set(lamp, add(flares, "Light_Object", "flare " + lamp, std::move(own)));
        }
        setValueAt(values, "baseVehicle.lightFlares", add(list, "VEH_LightFlares", "lights", std::move(lamps)));
    }
    if (!car.materials.empty()) {
        json::Array parts;
        for (const NewCar::Material& material : car.materials) {
            const std::string what = std::format("material {} {}", material.part["partCode"].asString(), material.part["subCode"].asString());
            json::Value entry;
            entry.set("part", material.part);
            entry.set("material", add(look, material.type, what, material.values));
            parts.push_back(add(look, "VEH_MaterialInstance", what + ", its part", std::move(entry)));
        }
        json::Value set;
        set.set("defaults", std::move(parts));
        set.set("defaultPaintJob", nullptr);
        setValueAt(values, "baseVehicle.materialOverrides", add(look, "VEH_MaterialDefaults", "materials", std::move(set)));
    }
    if (!car.builder.isNull()) {
        json::Value builder = car.builder;
        builder.set("Name", car.maker);
        builder.set("LocString", addText("MAKER", car.maker));
        if (car.badge.width) {
            builder.set("UiTexture", "man_" + car.key);
            builder.set("UiSquareTexture", false);
            pictures.push_back({"man_" + car.key, image::fitted(car.badge, kBadgeWidth, kBadgeHeight), false});
        }
        values.set("Manufacturer", add(list, "AmaxManufacturer", "maker", std::move(builder)));
    }
    json::Value wheel = car.wheel;
    wheel.set("fileName", car.key);
    values.set("wheelModel", add(list, "AmaxWheelModel", "wheels", std::move(wheel)));
    add(list, "AmaxVehicle", "", std::move(values));

    AddOnFiles out;
    for (const auto& [name, like, table] : std::initializer_list<std::tuple<std::string, std::string_view, const std::vector<FlaskRecord>*>>{
             {car.key + ".bin", "AmaxVehicle", &list},
             {car.key + " flares.bin", "Light_Object", &flares},
             {car.key + " handling.bin", "RP_CarDynamics", &handling},
             {car.key + " look.bin", "VEH_MaterialDefaults", &look}}) {
        if (table->empty())
            continue;
        const auto types = game.tableWith(like);
        auto data = types ? makeFlask(*types, *table) : Result<ByteBuffer>(std::unexpected(types.error()));
        if (!data)
            return fail(data.error().code, "{}: {}", name, data.error().message);
        out.files.emplace_back(name, std::move(*data));
    }
    out.files.emplace_back("loc/" + car.key + ".loc", writeLocTable(names));
    if (!pictures.empty()) {
        auto pack = writeUiPack(pictures);
        if (!pack)
            return std::unexpected(pack.error());
        out.files.emplace_back("ui/data/" + car.key + ".bpr", std::move(*pack));
    }
    out.files.emplace_back("models/vehicles/" + car.key + ".model", car.model);
    out.files.emplace_back("models/vehicles/wheels/" + car.key + ".model", car.rims);
    if (!car.showroom.samples.empty())
        out.files.emplace_back("audio/showroom.wav", audio::encodeWav(car.showroom));
    for (const auto& [name, data] : car.sounds)
        out.files.emplace_back("audio/" + name, data);
    out.files.append_range(car.own.files);
    AddOnCarFacts facts = car.facts;
    facts.name = car.name;
    facts.key = car.key;
    facts.hasOwnSounds = !car.own.used.empty();
    for (const auto& [path, text] : addOnTexts(facts)) {
        const ByteSpan bytes = asBytes(text);
        out.files.emplace_back(path, ByteBuffer(bytes.begin(), bytes.end()));
    }
    out.notes = car.facts.notes;
    return out;
}

} // namespace viewer::games::blur
