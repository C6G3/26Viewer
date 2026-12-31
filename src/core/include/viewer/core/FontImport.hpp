#pragma once

#include "viewer/core/ContentRegistry.hpp"
#include "viewer/core/Font.hpp"
#include "viewer/core/Vfs.hpp"

#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

/// Putting a font that people have (.ttf, .otf…) into a game: into a font of its own format, or onto the sheets of letters that it
/// draws texts from. For the app, the command line and the server for assistants.
namespace viewer::fonts {

/// A file of the game that another font can go into.
struct ImportTarget {
    const VfsNode* file = nullptr;   ///< The font. Of sheets: the table that says where the letters are.
    const VfsNode* sheets = nullptr; ///< The file with the sheets, if it is a table.
    std::vector<SheetFontFormat::Entry> fonts; ///< Those in the table.
};
/// What a font for `node` goes into: itself, or, for a pack of sheets, the table that belongs to it. Nothing: no font can.
[[nodiscard]] std::optional<ImportTarget> importTarget(const Vfs& vfs, const ContentRegistry& content, const VfsNode& node);

struct Import {
    std::vector<std::pair<const VfsNode*, ByteBuffer>> files; ///< What becomes of the game's files.
    std::vector<std::string> notes;                           ///< What the user should know.
};
/// The letters of the font in `file` for `target`. Of a table, for the fonts `which` in it.
[[nodiscard]] Result<Import> importFont(const Vfs& vfs, const ContentRegistry& content, const ImportTarget& target, const std::filesystem::path& file,
                                        std::span<const std::size_t> which = {});
/// The same as a new file, stored as `like` is, and called like `file`.
[[nodiscard]] Result<ByteBuffer> newFont(const Vfs& vfs, const ContentRegistry& content, const VfsNode& like, const std::filesystem::path& file,
                                         std::vector<std::string>& notes);

} // namespace viewer::fonts
