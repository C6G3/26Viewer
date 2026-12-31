// Blur "2KAP" package reader.
//
// Layout (little endian, verified against every .pak shipped with the PC game):
//
//   0x00  char[4]  magic "2KAP"
//   0x04  u32      version (1 or 2)
//   0x08  u32      alignment (0x800) — data offsets are stored in these units
//   0x10  u16      flags (v2)         0x24 in v1. The low byte says how all files are stored: 1, 2 or 4
//   0x38  u32      name table size; when 0 the size lives at `alignment`
//   ....  name table, XOR-obfuscated with a 14-byte key, NUL-separated strings
//   align file table: u32 count, u32 tableBytes, then `count` fixed-size
//         entries (stride = tableBytes / count: 32, 40 or 64 bytes), sorted
//         by name hash
//
// Entry: u32 nameHash, u32 nameOffset, u32 parent (offset of the folder's own
//        entry in this table, -1 for the top one), u32 size, u64 microseconds
//        since 1970, i64 offset (alignment units, -1 = directory),
//        [v2] u32 contentHash, u32 storedSize, [stride 64] u32 flags + 20-byte
//        SHA-1 of the stored bytes
//
// Both hashes were recovered from Blur.exe (name lookup at 0xCB6720, archive
// self-check at 0xCB7340) and verified against every shipped entry.
//
// Data storage, the same for the whole archive:
//   1 stored            as it is (root_streaming.pak)
//   2 zlib              RFC 1950 stream (gamedata*.pak); in v1 after a u32 with its size
//   4 chunked deflate   u32 chunkSize (0x10000), then for every chunk u32 zsize and
//                       zsize bytes of raw deflate. The game reads them into a buffer of
//                       0x10000 bytes, so none may be larger; a chunk that doesn't get
//                       smaller has zsize 0xFFFFFFFF and stands there as it is, the last
//                       one filled up to the full chunk size
//
// See docs/formats/blur.md for the full write-up.

#include "PakArchive.hpp"

#include "PakWriter.hpp"

#include "viewer/core/Compression.hpp"
#include "viewer/core/FileTypes.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <format>
#include <map>
#include <set>

