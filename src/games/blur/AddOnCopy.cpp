// A new add-on that starts as another one. Everything the game goes by gets another name or number: the car, its records and
// texts, its pictures, 3D models and sounds. So the game can have both, and one can be changed without the other.

#include "AddOns.hpp"

#include "CarModel.hpp"
#include "CarSound.hpp"
#include "GameFiles.hpp"
#include "ModelDecoder.hpp"
#include "NewCar.hpp"
#include "UiPack.hpp"

#include "viewer/core/FileTypes.hpp"

#include <algorithm>
#include <array>
#include <format>
#include <map>
#include <set>

namespace viewer::games::blur {

namespace {

constexpr std::uint16_t kDefinedElsewhere = 0xFFFF;

/// A path in an add-on: "models/vehicles/", "chiron", ".model".
struct Path {
    std::string folder, stem, extension;

    explicit Path(std::string_view path)
    {
        const std::size_t slash = path.rfind('/');
        folder = slash == std::string_view::npos ? "" : path.substr(0, slash + 1);
        const std::string_view name = path.substr(folder.size());
        const std::size_t dot = std::min(name.rfind('.'), name.size());
        stem = name.substr(0, dot);
        extension = name.substr(dot);
    }
    [[nodiscard]] bool isIn(std::string_view where, std::string_view ending) const { return toLower(folder) == where && toLower(extension) == ending; }
    /// Whether only the add-on itself uses it. All other files share their names with those of the game and of other add-ons.
    [[nodiscard]] bool isPrivate() const
    {
        const std::string where = toLower(folder);
        return where.empty() || (where == "audio/" && toLower(extension) != ".baf" && toLower(extension) != ".wbl")
               || std::ranges::any_of(std::array{"lua/", "animations/", "blurcef/", "blurtriggers/", "gamedata/"}, [&](const char* own) { return where.starts_with(own); });
    }
};

bool isPartOfWord(char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }

/// Where `word` stands on its own in a text, in any capitals.
std::size_t wordIn(std::string_view text, std::string_view word, std::size_t from = 0)
{
    const std::string smallText = toLower(text), small = toLower(word);
    if (small.empty())
        return std::string::npos;
    for (std::size_t at = smallText.find(small, from); at != std::string::npos; at = smallText.find(small, at + 1)) {
        const std::size_t end = at + small.size();
        if ((at == 0 || !isPartOfWord(text[at - 1])) && (end == text.size() || !isPartOfWord(text[end])))
            return at;
    }
    return std::string::npos;
}

std::string_view textOf(ByteSpan data) { return {reinterpret_cast<const char*>(data.data()), data.size()}; }

ByteBuffer bytesOf(std::string_view text)
{
    const ByteSpan bytes = asBytes(text);
    return {bytes.begin(), bytes.end()};
}

class Copy {
public:
    Copy(const GameFiles& game, AddOnFiles from, std::string name)
        : m_game(game), m_from(std::move(from)), m_name(std::move(name)), m_records(game.recordIds()), m_textIds(game.textIds())
    {
    }

    Result<AddOnFiles> run()
    {
        for (const auto step : {&Copy::readTables, &Copy::nameCar, &Copy::nameModels, &Copy::copyPictures, &Copy::copySounds, &Copy::copyTexts,
                                &Copy::copyRecords, &Copy::copyDisplays})
            if (auto done = (this->*step)(); !done)
                return std::unexpected(done.error());
        nameFiles();
        return std::move(m_from);
    }

private:
    struct Table {
        std::size_t file = 0;
        std::vector<FlaskRecord> records;
    };

    /// The file with this path, given in small letters.
    [[nodiscard]] ByteBuffer* file(const std::string& path)
    {
        const auto found = std::ranges::find_if(m_from.files, [&](const auto& one) { return toLower(one.first) == path; });
        return found != m_from.files.end() ? &found->second : nullptr;
    }

    /// "chiron look" -> "my_car look". What isn't called like the car gets its name in front.
    [[nodiscard]] std::string renamed(const std::string& name) const
    {
        const std::size_t at = wordIn(name, m_before);
        return at != std::string::npos ? std::string(name).replace(at, m_before.size(), m_key) : m_key + "_" + name;
    }

