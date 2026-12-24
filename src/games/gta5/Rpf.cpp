// GTA V's archives ("RPF7"). Layout after CodeWalker's RpfFile.cs; see docs/formats/gta5.md.

#include "Rpf.hpp"

#include <algorithm>
#include <map>
#include <span>

namespace viewer::games::gta5 {

namespace {

constexpr std::uint32_t kMagic = 0x52504637; // "RPF7", read as a number
constexpr std::size_t kHeader = 16;
constexpr std::size_t kRecord = 16;
constexpr std::uint32_t kFolderMark = 0x7FFFFF00;
constexpr std::uint32_t kResourceMark = 0x80000000;
/// A resource this big or bigger has its real size in its own first 16 bytes.
constexpr std::uint32_t kHugeResource = 0xFFFFFF;

std::uint32_t load24(ByteSpan data, std::size_t at) noexcept
{
    return loadScalar<std::uint16_t>(data, at) | std::to_integer<std::uint32_t>(data[at + 2]) << 16;
}

void store24(std::span<std::byte> data, std::size_t at, std::uint32_t value) noexcept
{
    storeScalar(data, at, static_cast<std::uint16_t>(value));
    data[at + 2] = static_cast<std::byte>(value >> 16);
}

RpfRecord readRecord(ByteSpan data, std::size_t at)
{
    RpfRecord out;
    const auto second = loadScalar<std::uint32_t>(data, at + 4);
    if (second == kFolderMark) {
        out.name = loadScalar<std::uint32_t>(data, at);
        out.first = loadScalar<std::uint32_t>(data, at + 8);
        out.count = loadScalar<std::uint32_t>(data, at + 12);
        return out;
    }
    out.name = loadScalar<std::uint16_t>(data, at);
    out.stored = load24(data, at + 2);
    out.block = load24(data, at + 5);
    if ((second & kResourceMark) != 0) {
        out.kind = RpfRecord::Kind::Resource;
        out.block &= 0x7FFFFF;
        out.systemFlags = loadScalar<std::uint32_t>(data, at + 8);
        out.graphicsFlags = loadScalar<std::uint32_t>(data, at + 12);
    } else {
        out.kind = RpfRecord::Kind::Binary;
        out.size = loadScalar<std::uint32_t>(data, at + 8);
        out.locked = loadScalar<std::uint32_t>(data, at + 12) != 0;
        out.packed = out.stored != 0;
        if (!out.packed)
            out.stored = out.size;
    }
    return out;
}

bool endsWith(std::string_view name, std::string_view ending) noexcept
{
    return name.size() >= ending.size()
           && std::ranges::equal(name.substr(name.size() - ending.size()), ending,
                                 [](char a, char b) { return (a >= 'A' && a <= 'Z' ? a - 'A' + 'a' : a) == b; });
}

/// Every record must hang on exactly one folder, or the tree could run in circles.
Result<void> checkTree(const RpfDirectory& directory)
{
    const auto& records = directory.records;
    std::vector<bool> seen(records.size());
    std::vector<std::uint32_t> open{0};
    seen[0] = true;
    while (!open.empty()) {
        const RpfRecord& folder = records[open.back()];
        open.pop_back();
        if (folder.first > records.size() || folder.count > records.size() - folder.first)
            return fail(ErrorCode::InvalidFormat, "'{}' is damaged: a folder lists files that aren't there",
                        directory.name);
        for (std::uint32_t i = folder.first; i < folder.first + folder.count; ++i) {
            if (seen[i])
                return fail(ErrorCode::InvalidFormat, "'{}' is damaged: a file is in two folders", directory.name);
            seen[i] = true;
            if (records[i].kind == RpfRecord::Kind::Folder)
                open.push_back(i);
        }
    }
    return {};
}

} // namespace

std::string_view lockName(RpfLock lock) noexcept
{
    switch (lock) {
    case RpfLock::None: return "none";
    case RpfLock::Open: return "none (OPEN)";
    case RpfLock::Aes: return "AES";
    case RpfLock::Ng: return "NG";
    }
    return "unknown";
}

bool startsLikeRpf(ByteSpan data) noexcept
{
    return data.size() >= kHeader && loadScalar<std::uint32_t>(data, 0) == kMagic;
}

Result<RpfDirectory> readDirectory(const RandomAccessFile& file, std::uint64_t start, std::uint64_t size,
                                   std::string name, const GameKeys* keys)
{
    if (size < kHeader)
        return fail(ErrorCode::InvalidFormat, "'{}' is too small for an archive", name);
    // Most tables fit into the first read; that saves the disk a second trip.
    constexpr std::uint64_t kFirstRead = 16 * 1024;
    auto data = file.read(start, static_cast<std::size_t>(std::min(size, kFirstRead)));
    if (!data)
        return std::unexpected(data.error());
    if (!startsLikeRpf(*data))
        return fail(ErrorCode::InvalidFormat, "'{}' is not an RPF7 archive", name);

    RpfDirectory out;
    out.start = start;
    out.size = size;
    out.name = std::move(name);
    const std::size_t count = loadScalar<std::uint32_t>(*data, 4);
    const std::size_t namesSize = loadScalar<std::uint32_t>(*data, 8);
    out.lock = static_cast<RpfLock>(loadScalar<std::uint32_t>(*data, 12));
    const std::uint64_t used = kHeader + std::uint64_t{count} * kRecord + namesSize;
    if (count == 0 || used > size)
        return fail(ErrorCode::InvalidFormat, "'{}' is damaged: its table of contents doesn't fit", out.name);
    if (used > data->size()) {
        data = file.read(start, static_cast<std::size_t>(used));
        if (!data)
            return std::unexpected(data.error());
    }

    const std::span<std::byte> records = std::span(*data).subspan(kHeader, count * kRecord);
    const std::span<std::byte> names = std::span(*data).subspan(kHeader + count * kRecord, namesSize);
    if (out.lock != RpfLock::None && out.lock != RpfLock::Open) {
        if (!keys)
            return fail(ErrorCode::NotFound, "'{}' is locked, and there is no key for it", out.name);
        for (const auto part : {records, names}) {
            if (out.lock == RpfLock::Aes)
                Aes256(keys->aes).decrypt(part);
            else
                keys->unlock(part, out.name, static_cast<std::uint32_t>(size));
        }
    }

    out.names.assign(reinterpret_cast<const char*>(names.data()), names.size());
    out.records.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        RpfRecord record = readRecord(records, i * kRecord);
        if (record.name >= out.names.size() && !(record.name == 0 && i == 0))
            return fail(ErrorCode::InvalidFormat, "'{}' can't be read: its names don't fit (wrong key?)", out.name);
        if (record.kind == RpfRecord::Kind::Resource) {
            record.locked = endsWith(out.nameOf(record), ".ysc"); // nothing in the table says so
            if (record.stored == kHugeResource) {
                const auto head = file.read(start + record.block * kRpfBlock, kHeader);
                if (!head)
                    return std::unexpected(head.error());
                const auto byte = [&](std::size_t at) { return std::to_integer<std::uint32_t>((*head)[at]); };
                record.stored = byte(7) | byte(14) << 8 | byte(5) << 16 | byte(2) << 24;
            }
        }
        out.records.push_back(record);
    }
    if (out.records.front().kind != RpfRecord::Kind::Folder)
        return fail(ErrorCode::InvalidFormat, "'{}' is damaged: it has no top folder", out.name);
    if (auto ok = checkTree(out); !ok)
        return std::unexpected(ok.error());
    return out;
}

