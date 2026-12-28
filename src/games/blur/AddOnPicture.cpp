// The picture of an add-on's car in the menus, taken again. It is drawn like the one that a new add-on gets, but of the car as the
// add-on has it: its own 3D models on its own wheels, where they are parts of the game's too.

#include "AddOns.hpp"

#include "CarPicture.hpp"
#include "CustomCar.hpp"
#include "GameFiles.hpp"
#include "NewCar.hpp"
#include "UiPack.hpp"

#include "viewer/core/FileTypes.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <utility>

namespace viewer::games::blur {

namespace {

namespace fs = std::filesystem;

constexpr std::uint32_t kUnknownPaint = 0xB8BCC4;

/// The menus take a car's picture with its colours stored by how solid they are.
void multiply(Image& image)
{
    for (std::size_t i = 0; i + 3 < image.rgba.size(); i += 4)
        for (std::size_t c = 0; c < 3; ++c)
            image.rgba[i + c] = static_cast<std::uint8_t>((image.rgba[i + c] * image.rgba[i + 3] + 127) / 255);
}

void divide(Image& image)
{
    for (std::size_t i = 0; i + 3 < image.rgba.size(); i += 4)
        for (std::size_t c = 0; c < 3 && image.rgba[i + 3]; ++c)
            image.rgba[i + c] = static_cast<std::uint8_t>(std::min(255, (image.rgba[i + c] * 255 + image.rgba[i + 3] / 2) / image.rgba[i + 3]));
}

std::string_view nameIn(std::string_view path) { return path.substr(path.rfind('/') + 1); }

/// The game with an add-on in it. What the add-on has comes first, and its tables count as the game's, whatever they are called.
DecompileContext contextOf(const GameFiles& game, const AddOnFiles& addOn)
{
    DecompileContext context = game.context();
    context.findFiles = [&addOn, ofGame = context.findFiles](std::string_view name) {
        const std::string wanted = toLower(name);
        const bool isTable = wanted == "amax.bin" || wanted == "racingphysics.bin";
        std::vector<DecompileContext::File> out;
        for (const auto& [path, data] : addOn.files)
            if (isTable ? isAddOnTable(path) : toLower(nameIn(path)) == wanted)
                out.push_back({std::string(name), data, path});
        out.append_range(ofGame(name));
        return out;
    };
    return context;
}

class Portrait final : public AddOnPortrait {
public:
    static Result<std::unique_ptr<AddOnPortrait>> open(const fs::path& install, const fs::path& place)
    {
        auto files = readAddOn(place);
        if (!files)
            return std::unexpected(files.error());
        const auto game = GameFiles::open(install);
        if (!game)
            return std::unexpected(game.error());
        auto made = std::make_unique<Portrait>();
        made->m_install = install;
        made->m_place = place;
        if (auto done = made->read(*game, *files); !done)
            return std::unexpected(done.error());
        return made;
    }

    const Image& now() const noexcept override { return m_now; }
    AddOnPaint ownPaint() const noexcept override { return m_paint; }
    Image take(const PortraitStyle& style) const override { return pictureOfCar(m_car, style.paint ? style.paint : m_paint, style.around.get()); }

    Result<fs::path> save(const Image& picture) override
    {
        if (picture.width == 0 || picture.height == 0)
            return fail(ErrorCode::InvalidFormat, "there is no picture");
        AddOnFiles changed;
        auto pack = m_index ? replaced(picture) : added(picture);
        if (!pack)
            return std::unexpected(pack.error());
        changed.files.emplace_back(m_packPath, *pack);
        if (!m_index) // the car has to say that this is its picture
            for (const auto& [path, table] : m_tables)
                changed.files.emplace_back(path, table);
        auto kept = changeAddOnFiles(m_install, m_place, changed);
        if (!kept)
            return kept;
        m_pack = std::move(*pack);
        if (!m_index)
            m_index = m_added;
        m_now = image::fitted(picture, kCarPictureSize, kCarPictureSize);
        return kept;
    }

private:
    Result<void> read(const GameFiles& game, const AddOnFiles& files)
    {
        // The car, and where its records are: in the add-on, or in the game.
        std::vector<FlaskRecord> records;
        std::vector<const FlaskRecord*> cars;
        for (const auto& [path, data] : files.files) {
            const auto pack = isAddOnTable(path) ? readFlask(data) : Result<FlaskPack>(fail(ErrorCode::NotFound, ""));
            if (!pack)
                continue;
            for (const FlaskPack::Record& record : pack->records)
                if (record.block != 0xFFFF)
                    if (auto values = flaskValues(*pack, record))
                        records.push_back({record.id, pack->types[record.type].name, std::move(*values)});
        }
        for (const FlaskRecord& record : records)
            if (record.type == "AmaxVehicle")
                cars.push_back(&record);
        if (cars.size() != 1)
            return cars.empty() ? fail(ErrorCode::NotFound, "there is no car in it")
                                : fail(ErrorCode::Unsupported, "there are {} cars in it, and only the picture of a single one can be taken", cars.size());
        const json::Value& car = cars.front()->values;
        const std::string name = car["Name"].asString();
        const auto behind = [&](const json::Value& link) -> json::Value {
            const auto id = flaskLinked(link);
            if (const auto own = std::ranges::find(records, id.value_or(0), &FlaskRecord::id); id && own != records.end())
                return own->values;
            const GameFiles::Record* record = game.linked(link);
            auto values = record ? game.values(*record) : Result<json::Value>(json::Value());
            return values ? std::move(*values) : json::Value();
        };

        auto mesh = gameCarOnWheels(name, kUnknownPaint, contextOf(game, files));
        if (!mesh)
            return fail(mesh.error().code, "its 3D model can't be shown: {}", mesh.error().message);
        m_car = std::move(*mesh);
        if (const auto& paints = valueAt(car, "baseVehicle.paintJobs").asArray(); !paints.empty() && isPaintable(m_car)) {
            const json::Value paint = behind(paints.front());
            if (const auto& colours = paint["colours"].asArray(); !colours.empty()) {
                const auto part = [&](const char* channel) {
                    return static_cast<std::uint32_t>(std::lround(255 * image::toScreen(std::clamp(static_cast<float>(colours.front()[channel].asNumber()), 0.0f, 1.0f))));
                };
                m_paint = part("r") << 16 | part("g") << 8 | part("b");
            }
        }

        // Its picture: the game goes by the name, in all packs of pictures together.
        m_picture = car["UiIconName"].asString();
        for (const auto& [path, data] : files.files) {
            if (!toLower(path).starts_with("ui/data/") || !toLower(path).ends_with(".bpr"))
                continue;
            const auto list = UiPackTextures().list(data);
            for (std::size_t i = 0; list && i < list->size(); ++i)
                if (toLower((*list)[i].name) == toLower(m_picture)) {
                    m_packPath = path;
                    m_pack = data;
                    m_index = i;
                }
        }
        if (m_index) {
            const auto stored = UiPackTextures().surfaces(m_pack, *m_index);
            auto image = stored ? image::decodeLevel(*stored, 0, 0) : Result<Image>(std::unexpected(stored.error()));
            if (!image)
                return fail(image.error().code, "{} is damaged: {}", m_packPath, image.error().message);
            m_now = std::move(*image);
        } else {
            m_now = menuPicture(game, m_picture);
            if (auto done = makeRoom(files, name); !done)
                return done;
        }
        divide(m_now);
        return {};
    }

