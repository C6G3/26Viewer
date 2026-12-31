#pragma once

#include "viewer/core/Bytes.hpp"
#include "viewer/core/Error.hpp"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string_view>
#include <system_error>

namespace viewer {

/// A read-only file that supports positional reads from many threads at once.
///
/// Archives are opened once and then read concurrently (preview + background
/// extraction). Positional reads (ReadFile with an OVERLAPPED offset on
/// Windows, pread elsewhere) avoid a shared seek pointer, so no locking is needed.
class RandomAccessFile {
public:
    static Result<std::unique_ptr<RandomAccessFile>> open(const std::filesystem::path& path);

    ~RandomAccessFile();
    RandomAccessFile(const RandomAccessFile&) = delete;
    RandomAccessFile& operator=(const RandomAccessFile&) = delete;

    [[nodiscard]] std::uint64_t size() const noexcept { return m_size; }
    [[nodiscard]] const std::filesystem::path& path() const noexcept { return m_path; }

    /// Fills `out` completely from `offset`, or fails.
    Result<void> readAt(std::uint64_t offset, std::span<std::byte> out) const;

    /// Reads `count` bytes from `offset` into a new buffer.
    Result<ByteBuffer> read(std::uint64_t offset, std::size_t count) const;

private:
    RandomAccessFile() = default;

    std::filesystem::path m_path;
    std::uint64_t m_size = 0;
#ifdef _WIN32
    void* m_handle = nullptr;
#else
    int m_fd = -1;
#endif
};

/// Reads a whole file (or at most `limit` bytes of it) into memory.
Result<ByteBuffer> readFile(const std::filesystem::path& path, std::uint64_t limit = UINT64_MAX);

/// Writes a buffer to disk, creating parent directories as needed.
Result<void> writeFile(const std::filesystem::path& path, ByteSpan data);

/// Puts new contents in the place of a file in one step: when it is interrupted the file is as it was, and whoever
/// has it open (RandomAccessFile) goes on reading the old contents.
Result<void> replaceFile(const std::filesystem::path& path, ByteSpan data);

/// The last step of it: the file `fresh`, which lies in the same folder, becomes the one at `path`. When that fails, `fresh`
/// is deleted.
Result<void> takePlace(const std::filesystem::path& fresh, const std::filesystem::path& path);

/// Gives a file or a folder another name. A file that is called so already goes. Virus scanners look into everything that was just
/// written, and nobody can move it as long as they do: then this waits, up to two seconds.
[[nodiscard]] std::error_code moveTo(const std::filesystem::path& from, const std::filesystem::path& to);

/// Whether another program has this file open to write to it. Only known on Windows, elsewhere always false.
[[nodiscard]] bool isBeingWritten(const std::filesystem::path& path) noexcept;

/// Makes a file writable for the lifetime of the object, then restores its
/// read-only flag. Game installs often mark their archives read-only.
/// If the file has other names, too (hard links), it is a file of its own afterwards: Blur Map Builder's folder "rebrn" can have
/// the very files of the game's folder "cache", and those must not change along.
class ScopedWritable {
public:
    explicit ScopedWritable(std::filesystem::path path);
    ~ScopedWritable();
    ScopedWritable(const ScopedWritable&) = delete;
    ScopedWritable& operator=(const ScopedWritable&) = delete;

    /// Error if the file could not be made writable.
    [[nodiscard]] const Result<void>& status() const noexcept { return m_status; }

private:
    std::filesystem::path m_path;
    bool m_wasReadOnly = false;
    Result<void> m_status;
};

/// The folder originals are kept in, inside the game folder ("backup").
inline constexpr std::string_view kBackupFolder = "backup";

/// Where the untouched original of `file` is kept: `<root>/backup/<its path
/// under root>` when `file` is inside `root` (the game folder), otherwise
/// `<file's folder>/backup/<file name>`.
[[nodiscard]] std::filesystem::path backupPathFor(const std::filesystem::path& file,
                                                  const std::filesystem::path& root = {});

/// Where earlier versions kept it: "<file>.bak" beside it (still recognised).
[[nodiscard]] std::filesystem::path legacyBackupPathFor(const std::filesystem::path& file);

/// The backup that exists for `file` (the backup folder first, then a .bak), or empty.
[[nodiscard]] std::filesystem::path findBackup(const std::filesystem::path& file,
                                               const std::filesystem::path& root = {});

/// Copies `file` to its backup path unless a backup already exists (an
/// existing backup is the true original and is never overwritten).
/// Returns the backup path.
Result<std::filesystem::path> ensureBackup(const std::filesystem::path& file, const std::filesystem::path& root = {});

/// Copies the backup back over `file`. The file must not be open elsewhere.
Result<void> restoreBackup(const std::filesystem::path& file, const std::filesystem::path& root = {});

} // namespace viewer
