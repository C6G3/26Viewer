#pragma once

#include "viewer/core/ContentRegistry.hpp"
#include "viewer/core/SoundPlayers.hpp"

namespace viewer::games::blur {

/// Which sound graphs play the sounds of a bank (SoundGraphs.hpp). A graph finds a bank by its name, first in its own archive or add-on.
/// The graphs of the game are in root.pak, so for a bank in another archive those in the root.pak beside it count. For a bank of an
/// add-on only the graphs of the add-on do.
class BankPlayers final : public SoundPlayers {
public:
    Result<std::optional<Answer>> lookUp(const Bank& bank) const override;
    Result<std::vector<PlaceChange>> playOthers(const Bank& bank, const Names& sounds) const override;
    Result<std::vector<PlaceChange>> addSongs(const Bank& bank, std::span<const std::string> songs) const override;
    Result<std::vector<PlaceChange>> dropSounds(const Bank& bank, const Names& sounds) const override;
    Result<std::vector<PlaceChange>> renameBank(const Bank& bank, std::string_view fileName) const override;

    std::vector<std::filesystem::path> addOns(const Bank& bank) const override;
    Result<std::vector<Player>> playersIn(const std::filesystem::path& addOn, const Bank& bank) const override;
    Result<std::optional<PlaceChange>> followIn(const std::filesystem::path& addOn, const Bank& bank, const Names& sounds,
                                                std::string_view fileName) const override;
};

/// The list beside the graphs of an unpacked add-on (audio/<name>.wbl).
class BankListKeeper final : public ListKeeper {
public:
    Result<std::vector<std::filesystem::path>> keepUp(std::span<const std::filesystem::path> files) const override;
};

} // namespace viewer::games::blur
