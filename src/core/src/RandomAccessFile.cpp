#include "viewer/core/RandomAccessFile.hpp"

#include <algorithm>
#include <fstream>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace viewer {

namespace {

std::string displayPath(const std::filesystem::path& p)
{
    auto u8 = p.u8string();
    return {reinterpret_cast<const char*>(u8.data()), u8.size()};
}

} // namespace

Result<std::unique_ptr<RandomAccessFile>> RandomAccessFile::open(const std::filesystem::path& path)
{
    std::unique_ptr<RandomAccessFile> file(new RandomAccessFile());
    file->m_path = path;
#ifdef _WIN32
    // Other programs may write to it, rename it and put another file in its place meanwhile.
    HANDLE h = ::CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                             OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_RANDOM_ACCESS, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        return fail(ErrorCode::Io, "cannot open '{}' (error {})", displayPath(path), ::GetLastError());
    LARGE_INTEGER size{};
    if (!::GetFileSizeEx(h, &size)) {
        ::CloseHandle(h);
        return fail(ErrorCode::Io, "cannot query size of '{}'", displayPath(path));
    }
    file->m_handle = h;
    file->m_size = static_cast<std::uint64_t>(size.QuadPart);
#else
    int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return fail(ErrorCode::Io, "cannot open '{}'", displayPath(path));
    struct stat st{};
    if (::fstat(fd, &st) != 0) {
        ::close(fd);
        return fail(ErrorCode::Io, "cannot stat '{}'", displayPath(path));
    }
    file->m_fd = fd;
    file->m_size = static_cast<std::uint64_t>(st.st_size);
#endif
    return file;
}

RandomAccessFile::~RandomAccessFile()
{
#ifdef _WIN32
    if (m_handle)
        ::CloseHandle(static_cast<HANDLE>(m_handle));
#else
    if (m_fd >= 0)
        ::close(m_fd);
#endif
}

Result<void> RandomAccessFile::readAt(std::uint64_t offset, std::span<std::byte> out) const
{
    if (offset > m_size || out.size() > m_size - offset)
        return fail(ErrorCode::OutOfBounds, "read of {} bytes at {} exceeds file size {} ('{}')", out.size(),
                    offset, m_size, displayPath(m_path));

    std::size_t done = 0;
    while (done < out.size()) {
        const std::uint64_t pos = offset + done;
        // Single reads are capped at 1 GiB to fit the Win32 DWORD length.
        const std::size_t chunk = std::min<std::size_t>(out.size() - done, std::size_t{1} << 30);
#ifdef _WIN32
        OVERLAPPED ov{};
        ov.Offset = static_cast<DWORD>(pos & 0xFFFFFFFFu);
        ov.OffsetHigh = static_cast<DWORD>(pos >> 32);
        DWORD got = 0;
        if (!::ReadFile(static_cast<HANDLE>(m_handle), out.data() + done, static_cast<DWORD>(chunk), &got, &ov)
            || got == 0)
            return fail(ErrorCode::Io, "read failed at {} in '{}'", pos, displayPath(m_path));
#else
        const ssize_t got = ::pread(m_fd, out.data() + done, chunk, static_cast<off_t>(pos));
        if (got <= 0)
            return fail(ErrorCode::Io, "read failed at {} in '{}'", pos, displayPath(m_path));
#endif
        done += static_cast<std::size_t>(got);
    }
    return {};
}

Result<ByteBuffer> RandomAccessFile::read(std::uint64_t offset, std::size_t count) const
{
    ByteBuffer buffer(count);
    if (auto r = readAt(offset, buffer); !r)
        return std::unexpected(r.error());
    return buffer;
}

Result<ByteBuffer> readFile(const std::filesystem::path& path, std::uint64_t limit)
{
    auto file = RandomAccessFile::open(path);
    if (!file)
        return std::unexpected(file.error());
    const auto count = static_cast<std::size_t>(std::min((*file)->size(), limit));
    return (*file)->read(0, count);
}

