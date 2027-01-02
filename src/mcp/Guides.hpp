#pragma once

#include "viewer/core/Error.hpp"
#include "viewer/core/Game.hpp"

#include <span>
#include <string>
#include <string_view>

namespace viewer::mcp {

/// The guides of a game with what is in each.
[[nodiscard]] std::string guideList(const GameInfo& game, std::span<const GameGuide> guides);
/// One of them, by its name ("sounds", "blur/sounds").
[[nodiscard]] Result<std::string> guideText(std::span<const GameGuide> guides, std::string_view name);
/// Where the guides speak of something: the paragraphs, and the rows of their tables, that hold all of the words.
[[nodiscard]] Result<std::string> searchGuides(std::span<const GameGuide> guides, std::string_view words);

} // namespace viewer::mcp
