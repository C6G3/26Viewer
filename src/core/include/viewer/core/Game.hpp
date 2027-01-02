#pragma once

#include "viewer/core/AddOns.hpp"
#include "viewer/core/ContentRegistry.hpp"

#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace viewer {

struct GameInfo {
    std::string id;          ///< Stable key used in settings: "blur".
    std::string title;       ///< "Blur".
    std::string developer;   ///< "Bizarre Creations".
    int year = 0;
    std::string description; ///< One line shown in the game picker.
    std::string executable;  ///< Main executable, relative to the install ("Blur.exe"); its icon marks the game.
};

/// A text about one side of a game, for somebody who sees its files for the first time: what there is, where it is, and how it hangs
/// together. It says nothing about how one makes something. AI assistants get them (`src/mcp`).
struct GameGuide {
    std::string_view name;  ///< "sounds"
    std::string_view about; ///< What is in it, for the list.
    std::string_view text;  ///< Markdown.
};

/// A game module: knows how to recognise an install and which formats,
/// decoders and file types apply to it.
class Game {
public:
    virtual ~Game() = default;

    [[nodiscard]] virtual const GameInfo& info() const noexcept = 0;

    /// True if `directory` looks like an install of this game.
    [[nodiscard]] virtual bool detectInstall(const std::filesystem::path& directory) const = 0;

    /// Likely install locations to pre-fill the picker (registry, defaults...).
    [[nodiscard]] virtual std::vector<std::filesystem::path> suggestInstallPaths() const { return {}; }

    /// Adds this game's archive formats, decoders and file types.
    virtual void registerContent(ContentRegistry& registry) const = 0;

    /// Of several files with the same name the game uses the one in the place with
    /// the highest number: "mods/update/update.rpf/x64/…" before "x64e.rpf/…".
    [[nodiscard]] virtual int loadOrder(std::string_view virtualPath) const
    {
        (void)virtualPath;
        return 0;
    }

    /// Where a copy of the game's own `file` goes to be changed there instead, for games
    /// with a place for that ("<install>/mods/…"). Nothing: the file itself is changed.
    [[nodiscard]] virtual std::optional<std::filesystem::path> modCopyOf(const std::filesystem::path& install,
                                                                         const std::filesystem::path& file) const
    {
        (void)install;
        (void)file;
        return std::nullopt;
    }

    /// What can be done with this game's add-ons, or null: there are none.
    [[nodiscard]] virtual const AddOnTools* addOnTools() const noexcept { return nullptr; }

    /// What one should know about this game's files. The first text is the one to begin with.
    [[nodiscard]] virtual std::span<const GameGuide> guides() const noexcept { return {}; }
    /// The folders in which a search for a word takes only a moment, each with what is in it, for the help of such a search.
    [[nodiscard]] virtual std::string_view quickFolders() const noexcept { return {}; }

    /// Directories (relative to the install) to skip while scanning, e.g. caches.
    [[nodiscard]] virtual std::vector<std::string> ignoredDirectories() const { return {}; }
};

} // namespace viewer
