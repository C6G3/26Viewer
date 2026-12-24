#pragma once

#include "viewer/core/ContentRegistry.hpp"

namespace viewer::games::gta5 {

/// Names <-> hashes of GTA V: files, models, shaders, data fields, texts, and the numbers of bones.
class HashLookup final : public HashTool {
public:
    std::string_view name() const noexcept override { return "GTA V names and hashes"; }
    std::string_view description() const noexcept override
    {
        return "The game names nearly everything by a 32-bit hash of the lower-case name (joaat); bones by a 16-bit tag. "
               "A hash can't be undone: names are found when a file of the open game, or 26Viewer's own list, has them.";
    }
    std::vector<HashMatch> lookup(std::string_view query, const HashToolContext& context) const override;
};

} // namespace viewer::games::gta5