    /// It has the picture of a car of the game: a new one needs a place, and the car a name for it.
    Result<void> makeRoom(const AddOnFiles& files, const std::string& name)
    {
        m_picture = name;
        m_packPath = std::format("ui/data/{}.bpr", name);
        for (const auto& [path, data] : files.files)
            if (toLower(path) == toLower(m_packPath)) {
                m_packPath = path;
                m_pack = data;
            }
        FlaskNames names;
        names.change = [&](const std::string& field, const std::string& text) { return field == "UiIconName" ? name : text; };
        for (const auto& [path, data] : files.files) {
            const auto pack = isAddOnTable(path) ? readFlask(data) : Result<FlaskPack>(fail(ErrorCode::NotFound, ""));
            if (!pack || std::ranges::none_of(pack->records, [&](const FlaskPack::Record& r) { return r.block != 0xFFFF && pack->types[r.type].name == "AmaxVehicle"; }))
                continue;
            auto table = renamedFlask(data, names);
            if (!table)
                return fail(table.error().code, "{} can't be changed: {}", path, table.error().message);
            m_tables.emplace_back(path, std::move(*table));
        }
        return {};
    }

    /// The pack with another picture in the place of the car's, stored as that is.
    [[nodiscard]] Result<ByteBuffer> replaced(const Image& picture) const
    {
        const auto stored = UiPackTextures().surfaces(m_pack, *m_index);
        if (!stored)
            return std::unexpected(stored.error());
        Image image = image::fitted(picture, stored->width, stored->height);
        multiply(image);
        const auto surfaces = image::encodeSurfaces(image, stored->format, stored->mipCount);
        return surfaces ? UiPackTextures().replace(m_pack, *m_index, *surfaces) : std::unexpected(surfaces.error());
    }

    /// The pack with the picture as a new one.
    [[nodiscard]] Result<ByteBuffer> added(const Image& picture)
    {
        std::vector<UiPicture> pictures;
        const auto list = m_pack.empty() ? Result<std::vector<DictionaryTexture>>() : UiPackTextures().list(m_pack);
        if (!list)
            return std::unexpected(list.error());
        for (std::size_t i = 0; i < list->size(); ++i) {
            const auto stored = UiPackTextures().surfaces(m_pack, i);
            auto image = stored ? image::decodeLevel(*stored, 0, 0) : Result<Image>(std::unexpected(stored.error()));
            if (!image)
                return std::unexpected(image.error());
            pictures.push_back({(*list)[i].name, std::move(*image), false});
        }
        m_added = pictures.size();
        pictures.push_back({m_picture, image::fitted(picture, kCarPictureSize, kCarPictureSize), true});
        return writeUiPack(pictures);
    }

    fs::path m_install, m_place;
    Mesh m_car;
    AddOnPaint m_paint;
    Image m_now;
    std::string m_picture, m_packPath;
    ByteBuffer m_pack;                                         ///< The file that the picture is in.
    std::optional<std::size_t> m_index;                        ///< Which one in there. Nothing: it has none of its own yet.
    std::size_t m_added = 0;                                   ///< The same for a new one.
    std::vector<std::pair<std::string, ByteBuffer>> m_tables; ///< For a new one: the tables that name it.
};

} // namespace

Result<std::unique_ptr<AddOnPortrait>> BlurAddOnTools::portrait(const fs::path& install, const fs::path& place) const
{
    return guarded([&] { return Portrait::open(install, place); });
}

} // namespace viewer::games::blur