namespace viewer::games::blur {

namespace {

constexpr std::uint32_t kMagic = 0x50414B32;       // "2KAP" little endian
constexpr std::uint32_t kMagicXbox = 0x3250414B;   // "PAK2" (Xbox 360, big endian + XMemCompress)
constexpr std::uint32_t kPlainChunk = 0xFFFFFFFF; ///< In place of a chunk's packed size.

/// Blur counts microseconds since 1970. Before 26Viewer knew that, it wrote Windows file times, which are
/// larger than any date of that kind.
std::optional<std::chrono::system_clock::time_point> fromPakTime(std::uint64_t time) noexcept
{
    constexpr std::uint64_t kYear2200 = 7'258'118'400'000'000;
    if (time == 0 || time > kYear2200)
        return fromFileTime(time);
    return std::chrono::system_clock::time_point(
        std::chrono::duration_cast<std::chrono::system_clock::duration>(std::chrono::microseconds(time)));
}

std::string hex(std::uint64_t v, int width = 8)
{
    return std::format("0x{:0{}X}", v, width);
}

std::string u8name(const std::filesystem::path& p)
{
    auto s = p.filename().u8string();
    return {reinterpret_cast<const char*>(s.data()), s.size()};
}

} // namespace

// ---- PakFormat -------------------------------------------------------------------

bool PakFormat::probe(ByteSpan header, const std::filesystem::path&) const
{
    return header.size() >= 0x40 && loadScalar<std::uint32_t>(header, 0) == kMagic;
}

Result<std::unique_ptr<Archive>> PakFormat::open(const std::filesystem::path& path) const
{
    auto pak = PakArchive::open(path);
    if (!pak)
        return std::unexpected(pak.error());
    return std::unique_ptr<Archive>(std::move(*pak));
}

// ---- PakArchive ------------------------------------------------------------------

Result<std::unique_ptr<PakArchive>> PakArchive::open(const std::filesystem::path& path)
{
    auto fileResult = RandomAccessFile::open(path);
    if (!fileResult)
        return std::unexpected(fileResult.error());

    std::unique_ptr<PakArchive> pak(new PakArchive());
    pak->m_file = std::move(*fileResult);
    const RandomAccessFile& file = *pak->m_file;
    const std::string name = u8name(path);

    auto header = file.read(0, static_cast<std::size_t>(std::min<std::uint64_t>(file.size(), 0x40)));
    if (!header || header->size() < 0x40)
        return fail(ErrorCode::InvalidFormat, "{}: file too small for a PAK header", name);
    const ByteSpan h = *header;

    const auto magic = loadScalar<std::uint32_t>(h, 0);
    if (magic == kMagicXbox)
        return fail(ErrorCode::Unsupported, "{}: Xbox 360 'PAK2' archives are not supported yet", name);
    if (magic != kMagic)
        return fail(ErrorCode::InvalidFormat, "{}: not a Blur PAK (bad magic)", name);

    pak->m_version = loadScalar<std::uint32_t>(h, 4);
    pak->m_alignment = loadScalar<std::uint32_t>(h, 8);
    if (pak->m_version < 1 || pak->m_version > 2)
        return fail(ErrorCode::Unsupported, "{}: unsupported PAK version {}", name, pak->m_version);
    if (!std::has_single_bit(pak->m_alignment) || pak->m_alignment < 16 || pak->m_alignment > (1u << 20))
        return fail(ErrorCode::InvalidFormat, "{}: invalid alignment {}", name, pak->m_alignment);
    pak->m_flags = loadScalar<std::uint16_t>(h, pak->m_version >= 2 ? 0x10 : 0x24);
    pak->m_storage = static_cast<Storage>(pak->m_flags & 0xFF);
    const bool known = pak->m_storage == Storage::Zlib
                       || (pak->m_version >= 2 && (pak->m_storage == Storage::Stored || pak->m_storage == Storage::ChunkedDeflate));
    if (!known)
        return fail(ErrorCode::Unsupported, "{}: its files are stored in an unknown way (flags {})", name, hex(pak->m_flags, 4));

    // --- Name table -------------------------------------------------------------
    std::uint64_t namesOffset = 0x3C;
    std::uint32_t namesSize = loadScalar<std::uint32_t>(h, 0x38);
    if (namesSize == 0) {
        auto sizeBytes = file.read(pak->m_alignment, 4);
        if (!sizeBytes)
            return std::unexpected(sizeBytes.error());
        namesSize = loadScalar<std::uint32_t>(*sizeBytes, 0);
        namesOffset = pak->m_alignment + 4ull;
    }
    if (namesSize == 0 || namesOffset + namesSize > file.size())
        return fail(ErrorCode::InvalidFormat, "{}: name table out of range", name);
    pak->m_nameTableSize = namesSize;
    pak->m_namesOffset = namesOffset;

    auto names = file.read(namesOffset, namesSize);
    if (!names)
        return std::unexpected(names.error());
    scrambleNames(*names);

    // --- File table ---------------------------------------------------------------
    const std::uint64_t align = pak->m_alignment;
    const std::uint64_t tableOffset = (namesOffset + namesSize + align - 1) / align * align;
    auto tableHeader = file.read(tableOffset, 8);
    if (!tableHeader)
        return std::unexpected(tableHeader.error());
    const auto count = loadScalar<std::uint32_t>(*tableHeader, 0);
    const auto tableBytes = loadScalar<std::uint32_t>(*tableHeader, 4);
    pak->m_tableOffset = tableOffset;
    pak->m_records = count;
    if (count == 0) { // empty archive
        const auto head = pak->digestOfHead(file);
        if (!head)
            return std::unexpected(head.error());
        pak->m_head = *head;
        return pak;
    }
    const std::uint32_t stride = tableBytes / count;
    const bool strideOk = stride * count == tableBytes
                          && (pak->m_version == 1 ? stride >= 32 : (stride == 40 || stride == 64));
    if (!strideOk)
        return fail(ErrorCode::InvalidFormat, "{}: unexpected entry layout ({} bytes for {} entries)", name,
                    tableBytes, count);
    pak->m_entryStride = stride;

    const std::uint64_t entriesOffset = tableOffset + 8;
    auto table = file.read(entriesOffset, tableBytes);
    if (!table)
        return std::unexpected(table.error());

    pak->m_entries.reserve(count);
    pak->m_slots.reserve(count);
    for (std::uint32_t i = 0; i < count; ++i) {
        const ByteSpan e = ByteSpan(*table).subspan(static_cast<std::size_t>(i) * stride, stride);
        const auto nameOffset = loadScalar<std::uint32_t>(e, 4);
        const auto size = loadScalar<std::uint32_t>(e, 12);
        const auto time = loadScalar<std::uint64_t>(e, 16);
        const auto offset = loadScalar<std::int64_t>(e, 24);

        if (offset == -1) { // directory record — the VFS derives folders from paths
            pak->m_folders.emplace(normalizeArchivePath(cstringAt(*names, nameOffset)), time);
            continue;
        }
        if (offset < 0 || static_cast<std::uint64_t>(offset) * align >= file.size())
            return fail(ErrorCode::InvalidFormat, "{}: entry {} points outside the file", name, i);

        Slot slot;
        slot.entryOffset = entriesOffset + std::uint64_t{i} * stride;
        slot.dataOffset = static_cast<std::uint64_t>(offset) * align;
        slot.nameHash = loadScalar<std::uint32_t>(e, 0);
        std::uint64_t packed = 0;
        if (pak->m_version >= 2) {
            slot.hash = loadScalar<std::uint32_t>(e, 32);
            slot.storedSize = loadScalar<std::uint32_t>(e, 36);
            packed = slot.storedSize;
            if (stride == 64) {
                std::copy_n(e.data() + 44, slot.digest.size(), slot.digest.begin());
                slot.hasDigest = true;
            }
        } else {
            auto prefix = file.read(slot.dataOffset, 4);
            if (!prefix)
                return std::unexpected(prefix.error());
            slot.storedSize = loadScalar<std::uint32_t>(*prefix, 0);
            packed = slot.storedSize + 4ull;
        }
        if (slot.dataOffset + packed > file.size())
            return fail(ErrorCode::InvalidFormat, "{}: entry {} data runs past end of file", name, i);

        ArchiveEntry entry;
        entry.path = normalizeArchivePath(cstringAt(*names, nameOffset));
        entry.size = size;
        entry.packedSize = packed;
        entry.modified = fromPakTime(time);
        entry.stamp = slot.dataOffset ^ std::uint64_t{slot.hash} << 32;
        if (entry.path.empty())
            entry.path = std::format("unnamed_{:05}", i);

        pak->m_entries.push_back(std::move(entry));
        pak->m_slots.push_back(slot);
    }
    const auto head = pak->digestOfHead(file);
    if (!head)
        return std::unexpected(head.error());
    pak->m_head = *head;
    pak->findEmptyFolders();
    pak->lookAtPlace();
    return pak;
}

void PakArchive::findEmptyFolders()
{
    std::set<std::string, std::less<>> used;
    const auto use = [&used](std::string_view path) {
        for (std::size_t end = path.rfind('/'); end != std::string_view::npos; end = path.rfind('/', end - 1)) {
            if (!used.emplace(path.substr(0, end)).second || end == 0)
                return;
        }
    };
    for (const ArchiveEntry& entry : m_entries)
        use(entry.path);
    for (const auto& [folder, date] : m_folders)
        if (date != 0)
            use(folder);
    for (const auto& [folder, date] : m_folders)
        if (date != 0 && !used.contains(folder))
            m_emptyFolders.push_back(folder);
}

void PakArchive::lookAtPlace()
{
    std::error_code ec;
    const std::filesystem::path path = std::filesystem::absolute(m_file->path(), ec);
    const std::filesystem::path folder = path.parent_path();
    if (toLower(u8name(folder)) != "cache" || !std::filesystem::exists(folder.parent_path() / "Blur.exe", ec))
        return;
    const std::string name = toLower(u8name(path));
    if (name == "gamedata.pak")
        m_lock = "Blur closes itself a few seconds after the start when gamedata.pak has been changed. A copy in another folder can be edited";
    else if (name == "gamedata_boot.pak")
        m_lock = "Blur ignores changes in gamedata_boot.pak. A copy in another folder can be edited";
    else if (name == "root.pak")
        for (const char* first : {"boot.pak", "lut_rampak.pak"}) // the game looks in these first
            if (const auto other = open(folder / first))
                for (const ArchiveEntry& entry : (*other)->entries())
                    m_takenFrom.try_emplace(toLower(entry.path), first);
}

std::string PakArchive::refusalOf(std::string_view path) const
{
    const auto other = m_takenFrom.find(toLower(path));
    return other == m_takenFrom.end() ? std::string()
                                      : std::format("Blur takes {} from {}, so a change here does nothing. Change it there", path, other->second);
}

std::string PakArchive::refusal(std::size_t index, ByteSpan) const
{
    return index < m_entries.size() ? refusalOf(m_entries[index].path) : std::string();
}

Result<ByteBuffer> PakArchive::read(std::size_t index) const
{
    if (index >= m_entries.size())
        return fail(ErrorCode::NotFound, "entry {} out of range", index);
    const Slot& slot = m_slots[index];
    const auto size = static_cast<std::size_t>(m_entries[index].size);
    if (size == 0)
        return ByteBuffer{};
    auto raw = m_file->read(slot.dataOffset + (m_version < 2 ? 4 : 0), slot.storedSize);
    if (!raw)
        return std::unexpected(raw.error());
    switch (m_storage) {
    case Storage::Zlib: return compression::inflateZlib(*raw, size);
    case Storage::ChunkedDeflate: return readChunked(*raw, size);
    case Storage::Stored: break;
    }
    if (raw->size() != size)
        return fail(ErrorCode::InvalidFormat, "{} bytes are stored, not {}", raw->size(), size);
    return raw;
}

Result<ByteBuffer> PakArchive::readStart(std::size_t index, std::size_t count) const
{
    if (index >= m_entries.size())
        return fail(ErrorCode::NotFound, "entry {} out of range", index);
    const Slot& slot = m_slots[index];
    const auto want = static_cast<std::size_t>(std::min<std::uint64_t>(m_entries[index].size, count));
    if (want == m_entries[index].size)
        return read(index); // all of it
    // Packed data is hardly ever larger than what comes out of it, but its own head comes before that.
    constexpr std::size_t kHead = 1024;
    const std::uint64_t at = slot.dataOffset + (m_version < 2 ? 4 : 0);
    if (m_storage == Storage::ChunkedDeflate) {
        const auto sizes = m_file->read(at, std::min<std::size_t>(slot.storedSize, 8));
        if (!sizes)
            return std::unexpected(sizes.error());
        if (sizes->size() < 8)
            return fail(ErrorCode::InvalidFormat, "truncated chunk header");
        if (loadScalar<std::uint32_t>(*sizes, 0) < want) // more than one chunk is needed
            return Archive::readStart(index, count);
        const auto packed = loadScalar<std::uint32_t>(*sizes, 4);
        const bool isPlain = packed == kPlainChunk;
        const auto part = std::min<std::size_t>({slot.storedSize - 8u, isPlain ? want : packed, want + kHead});
        auto raw = m_file->read(at + 8, part);
        return !raw || isPlain ? raw : compression::inflateStart(*raw, want, /*isRaw=*/true);
    }
    auto raw = m_file->read(at, m_storage == Storage::Stored ? want : std::min<std::size_t>(slot.storedSize, want + kHead));
    return !raw || m_storage == Storage::Stored ? raw : compression::inflateStart(*raw, want);
}

Result<std::shared_ptr<const ByteSource>> PakArchive::openEntry(std::size_t index) const
{
    if (index >= m_entries.size())
        return fail(ErrorCode::NotFound, "entry {} out of range", index);
    if (m_storage == Storage::Stored)
        return fileSliceSource(*m_file, m_slots[index].dataOffset, m_slots[index].storedSize);
    return Archive::openEntry(index);
}

Result<ByteBuffer> PakArchive::readChunked(ByteSpan raw, std::size_t size) const
{
    BinaryReader r(raw);
    const auto chunkSize = r.read<std::uint32_t>();
    if (!chunkSize)
        return fail(ErrorCode::InvalidFormat, "truncated chunk header");
    if (*chunkSize == 0 || *chunkSize > (16u << 20))
        return fail(ErrorCode::InvalidFormat, "implausible chunk size {}", *chunkSize);

    ByteBuffer out;
    out.reserve(size);
    while (out.size() < size) {
        const std::size_t want = std::min<std::size_t>(*chunkSize, size - out.size());
        const auto packed = r.read<std::uint32_t>();
        if (!packed)
            return std::unexpected(packed.error());
        const auto block = r.readBytes(*packed == kPlainChunk ? *chunkSize : *packed);
        if (!block)
            return std::unexpected(block.error());
        if (*packed == kPlainChunk)
            out.insert(out.end(), block->begin(), block->begin() + static_cast<std::ptrdiff_t>(want));
        else if (auto ok = compression::inflateRawAppend(*block, want, out); !ok)
            return std::unexpected(ok.error());
    }
    return out;
}

// ---- The game's hashes ---------------------------------------------------------------

std::uint32_t PakArchive::nameHash(std::string_view archivePath) noexcept
{
    std::string lower(archivePath);
    for (char& c : lower) {
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c - 'A' + 'a');
        else if (c == '/')
            c = '\\';
    }
    return compression::crc32(asBytes(lower)) ^ 0xFFFFFFFFu;
}