Result<void> writeFile(const std::filesystem::path& path, ByteSpan data)
{
    std::error_code ec;
    if (path.has_parent_path())
        std::filesystem::create_directories(path.parent_path(), ec);
    if (ec && std::filesystem::is_directory(path.parent_path()))
        ec.clear(); // another thread made it at the same moment
    if (ec)
        return fail(ErrorCode::Io, "cannot create folder '{}': {}", displayPath(path.parent_path()),
                    ec.message());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out)
        return fail(ErrorCode::Io, "cannot create '{}'", displayPath(path));
    out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
    out.close(); // the last piece is written here: a full disk only shows now
    if (!out) {
        std::filesystem::remove(path, ec); // half a file is of no use
        return fail(ErrorCode::Io, "write failed for '{}' (is the disk full?)", displayPath(path));
    }
    return {};
}

namespace {

/// The name for a new file that is to take the place of the one at `path`. Beside it, so that it is on the same disk. The name is
/// free, or left over from an interrupted attempt.
std::filesystem::path nameForNew(const std::filesystem::path& path)
{
    std::filesystem::path fresh = path;
    fresh += ".new";
    return fresh;
}

} // namespace

std::error_code moveTo(const std::filesystem::path& from, const std::filesystem::path& to)
{
    std::error_code ec;
#ifdef _WIN32
    constexpr DWORD kBusy[] = {ERROR_SHARING_VIOLATION, ERROR_LOCK_VIOLATION, ERROR_ACCESS_DENIED};
    constexpr DWORD kLenient = REPLACEFILE_IGNORE_MERGE_ERRORS | REPLACEFILE_IGNORE_ACL_ERRORS;
    for (int tries = 0; tries < 25; ++tries) {
        if (tries > 0)
            ::Sleep(80);
        // Unlike a rename, the first works while the old file is open here, and keeps its rights and its day of birth.
        if (::ReplaceFileW(to.c_str(), from.c_str(), nullptr, kLenient, nullptr, nullptr) || ::MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING))
            return {};
        const DWORD error = ::GetLastError();
        ec = std::error_code(static_cast<int>(error), std::system_category());
        if (std::ranges::find(kBusy, error) == std::end(kBusy))
            break;
    }
#else
    std::filesystem::rename(from, to, ec);
#endif
    return ec;
}

Result<void> takePlace(const std::filesystem::path& fresh, const std::filesystem::path& path)
{
    std::error_code ec = moveTo(fresh, path);
    if (!ec)
        return {};
    const std::string why = ec.message();
    std::filesystem::remove(fresh, ec);
    return fail(ErrorCode::Io, "could not write '{}' (is another program using it?): {}", displayPath(path), why);
}

namespace {

/// A file can have several names (hard links), and whoever writes into it changes it under all of them. Gives this name a file of
/// its own.
Result<void> separate(const std::filesystem::path& path)
{
    std::error_code ec;
    if (const auto names = std::filesystem::hard_link_count(path, ec); ec || names < 2)
        return {};
    const std::filesystem::path fresh = nameForNew(path);
    if (std::filesystem::copy_file(path, fresh, std::filesystem::copy_options::overwrite_existing, ec))
        return takePlace(fresh, path);
    const std::string why = ec.message();
    std::filesystem::remove(fresh, ec);
    return fail(ErrorCode::Io, "'{}' is the same file as another one, and there can't be a copy of its own to change: {}", displayPath(path), why);
}

} // namespace

Result<void> replaceFile(const std::filesystem::path& path, ByteSpan data)
{
    const std::filesystem::path fresh = nameForNew(path);
    if (auto ok = writeFile(fresh, data); !ok) {
        std::error_code ec;
        if (std::filesystem::is_regular_file(fresh, ec))
            std::filesystem::remove(fresh, ec);
        return ok;
    }
    return takePlace(fresh, path);
}

bool isBeingWritten(const std::filesystem::path& path) noexcept
{
#ifdef _WIN32
    // Asking to be the only one that may write fails while somebody else does.
    HANDLE h = ::CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                             FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        return ::GetLastError() == ERROR_SHARING_VIOLATION;
    ::CloseHandle(h);
#else
    (void)path;
#endif
    return false;
}