Result<ByteBuffer> writeDirectory(RpfDirectory& directory)
{
    // Equal names are stored once.
    std::string names;
    std::map<std::string, std::uint32_t, std::less<>> places;
    for (RpfRecord& record : directory.records) {
        const std::string name(directory.nameOf(record));
        const auto [place, isNew] = places.try_emplace(name, static_cast<std::uint32_t>(names.size()));
        if (isNew) {
            names += name;
            names += '\0';
        }
        record.name = place->second;
        if (record.kind != RpfRecord::Kind::Folder && record.name > 0xFFFF)
            return fail(ErrorCode::Unsupported, "'{}' has more names than an archive can hold", directory.name);
    }
    names.resize((names.size() + 15) / 16 * 16, '\0');
    directory.names = names;

    const std::size_t recordsSize = directory.records.size() * kRecord;
    ByteBuffer out(blocksFor(kHeader + recordsSize + names.size()) * kRpfBlock);
    storeScalar<std::uint32_t>(out, 0, kMagic);
    storeScalar(out, 4, static_cast<std::uint32_t>(directory.records.size()));
    storeScalar(out, 8, static_cast<std::uint32_t>(names.size()));
    storeScalar(out, 12, static_cast<std::uint32_t>(directory.lock));
    for (std::size_t i = 0; i < directory.records.size(); ++i) {
        const RpfRecord& record = directory.records[i];
        const std::size_t at = kHeader + i * kRecord;
        if (record.kind == RpfRecord::Kind::Folder) {
            storeScalar(out, at, record.name);
            storeScalar(out, at + 4, kFolderMark);
            storeScalar(out, at + 8, record.first);
            storeScalar(out, at + 12, record.count);
            continue;
        }
        const bool resource = record.kind == RpfRecord::Kind::Resource;
        if (record.block > (resource ? 0x7FFFFFu : 0xFFFFFFu))
            return fail(ErrorCode::Unsupported, "'{}' is as big as an archive can get", directory.name);
        storeScalar(out, at, static_cast<std::uint16_t>(record.name));
        store24(out, at + 2, resource ? std::min(record.stored, kHugeResource) : record.packed ? record.stored : 0);
        store24(out, at + 5, resource ? record.block | 0x800000 : record.block);
        storeScalar(out, at + 8, resource ? record.systemFlags : record.size);
        storeScalar(out, at + 12, resource ? record.graphicsFlags : static_cast<std::uint32_t>(record.locked));
    }
    std::ranges::copy(asBytes(names), out.begin() + static_cast<std::ptrdiff_t>(kHeader + recordsSize));
    return out;
}

ByteBuffer emptyRpf()
{
    RpfDirectory directory;
    directory.records.push_back({}); // the top folder, without a name
    directory.names = std::string(1, '\0');
    return *writeDirectory(directory);
}

} // namespace viewer::games::gta5
