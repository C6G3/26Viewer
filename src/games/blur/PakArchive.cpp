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

#include "viewer/core/Compression.hpp"
#include "viewer/core/FileTypes.hpp"
#include "viewer/core/Hash.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <format>
#include <fstream>

namespace viewer::games::blur {

namespace {

constexpr std::uint32_t kMagic = 0x50414B32;       // "2KAP" little endian
constexpr std::uint32_t kMagicXbox = 0x3250414B;   // "PAK2" (Xbox 360, big endian + XMemCompress)
constexpr std::array<std::uint8_t, 14> kNameKey{'V', 'X', 'o', '4', '0', 'j', '3', '@', '$', '%', '\\', '%', '`', 'x'};
constexpr std::uint32_t kChunk = 0x10000;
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

std::uint64_t pakTimeNow() noexcept
{
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
                                          std::chrono::system_clock::now().time_since_epoch())
                                          .count());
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

    auto names = file.read(namesOffset, namesSize);
    if (!names)
        return std::unexpected(names.error());
    for (std::size_t i = 0; i < names->size(); ++i)
        (*names)[i] ^= std::byte{kNameKey[i % kNameKey.size()]};

    // --- File table ---------------------------------------------------------------
    const std::uint64_t align = pak->m_alignment;
    const std::uint64_t tableOffset = (namesOffset + namesSize + align - 1) / align * align;
    auto tableHeader = file.read(tableOffset, 8);
    if (!tableHeader)
        return std::unexpected(tableHeader.error());
    const auto count = loadScalar<std::uint32_t>(*tableHeader, 0);
    const auto tableBytes = loadScalar<std::uint32_t>(*tableHeader, 4);
    if (count == 0)
        return pak; // empty archive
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
            ++pak->m_directoryCount;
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
    pak->lookAtPlace();
    return pak;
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

std::string PakArchive::refusal(std::size_t index, ByteSpan) const
{
    if (index >= m_entries.size())
        return {};
    const auto other = m_takenFrom.find(toLower(m_entries[index].path));
    return other == m_takenFrom.end() ? std::string()
                                      : std::format("Blur takes {} from {}, so a change here does nothing. Change it there", m_entries[index].path, other->second);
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

// ---- Writing ---------------------------------------------------------------------

namespace {

void appendU32(ByteBuffer& out, std::uint32_t v)
{
    for (int i = 0; i < 4; ++i)
        out.push_back(static_cast<std::byte>(v >> (8 * i)));
}

template <typename T>
bool writeAt(std::fstream& f, std::uint64_t offset, T value)
{
    std::array<char, sizeof(T)> bytes;
    for (std::size_t i = 0; i < sizeof(T); ++i)
        bytes[i] = static_cast<char>(static_cast<std::uint64_t>(value) >> (8 * i));
    f.seekp(static_cast<std::streamoff>(offset));
    f.write(bytes.data(), bytes.size());
    return static_cast<bool>(f);
}

} // namespace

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

Result<ByteBuffer> PakArchive::encode(ByteSpan data) const
{
    if (m_storage == Storage::Stored)
        return ByteBuffer(data.begin(), data.end());
    if (m_storage == Storage::Zlib) {
        auto z = compression::deflateZlib(data);
        if (!z || m_version >= 2)
            return z;
        ByteBuffer out;
        appendU32(out, static_cast<std::uint32_t>(z->size()));
        out.insert(out.end(), z->begin(), z->end());
        return out;
    }
    ByteBuffer out;
    appendU32(out, kChunk);
    for (std::size_t pos = 0; pos < data.size(); pos += kChunk) {
        const ByteSpan piece = data.subspan(pos, std::min<std::size_t>(kChunk, data.size() - pos));
        ByteBuffer packed;
        if (auto ok = compression::deflateRawAppend(piece, packed); !ok)
            return std::unexpected(ok.error());
        const bool plain = packed.size() >= kChunk; // the game has no room for more
        if (plain) {
            packed.assign(piece.begin(), piece.end());
            packed.resize(kChunk);
        }
        appendU32(out, plain ? kPlainChunk : static_cast<std::uint32_t>(packed.size()));
        out.insert(out.end(), packed.begin(), packed.end());
    }
    return out;
}

std::string PakArchive::storageName() const
{
    switch (m_storage) {
    case Storage::Stored: return "plain data";
    case Storage::Zlib: return "zlib";
    case Storage::ChunkedDeflate: return "deflate in blocks of 64 KiB";
    }
    return "unknown";
}

Result<ReplaceReport> PakArchive::replace(std::size_t index, ByteSpan data) const
{
    if (index >= m_entries.size())
        return fail(ErrorCode::NotFound, "entry {} out of range", index);
    if (data.size() > UINT32_MAX)
        return fail(ErrorCode::Unsupported, "Blur archives cannot hold files of 4 GiB or more");
    if (const std::string why = m_lock.empty() ? refusal(index, data) : m_lock; !why.empty())
        return fail(ErrorCode::Unsupported, "{}", why);

    const Slot& slot = m_slots[index];
    ReplaceReport report;
    report.storage = storageName();
    auto blob = encode(data);
    if (!blob)
        return std::unexpected(blob.error());

    const auto& path = m_file->path();
    std::fstream f(path, std::ios::in | std::ios::out | std::ios::binary);
    if (!f)
        return fail(ErrorCode::Io, "cannot open '{}' for writing (read-only, or in use by the game?)",
                    u8name(path));

    // 1. Append the new data at the next alignment boundary (old data stays, unused).
    f.seekp(0, std::ios::end);
    const auto end = static_cast<std::uint64_t>(f.tellp());
    const std::uint64_t align = m_alignment;
    const std::uint64_t dataPos = (end + align - 1) / align * align;
    const std::uint64_t paddedEnd = (dataPos + blob->size() + align - 1) / align * align;
    const std::vector<char> zeros(static_cast<std::size_t>(dataPos - end), 0);
    f.write(zeros.data(), static_cast<std::streamsize>(zeros.size()));
    f.write(reinterpret_cast<const char*>(blob->data()), static_cast<std::streamsize>(blob->size()));
    const std::vector<char> tail(static_cast<std::size_t>(paddedEnd - dataPos - blob->size()), 0);
    f.write(tail.data(), static_cast<std::streamsize>(tail.size()));
    if (!f)
        return fail(ErrorCode::Io, "write failed in '{}' (disk full?)", u8name(path));
    f.flush();

    // 2. Re-point this entry's record at the new data. Done last, so an
    //    interrupted write leaves the archive pointing at the old data.
    //    The name (and so the name hash and sort order) is unchanged.
    const std::uint64_t e = slot.entryOffset;
    bool ok = writeAt(f, e + 12, static_cast<std::uint32_t>(data.size()))
              && writeAt(f, e + 16, pakTimeNow())
              && writeAt(f, e + 24, static_cast<std::int64_t>(dataPos / align));
    if (m_version >= 2) {
        ok = ok && writeAt(f, e + 32, contentHash(data))
             && writeAt(f, e + 36, static_cast<std::uint32_t>(blob->size()));
        if (m_entryStride == 64) {
            const auto digest = hash::sha1(*blob); // SHA-1 of the stored bytes
            f.seekp(static_cast<std::streamoff>(e + 44));
            f.write(reinterpret_cast<const char*>(digest.data()), static_cast<std::streamsize>(digest.size()));
            ok = ok && static_cast<bool>(f);
        }
    }
    f.flush();
    if (!ok || !f)
        return fail(ErrorCode::Io, "could not update the file table of '{}'", u8name(path));

    report.storedSize = blob->size();
    auto sig = path;
    sig.replace_extension(".sig");
    std::error_code ec;
    if (std::filesystem::exists(sig, ec))
        report.warnings.push_back(std::format("{} is signed ({}), and that doesn't fit any more. In its folder cache, Blur closes itself with a "
                                              "changed copy of such an archive",
                                              u8name(path), u8name(sig)));
    return report;
}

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
        {"Directory records", std::to_string(m_directoryCount)},
        {"Name table", std::format("{} bytes (XOR obfuscated)", m_nameTableSize)},
    };
    if (!m_lock.empty())
        out.push_back({"Read-only", m_lock});
    return out;
}

} // namespace viewer::games::blur
