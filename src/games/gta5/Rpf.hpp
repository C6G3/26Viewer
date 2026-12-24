#pragma once

#include "Cipher.hpp"

#include "viewer/core/Bytes.hpp"
#include "viewer/core/Error.hpp"
#include "viewer/core/RandomAccessFile.hpp"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace viewer::games::gta5 {

/// How an archive's table of contents is locked.
enum class RpfLock : std::uint32_t {
    None = 0,          ///< Made by some mod tools.
    Open = 0x4E45504F, ///< "OPEN": what mod tools write. The game takes it with a mod loader only.
    Aes = 0x0FFFFFF9,
    Ng = 0x0FEFFFFF, ///< Nearly all of the game's own.
};
[[nodiscard]] std::string_view lockName(RpfLock lock) noexcept;

/// Archives are divided into blocks of this many bytes; files begin at one.
inline constexpr std::uint64_t kRpfBlock = 512;
[[nodiscard]] constexpr std::uint64_t blocksFor(std::uint64_t bytes) noexcept
{
    return (bytes + kRpfBlock - 1) / kRpfBlock;
}

/// One line of an archive's table of contents (16 bytes in the file).
struct RpfRecord {
    enum class Kind : std::uint8_t { Folder, Binary, Resource };
    Kind kind = Kind::Folder;
    bool locked = false;           ///< Its contents are encrypted, too.
    std::uint32_t name = 0;        ///< Where its name begins in RpfDirectory::names.
    std::uint32_t block = 0;       ///< Files: first block, counted from the start of the archive.
    std::uint32_t stored = 0;      ///< Files: bytes in the archive.
    std::uint32_t size = 0;        ///< Binary files: bytes when unpacked.
    bool packed = false;           ///< Binary files: compressed.
    std::uint32_t systemFlags = 0; ///< Resources: sizes of their two blocks of memory (PageFlags).
    std::uint32_t graphicsFlags = 0;
    std::uint32_t first = 0; ///< Folders: number of the first record in it…
    std::uint32_t count = 0; ///< …and how many there are.
};

/// An archive's table of contents.
struct RpfDirectory {
    std::string name;        ///< The archive's file name; its key depends on it.
    std::uint64_t start = 0; ///< Where the archive begins in the file on disk (archives lie in archives).
    std::uint64_t size = 0;
    RpfLock lock = RpfLock::Open;
    std::vector<RpfRecord> records; ///< The first one is the top folder.
    std::string names;              ///< All names, each with a 0 behind it.

    [[nodiscard]] std::string_view nameOf(const RpfRecord& record) const noexcept
    {
        return record.name < names.size() ? std::string_view(names.data() + record.name) : std::string_view{};
    }
};

/// True if the bytes begin like an archive of GTA V.
[[nodiscard]] bool startsLikeRpf(ByteSpan data) noexcept;

/// Reads the table of contents of the archive that begins at `start`. `keys` are only needed when it is
/// locked and may be null.
[[nodiscard]] Result<RpfDirectory> readDirectory(const RandomAccessFile& file, std::uint64_t start,
                                                 std::uint64_t size, std::string name, const GameKeys* keys);

/// The bytes of a table of contents, unlocked: header, records, names, filled up to a whole block.
/// Names are written anew, so the records' `name` may change.
[[nodiscard]] Result<ByteBuffer> writeDirectory(RpfDirectory& directory);

/// An archive with nothing in it.
[[nodiscard]] ByteBuffer emptyRpf();

} // namespace viewer::games::gta5
