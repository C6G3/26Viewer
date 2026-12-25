// Reading .zip files (https://pkware.cachefly.net/webdocs/casestudies/APPNOTE.TXT). The list of files is at the end:
//
//   per file   "PK" 03 04, 26 bytes about it, name, extra; then its data
//   the list   per file "PK" 01 02, 42 bytes about it (sizes, checksum, where the above is), name, extra, comment
//   the end    "PK" 05 06, 18 bytes (how many files, where the list is), comment

#include "viewer/core/Zip.hpp"

#include "viewer/core/Archive.hpp"
#include "viewer/core/Compression.hpp"
#include "viewer/core/FileTypes.hpp"
#include "viewer/core/Text.hpp"

#include <algorithm>
#include <ctime>
#include <ranges>

namespace viewer {

namespace {

constexpr std::uint32_t kFileHeader = 0x04034B50, kListEntry = 0x02014B50, kEnd = 0x06054B50;
constexpr std::size_t kFileHeaderSize = 30, kListEntrySize = 46, kEndSize = 22;
constexpr std::size_t kLongestComment = 0xFFFF;
constexpr std::uint16_t kStored = 0, kDeflated = 8;
/// Deflate can't make anything smaller than this many times. A file that says so is damaged, or wants all the memory.
constexpr std::uint64_t kBestRatio = 1032;

/// DOS date and time, as the clock on the wall showed it.
std::optional<std::chrono::system_clock::time_point> dosTime(std::uint16_t date, std::uint16_t time)
{
    if (date == 0)
        return std::nullopt;
    std::tm t{};
    t.tm_year = 80 + (date >> 9);
    t.tm_mon = ((date >> 5) & 15) - 1;
    t.tm_mday = date & 31;
    t.tm_hour = time >> 11;
    t.tm_min = (time >> 5) & 63;
    t.tm_sec = (time & 31) * 2;
    t.tm_isdst = -1;
    const std::time_t seconds = std::mktime(&t);
    return seconds == std::time_t{-1} ? std::nullopt
                                      : std::optional(std::chrono::system_clock::from_time_t(seconds));
}

/// A stored name as UTF-8. Old programs wrote it in the PC's own characters, which it doesn't say.
std::string nameOf(ByteSpan bytes)
{
    if (auto text = decodeText(bytes))
        return std::move(text->text);
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

bool leadsOut(std::string_view path)
{
    return path.contains(':')
           || std::ranges::any_of(std::views::split(path, '/'),
                                  [](const auto& part) { return std::string_view(part.begin(), part.end()) == ".."; });
}

} // namespace

bool looksLikeZip(ByteSpan header) noexcept
{
    if (header.size() < 4)
        return false;
    const auto magic = loadScalar<std::uint32_t>(header, 0);
    return magic == kFileHeader || magic == kEnd; // (an empty one is only the end)
}

Result<ZipFile> ZipFile::open(std::shared_ptr<const ByteSource> source)
{
    const std::uint64_t size = source->size();
    const auto tailSize = static_cast<std::size_t>(std::min<std::uint64_t>(size, kEndSize + kLongestComment));
    const auto tail = source->read(size - tailSize, tailSize);
    if (!tail)
        return std::unexpected(tail.error());
    std::optional<std::size_t> end;
    for (std::size_t back = kEndSize; back <= tailSize && !end; ++back)
        if (loadScalar<std::uint32_t>(*tail, tailSize - back) == kEnd)
            end = tailSize - back;
    if (!end)
        return fail(ErrorCode::InvalidFormat, "this isn't a .zip file, or its end is missing");

    const std::size_t count = loadScalar<std::uint16_t>(*tail, *end + 10);
    const std::uint64_t listSize = loadScalar<std::uint32_t>(*tail, *end + 12);
    const std::uint64_t listOffset = loadScalar<std::uint32_t>(*tail, *end + 16);
    if (count == 0xFFFF || listOffset == 0xFFFFFFFF)
        return fail(ErrorCode::Unsupported, ".zip files of more than 4 GB or 65,534 files can't be read");
    if (listOffset > size || listSize > size - listOffset)
        return fail(ErrorCode::InvalidFormat, "the .zip file is damaged (its list of files is past the end)");
    const auto list = source->read(listOffset, static_cast<std::size_t>(listSize));
    if (!list)
        return std::unexpected(list.error());

    ZipFile zip;
    zip.m_source = std::move(source);
    std::size_t at = 0;
    for (std::size_t i = 0; i < count; ++i) {
        const ByteSpan rest = ByteSpan(*list).subspan(at);
        if (rest.size() < kListEntrySize || loadScalar<std::uint32_t>(rest, 0) != kListEntry)
            return fail(ErrorCode::InvalidFormat, "the .zip file is damaged (file {} of its list)", i + 1);
        const std::size_t name = loadScalar<std::uint16_t>(rest, 28);
        const std::size_t whole = kListEntrySize + name + loadScalar<std::uint16_t>(rest, 30)
                                  + loadScalar<std::uint16_t>(rest, 32);
        if (whole > rest.size())
            return fail(ErrorCode::InvalidFormat, "the .zip file is damaged (file {} of its list)", i + 1);
        at += whole;

        const std::string raw = nameOf(rest.subspan(kListEntrySize, name));
        if (raw.ends_with('/') || raw.ends_with('\\')) // a folder
            continue;
        Entry e;
        e.path = normalizeArchivePath(raw);
        if (e.path.empty() || leadsOut(e.path))
            continue;
        e.encrypted = (loadScalar<std::uint16_t>(rest, 8) & 1) != 0;
        e.method = loadScalar<std::uint16_t>(rest, 10);
        e.modified = dosTime(loadScalar<std::uint16_t>(rest, 14), loadScalar<std::uint16_t>(rest, 12));
        e.checksum = loadScalar<std::uint32_t>(rest, 16);
        e.packedSize = loadScalar<std::uint32_t>(rest, 20);
        e.size = loadScalar<std::uint32_t>(rest, 24);
        e.headerOffset = loadScalar<std::uint32_t>(rest, 42);
        zip.m_entries.push_back(std::move(e));
    }
    return zip;
}

const ZipFile::Entry* ZipFile::find(std::string_view path) const
{
    const std::string wanted = toLower(normalizeArchivePath(path));
    const auto it = std::ranges::find_if(m_entries, [&](const Entry& e) { return toLower(e.path) == wanted; });
    return it == m_entries.end() ? nullptr : &*it;
}

Result<std::uint64_t> ZipFile::dataOffset(const Entry& entry) const
{
    const auto header = m_source->read(entry.headerOffset, kFileHeaderSize);
    if (!header)
        return std::unexpected(header.error());
    if (loadScalar<std::uint32_t>(*header, 0) != kFileHeader)
        return fail(ErrorCode::InvalidFormat, "'{}' isn't where the .zip file says it is", entry.path);
    return entry.headerOffset + kFileHeaderSize + loadScalar<std::uint16_t>(*header, 26)
           + loadScalar<std::uint16_t>(*header, 28);
}

Result<ByteBuffer> ZipFile::read(const Entry& entry) const
{
    if (entry.encrypted)
        return fail(ErrorCode::Unsupported, "'{}' is locked with a password", entry.path);
    if (entry.method != kStored && entry.method != kDeflated)
        return fail(ErrorCode::Unsupported, "'{}' is packed in a way that can't be read (method {})", entry.path,
                    entry.method);
    const bool possible = entry.method == kStored ? entry.size == entry.packedSize
                                                  : entry.size <= (entry.packedSize + 1) * kBestRatio;
    if (!possible)
        return fail(ErrorCode::InvalidFormat, "'{}' can't be {} bytes long, packed into {}", entry.path, entry.size,
                    entry.packedSize);
    const auto offset = dataOffset(entry);
    if (!offset)
        return std::unexpected(offset.error());
    auto packed = m_source->read(*offset, static_cast<std::size_t>(entry.packedSize));
    if (!packed)
        return std::unexpected(packed.error());

    ByteBuffer data;
    if (entry.method == kStored) {
        data = std::move(*packed);
    } else if (entry.size > 0) {
        if (auto ok = compression::inflateRawAppend(*packed, static_cast<std::size_t>(entry.size), data); !ok)
            return fail(ok.error().code, "'{}': {}", entry.path, ok.error().message);
    }
    if (compression::crc32(data) != entry.checksum)
        return fail(ErrorCode::InvalidFormat, "'{}' is damaged (its checksum doesn't match)", entry.path);
    return data;
}

std::string ZipFile::methodName(const Entry& entry)
{
    switch (entry.method) {
    case kStored: return "stored";
    case kDeflated: return "deflate";
    default: return std::format("method {}", entry.method);
    }
}

} // namespace viewer
