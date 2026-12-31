#pragma once

#include "viewer/core/Archive.hpp"
#include "viewer/core/Hash.hpp"
#include "viewer/core/RandomAccessFile.hpp"

#include <array>
#include <functional>
#include <iosfwd>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace viewer::games::blur {

/// Blur's "2KAP" package format (cache/*.pak). See docs/formats/blur.md.
class PakArchive final : public Archive {
public:
    static Result<std::unique_ptr<PakArchive>> open(const std::filesystem::path& path);

    std::string_view formatName() const noexcept override { return "Blur PAK"; }
    const std::filesystem::path& path() const noexcept override { return m_file->path(); }
    std::span<const ArchiveEntry> entries() const noexcept override { return m_entries; }
    Result<ByteBuffer> read(std::size_t index) const override;
    /// Uncompressed entries (e.g. streaming audio banks) are read in place.
    Result<std::shared_ptr<const ByteSource>> openEntry(std::size_t index) const override;
    PropertyList describeEntry(std::size_t index) const override;
    PropertyList describe() const override;
    /// Those that change() made. The game's own (boot.pak has the folders of root.pak, too) aren't worth showing.
    std::span<const std::string> emptyFolders() const noexcept override { return m_emptyFolders; }

    /// Two of the game's own archives: Blur refuses the one and ignores the other when they are changed. (Tried in the game;
    /// docs/formats/blur.md, "Writing".) The same files in any other folder can be changed.
    std::string lockReason() const override { return m_lock; }
    bool canReplace() const noexcept override { return m_lock.empty(); }
    Result<ByteBuffer> readStart(std::size_t index, std::size_t count) const override;
    /// The game takes some files of its root.pak from another archive, so that a change here does nothing.
    std::string refusal(std::size_t index, ByteSpan data) const override;
    /// Writes the newly encoded data into a gap or at the end of the archive and re-points
    /// the entry's record at it (other entries are untouched).
    Result<ReplaceReport> replace(std::size_t index, ByteSpan data) const override;
    /// Files and folders can come and go (not in the older version 1, which only holds the game's effects).
    bool canChange() const noexcept override { return m_lock.empty() && m_version >= 2 && m_entryStride > 0; }
    /// Files that are stored as they are can also be changed in single places: then only those are written.
    bool canPatch() const noexcept override { return canChange(); }
    Result<ReplaceReport> change(std::span<const ArchiveChange> changes) const override;
    std::uint64_t wastedBytes() const override;
    Result<ReplaceReport> compact() const override;

    /// Blur's name hash: CRC-32 without the final inversion over the lower-case
    /// in-archive path with backslashes, e.g. `\models\cars\a.model`. The file
    /// table is sorted by it (the game binary-searches it).
    static std::uint32_t nameHash(std::string_view archivePath) noexcept;
    /// Blur's content hash: the 32-bit sum of `~crc32(block)` over every
    /// 32 KiB block of the uncompressed data.
    static std::uint32_t contentHash(ByteSpan data) noexcept;

private:
    /// Format-specific data kept alongside each public ArchiveEntry.
    struct Slot {
        std::uint64_t entryOffset = 0; ///< File offset of this entry's table record.
        std::uint64_t dataOffset = 0;
        std::uint32_t storedSize = 0; ///< v2: stored size; v1: zlib size after the u32 prefix.
        std::uint32_t hash = 0;
        std::uint32_t nameHash = 0;
        std::array<std::byte, 20> digest{};
        bool hasDigest = false;
    };

    /// How all files of the archive are stored, as the low byte of its flags says it.
    enum class Storage { Stored = 1, Zlib = 2, ChunkedDeflate = 4 };

    PakArchive() = default;
    Result<ByteBuffer> readChunked(ByteSpan raw, std::size_t size) const;
    [[nodiscard]] std::string storageName() const;
    void findEmptyFolders();
    /// Finds out whether this is one of the archives that the game opens, and what that means for changes.
    void lookAtPlace();
    /// Why a change of the file at `path` would do nothing, or nothing.
    [[nodiscard]] std::string refusalOf(std::string_view path) const;

