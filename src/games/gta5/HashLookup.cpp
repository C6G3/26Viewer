#include "HashLookup.hpp"

#include "Drawable.hpp"
#include "Names.hpp"

#include "viewer/core/TextEdit.hpp"

#include <algorithm>
#include <cctype>
#include <format>
#include <optional>

namespace viewer::games::gta5 {

namespace {

/// "0x5F726638", "5F726638", "1601332792" or "-123": the number meant, if it is one.
std::optional<std::uint32_t> numberIn(std::string_view query)
{
    if (query.starts_with("hash_"))
        query.remove_prefix(5);
    if (const auto value = parseInteger(query); value && *value >= -0x80000000LL && *value <= 0xFFFFFFFFLL)
        return static_cast<std::uint32_t>(*value);
    const bool hex = query.size() == 8 && std::ranges::all_of(query, [](char c) { return std::isxdigit(static_cast<unsigned char>(c)) != 0; });
    if (hex)
        if (const auto value = parseUnsigned("0x" + std::string(query)))
            return static_cast<std::uint32_t>(*value);
    return std::nullopt;
}

} // namespace

std::vector<HashMatch> HashLookup::lookup(std::string_view query, const HashToolContext&) const
{
    while (!query.empty() && query.front() == ' ')
        query.remove_prefix(1);
    while (!query.empty() && query.back() == ' ')
        query.remove_suffix(1);
    std::vector<HashMatch> out;
    if (query.empty())
        return out;
    if (const auto number = numberIn(query)) {
        const std::string known = names::find(*number);
        if (!known.empty())
            out.push_back({"Name", known, std::format("0x{:08X}", *number)});
        else
            out.push_back({"Name", "(not known)", std::format("0x{0:08X} = {0} = {1}", *number, static_cast<std::int32_t>(*number))});
    }
    const std::uint32_t hash = joaat(query);
    out.push_back({"Hash", std::format("0x{:08X}", hash), std::format("{} · signed {}", hash, static_cast<std::int32_t>(hash))});
    if (const std::uint32_t exact = joaatExact(query); exact != hash)
        out.push_back({"Hash as a data field", std::format("0x{:08X}", exact), "with its capitals, as fields of game data are hashed"});
    out.push_back({"Bone tag", std::format("{}", boneTag(query)), "the number of a bone with this name"});
    return out;
}

} // namespace viewer::games::gta5
