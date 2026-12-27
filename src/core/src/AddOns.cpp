#include "viewer/core/AddOns.hpp"

#include <format>

namespace viewer {

Result<AddOnResult> changeForm(const AddOnTools& tools, const std::filesystem::path& install, const std::filesystem::path& place,
                               bool replace, const AddOnRemover& remove, const AddOnTools::Progress& progress)
{
    const auto addOn = tools.look(place);
    if (!addOn)
        return fail(ErrorCode::NotFound, "this is no add-on");
    std::error_code ignored;
    const std::filesystem::path own = install.empty() ? std::filesystem::path() : tools.folder(install);
    const bool isInGame = !own.empty() && std::filesystem::equivalent(place.parent_path(), own, ignored);
    const AddOnTarget to{own.empty() ? place.parent_path() : own, !addOn->isPacked, replace ? remove : AddOnRemover()};
    std::filesystem::create_directories(to.folder, ignored);
    auto result = addOn->isPacked ? tools.unpack(place, to, progress) : tools.pack(place, to, progress);
    if (!result || !isInGame)
        return result;
    if (const std::string problem = remove(place); !problem.empty())
        result->notes.push_back(std::format("The original is still there, too: {}. The game takes the folder of the two", problem));
    return result;
}

} // namespace viewer
