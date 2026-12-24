#pragma once

#include <cstdint>
#include <string_view>

namespace viewer::games::rage {

/// The engine's 32-bit name hash ("joaat": Jenkins one-at-a-time), of the lower-case name as it mostly takes it.
[[nodiscard]] std::uint32_t joaat(std::string_view name) noexcept;
/// The same hash of the name as it is written.
[[nodiscard]] std::uint32_t joaatExact(std::string_view name) noexcept;

} // namespace viewer::games::rage
