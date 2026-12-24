// Reference tables for AI assistants: CSV files with one row per part, effect,
// texture… of a game, looked up by the "reference" tool.

#include "Tables.hpp"

#include "Place.hpp"
#include "Words.hpp"

#include "viewer/core/FileTypes.hpp"
#include "viewer/core/RandomAccessFile.hpp"

#include <algorithm>
#include <charconv>
#include <format>
#include <map>
#include <optional>
#include <ranges>

namespace viewer::mcp {

namespace fs = std::filesystem;

namespace {

/// Splits CSV into lines of values. Values in quotes may hold commas, line ends
/// and doubled quotes.
Result<std::vector<std::vector<std::string>>> parseCsv(std::string_view text)
{
    if (text.starts_with("\xEF\xBB\xBF"))
        text.remove_prefix(3); // (Excel's mark for UTF-8)
    std::vector<std::vector<std::string>> lines;
    std::vector<std::string> line;
    std::string value;
    bool quoted = false, started = false;
    const auto endValue = [&] {
        line.push_back(std::move(value));
        value.clear();
    };
    const auto endLine = [&] {
        if (!started)
            return; // an empty line
        endValue();
        lines.push_back(std::move(line));
        line.clear();
        started = false;
    };
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (quoted) {
            if (c != '"')
                value += c;
            else if (i + 1 < text.size() && text[i + 1] == '"')
                value += text[++i];
            else
                quoted = false;
        } else if (c == '"') {
            quoted = started = true;
        } else if (c == ',') {
            started = true;
            endValue();
        } else if (c == '\n') {
            endLine();
        } else if (c != '\r') {
            started = true;
            value += c;
        }
    }
    if (quoted)
        return fail(ErrorCode::InvalidFormat, "a quote is never closed");
    endLine();
    return lines;
}

Result<Table> readTable(const std::string& name, const fs::path& file)
{
    auto data = readFile(file);
    if (!data)
        return std::unexpected(data.error());
    return parseTable(name, std::string_view(reinterpret_cast<const char*>(data->data()), data->size()));
}

/// Which columns to show: those asked for, or all but the first.
Result<std::vector<std::size_t>> columnsOf(const Table& table, const std::vector<std::string>& wanted)
{
    std::vector<std::size_t> out;
    if (wanted.empty()) {
        for (std::size_t c = 1; c < table.columns.size(); ++c)
            out.push_back(c);
        return out;
    }
    for (const std::string& name : wanted) {
        const auto at = std::ranges::find(table.columns, toLower(name), [](const std::string& c) { return toLower(c); });
        if (at == table.columns.end()) {
            std::string known;
            for (const std::string& column : table.columns)
                known += (known.empty() ? "" : ", ") + column;
            return fail(ErrorCode::NotFound, "{} has no column '{}'. It has: {}", table.name, name, known);
        }
        if (at != table.columns.begin())
            out.push_back(static_cast<std::size_t>(at - table.columns.begin()));
    }
    return out;
}

/// The number `text` is, or begins with ("4.5 m").
std::optional<double> numberIn(std::string_view text, bool whole)
{
    double value = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc{} || (whole && end != text.data() + text.size()))
        return std::nullopt;
    return value;
}

/// Leaves only the rows that fit "kind=van, doors=4, length=4.5..5.3, sirens!=0": a value that holds the word, is the
/// same number, or lies between the two; with != all others.
Result<void> keepOnly(Table& table, std::string_view where)
{
    for (const auto part : std::views::split(where, ',')) {
        const std::string_view condition(part.begin(), part.end());
        const auto trimmed = [](std::string_view text) {
            const std::size_t first = std::min(text.find_first_not_of(' '), text.size());
            return text.substr(first, text.find_last_not_of(' ') + 1 - first);
        };
        const std::size_t sign = condition.find('=');
        if (trimmed(condition).empty())
            continue;
        if (sign == std::string_view::npos)
            return fail(ErrorCode::InvalidFormat, "where: '{}' is no condition. Write column=word, column=4, column=4.5..5.3 "
                                                  "or column!=word",
                        trimmed(condition));
        const bool isNot = sign > 0 && condition[sign - 1] == '!';
        const std::string name(trimmed(condition.substr(0, sign - (isNot ? 1 : 0))));
        const std::string wanted = toLower(trimmed(condition.substr(sign + 1)));
        const auto at = std::ranges::find(table.columns, toLower(name), [](const std::string& c) { return toLower(c); });
        if (at == table.columns.end())
            return fail(ErrorCode::NotFound, "where: {} has no column '{}'", table.name, name);
        const auto column = static_cast<std::size_t>(at - table.columns.begin());
        const std::size_t dots = wanted.find("..");
        const auto low = numberIn(wanted.substr(0, dots), true);
        const auto high = dots == std::string::npos ? low : numberIn(wanted.substr(dots + 2), true);
        const auto fits = [&](const std::string& cell) {
            if (wanted.empty() || wanted == "-") // (how the tables write "nothing")
                return cell == wanted;
            const auto value = numberIn(cell, dots == std::string::npos);
            if (low && high && value)
                return *value >= *low && *value <= *high;
            return dots == std::string::npos && toLower(cell).contains(wanted);
        };
        std::erase_if(table.rows, [&](const std::vector<std::string>& row) { return fits(row[column]) == isNot; });
    }
    if (table.rows.empty())
        return fail(ErrorCode::NotFound, "no row of {} fits '{}'. Ask for less, or look at one row to see what the columns hold",
                    table.name, where);
    return {};
}

