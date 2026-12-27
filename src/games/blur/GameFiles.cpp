#include "GameFiles.hpp"

#include "viewer/core/FileTypes.hpp"

#include <algorithm>
#include <charconv>

namespace viewer::games::blur {

namespace {

constexpr std::uint16_t kDefinedElsewhere = 0xFFFF;

std::string inSmall(std::string_view path)
{
    return toLower(normalizeArchivePath(path));
}

} // namespace

Result<GameFiles> GameFiles::open(const std::filesystem::path& install)
{
    GameFiles game;
    for (const char* name : {"root.pak", "gamedata.pak", "boot.pak"}) {
        const std::filesystem::path file = install / "cache" / name;
        std::error_code ignored;
        if (!std::filesystem::exists(file, ignored) && std::string_view(name) == "boot.pak")
            continue; // (it only has some pictures)
        auto archive = PakArchive::open(file);
        if (!archive)
            return fail(archive.error().code, "the game's own files can't be read: {}", archive.error().message);
        for (std::size_t i = 0; i < (*archive)->entries().size(); ++i)
            game.m_files.try_emplace(inSmall((*archive)->entries()[i].path), Place{game.m_archives.size(), i});
        game.m_archives.push_back(std::move(*archive));
    }

    std::vector<DecompileContext::File> texts;
    std::vector<std::string> paths;
    for (const auto& [path, place] : game.m_files)
        paths.push_back(path);
    std::ranges::sort(paths);
    for (const std::string& path : paths) {
        if (path.starts_with("gamedata/xt/loc/") && path.ends_with(".loc")) {
            if (auto data = game.read(path))
                texts.push_back({path.substr(path.rfind('/') + 1), std::move(*data), path});
            continue;
        }
        if (!path.starts_with("gamedata/xt/") || !(path.ends_with(".bin") || path.ends_with(".xt")))
            continue;
        auto data = game.read(path);
        if (!data)
            return std::unexpected(data.error());
        auto table = std::make_unique<Table>(Table{path, std::move(*data), {}});
        auto pack = readFlask(table->data);
        if (!pack)
            continue; // (another kind of file)
        table->pack = std::move(*pack);
        for (std::size_t i = 0; i < table->pack.records.size(); ++i) {
            const FlaskPack::Record& record = table->pack.records[i];
            game.m_ids.insert(record.id);
            if (record.block == kDefinedElsewhere)
                continue;
            auto name = flaskText(table->pack, record, "Name");
            if (!name)
                name = flaskText(table->pack, record, "name");
            game.m_records.try_emplace(record.id, Record{record.id, table->pack.types[record.type].name, name.value_or(""), game.m_tables.size(), i});
        }
        game.m_tables.push_back(std::move(table));
    }
    for (const DecompileContext::File& file : texts)
        if (const auto table = readLocTable(file.data))
            for (const LocString& entry : table->strings)
                game.m_textIds.insert(entry.id);
    game.m_english = englishTexts(texts);
    if (game.ofType("AmaxVehicle").empty())
        return fail(ErrorCode::NotFound, "the game's list of cars isn't there");
    return game;
}

Result<ByteBuffer> GameFiles::read(std::string_view path) const
{
    const auto found = m_files.find(inSmall(path));
    if (found == m_files.end())
        return fail(ErrorCode::NotFound, "the game has no {}", path);
    return m_archives[found->second.archive]->read(found->second.entry);
}

bool GameFiles::has(std::string_view path) const { return m_files.contains(inSmall(path)); }

std::vector<std::string> GameFiles::ending(std::string_view end) const
{
    std::vector<std::string> out;
    for (const auto& [path, place] : m_files)
        if (path.ends_with(end))
            out.push_back(path);
    std::ranges::sort(out);
    return out;
}

std::vector<const GameFiles::Record*> GameFiles::ofType(std::string_view type) const
{
    std::vector<const Record*> out;
    for (const auto& [id, record] : m_records)
        if (record.type == type)
            out.push_back(&record);
    std::ranges::stable_sort(out, {}, [](const Record* record) { return toLower(record->name); });
    return out;
}

const GameFiles::Record* GameFiles::find(std::uint32_t id) const
{
    const auto found = m_records.find(id);
    return found != m_records.end() ? &found->second : nullptr;
}

const GameFiles::Record* GameFiles::find(std::string_view type, std::string_view name) const
{
    if (name.starts_with("0x")) {
        std::uint32_t id = 0;
        std::from_chars(name.data() + 2, name.data() + name.size(), id, 16);
        const Record* record = find(id);
        return record && record->type == type ? record : nullptr;
    }
    const std::string wanted = toLower(name);
    for (const auto& [id, record] : m_records)
        if (record.type == type && toLower(record.name) == wanted)
            return &record;
    return nullptr;
}

Result<json::Value> GameFiles::values(const Record& record) const
{
    const FlaskPack& pack = m_tables[record.table]->pack;
    return flaskValues(pack, pack.records[record.index]);
}

const GameFiles::Record* GameFiles::linked(const json::Value& value) const
{
    const auto id = flaskLinked(value);
    return id ? find(*id) : nullptr;
}

Result<ByteSpan> GameFiles::tableWith(std::string_view type) const
{
    for (const auto& [id, record] : m_records)
        if (record.type == type)
            return ByteSpan(m_tables[record.table]->data);
    return fail(ErrorCode::NotFound, "the game has no {}", type);
}

DecompileContext GameFiles::context() const
{
    DecompileContext context;
    context.findFiles = [this](std::string_view name) {
        const std::string wanted = toLower(name);
        std::vector<DecompileContext::File> out;
        for (const auto& [path, place] : m_files)
            if (path.substr(path.rfind('/') + 1) == wanted)
                if (auto data = m_archives[place.archive]->read(place.entry))
                    out.push_back({std::string(name), std::move(*data), path});
        return out;
    };
    context.findFile = [find = context.findFiles](std::string_view name) -> std::optional<DecompileContext::File> {
        auto files = find(name);
        return files.empty() ? std::nullopt : std::optional(std::move(files.back()));
    };
    return context;
}

std::string GameFiles::text(std::uint32_t id) const
{
    const auto found = m_english.find(id);
    return found != m_english.end() ? found->second : "";
}

} // namespace viewer::games::blur
