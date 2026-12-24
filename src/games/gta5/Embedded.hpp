#pragma once

#include "viewer/core/Bytes.hpp"

/// Data files built into the program (src/games/gta5/data).
namespace viewer::games::gta5::embedded {

/// The tables of the archives' cipher, locked with the key in the game's program. Made by
/// tools/research/gta5_tables.py.
[[nodiscard]] ByteSpan cipherTables() noexcept;

/// Names of the game's data, one per line; made by tools/research/gta5_names.py.
[[nodiscard]] std::string_view names() noexcept;

} // namespace viewer::games::gta5::embedded
