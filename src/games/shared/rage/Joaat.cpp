#include "rage/Joaat.hpp"

namespace viewer::games::rage {

namespace {

template <typename Change>
std::uint32_t hashWith(std::string_view name, Change change) noexcept
{
    std::uint32_t value = 0;
    for (const char c : name) {
        value += static_cast<std::uint8_t>(change(c));
        value += value << 10;
        value ^= value >> 6;
    }
    value += value << 3;
    value ^= value >> 11;
    value += value << 15;
    return value;
}

} // namespace

std::uint32_t joaat(std::string_view name) noexcept
{
    return hashWith(name, [](char c) { return static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c); });
}

std::uint32_t joaatExact(std::string_view name) noexcept
{
    return hashWith(name, [](char c) { return c; });
}

} // namespace viewer::games::rage