    Result<void> readTables()
    {
        std::size_t cars = 0;
        for (std::size_t i = 0; i < m_from.files.size(); ++i) {
            const auto& [path, data] = m_from.files[i];
            if (!Path(path).isIn("", ".bin"))
                continue;
            const auto pack = readFlask(data);
            if (!pack)
                return fail(pack.error().code, "{} is damaged: {}", path, pack.error().message);
            Table table{i, {}};
            for (const FlaskPack::Record& record : pack->records) {
                if (record.block == kDefinedElsewhere) {
                    m_mentioned.insert(record.id);
                    continue;
                }
                auto values = flaskValues(*pack, record);
                if (!values)
                    return fail(values.error().code, "{} is damaged: {}", path, values.error().message);
                table.records.push_back({record.id, pack->types[record.type].name, std::move(*values)});
                m_records.insert(record.id);
                cars += table.records.back().type == "AmaxVehicle";
            }
            m_tables.push_back(std::move(table));
        }
        if (cars == 0)
            return fail(ErrorCode::NotFound, "there is no car in it");
        if (cars > 1)
            return fail(ErrorCode::Unsupported, "there are {} cars in it, and a new add-on can only start as one", cars);
        for (Table& table : m_tables)
            for (FlaskRecord& record : table.records)
                if (record.type == "AmaxVehicle")
                    m_car = &record;
        for (const auto& [field, what] : {std::pair{"dynamics", "how it drives"}, std::pair{"wheelModel", "which wheels it has"}})
            if (const auto id = flaskLinked(m_car->values[field]); !id || !m_records.contains(*id))
                return fail(ErrorCode::NotFound, "it doesn't say {}", what);
        return {};
    }

    /// What it is called now, and what it will be.
    Result<void> nameCar()
    {
        m_before = toLower(m_car->values["Name"].asString());
        if (m_before.empty())
            return fail(ErrorCode::InvalidFormat, "its car has no name");
        m_key = keyFor(m_game, m_name);
        if (m_key.empty())
            return fail(ErrorCode::InvalidFormat, "a car needs a name with letters or digits in it");
        if (m_key == m_before)
            m_key += "_2";
        m_sounds = SoundNames(m_key);
        return {};
    }

    static Result<void> check(ByteSpan model, std::string_view what)
    {
        const auto mesh = ModelDecoder().decode(model);
        if (!mesh)
            return fail(mesh.error().code, "{} can't be read: {}", what, mesh.error().message);
        if (mesh->emptyBuffers)
            return fail(ErrorCode::InvalidFormat, "{} has empty buffers, which make the game stop", what);
        return {};
    }

    /// Its 3D models. A body that is the game's becomes its own.
    Result<void> nameModels()
    {
        const std::string path = std::format("models/vehicles/{}.model", m_before);
        const ByteBuffer* body = file(path);
        if (!body) {
            auto model = m_game.read(path);
            if (!model)
                return fail(ErrorCode::NotFound, "its 3D model, {}, is missing", path);
            body = &m_from.files.emplace_back(path, std::move(*model)).second;
        }
        if (auto good = check(*body, "its 3D model"); !good)
            return good;
        if (const auto opened = CarModel::open(*body); !opened)
            return fail(opened.error().code, "its 3D model can't be used: {}", opened.error().message);
        m_files.emplace(path, std::format("models/vehicles/{}.model", m_key));
        for (const Table& table : m_tables)
            for (const FlaskRecord& record : table.records) {
                if (record.type != "AmaxWheelModel")
                    continue;
                const std::string wheels = toLower(record.values["fileName"].asString());
                const std::string where = std::format("models/vehicles/wheels/{}.model", wheels);
                const ByteBuffer* own = file(where);
                if (!own) {
                    if (!m_game.has(where))
                        return fail(ErrorCode::NotFound, "the 3D model of its wheels, {}, is missing", where);
                    continue;
                }
                if (auto good = check(*own, "the 3D model of its wheels"); !good)
                    return good;
                m_files.emplace(where, std::format("models/vehicles/wheels/{}.model", renamed(wheels)));
                m_wheels.emplace(wheels, renamed(wheels));
            }
        return {};
    }

