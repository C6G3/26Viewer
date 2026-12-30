#pragma once

#include "viewer/core/Bytes.hpp"

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace viewer {

class ByteSource;

/// Other files a decoder may consult: names for the ids a table holds, or
/// the second half of a format split over two files (a Blur level's
/// .levelrender and .levelstream). Every member may be empty (a file opened
/// on its own).
struct DecompileContext {
    struct File {
        std::string name;
        ByteBuffer data;
        std::string path{}; ///< Where it is in the open game ("x64e.rpf/…/adder.ytd"), if that is known.
    };
    /// The files in a folder, given relative to the archive (or the game
    /// folder) holding the decoded file: "gamedata/xt/loc".
    std::function<std::vector<File>(std::string_view folder)> readFolder;
    /// The whole of a file in the same folder as the decoded one (the name
    /// is matched without regard to case), or nullopt if there is none.
    std::function<std::optional<File>(std::string_view name)> readSibling;
    /// The whole of the file with this name (in any case) anywhere in the open
    /// game. When there are several, the one the game would use (Game::loadOrder).
    std::function<std::optional<File>(std::string_view name)> findFile;
    /// Every file with this name anywhere in the open game, the one the game would use last.
    std::function<std::vector<File>(std::string_view name)> findFiles;
    /// The same without reading them, for very large ones.
    std::function<std::vector<std::shared_ptr<const ByteSource>>(std::string_view name)> openFiles;
    /// The decoded file's own name ("car.model"), for one that is described
    /// in another file, which lists it by its name.
    std::string fileName;
};

/// What a game's hash tool (HashTool) may consult: the whole open game.
struct HashToolContext {
    /// The files of a folder in every open archive and the game folder:
    /// "gamedata/xt/loc".
    std::function<std::vector<DecompileContext::File>(std::string_view folder)> readFolder;
    /// The path of every file and folder inside the open archives, relative to
    /// its archive, with / separators: "models/vehicles/a.model".
    std::function<std::vector<std::string>()> archivePaths;
    /// The same for what isn't in an archive, relative to the game folder.
    std::function<std::vector<std::string>()> loosePaths;
};

} // namespace viewer
