#pragma once

#include "viewer/core/Error.hpp"

#include <filesystem>

namespace viewer {

/// Puts a file or a folder into the Recycle Bin. On a disk that has none, and on other systems than Windows, it stays where it
/// is and the result says so.
[[nodiscard]] Result<void> moveToTrash(const std::filesystem::path& path);

} // namespace viewer