/// The most characters to answer with: longer ones are more than an assistant can
/// take in at once.
constexpr std::size_t kLong = 30'000;

/// Only the names; those that begin alike ("flags.solid", "flags.wet") share a line.
std::string namesOf(const Table& table)
{
    std::vector<std::pair<std::string, std::string>> lines; // the beginning, the rest of each name
    std::map<std::string, std::size_t> at;
    for (const auto& row : table.rows) {
        const std::size_t rest = row.front().rfind('.') + 1; // (0 without a dot)
        const std::string group = row.front().substr(0, rest);
        const auto [known, added] = at.emplace(group, lines.size());
        if (added)
            lines.emplace_back(group, "");
        std::string& names = lines[known->second].second;
        names += (names.empty() ? "" : ", ") + row.front().substr(rest);
    }
    std::string out = std::format("{}: {} row(s), too many to show more than their names. Say in find what you look "
                                  "for.\n\n",
                                  table.name, table.rows.size());
    for (const auto& [group, names] : lines)
        out += (group.empty() ? "" : group + " ") + names + "\n";
    return out;
}

/// One line per row: its name and the first columns (or those asked for).
std::string overviewOf(const Table& table, std::vector<std::size_t> shown, bool chosen)
{
    constexpr std::size_t kFirst = 3;
    if (!chosen && shown.size() > kFirst)
        shown.resize(kFirst);
    std::string out = std::format("{}: {} row(s). Each line: {}", table.name, table.rows.size(), table.columns.front());
    for (const std::size_t c : shown)
        out += " | " + table.columns[c];
    out += "\n\n";
    for (const auto& row : table.rows) {
        out += row.front();
        for (const std::size_t c : shown)
            out += " | " + row[c];
        out += "\n";
    }
    return out.size() > kLong ? namesOf(table) : out;
}

} // namespace

Result<Table> parseTable(std::string name, std::string_view csv)
{
    auto lines = parseCsv(csv);
    if (!lines)
        return fail(ErrorCode::InvalidFormat, "{}: {}", name, lines.error().message);
    if (lines->empty())
        return fail(ErrorCode::InvalidFormat, "{} is empty", name);
    Table table{std::move(name), std::move(lines->front()), {}};
    std::map<std::string, std::size_t> seen; // each name, in small letters
    for (std::size_t i = 1; i < lines->size(); ++i) {
        std::vector<std::string>& row = (*lines)[i];
        if (row.size() != table.columns.size())
            return fail(ErrorCode::InvalidFormat, "{}: row {} ({}) has {} values for {} columns", table.name, i,
                        row.front(), row.size(), table.columns.size());
        if (row.front().empty())
            return fail(ErrorCode::InvalidFormat, "{}: row {} has no name in its first column", table.name, i);
        if (const auto [same, added] = seen.emplace(toLower(row.front()), i); !added)
            return fail(ErrorCode::InvalidFormat, "{}: rows {} and {} are both called {}; every row needs a name of "
                                                  "its own",
                        table.name, same->second, i, row.front());
        table.rows.push_back(std::move(row));
    }
    return table;
}

std::vector<std::pair<std::string, fs::path>> tablesIn(const fs::path& folder)
{
    std::vector<std::pair<std::string, fs::path>> tables;
    const auto addFrom = [&](const fs::path& parent, const std::string& prefix) {
        std::error_code ec;
        fs::directory_iterator owners(parent, fs::directory_options::skip_permission_denied, ec);
        for (; !ec && owners != fs::directory_iterator(); owners.increment(ec)) {
            const std::string owner = prefix + utf8(owners->path().filename()) + "/";
            std::error_code none;
            fs::directory_iterator files(owners->path() / "reference", none);
            for (; !none && files != fs::directory_iterator(); files.increment(none))
                if (extensionOf(files->path()) == "csv")
                    tables.emplace_back(owner + utf8(files->path().stem()), files->path());
        }
    };
    addFrom(folder, "");
    addFrom(folder / "tools", "tools/");
    std::ranges::sort(tables);
    return tables;
}

