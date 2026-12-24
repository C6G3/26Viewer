#include "TextEdits.hpp"

#include <algorithm>
#include <format>

namespace viewer::mcp {

namespace {

constexpr std::size_t kMostLines = 40;    ///< Changed lines shown, and line numbers named in a message.
constexpr std::size_t kLongestLine = 160; ///< Characters shown of a line.

struct Hit {
    std::size_t at;
    const TextEdit* edit;
};

/// Where new text went in.
struct Place {
    std::size_t at;
    std::size_t size;
};

std::size_t lineOf(std::string_view text, std::size_t at)
{
    return 1 + static_cast<std::size_t>(std::ranges::count(text.substr(0, at), '\n'));
}

/// Where line `number` starts, or the text's end when it has fewer lines.
std::size_t startOf(std::string_view text, std::size_t number)
{
    std::size_t at = 0;
    for (; number > 1 && at < text.size(); --number) {
        const std::size_t end = text.find('\n', at);
        at = end == std::string_view::npos ? text.size() : end + 1;
    }
    return at;
}

/// Adds the lines `place` reaches over, without their indentation, to those the result shows.
void addLines(EditedText& result, Place place)
{
    const std::string_view text = result.text;
    const std::size_t last = place.at + std::max<std::size_t>(place.size, 1) - 1;
    const std::size_t before = text.substr(0, place.at).rfind('\n');
    std::size_t number = lineOf(text, place.at);
    for (std::size_t start = before == std::string_view::npos ? 0 : before + 1; start <= last; ++number) {
        if (result.lines.size() == kMostLines) {
            result.more = true;
            return;
        }
        const std::size_t end = std::min(text.find('\n', start), text.size());
        std::string_view line = text.substr(start, end - start);
        line.remove_prefix(std::min(line.find_first_not_of(" \t"), line.size()));
        result.lines.push_back(std::format("line {}: {}{}", number, line.substr(0, kLongestLine),
                                           line.size() > kLongestLine ? "…" : ""));
        start = end + 1;
    }
}

} // namespace

Result<EditedText> applyEdits(std::string_view text, std::span<const TextEdit> edits, LineRange range, bool everywhere)
{
    const std::size_t begin = startOf(text, range.first);
    const std::size_t end = range.last < std::numeric_limits<std::size_t>::max() ? startOf(text, range.last + 1) : text.size();
    const std::string_view within = text.substr(begin, end > begin ? end - begin : 0);
    const std::string_view there = within.size() < text.size() ? " between those lines" : "";

    std::vector<Hit> hits;
    for (const TextEdit& edit : edits) {
        if (edit.from.empty())
            return fail(ErrorCode::InvalidFormat, "nothing to find: say what to change (find and replace, or edits)");
        const std::size_t before = hits.size();
        for (std::size_t at = within.find(edit.from); at != std::string_view::npos;
             at = within.find(edit.from, at + edit.from.size()))
            hits.push_back({begin + at, &edit});
        const std::size_t count = hits.size() - before;
        if (count == 0)
            return fail(ErrorCode::NotFound, "'{}' isn't there{} (check spaces and case with read_file); nothing was changed",
                        edit.from, there);
        if (count > 1 && !everywhere) {
            std::string numbers;
            for (std::size_t i = before; i < hits.size() && i < before + kMostLines; ++i)
                numbers += std::format(" {}", lineOf(text, hits[i].at));
            return fail(ErrorCode::InvalidFormat,
                        "'{}' is in {} places{} (lines{}); nothing was changed. Pick one with first_line and last_line, "
                        "include more of the line, or set all",
                        edit.from, count, there, numbers);
        }
    }

    std::ranges::sort(hits, {}, &Hit::at);
    EditedText result;
    std::vector<Place> places;
    std::size_t done = 0;
    for (const Hit& hit : hits) {
        if (hit.at < done)
            return fail(ErrorCode::InvalidFormat, "two of the changes are about the same text (line {}: '{}'); nothing was changed",
                        lineOf(text, hit.at), hit.edit->from);
        result.text += text.substr(done, hit.at - done);
        places.push_back({result.text.size(), hit.edit->to.size()});
        result.text += hit.edit->to;
        done = hit.at + hit.edit->from.size();
    }
    result.text += text.substr(done);
    result.places = places.size();
    for (const Place& place : places)
        if (!result.more)
            addLines(result, place);
    return result;
}

} // namespace viewer::mcp
