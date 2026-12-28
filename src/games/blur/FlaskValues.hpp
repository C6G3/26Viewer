#pragma once

#include "FlaskTable.hpp"

#include "viewer/core/Json.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace viewer::games::blur {

/// A record of a data table as values that can be read and changed, whatever its type is, and new tables made of such
/// records. Its fields are the members of an object, in the game's order:
///
///     {"mass": 1179, "class": "ClassA", "engine": {...}, "gearRatios": [2.62, ...], "dynamics": "-> 0x3dc98afc"}
///
/// Lists can have any length. "@type" names what an object is where the game has something more special than the field
/// asks for. Whole numbers of 64 bits are texts, because JSON has no room for them.
struct FlaskRecord {
    std::uint32_t id = 0;
    std::string type; ///< "AmaxVehicle"
    json::Value values;
};

/// The values of a record that `pack` itself defines.
[[nodiscard]] Result<json::Value> flaskValues(const FlaskPack& pack, const FlaskPack::Record& record);

/// How a reference to another record is written: "-> 0x3dc98afc".
[[nodiscard]] std::string flaskLink(std::uint32_t id);
/// The record a value refers to, or nothing.
[[nodiscard]] std::optional<std::uint32_t> flaskLinked(const json::Value& value);

/// All records that a value refers to, in it and below it, each once.
[[nodiscard]] std::vector<std::uint32_t> flaskLinks(const json::Value& value);

/// The value at "baseVehicle.paintJobs", or null.
[[nodiscard]] const json::Value& valueAt(const json::Value& values, std::string_view path) noexcept;
/// Changes the value there. What isn't there yet is added.
void setValueAt(json::Value& values, std::string_view path, json::Value value);

/// A data table with these records. `like` is one of the game's that knows their types.
[[nodiscard]] Result<ByteBuffer> makeFlask(ByteSpan like, std::span<const FlaskRecord> records);

/// Other names for what is in a table.
struct FlaskNames {
    std::map<std::uint32_t, std::uint32_t> records; ///< The new number of a record, by the old one. All others keep theirs.
    std::map<std::uint32_t, std::uint32_t> texts;   ///< The same for the game's texts (fields such as "LocString").
    /// Gives what a field says, as the new table shall have it.
    std::function<std::string(const std::string& field, const std::string& text)> change;
    std::set<std::uint32_t> only; ///< The new table defines only these records, by their old numbers. Empty: all.
};

/// The same table under these names. All that isn't a name stays as it was, also where several fields point at one thing,
/// which values can't say.
[[nodiscard]] Result<ByteBuffer> renamedFlask(ByteSpan table, const FlaskNames& names);

/// The number of a new record called `name`, which none of `taken` has. It is below 2^31, so that scripts see it as it is.
template <typename Set>
[[nodiscard]] std::uint32_t newRecordId(std::string_view name, const Set& taken);

namespace detail {
[[nodiscard]] std::uint32_t firstRecordId(std::string_view name) noexcept;
}

template <typename Set>
std::uint32_t newRecordId(std::string_view name, const Set& taken)
{
    std::uint32_t id = detail::firstRecordId(name);
    while (id == 0 || taken.contains(id))
        id = (id + 1) & 0x7FFFFFFF;
    return id;
}

} // namespace viewer::games::blur