    /// The pictures for the menus: they go by their names, in all packs of the game together.
    Result<void> copyPictures()
    {
        for (auto& [path, data] : m_from.files) {
            if (!Path(path).isIn("ui/data/", ".bpr"))
                continue;
            const UiPackTextures format;
            const auto list = format.list(data);
            if (!list)
                return fail(list.error().code, "{} is damaged: {}", path, list.error().message);
            std::vector<UiPicture> pictures;
            for (std::size_t i = 0; i < list->size(); ++i) {
                const auto stored = format.surfaces(data, i);
                auto image = stored ? image::decodeLevel(*stored, 0, 0) : Result<Image>(std::unexpected(stored.error()));
                if (!image)
                    return fail(image.error().code, "{} is damaged: {}", path, image.error().message);
                const std::string& name = (*list)[i].name;
                m_pictures.emplace(toLower(name), renamed(name));
                pictures.push_back({renamed(name), std::move(*image), false}); // (they are stored the way the game wants them already)
            }
            auto pack = writeUiPack(pictures);
            if (!pack)
                return fail(pack.error().code, "{}: {}", path, pack.error().message);
            data = std::move(*pack);
        }
        return {};
    }

    Result<void> copySounds()
    {
        const auto isBank = [](const std::string& path) { return Path(path).isIn("audio/", ".baf"); };
        const auto isGraph = [](const std::string& path) { return Path(path).isIn("audio/dat/", ".dat"); };
        for (const auto& [path, data] : m_from.files)
            if (isBank(path) || isGraph(path))
                m_sounds.add(Path(path).stem, m_before);
        for (auto& [path, data] : m_from.files) {
            if (isBank(path))
                m_sounds.putIntoBank(data);
            else if (isGraph(path))
                m_sounds.putIntoGraph(data);
            else if (Path(path).isIn("audio/", ".wbl"))
                data = bytesOf(m_sounds.putIntoList(textOf(data)));
            if (isBank(path) || isGraph(path))
                m_files.emplace(toLower(path), Path(path).folder + m_sounds.of(Path(path).stem) + Path(path).extension);
        }
        return {};
    }

    [[nodiscard]] std::uint32_t newText(const std::string& what)
    {
        const std::uint32_t id = newRecordId(m_key + " " + what, m_textIds);
        m_textIds.insert(id);
        return id;
    }

    Result<void> copyTexts()
    {
        std::string upper = m_key;
        std::ranges::transform(upper, upper.begin(), [](char c) { return c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c; });
        // The name that players read. The game has a second one, for places with more room.
        std::set<std::uint32_t> names;
        for (const char* field : {"LocString", "locStringFull"})
            if (const json::Value& id = m_car->values[field]; id.isNumber() && id.asNumber() != 0)
                names.insert(static_cast<std::uint32_t>(id.asNumber()));

        std::vector<LocTable> tables;
        for (auto& [path, data] : m_from.files) {
            if (!Path(path).isIn("loc/", ".loc"))
                continue;
            auto table = readLocTable(data);
            if (!table)
                return fail(table.error().code, "{} is damaged: {}", path, table.error().message);
            for (const LocString& text : table->strings)
                m_textIds.insert(text.id);
            for (LocString& text : table->strings) {
                if (names.contains(text.id)) {
                    if (m_oldName.empty() && !text.texts.empty())
                        m_oldName = text.texts.front();
                    std::ranges::fill(text.texts, m_name);
                }
                if (!m_texts.contains(text.id))
                    m_texts.emplace(text.id, newText(std::format("text {:08x}", text.id)));
                text.id = m_texts.at(text.id);
                const std::size_t at = wordIn(text.key, m_before);
                text.key = at != std::string::npos ? text.key.replace(at, m_before.size(), upper) : text.key + "_" + upper;
            }
            data = writeLocTable(*table);
        }
        // One that is called like a car of the game.
        for (const std::uint32_t id : names)
            if (!m_texts.contains(id)) {
                const std::string what = std::format("NAME{}", m_texts.size() + 1);
                m_texts.emplace(id, newText(what));
                m_from.files.emplace_back(std::format("loc/{} {}.loc", m_before, toLower(what)),
                                          writeLocTable({{"en", "fr", "de", "it", "es"}, {{m_texts.at(id), "ADDON_" + what + "_" + upper, std::vector<std::string>(5, m_name)}}}));
            }
        return {};
    }

