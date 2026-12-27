#pragma once

#include "viewer/core/Archive.hpp"
#include "viewer/core/RandomAccessFile.hpp"

#include <array>
#include <functional>
#include <map>
#include <memory>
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

    /// Two of the game's own archives: Blur refuses the one and ignores the other when they are changed. (Tried in the game;
    /// docs/formats/blur.md, "Writing".) The same files in any other folder can be changed.
    std::string lockReason() const override { return m_lock; }
    bool canReplace() const noexcept override { return m_lock.empty(); }
    /// The game takes some files of its root.pak from another archive, so that a change here does nothing.
    std::string refusal(std::size_t index, ByteSpan data) const override;
    /// Appends the newly encoded data at the end of the archive and re-points
    /// the entry's record at it (other entries are untouched).
    Result<ReplaceReport> replace(std::size_t index, ByteSpan data) const override;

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
    /// A file the way it lies in this archive.
    Result<ByteBuffer> encode(ByteSpan data) const;
    [[nodiscard]] std::string storageName() const;
    /// Finds out whether this is one of the archives that the game opens, and what that means for changes.
    void lookAtPlace();

    std::unique_ptr<RandomAccessFile> m_file;
    std::vector<ArchiveEntry> m_entries;
    std::vector<Slot> m_slots;

    std::uint32_t m_version = 0;
    std::uint32_t m_alignment = 0;
    std::uint16_t m_flags = 0;
    Storage m_storage = Storage::Stored;
    std::uint32_t m_entryStride = 0;
    std::uint32_t m_directoryCount = 0;
    std::uint32_t m_nameTableSize = 0;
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
