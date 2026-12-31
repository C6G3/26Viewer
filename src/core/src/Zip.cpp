// Reading and writing .zip files (https://pkware.cachefly.net/webdocs/casestudies/APPNOTE.TXT). The list of files is at
// the end:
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
constexpr std::uint16_t kLocked = 1, kSizesFollow = 8, kUtf8 = 0x0800; ///< What a file's flags say.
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

struct DosTime {
    std::uint16_t date, time;
};

/// The clock on the wall, the way a .zip has it.
DosTime dosNow()
{
    const std::time_t now = std::time(nullptr);
    const std::tm* t = std::localtime(&now);
    if (!t || t->tm_year < 80)
        return {0x21, 0}; // 1 January 1980, the first there is
    return {static_cast<std::uint16_t>((t->tm_year - 80) << 9 | (t->tm_mon + 1) << 5 | t->tm_mday),
            static_cast<std::uint16_t>(t->tm_hour << 11 | t->tm_min << 5 | std::min(t->tm_sec, 59) / 2)};
}

/// A stored name as UTF-8. Old programs wrote it in the PC's own characters, which it doesn't say.
std::string nameOf(ByteSpan bytes)
{
    if (auto text = decodeText(bytes))
        return std::move(text->text);
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

/// Whether `path` lies in `folder`, however deep.
bool isInside(std::string_view path, std::string_view folder)
{
    return path.size() > folder.size() && path[folder.size()] == '/' && toLower(path.substr(0, folder.size())) == toLower(folder);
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
    zip.m_comment.assign(tail->begin() + static_cast<std::ptrdiff_t>(*end + kEndSize), tail->end());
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

        Record record;
        record.bytes.assign(rest.begin(), rest.begin() + static_cast<std::ptrdiff_t>(whole));
        const std::string raw = nameOf(rest.subspan(kListEntrySize, name));
        record.isFolder = raw.ends_with('/') || raw.ends_with('\\');
        Entry& e = record.entry;
        e.path = normalizeArchivePath(raw);
        while (e.path.ends_with('/'))
            e.path.pop_back();
        record.isHidden = e.path.empty() || leadsOut(e.path);
        e.encrypted = (loadScalar<std::uint16_t>(rest, 8) & kLocked) != 0;
        e.method = loadScalar<std::uint16_t>(rest, 10);
        e.modified = dosTime(loadScalar<std::uint16_t>(rest, 14), loadScalar<std::uint16_t>(rest, 12));
        e.checksum = loadScalar<std::uint32_t>(rest, 16);
        e.packedSize = loadScalar<std::uint32_t>(rest, 20);
        e.size = loadScalar<std::uint32_t>(rest, 24);
        e.headerOffset = loadScalar<std::uint32_t>(rest, 42);
        if (!record.isFolder && !record.isHidden)
            zip.m_entries.push_back(e);
        zip.m_records.push_back(std::move(record));
    }
    for (const Record& folder : zip.m_records)
        if (folder.isFolder && !folder.isHidden && !std::ranges::any_of(zip.m_records, [&](const Record& other) {
                return !other.isHidden && isInside(other.entry.path, folder.entry.path);
            }))
            zip.m_emptyFolders.push_back(folder.entry.path);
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

// ---- Writing -----------------------------------------------------------------------------------------------

namespace {

template <typename T>
void append(ByteBuffer& out, T value)
{
    for (std::size_t i = 0; i < sizeof(T); ++i)
        out.push_back(static_cast<std::byte>(static_cast<std::uint64_t>(value) >> (8 * i)));
}

template <typename T>
void patch(ByteBuffer& bytes, std::size_t offset, T value)
{
    for (std::size_t i = 0; i < sizeof(T); ++i)
        bytes[offset + i] = static_cast<std::byte>(static_cast<std::uint64_t>(value) >> (8 * i));
}

bool isSame(std::string_view a, std::string_view b)
{
    return toLower(a) == toLower(b);
}

} // namespace

/// The list of a .zip while it is being changed.
class ZipFile::Writer {
public:
    explicit Writer(const ZipFile& zip) : m_zip(zip)
    {
        for (const Record& record : zip.m_records)
            m_items.push_back({record.entry.path, &record, record.isFolder, record.isHidden, {}, {}});
    }

    Result<void> apply(const ArchiveChange& change)
    {
        const std::string path = normalizeArchivePath(change.path);
        if (path.empty() || path.ends_with('/') || leadsOut(path))
            return fail(ErrorCode::InvalidFormat, "'{}' can't be a path in an archive", change.path);
        switch (change.kind) {
        case ArchiveChange::Kind::Write: return write(path, change.data);
        case ArchiveChange::Kind::AddFolder:
            if (hasFile(path) || hasFolder(path))
                return fail(ErrorCode::InvalidFormat, "'{}' is there already", path);
            m_items.push_back({path, nullptr, /*isFolder=*/true, false, {}, {}});
            return {};
        case ArchiveChange::Kind::Remove:
            if (!hasFile(path) && !hasFolder(path))
                return fail(ErrorCode::NotFound, "'{}' isn't in this archive", path);
            std::erase_if(m_items, [&](const Item& i) { return i.isAtOrIn(path); });
            return {};
        case ArchiveChange::Kind::Rename: return rename(path, change.name);
        case ArchiveChange::Kind::Patch: return fail(ErrorCode::Unsupported, "'{}' can only be written as a whole", path);
        }
        return {};
    }

    Result<ByteBuffer> finish()
    {
        // A folder is named by the files in it. Only one with nothing in it needs a record of its own.
        std::erase_if(m_items, [&](const Item& folder) {
            return folder.isFolder && !folder.isHidden
                   && std::ranges::any_of(m_items, [&](const Item& i) { return !i.isHidden && isInside(i.path, folder.path); });
        });
        if (m_items.size() >= 0xFFFF)
            return tooMuch();
        ByteBuffer out, list;
        for (const Item& item : m_items) {
            if (auto ok = add(item, out, list); !ok)
                return std::unexpected(ok.error());
            if (out.size() + list.size() >= 0xFFFFFFFF)
                return tooMuch();
        }
        const std::size_t listAt = out.size();
        out.append_range(list);
        append(out, kEnd);
        append<std::uint32_t>(out, 0); // (only one disk)
        append(out, static_cast<std::uint16_t>(m_items.size()));
        append(out, static_cast<std::uint16_t>(m_items.size()));
        append(out, static_cast<std::uint32_t>(list.size()));
        append(out, static_cast<std::uint32_t>(listAt));
        append(out, static_cast<std::uint16_t>(m_zip.m_comment.size()));
        out.append_range(m_zip.m_comment);
        return out;
    }

private:
    struct NewData {
        ByteBuffer packed;
        std::uint32_t checksum = 0, size = 0;
        std::uint16_t method = kStored;
    };
    struct Item {
        std::string path;
        const Record* old; ///< What the .zip has about it; null for something new.
        bool isFolder;
        bool isHidden;
        std::optional<NewData> data; ///< New contents.
        bool isRenamed;

        [[nodiscard]] bool isAtOrIn(std::string_view other) const
        {
            return !isHidden && (isSame(path, other) || isInside(path, other));
        }
    };

    static std::unexpected<Error> tooMuch()
    {
        return fail(ErrorCode::Unsupported, ".zip files of more than 4 GB or 65,534 files can't be written");
    }

    [[nodiscard]] bool hasFile(std::string_view path) const
    {
        return std::ranges::any_of(m_items, [&](const Item& i) { return !i.isHidden && !i.isFolder && isSame(i.path, path); });
    }
    [[nodiscard]] bool hasFolder(std::string_view path) const
    {
        return std::ranges::any_of(m_items, [&](const Item& i) {
            return !i.isHidden && ((i.isFolder && isSame(i.path, path)) || isInside(i.path, path));
        });
    }

    Result<void> write(const std::string& path, const ByteBuffer& contents)
    {
        if (hasFolder(path))
            return fail(ErrorCode::InvalidFormat, "'{}' is a folder", path);
        for (std::size_t end = path.find('/'); end != std::string::npos; end = path.find('/', end + 1))
            if (hasFile(path.substr(0, end)))
                return fail(ErrorCode::InvalidFormat, "'{}' is a file, not a folder", path.substr(0, end));
        if (contents.size() >= 0xFFFFFFFF)
            return tooMuch();
        NewData data{{}, compression::crc32(contents), static_cast<std::uint32_t>(contents.size()), kDeflated};
        if (auto ok = compression::deflateRawAppend(contents, data.packed); !ok)
            return ok;
        if (data.packed.size() >= contents.size()) {
            data.packed = contents;
            data.method = kStored;
        }
        const auto at = std::ranges::find_if(m_items, [&](const Item& i) { return !i.isHidden && isSame(i.path, path); });
        if (at == m_items.end()) {
            m_items.push_back({path, nullptr, false, false, std::move(data), false});
            return {};
        }
        at->data = std::move(data);
        // (Should the same path be there twice, only this one stays.)
        m_items.erase(std::remove_if(at + 1, m_items.end(), [&](const Item& i) { return !i.isHidden && isSame(i.path, path); }),
                      m_items.end());
        return {};
    }

    Result<void> rename(const std::string& path, const std::string& name)
    {
        if (!hasFile(path) && !hasFolder(path))
            return fail(ErrorCode::NotFound, "'{}' isn't in this archive", path);
        if (name.empty() || name == "." || name == ".." || name.find_first_of("/\\:*?\"<>|") != std::string::npos)
            return fail(ErrorCode::InvalidFormat, "'{}' can't be a file name", name);
        const std::size_t slash = path.rfind('/');
        const std::string renamed = (slash == std::string::npos ? "" : path.substr(0, slash + 1)) + name;
        if (!isSame(renamed, path) && (hasFile(renamed) || hasFolder(renamed)))
            return fail(ErrorCode::InvalidFormat, "'{}' is there already", name);
        for (Item& item : m_items)
            if (item.isAtOrIn(path)) {
                item.path = renamed + item.path.substr(path.size());
                item.isRenamed = true;
            }
        return {};
    }

    /// Appends an item's own header and data to `out`, and its record to `list`.
    Result<void> add(const Item& item, ByteBuffer& out, ByteBuffer& list) const
    {
        // The record: as it was, or a plain one.
        ByteBuffer record(kListEntrySize);
        ByteSpan name, after;
        const std::string path = item.path + (item.isFolder ? "/" : "");
        if (item.old) {
            const ByteSpan old = item.old->bytes;
            if (item.old->entry.encrypted)
                return fail(ErrorCode::Unsupported, "'{}' is locked with a password, so the archive can't be written anew",
                            item.path);
            record.assign(old.begin(), old.begin() + kListEntrySize);
            const std::size_t length = loadScalar<std::uint16_t>(old, 28);
            name = old.subspan(kListEntrySize, length);
            if (!item.isRenamed)
                after = old.subspan(kListEntrySize + length); // (some programs repeat the name in there)
        } else {
            patch(record, 0, kListEntry);
            patch<std::uint16_t>(record, 4, 20); // made with, and needs, version 2.0
            patch<std::uint16_t>(record, 6, 20);
            patch<std::uint32_t>(record, 38, item.isFolder ? 0x10 : 0); // (what Windows calls a folder)
        }
        std::uint16_t flags = loadScalar<std::uint16_t>(record, 8) & static_cast<std::uint16_t>(~kSizesFollow);
        if (!item.old || item.isRenamed) {
            name = asBytes(path);
            if (name.size() > 0xFFFF)
                return fail(ErrorCode::InvalidFormat, "'{}' is too long", item.path);
            flags |= kUtf8;
            patch(record, 28, static_cast<std::uint16_t>(name.size()));
            patch<std::uint16_t>(record, 30, 0);
            patch<std::uint16_t>(record, 32, 0);
        }
        patch(record, 8, flags);

        ByteBuffer kept;
        ByteSpan data;
        if (item.data || !item.old) {
            const DosTime now = dosNow();
            patch(record, 12, now.time);
            patch(record, 14, now.date);
        }
        if (item.data) {
            data = item.data->packed;
            patch(record, 10, item.data->method);
            patch(record, 16, item.data->checksum);
            patch(record, 20, static_cast<std::uint32_t>(data.size()));
            patch(record, 24, item.data->size);
        } else if (item.old) {
            const auto offset = m_zip.dataOffset(item.old->entry);
            if (!offset)
                return std::unexpected(offset.error());
            auto packed = m_zip.m_source->read(*offset, static_cast<std::size_t>(item.old->entry.packedSize));
            if (!packed)
                return std::unexpected(packed.error());
            kept = std::move(*packed);
            data = kept;
        }
        patch(record, 42, static_cast<std::uint32_t>(out.size()));

        append(out, kFileHeader);
        out.insert(out.end(), record.begin() + 6, record.begin() + 30); // version, flags, method, time, checksum, sizes, name
        append<std::uint16_t>(out, 0);
        out.append_range(name);
        out.append_range(data);
        list.append_range(record);
        list.append_range(name);
        list.append_range(after);
        return {};
    }

    const ZipFile& m_zip;
    std::vector<Item> m_items;
};

Result<ByteBuffer> ZipFile::changed(std::span<const ArchiveChange> changes) const
{
    Writer writer(*this);
    for (const ArchiveChange& change : changes)
        if (auto ok = writer.apply(change); !ok)
            return std::unexpected(ok.error());
    return writer.finish();
}

} // namespace viewer
