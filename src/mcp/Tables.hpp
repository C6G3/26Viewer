#pragma once

#include "viewer/core/Error.hpp"

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace viewer::mcp {

/// A table to look things up in while working on a model: a CSV file at
/// "agents/<game>/reference/<table>.csv" or "agents/tools/<tool>/reference/…". Its
/// first line names the columns; every other line is one thing the game or tool
/// knows (a part, an effect), and its first column is that thing's name, which no
/// other line has.
struct Table {
    std::string name; ///< "blur/parts", "tools/sollumz/operators".
    std::vector<std::string> columns;
    std::vector<std::vector<std::string>> rows; ///< Each with as many values as there are columns.
};

/// Reads a table. Fails when two rows have the same name or a row is incomplete.
[[nodiscard]] Result<Table> parseTable(std::string name, std::string_view csv);

/// The tables under `folder`, by name, sorted.
[[nodiscard]] std::vector<std::pair<std::string, std::filesystem::path>> tablesIn(const std::filesystem::path& folder);

/// What tables there are, with their columns.
[[nodiscard]] Result<std::string> tableList(const std::filesystem::path& folder);

/// The rows of a table ("blur/parts", or "parts" when only one is called that).
/// With `find`, those whose name and second column hold all of its words, in full,
/// and where else the words occur; without, one line per row, or only the names
/// when the table is long. `columns` limits what is shown of each row, `where` leaves only rows that fit it:
/// "kind=van, doors=4, length=4.5..5.3, sirens!=0".
[[nodiscard]] Result<std::string> tableText(const std::filesystem::path& folder, std::string_view name,
                                            std::string_view find, const std::vector<std::string>& columns,
                                            std::string_view where = {});

} // namespace viewer::mcp
