#pragma once

#include "Cipher.hpp"

#include "viewer/core/Error.hpp"

#include <filesystem>
#include <memory>
#include <optional>
#include <vector>

namespace viewer::games::gta5 {

/// The game's program in `folder` ("GTA5.exe", or "GTA5_Enhanced.exe"), or nothing.
[[nodiscard]] std::optional<std::filesystem::path> gameProgram(const std::filesystem::path& folder);

/// The game folder `path` lies in: the nearest one above it with the game's program. Empty: none.
[[nodiscard]] std::filesystem::path gameFolderAbove(const std::filesystem::path& path);

/// Where the game is usually installed, and where Windows' registry says it is.
[[nodiscard]] std::vector<std::filesystem::path> likelyGameFolders();

/// The keys for the archive `path`. They come from the user's own game: its program holds the key that
/// opens the tables built into 26Viewer. Looked for above `path`; a file from elsewhere (a downloaded
/// mod) gets the keys of the game opened last, or of an installed one. Found once, then remembered.
[[nodiscard]] Result<std::shared_ptr<const GameKeys>> keysFor(const std::filesystem::path& path);

/// The key in the game's program (its bytes), if it is there.
[[nodiscard]] std::optional<Aes256::Key> findKey(ByteSpan program);

/// Opens the built-in tables with the key of the game's program.
[[nodiscard]] Result<GameKeys> unlockTables(const Aes256::Key& key, ByteSpan locked);

} // namespace viewer::games::gta5
