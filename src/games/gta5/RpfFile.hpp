#pragma once

#include "Rpf.hpp"

#include "viewer/core/Archive.hpp"
#include "viewer/core/ByteSource.hpp"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <shared_mutex>
#include <span>
#include <string>
#include <vector>

namespace viewer::games::gta5 {

/// One .rpf file on the disk with all the archives inside it. Everything that has the file open shares one
/// of these, so a change made through one archive is known to the others at once. All members may be called
/// from several threads.
class RpfFile : public std::enable_shared_from_this<RpfFile> {
public:
    /// An archive in the file: the names of the entries that lead to it ("x64/vehicles.rpf"). Empty: the
    /// file itself.
    using Inner = std::vector<std::string>;

    /// Opens a file, or returns the one that is open already (unless another program changed it since).
    static Result<std::shared_ptr<RpfFile>> open(const std::filesystem::path& path);

    [[nodiscard]] const std::filesystem::path& path() const noexcept { return m_path; }

    /// A copy of an archive's table of contents, and the number of changes the file had when it was made.
    struct Listing {
        RpfDirectory directory;
        std::uint64_t generation = 0;
    };
    [[nodiscard]] Result<Listing> list(const Inner& archive) const;

    /// A place in an archive: found by its number as long as nothing changed since `generation`, else by its
    /// path.
    struct Entry {
        std::uint32_t record = 0;
        std::uint64_t generation = 0;
        std::string_view path;
    };
    /// A file's contents, unlocked and unpacked. Resources come as files of their own: with the header
    /// ("RSC7"), and compressed as they are.
    [[nodiscard]] Result<ByteBuffer> read(const Inner& archive, const Entry& entry) const;
    /// The same for files that lie in the archive as they are, without reading all of it. Null for others.
    [[nodiscard]] Result<std::shared_ptr<const ByteSource>> slice(const Inner& archive, const Entry& entry) const;
    /// What the table of contents says about a file now.
    [[nodiscard]] Result<RpfRecord> record(const Inner& archive, const Entry& entry) const;

    /// Changes an archive on the disk. Locked archives on the way to it are unlocked (nobody but Rockstar can
    /// lock them); the game takes such files with a mod loader only.
    [[nodiscard]] Result<ReplaceReport> change(const Inner& archive, std::span<const ArchiveChange> changes);
    /// Writes the whole file anew without the gaps that changes leave behind.
    [[nodiscard]] Result<ReplaceReport> compact();
    /// True if the file still has the lock that only Rockstar can make: it is the game's own, never changed.
    [[nodiscard]] bool isLocked() const;
    /// Bytes compact() would save.
    [[nodiscard]] std::uint64_t wasted() const;

private:
    /// An archive whose table of contents has been read.
    struct Node {
        RpfDirectory directory;
        Node* parent = nullptr;
        std::uint32_t record = 0; ///< Its own record in `parent`.
        std::map<std::uint32_t, std::unique_ptr<Node>> children; ///< By record number.
    };
    struct Item;
    class Writer;

    explicit RpfFile(std::filesystem::path path) : m_path(std::move(path)) {}
    Result<void> load();
    /// Reads the archive in record `number` of `node`, unless that was done before.
    Result<Node*> child(Node& node, std::uint32_t number) const;
    Result<Node*> find(const Inner& archive) const;
    /// The same without reading anything: null when a table of contents on the way isn't known yet.
    [[nodiscard]] const Node* findRead(const Inner& archive) const;
    static Result<std::uint32_t> findRecord(const RpfDirectory& directory, std::string_view path);
    Result<std::uint32_t> findRecord(const Node& node, const Entry& entry) const;
    Result<ByteBuffer> readRecord(const Node& node, const RpfRecord& record, std::string_view name) const;
    Result<const GameKeys*> keys() const;
    /// Reads the tables of contents of all archives inside `node`.
    void readInner(Node& node) const;
    static std::uint64_t compactSize(const Node& node);
    Result<void> writeCompact(Node& node, std::ofstream& out, std::uint64_t start) const;
    [[nodiscard]] bool isCurrent() const;
    void rememberStamp();

    std::filesystem::path m_path;
    std::shared_ptr<const RandomAccessFile> m_reader;
    mutable std::shared_ptr<const GameKeys> m_keys;
    std::unique_ptr<Node> m_root;
    std::uint64_t m_generation = 0;
    std::uintmax_t m_fileSize = 0;
    std::filesystem::file_time_type m_fileTime{};
    mutable std::shared_mutex m_mutex;
};

} // namespace viewer::games::gta5
