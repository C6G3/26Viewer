#include "AddOnSettings.hpp"

#include "viewer/core/FileTypes.hpp"

#include <algorithm>
#include <cctype>
#include <ranges>
#include <vector>

namespace viewer::games::blur {

namespace {

constexpr std::string_view kBlank = " \t\r\n";

/// "stand_in", "Stand In" and "standIn" are all "standin".
std::string lettersOf(std::string_view name)
{
    std::string letters;
    for (const unsigned char c : name)
        if (std::isalnum(c) != 0 || c >= 0x80)
            letters += static_cast<char>(std::tolower(c));
    return letters;
}

/// A text in such a file, and the way to it: "addon/id", "screens/dashboard/texture".
struct Found {
    std::string way;
    std::size_t from, to; ///< without the quotation marks

    [[nodiscard]] bool isTexture() const { return way.ends_with("/texture"); }
};
struct Contents {
    std::vector<Found> texts;
    std::vector<std::pair<std::size_t, std::size_t>> comments; ///< from, to
};

std::string wayTo(const std::vector<std::string>& groups, const std::string& name)
{
    std::string way;
    for (const std::string& group : groups)
        if (!group.empty())
            way += group + "/";
    return way + name;
}

Contents contentsOf(std::string_view json)
{
    Contents all;
    std::vector<std::string> groups; // around the place where it reads
    std::string name;                // of what comes next
    for (std::size_t at = 0; (at = json.find_first_not_of(kBlank, at)) != std::string_view::npos;) {
        const std::string_view rest = json.substr(at);
        if (rest.starts_with("//") || rest.starts_with("/*")) {
            const std::size_t last = rest[1] == '/' ? json.find('\n', at) : json.find("*/", at + 2);
            const std::size_t end = last == std::string_view::npos ? json.size() : rest[1] == '/' ? last : last + 2;
            all.comments.emplace_back(at, end);
            at = end;
            continue;
        }
        if (rest.front() != '"') {
            if (rest.front() == '{')
                groups.push_back(name);
            if (rest.front() == '}' && !groups.empty())
                groups.pop_back();
            if (std::string_view("{},").contains(rest.front()))
                name.clear();
            ++at;
            continue;
        }
        std::size_t end = at + 1;
        while (end < json.size() && json[end] != '"' && json[end] != '\n')
            end += json[end] == '\\' ? 2 : 1;
        end = std::min(end, json.size());
        const std::size_t behind = json.find_first_not_of(kBlank, std::min(end + 1, json.size()));
        if (behind != std::string_view::npos && json[behind] == ':')
            name = lettersOf(json.substr(at + 1, end - at - 1));
        else if (!name.empty())
            all.texts.push_back({wayTo(groups, name), at + 1, end});
        at = std::min(end + 1, json.size());
    }
    return all;
}

} // namespace

bool isAddOnSettings(std::string_view name)
{
    return toLower(name) == "bluraddons.json";
}

std::string idIn(std::string_view settings)
{
    const Contents all = contentsOf(settings);
    const auto id = std::ranges::find(all.texts, std::string_view("addon/id"), &Found::way);
    return id != all.texts.end() ? std::string(settings.substr(id->from, id->to - id->from)) : std::string();
}

std::string withTextures(std::string_view settings, const std::function<std::string(const std::string&)>& renamed)
{
    std::string out(settings);
    for (const Found& found : std::views::reverse(contentsOf(settings).texts)) // from the end: the places before it stay right
        if (found.isTexture() && found.to > found.from)
            out.replace(found.from, found.to - found.from, renamed(std::string(settings.substr(found.from, found.to - found.from))));
    return out;
}

std::string settingsForCopy(std::string_view settings, std::string_view before, std::string_view now)
{
    const Contents all = contentsOf(settings);
    struct Change {
        std::size_t from, to;
        std::string text;
    };
    std::vector<Change> changes;
    for (const Found& found : all.texts)
        if (found.way == "addon/id")
            changes.push_back({found.from, found.to, ""});
    const std::string old = std::string(before) + "_";
    for (const auto& [from, to] : all.comments) {
        std::string comment(settings.substr(from, to - from));
        for (std::size_t at = 0; (at = comment.find(old, at)) != std::string::npos; at += now.size() + 1)
            comment.replace(at, before.size(), now);
        changes.push_back({from, to, std::move(comment)});
    }
    std::ranges::sort(changes, std::greater(), &Change::from);
    std::string out(settings);
    for (const Change& change : changes)
        out.replace(change.from, change.to - change.from, change.text);
    return out;
}

} // namespace viewer::games::blur
