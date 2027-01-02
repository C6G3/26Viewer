#include "Guides.hpp"

#include "Words.hpp"

#include <algorithm>
#include <format>
#include <ranges>
#include <vector>

namespace viewer::mcp {

std::string guideList(const GameInfo& game, std::span<const GameGuide> guides)
{
    std::string out = std::format("Guides about the files of {}. Read one with its name, or search all of them with find.\n\n", game.title);
    for (const GameGuide& guide : guides)
        out += std::format("{}: {}\n", guide.name, guide.about);
    return out;
}

Result<std::string> guideText(std::span<const GameGuide> guides, std::string_view name)
{
    std::string wanted = toLower(name);
    wanted.erase(0, wanted.find_last_of("/\\") + 1);
    if (wanted.ends_with(".md"))
        wanted.resize(wanted.size() - 3);
    const auto guide = std::ranges::find(guides, wanted, &GameGuide::name);
    if (guide != guides.end())
        return std::string(guide->text);
    std::string names;
    for (const GameGuide& one : guides)
        names += (names.empty() ? "" : ", ") + std::string(one.name);
    return fail(ErrorCode::NotFound, "there is no guide '{}'. There are: {}", name, names);
}

Result<std::string> searchGuides(std::span<const GameGuide> guides, std::string_view asked)
{
    const std::vector<std::string> words = wordsOf(asked);
    if (words.empty())
        return fail(ErrorCode::InvalidFormat, "find is empty");
    std::string out;
    std::size_t places = 0;
    for (const GameGuide& guide : guides) {
        std::string found, paragraph, head; // (the head of a table says what its columns are: it comes once before its rows)
        bool isHeadShown = false;
        const auto end = [&] {
            if (holdsAll(paragraph, words)) {
                found += paragraph + "\n";
                ++places;
            }
            paragraph.clear();
        };
        for (const auto part : std::views::split(guide.text, '\n')) {
            std::string line(part.begin(), part.end());
            std::erase(line, '\r');
            if (!line.starts_with('|')) {
                if (isHeadShown)
                    found += "\n";
                isHeadShown = false;
                head.clear();
                if (line.empty())
                    end();
                else
                    paragraph += line + "\n";
                continue;
            }
            end();
            if (head.empty())
                head = line;
            else if (!line.starts_with("| ---") && holdsAll(line, words)) {
                found += (isHeadShown ? "" : head + "\n") + line + "\n";
                isHeadShown = true;
                ++places;
            }
        }
        end();
        if (!found.empty())
            out += std::format("In the guide {}:\n\n{}", guide.name, found);
    }
    if (places == 0)
        return fail(ErrorCode::NotFound, "no paragraph and no row of a table holds all of these words. Try fewer, shorter or other words");
    return std::format("{} place(s)\n\n{}", places, out);
}

} // namespace viewer::mcp
