#pragma once

#include "viewer/core/Error.hpp"

#include <cstddef>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace viewer::mcp {

/// One change to a text: `from` becomes `to`.
struct TextEdit {
    std::string from;
    std::string to;
};

/// Lines of a text, counted from 1, both included.
struct LineRange {
    std::size_t first = 1;
    std::size_t last = std::numeric_limits<std::size_t>::max();
};

struct EditedText {
    std::string text;
    std::size_t places = 0;         ///< How many were changed.
    std::vector<std::string> lines; ///< The changed lines as they read now: "line 12: mass = 1995".
    bool more = false;              ///< There are more changed lines than `lines` holds.
};

/// `text` with all of `edits` made, or why that can't be done. Every `from` is
/// looked for in the text as it was; it has to be there exactly once within
/// `range`, or with `everywhere` at least once.
[[nodiscard]] Result<EditedText> applyEdits(std::string_view text, std::span<const TextEdit> edits, LineRange range = {},
                                            bool everywhere = false);

} // namespace viewer::mcp
