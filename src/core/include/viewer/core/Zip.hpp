#pragma once

#include "viewer/core/ByteSource.hpp"
#include "viewer/core/Error.hpp"

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace viewer {

/// A .zip file, read a piece at a time: for formats that are a .zip under a name of their own. Files in it can be
/// stored as they are or deflated, as every program writes them. Reading works from several threads at once.
class ZipFile {
public:
    struct Entry {
        std::string path; ///< Normalised, see normalizeArchivePath.
        std::uint64_t size = 0;
        std::uint64_t packedSize = 0;
        std::uint64_t headerOffset = 0; ///< Where its own header is, which its data follows.
        std::uint32_t checksum = 0;     ///< CRC-32 of its contents.
        std::uint16_t method = 0;       ///< 0 stored, 8 deflated.
        bool encrypted = false;
        std::optional<std::chrono::system_clock::time_point> modified;
    };

    /// Reads the list of files. Folders are left out, and so are paths that lead out of the archive ("../x").
    [[nodiscard]] static Result<ZipFile> open(std::shared_ptr<const ByteSource> source);

    [[nodiscard]] const std::vector<Entry>& entries() const noexcept { return m_entries; }
    /// The file at `path` (in any case), or null.
    [[nodiscard]] const Entry* find(std::string_view path) const;

    /// A file's contents, checked against its checksum.
    [[nodiscard]] Result<ByteBuffer> read(const Entry& entry) const;
    /// Where its data starts in the .zip.
    [[nodiscard]] Result<std::uint64_t> dataOffset(const Entry& entry) const;

    /// "deflate", "stored"…
    [[nodiscard]] static std::string methodName(const Entry& entry);

private:
    std::shared_ptr<const ByteSource> m_source;
    std::vector<Entry> m_entries;
};

/// Whether a file starts like a .zip.
[[nodiscard]] bool looksLikeZip(ByteSpan header) noexcept;

} // namespace viewer