    // Changing it (PakChange.cpp)
    class Room;
    struct Contents;
    [[nodiscard]] Room usedRoom() const;
    /// The names and the table of files in `file`, in short. Whatever is changed shows in there, also other contents of a file: they lie in another place
    /// and have another date.
    [[nodiscard]] Result<hash::Sha1Digest> digestOfHead(const RandomAccessFile& file) const;
    /// An error when the archive on the disk isn't the one any more that was opened. This object only knows where that one had its gaps: what it writes
    /// could land in the middle of what another change has just put there.
    [[nodiscard]] Result<void> checkUnchanged() const;
    /// Where the table of files ends.
    [[nodiscard]] std::uint64_t headSize() const noexcept { return m_tableOffset + 8 + std::uint64_t{m_records} * m_entryStride; }
    /// A file the way it lies in this archive, unless its files are stored as they are.
    Result<ByteBuffer> encode(ByteSpan data) const;
    Result<std::uint64_t> store(std::ostream& out, Room& room, ByteSpan data, std::span<std::byte> record) const;
    /// Where the next file begins behind the data of entry `index`, or the end of the numbers when it is the last one. Nothing when another entry has the
    /// same data.
    [[nodiscard]] std::optional<std::uint64_t> roomBehind(std::size_t index) const;
    /// contentHash() of entry `index` with `patch` in it: only the blocks in which something changes are read.
    [[nodiscard]] Result<std::uint32_t> patchedHash(std::size_t index, const FilePatch& patch) const;
    /// Changes entry `index` where it lies: what comes behind its old end at once, and what changes in the old data goes into `last`, for when all else is
    /// written. Nothing when it can't stay there.
    Result<bool> patchInPlace(std::ostream& out, Room& room, std::size_t index, const FilePatch& patch, std::span<std::byte> record,
                              std::vector<FilePatch::Piece>& last) const;
    Result<void> copyData(std::ostream& out, std::uint64_t from, std::uint64_t to, std::uint64_t size) const;
    Result<void> write(const std::function<Result<void>(std::fstream&)>& job) const;
    Result<void> apply(Contents& contents, const ArchiveChange& change) const;
    /// The lists that say what the sound graphs need (SoundGraphs.hpp), as far as they are other ones with these contents.
    [[nodiscard]] std::map<std::string, ByteBuffer> listsAlong(const Contents& contents) const;
    void warnOfSignature(ReplaceReport& report) const;

    std::unique_ptr<RandomAccessFile> m_file;
    hash::Sha1Digest m_head{}; ///< digestOfHead() when it was opened.
    std::vector<ArchiveEntry> m_entries;
    std::vector<Slot> m_slots;

    std::uint32_t m_version = 0;
    std::uint32_t m_alignment = 0;
    std::uint16_t m_flags = 0;
    Storage m_storage = Storage::Stored;
    std::uint32_t m_entryStride = 0;
    std::uint32_t m_nameTableSize = 0;
    std::uint64_t m_namesOffset = 0;
    std::uint64_t m_tableOffset = 0;
    std::uint32_t m_records = 0; ///< In the table, those of folders included.
    std::map<std::string, std::uint64_t> m_folders; ///< With the date of their record: only those that change() made have one.
    std::vector<std::string> m_emptyFolders;
    std::string m_lock;
    std::map<std::string, std::string, std::less<>> m_takenFrom; ///< Path -> the archive with the copy that counts.
};

/// Registers PakArchive with the content registry.
class PakFormat final : public ArchiveFormat {
public:
    std::string_view name() const noexcept override { return "Blur PAK"; }
    std::vector<std::string> extensions() const override { return {"pak"}; }
    bool probe(ByteSpan header, const std::filesystem::path& path) const override;
    Result<std::unique_ptr<Archive>> open(const std::filesystem::path& path) const override;
};

} // namespace viewer::games::blur
