#pragma once

#include "viewer/core/Archive.hpp"
#include "viewer/core/Error.hpp"

#include <filesystem>
#include <map>
#include <optional>
#include <span>
#include <string>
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
/// graphs, which can be in another archive than the bank, or in an add-on. So a new sound isn't heard before something there
/// names it, and whatever names a sound has to follow when that gets another name or goes.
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
    };
    struct Answer {
        std::vector<Player> players;
        /// Songs of this bank are played one after the other, and there can be more of them: addSongs().
        bool isPlaylist = false;
        /// Names in it can't change: several banks share them, one for each language.
        bool isFixed = false;
    };
    /// What is known about a sound that something is to play.
    struct Song {
        std::string sound;  ///< Its name in the bank.
        std::string title;  ///< For games that show it. Empty: the sound only got another name.
        double seconds = 0;
    };

    /// Who plays what in `bank`. Nothing when that can't be told: there is no game around it that knows this kind.
    [[nodiscard]] virtual Result<std::optional<Answer>> lookUp(const Bank& bank) const = 0;
    /// The changes with which everything that plays one of these sounds plays another: old name -> new sound.
    [[nodiscard]] virtual Result<std::vector<PlaceChange>> playOthers(const Bank& bank, const std::map<std::string, Song>& sounds) const = 0;
    /// The changes with which these songs are played as well (Answer::isPlaylist). `changed`: songs that are played already and have
    /// other contents now. Both change the same lists, so what happens at the same time has to come in one call.
    [[nodiscard]] virtual Result<std::vector<PlaceChange>> addSongs(const Bank& bank, std::span<const Song> songs, std::span<const Song> changed = {}) const = 0;
    /// The changes with which everything that plays sounds of the bank finds it under another file name.
    [[nodiscard]] virtual Result<std::vector<PlaceChange>> renameBank(const Bank& bank, std::string_view fileName) const = 0;
};

} // namespace viewer
