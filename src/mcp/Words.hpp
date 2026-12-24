#pragma once

#include "viewer/core/FileTypes.hpp"

#include <algorithm>
#include <ranges>
#include <string>
#include <string_view>
#include <vector>

namespace viewer::mcp {

/// The words of a question, in small letters.
[[nodiscard]] inline std::vector<std::string> wordsOf(std::string_view text)
{
    std::vector<std::string> words;
    for (const auto part : std::views::split(text, ' '))
        if (!part.empty())
            words.push_back(toLower(std::string_view(part.begin(), part.end())));
    return words;
}

/// Whether all of them occur in a text, in any case and order.
[[nodiscard]] inline bool holdsAll(std::string_view text, const std::vector<std::string>& words)
{
    const std::string lower = toLower(text);
    return std::ranges::all_of(words, [&](const std::string& word) { return lower.contains(word); });
}

} // namespace viewer::mcp
