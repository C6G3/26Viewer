#pragma once

#include "viewer/core/Game.hpp"

#include <span>
#include <string_view>

namespace viewer::games::gta5 {

[[nodiscard]] std::span<const GameGuide> guides() noexcept;
[[nodiscard]] std::string_view quickFolders() noexcept;

} // namespace viewer::games::gta5
