#include "Names.hpp"

#include "Embedded.hpp"

#include <algorithm>
#include <charconv>
#include <format>
#include <mutex>
#include <shared_mutex>
#include <unordered_map>
#include <utility>

namespace viewer::games::gta5 {

namespace {

/// The built-in names, sorted by hash.
const std::vector<std::pair<std::uint32_t, std::string_view>>& builtin()
{
    static const auto kNames = [] {
        std::vector<std::pair<std::uint32_t, std::string_view>> out;
        std::string_view text = embedded::names();
        while (!text.empty()) {
            const std::size_t end = std::min(text.find('\n'), text.size());
            const std::string_view name = text.substr(0, end);
            text.remove_prefix(std::min(end + 1, text.size()));
            if (name.empty() || name.front() == '#')
                continue;
            out.emplace_back(joaatExact(name), name);
            if (const std::uint32_t lower = joaat(name); lower != out.back().first)
                out.emplace_back(lower, name);
        }
        std::ranges::stable_sort(out, {}, &std::pair<std::uint32_t, std::string_view>::first);
        return out;
    }();
    return kNames;
}

struct Learned {
    std::shared_mutex mutex;
    std::unordered_map<std::uint32_t, std::string> names;
};
Learned& learned()
{
    static Learned instance;
    return instance;
}

} // namespace

namespace names {

std::string find(std::uint32_t hash)
{
    const auto& known = builtin();
    const auto it = std::ranges::lower_bound(known, hash, {}, &std::pair<std::uint32_t, std::string_view>::first);
    if (it != known.end() && it->first == hash)
        return std::string(it->second);
    const std::shared_lock lock(learned().mutex);
    const auto other = learned().names.find(hash);
    return other != learned().names.end() ? other->second : std::string{};
}

std::string label(std::uint32_t hash)
{
    if (hash == 0)
        return {};
    std::string name = find(hash);
    return name.empty() ? std::format("hash_{:08X}", hash) : name;
}

std::uint32_t parse(std::string_view label) noexcept
{
    constexpr std::string_view kPrefix = "hash_";
    if (label.empty())
        return 0;
    if (label.starts_with(kPrefix) && label.size() == kPrefix.size() + 8) {
        std::uint32_t value = 0;
        const auto [end, error] = std::from_chars(label.data() + kPrefix.size(), label.data() + label.size(), value, 16);
        if (error == std::errc{} && end == label.data() + label.size())
            return value;
    }
    return joaat(label);
}

void learn(const std::vector<std::string>& found)
{
    const std::unique_lock lock(learned().mutex);
    for (const std::string& name : found)
        learned().names.try_emplace(joaat(name), name);
}

} // namespace names

} // namespace viewer::games::gta5