    Result<void> copyRecords()
    {
        FlaskNames names;
        names.texts = m_texts;
        for (const Table& table : m_tables)
            for (const FlaskRecord& record : table.records) {
                const std::uint32_t id = newRecordId(&record == m_car ? m_key : std::format("{} {:08x}", m_key, record.id), m_records);
                m_records.insert(id);
                names.records.emplace(record.id, id);
            }
        names.change = [this](const std::string& field, const std::string& text) -> std::string {
            if (field == "filename")
                return m_sounds.ofFile(text);
            if (const auto wheels = m_wheels.find(toLower(text)); field == "fileName" && wheels != m_wheels.end())
                return wheels->second;
            if (const auto picture = m_pictures.find(toLower(text)); field.starts_with("Ui") && picture != m_pictures.end())
                return picture->second;
            return (field == "Name" || field == "name") && wordIn(text, m_before) != std::string::npos ? renamed(text) : text;
        };
        for (const Table& table : m_tables) {
            auto& [path, data] = m_from.files[table.file];
            auto made = renamedFlask(data, names);
            if (!made)
                return fail(made.error().code, "{} can't be written again: {}", path, made.error().message);
            data = std::move(*made);
        }
        std::erase_if(m_mentioned, [&](std::uint32_t id) { return names.records.contains(id) || m_game.find(id); });
        if (!m_mentioned.empty())
            m_from.notes.push_back(std::format("It uses {} that are not in this add-on and not in the game, for example 0x{:08x}",
                                               m_mentioned.size() == 1 ? "a record" : std::format("{} records", m_mentioned.size()), *m_mentioned.begin()));
        return {};
    }

    /// The pictures on its 3D models that BlurCef and BlurAddOns make live: displays and mirrors. They know them by their names alone,
    /// whichever car they are on.
    Result<void> copyDisplays()
    {
        std::map<std::string, std::string> names;
        for (const char* path : {"blurcef.ini", "bluraddons.ini"})
            if (ByteBuffer* settings = file(path))
                *settings = bytesOf(withTexturesNamed(textOf(*settings), names));
        if (names.empty())
            return {};
        for (const auto& [path, now] : m_files) {
            ByteBuffer* data = path.ends_with(".model") ? file(path) : nullptr;
            if (!data)
                continue;
            auto model = withPicturesNamed(*data, names);
            if (!model)
                return fail(model.error().code, "{}: {}", path, model.error().message);
            *data = std::move(*model);
        }
        return {};
    }

    /// Such a file with another name behind every "Texture=". They are put into `names`: what it was, in small letters -> what it is now.
    [[nodiscard]] std::string withTexturesNamed(std::string_view settings, std::map<std::string, std::string>& names) const
    {
        std::string out;
        for (std::string_view rest = settings; !rest.empty();) {
            const std::size_t end = std::min(rest.find('\n'), rest.size() - 1) + 1;
            std::string line(rest.substr(0, end));
            rest.remove_prefix(end);
            const std::size_t start = line.find_first_not_of(" \t"), equals = line.find('=');
            if (start != std::string::npos && equals != std::string::npos && toLower(line.substr(start)).starts_with("texture")
                && line.find_last_not_of(" \t", equals - 1) == start + 6) {
                const std::size_t first = line.find_first_not_of(" \t", equals + 1), last = line.find_last_not_of(" \t\r\n");
                if (first != std::string::npos && first <= last) {
                    const std::string name = line.substr(first, last + 1 - first);
                    line.replace(first, name.size(), renamed(name));
                    names.emplace(toLower(name), renamed(name));
                }
            }
            out += line;
        }
        return out;
    }

