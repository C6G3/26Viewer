#pragma once

#include "rage/Joaat.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace viewer::games::gta5 {

using rage::joaat;
using rage::joaatExact; // the names of data fields are hashed as they are written

/// Names and their hashes. A hash can't be turned back into its name: all one can do is hash likely names
/// and see which ones turn up. Known are the names built into 26Viewer and those of all files in the
/// archives opened so far. May be used from several threads.
namespace names {

/// The name with this hash, or empty when it isn't known.
[[nodiscard]] std::string find(std::uint32_t hash);
/// The name, or "hash_1A2B3C4D" as CodeWalker writes unknown ones. 0 gives an empty text.
[[nodiscard]] std::string label(std::uint32_t hash);
/// The reverse of label(): the number in "hash_1A2B3C4D", or the name's hash.
[[nodiscard]] std::uint32_t parse(std::string_view label) noexcept;
/// Remembers names (of files, without their extension).
void learn(const std::vector<std::string>& found);

} // namespace names

} // namespace viewer::games::gta5
