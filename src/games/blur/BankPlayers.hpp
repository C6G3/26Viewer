#pragma once

#include "viewer/core/ContentRegistry.hpp"
#include "viewer/core/SoundPlayers.hpp"

namespace viewer::games::blur {

/// Which sound graphs play the sounds of a bank (SoundGraphs.hpp). A graph finds a bank by its name: first in its own archive or
/// add-on, then in the game's archives. So the graphs of the game and of every add-on count for a bank of the game, for one of
/// an add-on only those of the add-on.
class BankPlayers final : public SoundPlayers {
public:
    Result<std::optional<Answer>> lookUp(const Bank& bank) const override;
    Result<std::vector<PlaceChange>> playOthers(const Bank& bank, const std::map<std::string, Song>& sounds) const override;
    Result<std::vector<PlaceChange>> addSongs(const Bank& bank, std::span<const Song> songs, std::span<const Song> changed = {}) const override;
    Result<std::vector<PlaceChange>> renameBank(const Bank& bank, std::string_view fileName) const override;
};

/// The list beside the graphs of an unpacked add-on (audio/<name>.wbl).
class BankListKeeper final : public ListKeeper {
public:
    Result<std::vector<std::filesystem::path>> keepUp(std::span<const std::filesystem::path> files) const override;
};

} // namespace viewer::games::blur
