#pragma once

#include "viewer/core/ByteSource.hpp"
#include "viewer/core/Bytes.hpp"
#include "viewer/core/Error.hpp"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace viewer {

/// A name/value pair shown in the UI's "Properties" panel.
struct Property {
    std::string name;
    std::string value;
    /// How much that is of the most it can be, 0 to 1: drawn as a bar where there is room for one.
    std::optional<float> level{};
    /// The colour the value names (0xRRGGBB), to be shown beside it.
    std::optional<std::uint32_t> color{};
};
using PropertyList = std::vector<Property>;

/// One file stored in an archive.
struct ArchiveEntry {
    /// Normalised path: forward slashes, no leading slash ("models/cars/a.model").
    std::string path;
    std::uint64_t size = 0;       ///< Uncompressed size in bytes.
    std::uint64_t packedSize = 0; ///< Size as stored in the archive.
    std::optional<std::chrono::system_clock::time_point> modified;
    /// Another number once the file is written anew: from where it lies in the archive and, if there is one,
    /// its checksum.
    std::uint64_t stamp = 0;
};

/// Outcome of replacing a file's contents on disk.
struct ReplaceReport {
    std::string storage;           ///< How the new data was written ("chunked deflate", ...).
    std::uint64_t storedSize = 0;  ///< Bytes written for the entry.
    std::filesystem::path backup;  ///< Existing backup of the original file (empty if none).
    std::vector<std::string> along; ///< Other files that had to follow this change: "audio/datbanklists.wbl".
    std::vector<std::string> warnings;
};

/// Other contents for a file that is there, told by what is different in them: a bank with all the music of a game gets one more song, say, without
/// anybody reading or writing the rest of it.
struct FilePatch {
    struct Piece {
        std::uint64_t at = 0;
        ByteBuffer data;
    };
    std::uint64_t size = 0;    ///< Of the file afterwards.
    std::vector<Piece> pieces; ///< In the order of their places, and none on top of another. Behind the old end, what no piece says is 0.

    /// The whole file.
    [[nodiscard]] ByteBuffer appliedTo(ByteBuffer original) const;
};

/// One change to what an archive holds (see Archive::change).
struct ArchiveChange {
    enum class Kind {
        Write,     ///< Puts a file at `path`, in the place of one that is there. Makes the folders it needs.
        AddFolder, ///< Makes an empty folder.
        Remove,    ///< Takes out a file, or a folder with everything in it.
        Rename,    ///< Gives the file or folder at `path` the name `name`.
        Patch,     ///< Changes some places of the file at `path`. Only for archives that canPatch(); pack::change() takes care of the others.
    };
    Kind kind = Kind::Write;
    std::string path; ///< Inside the archive, with forward slashes.
    std::string name; ///< Rename: the new name, without a path.
    ByteBuffer data;  ///< Write: the file's contents.
    FilePatch patch{};
};

/// An opened archive. Implementations must allow read() from several threads
/// at once (the UI previews while a background job extracts).
class Archive {
public:
    virtual ~Archive() = default;

    [[nodiscard]] virtual std::string_view formatName() const noexcept = 0;
    [[nodiscard]] virtual const std::filesystem::path& path() const noexcept = 0;
    [[nodiscard]] virtual std::span<const ArchiveEntry> entries() const noexcept = 0;

    /// Returns the fully decompressed contents of entry `index`.
    [[nodiscard]] virtual Result<ByteBuffer> read(std::size_t index) const = 0;

    /// The first `count` bytes of entry `index`, or all if it has fewer: enough to tell what it is. The default unpacks
    /// the whole entry for them; formats override this.
    [[nodiscard]] virtual Result<ByteBuffer> readStart(std::size_t index, std::size_t count) const;

    /// Random access to entry `index` without necessarily loading all of it.
    /// The default reads the whole entry once; formats override this for
    /// entries stored uncompressed. The source must not outlive the archive.
    [[nodiscard]] virtual Result<std::shared_ptr<const ByteSource>> openEntry(std::size_t index) const;

    /// Folders with nothing in them, for formats that keep those.
    [[nodiscard]] virtual std::span<const std::string> emptyFolders() const noexcept { return {}; }

    /// The archive stored as entry `index`, opened in place: some formats hold
    /// archives in archives (GTA V's .rpf). Null for an ordinary file.
    [[nodiscard]] virtual Result<std::unique_ptr<Archive>> openNested(std::size_t /*index*/) const { return nullptr; }

