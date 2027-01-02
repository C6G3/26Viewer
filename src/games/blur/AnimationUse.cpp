// How an animation cycle is used with the plugins BlurTriggers and BlurScriptHook: which line stands where.
//
// BlurAddOns puts the files of all add-ons into one tree: animations\roadster\roof.cycle is the file animations\roof.cycle of the add-on roadster. An
// add-on calls its own files without its name; another one puts that in front: roadster/roof.cycle. The name is that of the folder or of the .pak
// file, or what "id" in its BlurAddOns.json says.

#include "AddOnSettings.hpp"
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

/// The permanent name of the add-on in this folder.
std::string idOf(const DecompileContext& context, const std::string& folder)
{
    if (!context.readFolder)
        return {};
    for (const DecompileContext::File& file : context.readFolder(folder))
        if (isAddOnSettings(file.name))
            return idIn({reinterpret_cast<const char*>(file.data.data()), file.data.size()});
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
    const auto clip = [](const std::string& name) { return std::format("\"clip\": \"{}\"", name); };
    const auto play = [](const std::string& name) { return std::format("car.animate(\"{}\")", name); };

    // The player's own ones, for the cars of the game.
    if (steps.size() >= 3 && lowered(steps[steps.size() - 2]) == "blurtriggers" && lowered(steps[steps.size() - 3]) == "scripts")
        return {{"In BlurTriggers.json", clip(steps.back())}, {"In a Lua script", play(steps.back())}, {"In the shared files", "animations/" + steps.back()}};

    std::size_t folder = steps.size();
    for (std::size_t i = 0; i + 1 < steps.size(); ++i)
        if (lowered(steps[i]) == "animations")
            folder = i;
    if (folder == steps.size() || folder == 0) // one of the game's own, or an add-on that nobody has said the name of
        return {{"To use it on a car, copy it into the folder \"animations\" of an add-on.", ""}};

    const bool isArchive = lowered(steps[folder - 1]).ends_with(".pak");
    std::string addOn = isArchive ? steps[folder - 1].substr(0, steps[folder - 1].size() - 4) : steps[folder - 1];
    // (The first step is where the game or the add-on is. The context counts from there on, or from the archive.)
    if (const std::string id = idOf(context, isArchive ? std::string() : joined(steps, 1, folder)); !id.empty())
        addOn = id;
    const std::string own = joined(steps, folder + 1, steps.size()), others = addOn + "/" + own;
    return {{"In BlurTriggers.json of this add-on", clip(own)},
            {"In a Lua script of this add-on", play(own)},
            {"In BlurTriggers.json of a different add-on", clip(others)},
            {"In a Lua script of a different add-on", play(others)},
            {"In the shared files", "animations/" + others}};
}

} // namespace viewer::games::blur
