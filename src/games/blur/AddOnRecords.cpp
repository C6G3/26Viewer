#include "AddOnRecords.hpp"

#include <algorithm>

namespace viewer::games::blur {

AddOnRecords::AddOnRecords(const GameFiles& game, const AddOnFiles& files) : m_game(game)
{
    for (const auto& [path, data] : files.files) {
        const auto pack = isAddOnTable(path) ? readFlask(data) : Result<FlaskPack>(fail(ErrorCode::NotFound, ""));
        if (!pack)
            continue;
        for (const FlaskPack::Record& record : pack->records)
            if (record.block != 0xFFFF)
                if (auto values = flaskValues(*pack, record))
                    m_own.push_back({record.id, pack->types[record.type].name, std::move(*values)});
    }
}

Result<json::Value> AddOnRecords::car() const
{
    const auto count = std::ranges::count(m_own, "AmaxVehicle", &FlaskRecord::type);
    if (count == 0)
        return fail(ErrorCode::NotFound, "there is no car in it");
    if (count > 1)
        return fail(ErrorCode::Unsupported, "there are {} cars in it, and this works with a single one", count);
    return std::ranges::find(m_own, "AmaxVehicle", &FlaskRecord::type)->values;
}

json::Value AddOnRecords::values(std::uint32_t id) const
{
    if (const auto own = std::ranges::find(m_own, id, &FlaskRecord::id); own != m_own.end())
        return own->values;
    const GameFiles::Record* record = m_game.find(id);
    auto values = record ? m_game.values(*record) : Result<json::Value>(json::Value());
    return values ? std::move(*values) : json::Value();
}

json::Value AddOnRecords::behind(const json::Value& link) const
{
    const auto id = flaskLinked(link);
    return id ? values(*id) : json::Value();
}

} // namespace viewer::games::blur