    /// Format-specific details about one entry (compression, hashes, ...).
    [[nodiscard]] virtual PropertyList describeEntry(std::size_t /*index*/) const { return {}; }
    /// Format-specific details about the archive as a whole.
    [[nodiscard]] virtual PropertyList describe() const { return {}; }

    /// True for an archive that also is one thing to look at: a car, say, in one file with its pictures and sounds.
    /// It opens like any other archive; to show it as that thing, decoders get the archive's own bytes.
    [[nodiscard]] virtual bool isBundle() const noexcept { return false; }
    /// The picture file (.png, .jpg…) that stands for a bundle, like a car's logo. Empty: it has none.
    [[nodiscard]] virtual ByteBuffer emblem() const { return {}; }

    /// Why this archive stays as it is: the game doesn't start with a change in it, say, or ignores it. canReplace() and
    /// canChange() are false then. Nothing: there is no such reason.
    [[nodiscard]] virtual std::string lockReason() const { return {}; }

    /// True if this format implements replace().
    [[nodiscard]] virtual bool canReplace() const noexcept { return false; }

    /// Writes new contents for entry `index` into the archive file on disk,
    /// keeping the entry's name. Encodes the data the same way the original
    /// was stored. This object is NOT updated: re-open the archive afterwards. A format whose object only knows what the
    /// archive was like when it was opened refuses the next change until then.
    /// Callers are responsible for backups (see Vfs::replace).
    [[nodiscard]] virtual Result<ReplaceReport> replace(std::size_t /*index*/, ByteSpan /*data*/) const
    {
        return fail(ErrorCode::Unsupported, "{} archives cannot be modified yet", formatName());
    }

    /// Why `data` can't become the contents of entry `index`, or nothing: the archive wouldn't open any more, say.
    /// replace() refuses the same; this is to know it beforehand.
    [[nodiscard]] virtual std::string refusal(std::size_t /*index*/, ByteSpan /*data*/) const { return {}; }

    /// True if this format implements change(): files and folders can be added,
    /// renamed and taken out.
    [[nodiscard]] virtual bool canChange() const noexcept { return false; }

    /// True if change() knows what to do with a Patch.
    [[nodiscard]] virtual bool canPatch() const noexcept { return false; }

    /// Makes all of `changes` in the archive file on disk, or none when one of
    /// them can't be made. As with replace(), re-open the archive afterwards.
    [[nodiscard]] virtual Result<ReplaceReport> change(std::span<const ArchiveChange> /*changes*/) const
    {
        return fail(ErrorCode::Unsupported, "files can't be added to or removed from {} archives yet", formatName());
    }

    /// Bytes that changes left unused in the archive file, and writing it anew without them.
    [[nodiscard]] virtual std::uint64_t wastedBytes() const { return 0; }
    [[nodiscard]] virtual Result<ReplaceReport> compact() const
    {
        return fail(ErrorCode::Unsupported, "{} archives can't be tidied up", formatName());
    }

    /// Why this archive had better not be changed (it is the game's own, say), or nothing.
    [[nodiscard]] virtual std::string changeWarning() const { return {}; }
};

/// Recognises and opens one archive format. Registered by game modules (or
/// globally for formats shared by many games).
class ArchiveFormat {
public:
    virtual ~ArchiveFormat() = default;

    [[nodiscard]] virtual std::string_view name() const noexcept = 0;
    /// Lowercase extensions without the dot, e.g. {"pak"}.
    [[nodiscard]] virtual std::vector<std::string> extensions() const = 0;
    /// Cheap check on the first bytes of a file (up to 4 KiB are provided).
    [[nodiscard]] virtual bool probe(ByteSpan header, const std::filesystem::path& path) const = 0;
    [[nodiscard]] virtual Result<std::unique_ptr<Archive>> open(const std::filesystem::path& path) const = 0;
    /// The file of an archive with nothing in it, when this format can make new ones.
    [[nodiscard]] virtual std::optional<ByteBuffer> emptyArchive() const { return std::nullopt; }
    /// True if these files need the game to be shown whole: a car whose wheels are one of the game's, say.
    [[nodiscard]] virtual bool usesGameFiles() const noexcept { return false; }
};

/// Turns "\\Models\\a.model" or "/x//y" into "Models/a.model" / "x/y".
[[nodiscard]] std::string normalizeArchivePath(std::string_view raw);

/// Converts a Windows FILETIME (100ns ticks since 1601) to a time_point.
[[nodiscard]] std::optional<std::chrono::system_clock::time_point> fromFileTime(std::uint64_t ticks) noexcept;
/// The reverse of fromFileTime().
[[nodiscard]] std::uint64_t toFileTime(std::chrono::system_clock::time_point time) noexcept;

} // namespace viewer
