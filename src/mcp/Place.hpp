#pragma once

#include "viewer/core/ContentRegistry.hpp"
#include "viewer/core/GameRegistry.hpp"
#include "viewer/core/Mesh.hpp"
#include "viewer/core/Vfs.hpp"

#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace viewer::mcp {

[[nodiscard]] std::string utf8(const std::filesystem::path& path);
[[nodiscard]] std::filesystem::path pathOf(std::string_view utf8);

/// Whether `filter` is in `path`, in any case; a * in it stands for anything.
[[nodiscard]] bool passes(std::string_view path, std::string_view filter);

/// Where the tools look for files: a game's folder, a mod's folder or a single
/// archive, with the readers of the game it belongs to (of every game when it
/// isn't recognised).
///
/// Its archives are opened when a file in it is first asked for: a large game takes
/// seconds and hundreds of megabytes. In a team of assistants each may run a server of
/// its own, and most of them only read guides or work in the job's folder.
class Place {
public:
    explicit Place(std::filesystem::path target);
    Place(const Place&) = delete;
    Place& operator=(const Place&) = delete;

    /// A file in it was written, or may have been: what is different on the disk is read again.
    void reload();
    /// What this folder's files ask for and isn't in it is looked up in `game`: a car's wheels, say. (`game` has to
    /// stay as long as this does.)
    void takeMissingFrom(const Place& game) noexcept { m_missingFrom = &game; }

    [[nodiscard]] const std::filesystem::path& target() const noexcept { return m_target; }
    [[nodiscard]] const Game* game() const noexcept { return m_game; }
    [[nodiscard]] const ContentRegistry& content() const noexcept { return m_content; }
    [[nodiscard]] Vfs& vfs() const
    {
        open();
        return *m_vfs;
    }
    /// Why it couldn't be opened, or empty.
    [[nodiscard]] const std::string& mountError() const
    {
        open();
        return m_mountError;
    }

    /// A file by its path ("cache/root.pak/models/a.model"; any case, / or \), or a car or a track in one file;
    /// or the one whose path ends with what was given. With `folders`, a folder
    /// or an archive as well.
    [[nodiscard]] Result<const VfsNode*> find(std::string_view path, bool folders = false) const;
    /// What kind of file it is ("3D model"), or empty.
    [[nodiscard]] std::string typeOf(const VfsNode& file) const;
    /// What decoders get for `file`, with folder reads cached (until the next mount).
    [[nodiscard]] DecompileContext contextFor(const VfsNode& file);
    /// The file as text: decompiled (game data, texts, audio entities…) or a
    /// text file; nullopt for other binary files.
    [[nodiscard]] Result<std::optional<std::string>> textOf(const VfsNode& file);
    /// The file as a 3D model.
    [[nodiscard]] Result<Mesh> meshOf(const VfsNode& file);

private:
    void open() const;
    [[nodiscard]] bool looksLikeText(const VfsNode& file, ByteSpan data) const;

    std::filesystem::path m_target;
    GameRegistry m_games;
    ContentRegistry m_content;
    const Game* m_game = nullptr;
    const Place* m_missingFrom = nullptr;
    mutable std::unique_ptr<Vfs> m_vfs; ///< Empty until it is needed.
    mutable std::string m_mountError;
    std::map<std::string, std::string> m_texts; ///< virtual path -> its text (decompiled), cached
    std::size_t m_textBytes = 0;                ///< How much that is.
    std::set<std::string> m_binaries;           ///< virtual paths found not to be text
    /// (archive, folder) -> its files, as read for decompilers: game data looks up
    /// the text tables (several MB) for every file, far too slow for a search
    /// without this.
    std::map<std::pair<const VfsNode*, std::string>, std::vector<DecompileContext::File>> m_folders;
};

} // namespace viewer::mcp