ScopedWritable::ScopedWritable(std::filesystem::path path) : m_path(std::move(path))
{
    namespace fs = std::filesystem;
    std::error_code ec;
    const auto perms = fs::status(m_path, ec).permissions();
    if (ec) {
        m_status = fail(ErrorCode::Io, "cannot access '{}': {}", displayPath(m_path), ec.message());
        return;
    }
    if ((perms & fs::perms::owner_write) == fs::perms::none) {
        // On Windows this clears the FILE_ATTRIBUTE_READONLY flag.
        fs::permissions(m_path, fs::perms::owner_write, fs::perm_options::add, ec);
        if (ec) {
            m_status = fail(ErrorCode::Io, "'{}' is read-only and could not be unlocked: {}", displayPath(m_path),
                            ec.message());
            return;
        }
        m_wasReadOnly = true;
    }
    m_status = separate(m_path);
}

ScopedWritable::~ScopedWritable()
{
    if (m_wasReadOnly) {
        std::error_code ec;
        std::filesystem::permissions(m_path, std::filesystem::perms::owner_write,
                                     std::filesystem::perm_options::remove, ec);
    }
}

std::filesystem::path backupPathFor(const std::filesystem::path& file, const std::filesystem::path& root)
{
    namespace fs = std::filesystem;
    if (!root.empty()) {
        const fs::path rel = file.lexically_normal().lexically_relative(root.lexically_normal());
        if (!rel.empty() && *rel.begin() != ".." && rel.is_relative())
            return root / kBackupFolder / rel;
    }
    return file.parent_path() / kBackupFolder / file.filename();
}

std::filesystem::path legacyBackupPathFor(const std::filesystem::path& file)
{
    auto backup = file;
    backup += ".bak";
    return backup;
}

std::filesystem::path findBackup(const std::filesystem::path& file, const std::filesystem::path& root)
{
    std::error_code ec;
    for (const auto& candidate : {backupPathFor(file, root), legacyBackupPathFor(file)})
        if (std::filesystem::is_regular_file(candidate, ec))
            return candidate;
    return {};
}

Result<std::filesystem::path> ensureBackup(const std::filesystem::path& file, const std::filesystem::path& root)
{
    namespace fs = std::filesystem;
    if (fs::path existing = findBackup(file, root); !existing.empty())
        return existing;
    const fs::path backup = backupPathFor(file, root);
    std::error_code ec;
    fs::create_directories(backup.parent_path(), ec);
    if (ec)
        return fail(ErrorCode::Io, "could not create the backup folder '{}': {}", displayPath(backup.parent_path()),
                    ec.message());

    // Copy to a temporary name first so an interrupted copy never looks like a valid backup.
    fs::path temp = backup;
    temp += ".tmp";
    fs::copy_file(file, temp, fs::copy_options::overwrite_existing, ec);
    if (!ec)
        ec = moveTo(temp, backup);
    if (ec) {
        const std::string why = ec.message();
        fs::remove(temp, ec);
        return fail(ErrorCode::Io, "could not back up '{}': {}", displayPath(file), why);
    }
    return backup;
}

Result<void> restoreBackup(const std::filesystem::path& file, const std::filesystem::path& root)
{
    namespace fs = std::filesystem;
    const fs::path backup = findBackup(file, root);
    if (backup.empty())
        return fail(ErrorCode::NotFound, "no backup exists for '{}'", displayPath(file));
    const ScopedWritable writable(file);
    if (!writable.status())
        return std::unexpected(writable.status().error());

    // Stream copy rather than CopyFile: it coexists with read handles that
    // other parts of the app may still hold on the archive.
    std::ifstream in(backup, std::ios::binary);
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    if (!in || !out)
        return fail(ErrorCode::Io, "could not restore '{}' (in use?)", displayPath(file));
    std::vector<char> buffer(4 << 20);
    while (in) {
        in.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        out.write(buffer.data(), in.gcount());
    }
    out.close();
    if (!out || in.bad())
        return fail(ErrorCode::Io, "could not restore '{}': write failed", displayPath(file));
    return {};
}

} // namespace viewer
