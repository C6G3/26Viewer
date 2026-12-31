#pragma once

#include "viewer/core/Archive.hpp"
#include "viewer/core/Error.hpp"

#include <filesystem>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace viewer {

/// Changes in one archive, or in one folder on the disk.
struct PlaceChange {
    std::filesystem::path place;
    std::vector<ArchiveChange> changes; ///< Their paths start there.
};

/// Who plays the sounds of a bank.
///
/// A bank only holds sounds that have names. What plays them is somewhere else and calls them by these names: in Blur the sound
/// graphs, which can be in another archive than the bank. So a new sound isn't heard before something there names it, and whatever
/// names a sound has to follow when that gets another name or goes.
///
/// A folder with archives is a world of its own. Only what lies beside the bank counts, and never a copy of the game in another folder.
/// Add-ons can play the game's sounds, too. There can be hundreds of them, so they are only looked at when somebody asks for that: see
/// addOns().
class SoundPlayers {
public:
    virtual ~SoundPlayers() = default;

    /// A bank, by where it is.
    struct Bank {
        std::filesystem::path file; ///< The archive that it lies in, or the bank itself when that is a file on the disk.
        std::string inside;         ///< Its path in the archive.
    };
    /// Something that plays a sound.
    struct Player {
        std::string name;            ///< "InGameMusic00"
        std::string sound;           ///< Which one, as it is written there.
        std::filesystem::path place; ///< The archive or folder that it is in…
        std::string file;            ///< …and the file: "audio/dat/music_controller.dat".
        bool isSong = false;         ///< It is one of the songs of a list (Answer::isPlaylist).
    };
    struct Answer {
        std::vector<Player> players;
        /// Songs of this bank are played one after the other. There can be more of them, addSongs(), and fewer, dropSounds().
        bool isPlaylist = false;
        /// Names in it can't change: several banks share them, one for each language.
        bool isFixed = false;
    };
    /// What a sound is called where it is played -> what is to be played there.
    using Names = std::map<std::string, std::string>;

    /// Who plays what in `bank`. Nothing when that can't be told: there is no game around it that knows this kind.
    [[nodiscard]] virtual Result<std::optional<Answer>> lookUp(const Bank& bank) const = 0;
    /// The changes with which everything that plays one of these sounds plays another.
    [[nodiscard]] virtual Result<std::vector<PlaceChange>> playOthers(const Bank& bank, const Names& sounds) const = 0;
    /// The changes with which these songs are played as well (Answer::isPlaylist).
    [[nodiscard]] virtual Result<std::vector<PlaceChange>> addSongs(const Bank& bank, std::span<const std::string> songs) const = 0;
    /// The opposite, for sounds of any kind: the changes with which nothing plays them any more. Songs leave their list; what else plays
    /// one of the sounds plays the other one that is given here.
    [[nodiscard]] virtual Result<std::vector<PlaceChange>> dropSounds(const Bank& bank, const Names& sounds) const = 0;
    /// The changes with which everything that plays sounds of the bank finds it under another file name.
    [[nodiscard]] virtual Result<std::vector<PlaceChange>> renameBank(const Bank& bank, std::string_view fileName) const = 0;

    /// The add-ons that could play sounds of this bank: where they are. None of them is opened for that.
    [[nodiscard]] virtual std::vector<std::filesystem::path> addOns(const Bank& bank) const = 0;
    /// What in one of them plays sounds of the bank.
    [[nodiscard]] virtual Result<std::vector<Player>> playersIn(const std::filesystem::path& addOn, const Bank& bank) const = 0;
    /// The change with which it plays others, and finds the bank under another file name (empty: it has kept its name). Nothing when it
    /// needs none.
    [[nodiscard]] virtual Result<std::optional<PlaceChange>> followIn(const std::filesystem::path& addOn, const Bank& bank, const Names& sounds,
                                                                      std::string_view fileName) const = 0;
};

} // namespace viewer
