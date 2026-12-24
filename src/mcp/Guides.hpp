#pragma once

#include "viewer/core/Error.hpp"

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace viewer::mcp {

/// One of the instructions for AI assistants: a Markdown file under the
/// "agents" folder ("agents/blur/parts.md"), headed by its name and a line that
/// says when to read it, like an Agent Skill (https://agentskills.io).
struct Guide {
    std::string name;        ///< Its path without the extension: "blur/parts".
    std::string description; ///< From its heading.
    std::filesystem::path file;
};

/// Every guide under `folder`, sorted by name. Under "tools" only the files with a
/// description in their heading are guides ("tools/sollumz/start").
[[nodiscard]] std::vector<Guide> guidesIn(const std::filesystem::path& folder);

/// The introduction (README.md) and the list of guides with their descriptions.
[[nodiscard]] Result<std::string> guideList(const std::filesystem::path& folder);

/// A guide's text, by its name or the end of it ("blur/parts", "parts").
/// "{agents}" in it becomes the folder's real path.
[[nodiscard]] Result<std::string> guideText(const std::filesystem::path& folder, std::string_view name);

/// Where the guides and tables speak of something: the paragraphs and rows that hold all of the words, those of
/// `game` ("gta5") first. With `within`, only guides and tables whose names begin like that.
[[nodiscard]] Result<std::string> searchGuides(const std::filesystem::path& folder, std::string_view words,
                                               std::string_view game, std::string_view within = {});

} // namespace viewer::mcp