    /// Each file under its new name, and the texts that explain them.
    void nameFiles()
    {
        std::vector<std::pair<std::string, std::string>> changes; // of names without a folder
        for (auto& [path, data] : m_from.files) {
            const Path had(path);
            const bool isNamedByUser = (had.folder.empty() && toLower(had.extension) == ".bin") || had.isIn("loc/", ".loc") || had.isIn("ui/data/", ".bpr")
                                       || had.isIn("audio/", ".wbl");
            if (const auto now = m_files.find(toLower(path)); now != m_files.end())
                path = now->second;
            else if (isNamedByUser)
                path = had.folder + renamed(had.stem) + had.extension;
            else if (!had.isPrivate())
                m_from.notes.push_back(std::format("The two add-ons contain {}. The game uses only one of these files", path));
            const Path now(path);
            if (now.stem != had.stem)
                changes.emplace_back(had.stem + had.extension, now.stem + now.extension);
        }
        // The longest first: "chiron look.bin" has "look.bin" in it.
        std::ranges::sort(changes, std::greater(), [](const auto& change) { return change.first.size(); });
        for (auto& [path, data] : m_from.files) {
            if (toLower(Path(path).stem + Path(path).extension) == "readme.txt")
                data = bytesOf(withNames(std::string(textOf(data)), changes));
            else if (Path(path).folder.empty() && toLower(Path(path).extension) == ".ini")
                data = bytesOf(asSettingsOfCopy(textOf(data), toLower(path) == "bluraddons.ini"));
        }
    }

    /// The name that other add-ons know this one by belongs to the original: with it in both, one of them would get another name. And the
    /// examples in the lines with a ; are for the files as they are called now.
    [[nodiscard]] std::string asSettingsOfCopy(std::string_view settings, bool hasId) const
    {
        std::string out;
        bool isAtTop = true;
        for (std::string_view rest = settings; !rest.empty();) {
            const std::size_t end = std::min(rest.find('\n'), rest.size() - 1) + 1;
            std::string line(rest.substr(0, end));
            rest.remove_prefix(end);
            const std::size_t start = line.find_first_not_of(" \t"), equals = line.find('=');
            const char first = start != std::string::npos ? line[start] : '\n';
            isAtTop = isAtTop && first != '[';
            if (hasId && isAtTop && first != ';' && equals != std::string::npos && toLower(line.substr(start, line.find_last_not_of(" \t", equals - 1) + 1 - start)) == "id")
                line.replace(equals + 1, line.find_last_not_of("\r\n") - equals, "");
            else if (first == ';')
                for (std::size_t at = 0; (at = line.find(m_before + "_", at)) != std::string::npos; at += m_key.size() + 1)
                    line.replace(at, m_before.size(), m_key);
            out += line;
        }
        return out;
    }

    [[nodiscard]] std::string withNames(std::string text, const std::vector<std::pair<std::string, std::string>>& changes) const
    {
        for (const auto& [before, now] : changes)
            for (std::size_t at = 0; (at = wordIn(text, before, at)) != std::string::npos; at += now.size()) {
                text.replace(at, before.size(), now);
                // What stands in the next column stays there.
                const std::size_t gap = at + now.size(), end = std::min(text.find_first_not_of(' ', gap), text.size());
                if (end - gap < 2)
                    continue;
                const auto room = static_cast<std::ptrdiff_t>(end - gap) + static_cast<std::ptrdiff_t>(before.size()) - static_cast<std::ptrdiff_t>(now.size());
                text.replace(gap, end - gap, std::string(static_cast<std::size_t>(std::max<std::ptrdiff_t>(room, 2)), ' '));
            }
        for (std::size_t at = 0; (at = wordIn(text, m_oldName, at)) != std::string::npos; at += m_name.size())
            text.replace(at, m_oldName.size(), m_name);
        return text;
    }

    const GameFiles& m_game;
    AddOnFiles m_from;
    std::string m_name;               ///< What players read.
    std::set<std::uint32_t> m_records, m_textIds; ///< Those that are taken.
    std::set<std::uint32_t> m_mentioned;          ///< Records that it uses and that are in other tables.
    std::vector<Table> m_tables;
    FlaskRecord* m_car = nullptr;
    std::string m_before, m_key;      ///< What its files are called by: before, in small letters, and now.
    std::string m_oldName;
    SoundNames m_sounds{""};
    std::map<std::string, std::string> m_files;    ///< By path in small letters: the new one, where that isn't renamed().
    std::map<std::string, std::string> m_pictures; ///< The same for the names of pictures in the menus,
    std::map<std::string, std::string> m_wheels;   ///< and of its wheels.
    std::map<std::uint32_t, std::uint32_t> m_texts;
};

} // namespace

Result<AddOnFiles> renamedAddOn(const GameFiles& game, AddOnFiles from, const std::string& name)
{
    return Copy(game, std::move(from), name).run();
}

} // namespace viewer::games::blur