Result<std::string> tableList(const fs::path& folder)
{
    const auto tables = tablesIn(folder);
    if (tables.empty())
        return fail(ErrorCode::NotFound, "no reference tables found ({})",
                    folder.empty() ? "26Viewer's \"agents\" folder is missing" : utf8(folder));
    std::string out = "Reference tables (table = one of these names, find = words to look for):\n";
    for (const auto& [name, file] : tables) {
        const auto table = readTable(name, file);
        if (!table) {
            out += std::format("\n{} can't be read: {}\n", name, table.error().message);
            continue;
        }
        out += std::format("\n{}: {} row(s)\n  columns: ", name, table->rows.size());
        for (std::size_t c = 0; c < table->columns.size(); ++c)
            out += (c ? ", " : "") + table->columns[c];
        out += std::format("\n  file: {}\n", utf8(fs::path(file).make_preferred()));
    }
    return out;
}

Result<std::string> tableText(const fs::path& folder, std::string_view name, std::string_view find,
                              const std::vector<std::string>& columns, std::string_view where)
{
    std::string wanted = toLower(name);
    std::ranges::replace(wanted, '\\', '/');
    if (wanted.ends_with(".csv"))
        wanted.resize(wanted.size() - 4);
    const auto tables = tablesIn(folder);
    std::vector<const std::pair<std::string, fs::path>*> hits;
    for (const auto& entry : tables) {
        const std::string has = toLower(entry.first);
        if (has == wanted || has.ends_with("/" + wanted))
            hits.push_back(&entry);
    }
    if (hits.size() != 1) {
        std::string names;
        for (const auto& entry : tables)
            if (hits.empty() || std::ranges::contains(hits, &entry))
                names += "\n  " + entry.first;
        return fail(ErrorCode::NotFound, "{} '{}'. {}{}", hits.empty() ? "there is no table" : "several tables are called",
                    name, hits.empty() ? "These exist:" : "Which one?", names);
    }
    auto table = readTable(hits.front()->first, hits.front()->second);
    if (!table)
        return std::unexpected(table.error());
    if (auto ok = keepOnly(*table, where); !where.empty() && !ok)
        return std::unexpected(ok.error());
    const auto shown = columnsOf(*table, columns);
    if (!shown)
        return std::unexpected(shown.error());
    const std::vector<std::string> words = wordsOf(find);
    if (words.empty())
        return overviewOf(*table, *shown, !columns.empty());

    // Rows that are what was asked for come in full, or in one line each when there
    // are very many. Those that only mention it ("moves with e_door_left") are named,
    // with the columns that do.
    constexpr std::size_t kMentions = 40;
    std::string exact, found, brief, mentioned;
    std::size_t count = 0, inBrief = 0, mentions = 0;
    for (const auto& row : table->rows) {
        const std::string about = row.size() > 1 ? row[1] : "";
        const bool isIt = toLower(row.front()) == toLower(find);
        if (isIt || holdsAll(row.front() + " " + about, words)) {
            ++count;
            std::string block = row.front() + "\n";
            for (const std::size_t c : *shown)
                if (!row[c].empty())
                    block += std::format("  {}: {}\n", table->columns[c], row[c]);
            (isIt ? exact : found) += block + "\n";
            if (!isIt && brief.size() < kLong) {
                brief += row.front() + " | " + about + "\n";
                ++inBrief;
            }
            continue;
        }
        std::string places;
        for (std::size_t c = 1; c < row.size(); ++c) // how_sure is about the row, not about the thing
            if (table->columns[c] != "how_sure" && holdsAll(row[c], words))
                places += (places.empty() ? "" : ", ") + table->columns[c];
        if (!places.empty() && ++mentions <= kMentions)
            mentioned += std::format("  {} (in {})\n", row.front(), places);
    }
    if (count == 0 && mentions == 0)
        return fail(ErrorCode::NotFound, "nothing in {} matches '{}'. Leave find out to see all {} names.", table->name,
                    find, table->rows.size());
    std::string out = std::format("{}: {} row(s) called \"{}\"\n\n{}", table->name, count, find, exact);
    if (found.size() <= kLong) {
        out += found;
    } else {
        out += "Too many to show in full. Say more words, or a whole name, to see everything about it:\n" + brief;
        if (const std::size_t more = count - inBrief - (exact.empty() ? 0 : 1); more > 0)
            out += std::format("… and {} more\n", more);
        out += "\n";
    }
    if (!mentioned.empty())
        out += "Rows that mention it (look them up by name):\n" + mentioned;
    if (mentions > kMentions)
        out += std::format("  … and {} more; say more words to find fewer\n", mentions - kMentions);
    return out;
}

} // namespace viewer::mcp
