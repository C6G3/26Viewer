// How an animation cycle is used with the plugins BlurTriggers and BlurScriptHook: which line stands where.
//
// BlurAddOns puts the files of all add-ons into one tree: animations\chiron\roof.cycle is the file animations\roof.cycle of the add-on chiron. An
// add-on calls its own files without its name; another one puts that in front: chiron/roof.cycle. The name is that of the folder or of the .pak
// file, or what Id= in its BlurAddOns.ini says.

#include "Animation.hpp"

#include "viewer/core/FileContext.hpp"

#include <algorithm>
#include <cctype>
#include <format>

namespace viewer::games::blur {

namespace {

std::string lowered(std::string_view text)
{
    std::string out(text);
    std::ranges::transform(out, out.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

std::string joined(const std::vector<std::string>& steps, std::size_t from, std::size_t to)
{
    std::string out;
    for (std::size_t i = from; i < to; ++i)
        out += (i > from ? "/" : "") + steps[i];
    return out;
}

std::string_view trimmed(std::string_view text)
{
    const auto isSpace = [](char c) { return c == ' ' || c == '\t' || c == '\r'; };
    while (!text.empty() && isSpace(text.front()))
        text.remove_prefix(1);
    while (!text.empty() && isSpace(text.back()))
        text.remove_suffix(1);
    return text;
}

/// What "Id=" says in the settings of an add-on, before the first [ ].
std::string idIn(const DecompileContext& context, const std::string& folder)
{
    if (!context.readFolder)
        return {};
    for (const DecompileContext::File& file : context.readFolder(folder)) {
        if (lowered(file.name) != "bluraddons.ini")
            continue;
        std::string_view rest(reinterpret_cast<const char*>(file.data.data()), file.data.size());
        while (!rest.empty()) {
            const std::string_view line = trimmed(rest.substr(0, rest.find('\n')));
            rest.remove_prefix(std::min(rest.size(), rest.find('\n') == std::string_view::npos ? rest.size() : rest.find('\n') + 1));
            if (line.starts_with('['))
                break;
            if (const std::size_t equals = line.find('='); equals != std::string_view::npos && lowered(trimmed(line.substr(0, equals))) == "id")
                return std::string(trimmed(line.substr(equals + 1)));
        }
    }
    return {};
}

} // namespace

std::vector<UseLine> CycleDecoder::uses(std::string_view path, const DecompileContext& context) const
{
    std::vector<std::string> steps;
    for (std::string_view rest = path; !rest.empty();) {
        const std::size_t end = std::min(rest.find_first_of("/\\"), rest.size());
        if (end > 0)
            steps.emplace_back(rest.substr(0, end));
        rest.remove_prefix(std::min(end + 1, rest.size()));
    }
    const auto clip = [](const std::string& name) { return "Clip=" + name; };
    const auto play = [](const std::string& name) { return std::format("car.animate(\"{}\")", name); };

    // The player's own ones, for the cars of the game.
    if (steps.size() >= 3 && lowered(steps[steps.size() - 2]) == "blurtriggers" && lowered(steps[steps.size() - 3]) == "scripts")
        return {{"In BlurTriggers.ini", clip(steps.back())}, {"In a Lua script", play(steps.back())}, {"In the shared files", "animations/" + steps.back()}};

    std::size_t folder = steps.size();
    for (std::size_t i = 0; i + 1 < steps.size(); ++i)
        if (lowered(steps[i]) == "animations")
            folder = i;
    if (folder == steps.size() || folder == 0) // one of the game's own, or an add-on that nobody has said the name of
        return {{"To use it on a car, copy it into the folder \"animations\" of an add-on.", ""}};

    const bool isArchive = lowered(steps[folder - 1]).ends_with(".pak");
    std::string addOn = isArchive ? steps[folder - 1].substr(0, steps[folder - 1].size() - 4) : steps[folder - 1];
    // (The first step is where the game or the add-on is. The context counts from there on, or from the archive.)
    if (const std::string id = idIn(context, isArchive ? std::string() : joined(steps, 1, folder)); !id.empty())
        addOn = id;
    const std::string own = joined(steps, folder + 1, steps.size()), others = addOn + "/" + own;
    return {{"In BlurTriggers.ini of this add-on", clip(own)},
            {"In a Lua script of this add-on", play(own)},
            {"In BlurTriggers.ini of a different add-on", clip(others)},
            {"In a Lua script of a different add-on", play(others)},
            {"In the shared files", "animations/" + others}};
}

} // namespace viewer::games::blur