std::uint32_t PakArchive::contentHash(ByteSpan data) noexcept
{
    constexpr std::size_t kBlock = 32 * 1024;
    std::uint32_t sum = 0;
    for (std::size_t pos = 0; pos < data.size(); pos += kBlock)
        sum += compression::crc32(data.subspan(pos, std::min(kBlock, data.size() - pos))) ^ 0xFFFFFFFFu;
    return sum;
}

// ---- Details ---------------------------------------------------------------------

PropertyList PakArchive::describeEntry(std::size_t index) const
{
    if (index >= m_entries.size())
        return {};
    const Slot& slot = m_slots[index];
    PropertyList props;

    props.push_back({"Storage", storageName()});
    props.push_back({"Data offset", hex(slot.dataOffset, 10)});
    props.push_back({"Stored size", std::format("{} bytes", m_entries[index].packedSize)});
    if (m_version >= 2)
        props.push_back({"Hash", hex(slot.hash)});
    props.push_back({"Name hash", hex(slot.nameHash)});
    if (slot.hasDigest) {
        std::string digest;
        for (auto b : slot.digest)
            digest += std::format("{:02x}", std::to_integer<unsigned>(b));
        props.push_back({"Digest", digest});
    }
    return props;
}

PropertyList PakArchive::describe() const
{
    PropertyList out{
        {"Format", "Blur PAK (2KAP)"},
        {"Version", std::to_string(m_version)},
        {"Alignment", hex(m_alignment, 4)},
        {"Flags", hex(m_flags, 4)},
        {"Entry size", std::format("{} bytes", m_entryStride)},
        {"Files", std::to_string(m_entries.size())},
        {"Directory records", std::to_string(m_folders.size())},
        {"Name table", std::format("{} bytes (XOR obfuscated)", m_nameTableSize)},
    };
    if (const std::uint64_t wasted = wastedBytes(); wasted >= (1u << 20))
        out.push_back({"Gaps", std::format("{} left over from changes (Tidy Up Archive removes them)", formatSize(wasted))});
    if (!m_lock.empty())
        out.push_back({"Read-only", m_lock});
    return out;
}

} // namespace viewer::games::blur
