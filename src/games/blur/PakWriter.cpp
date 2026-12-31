// Writes Blur "2KAP" archives, version 2. How they look inside: PakArchive.cpp and docs/formats/blur.md.

#include "PakWriter.hpp"

#include "PakArchive.hpp"

#include "viewer/core/Archive.hpp"
#include "viewer/core/Compression.hpp"
#include "viewer/core/RandomAccessFile.hpp"

#include <algorithm>
#include <array>
#include <fstream>
#include <map>
#include <set>
#include <vector>

namespace viewer::games::blur {

namespace {

constexpr std::array<std::uint8_t, 14> kNameKey{'V', 'X', 'o', '4', '0', 'j', '3', '@', '$', '%', '\\', '%', '`', 'x'};
constexpr std::uint32_t kAlignment = 0x800;
constexpr std::uint32_t kChunk = 0x10000;
constexpr std::uint32_t kPlainChunk = 0xFFFFFFFF; ///< In place of a chunk's packed size.
constexpr std::uint16_t kChunked = 4;             ///< How all files are stored.
constexpr std::uint32_t kNoFolder = 0xFFFFFFFF;   ///< Of the top folder: there is none around it.
constexpr std::size_t kHeadSize = 0x2C, kRecordSize = 40;

std::uint64_t microseconds(std::chrono::system_clock::time_point time) noexcept
{
    const auto since = std::chrono::duration_cast<std::chrono::microseconds>(time.time_since_epoch()).count();
    return since > 0 ? static_cast<std::uint64_t>(since) : 0;
}

template <typename T>
void put(ByteBuffer& out, T value)
{
    out.resize(out.size() + sizeof(T));
    storeScalar(out, out.size() - sizeof(T), value);
}

void align(ByteBuffer& out)
{
    out.resize((out.size() + kAlignment - 1) / kAlignment * kAlignment);
}

/// A file the way it lies in the archive.
Result<ByteBuffer> packed(ByteSpan data)
{
    // Other programs take a file for one that isn't packed when both sizes are the same. Then it is packed less.
    for (const int level : {9, 6, 1, 0}) {
        ByteBuffer out;
        put(out, kChunk);
        for (std::size_t at = 0; at < data.size(); at += kChunk) {
            const ByteSpan piece = data.subspan(at, std::min<std::size_t>(kChunk, data.size() - at));
            ByteBuffer small;
            if (auto ok = compression::deflateRawAppend(piece, small, level); !ok)
                return std::unexpected(ok.error());
            const bool plain = small.size() >= kChunk; // the game has no room for more
            put(out, plain ? kPlainChunk : static_cast<std::uint32_t>(small.size()));
            out.append_range(plain ? piece : ByteSpan(small));
            if (plain)
                out.resize(out.size() + kChunk - piece.size());
        }
        if (out.size() != data.size())
            return out;
    }
    return fail(ErrorCode::Unsupported, "it can't be packed");
}

struct Entry {
    const PakSource* source = nullptr; ///< Null for a folder.
    std::uint32_t hash = 0;
    std::uint32_t nameAt = 0;
    std::uint32_t record = 0; ///< Where its record is in the table.
    std::uint32_t size = 0, checksum = 0, packedSize = 0;
    std::int64_t place = -1; ///< In units of the alignment. -1: a folder.
};

} // namespace

std::string pakPath(std::string_view path)
{
    std::string out = "\\" + normalizeArchivePath(path);
    for (char& c : out)
        c = c == '/' ? '\\' : c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
    return out;
}

std::string pakFolderOf(const std::string& path)
{
    const std::size_t end = path.rfind('\\');
    return end == 0 || end == std::string::npos ? "\\" : path.substr(0, end);
}

void scrambleNames(std::span<std::byte> names) noexcept
{
    for (std::size_t i = 0; i < names.size(); ++i)
        names[i] ^= std::byte{kNameKey[i % kNameKey.size()]};
}

std::string pakPathProblem(const std::string& path)
{
    const bool plain = std::ranges::all_of(path, [](char c) { return c >= ' ' && c < 0x7F; });
    return plain ? "" : "the game wants names of plain letters, without accents";
}

Result<void> writePak(const std::filesystem::path& target, std::span<const PakSource> files,
                      const std::function<void(const PakSource&)>& progress)
{
    std::map<std::string, Entry> entries{{"\\", {}}}; // in the order of their paths
    for (const PakSource& file : files) {
        if (const std::string problem = pakPathProblem(file.path); !problem.empty())
            return fail(ErrorCode::Unsupported, "{}: {}", file.path, problem);
        const std::string path = pakPath(file.path);
        if (path.size() < 2)
            return fail(ErrorCode::InvalidFormat, "a file has no name");
        if (Entry& entry = entries[path]; entry.source)
            return fail(ErrorCode::InvalidFormat, "{} is there twice", file.path);
        else
            entry.source = &file;
        for (std::string folder = pakFolderOf(path); folder.size() > 1; folder = pakFolderOf(folder))
            entries.try_emplace(folder);
    }

    // The names, and the table's order: the game searches it by halves, sorted by hash.
    ByteBuffer names(1);
    std::vector<Entry*> table;
    std::set<std::uint32_t> hashes;
    for (auto& [path, entry] : entries) {
        entry.nameAt = static_cast<std::uint32_t>(names.size());
        entry.hash = PakArchive::nameHash(path);
        names.append_range(asBytes(path));
        names.push_back(std::byte{0});
        table.push_back(&entry);
        if (!hashes.insert(entry.hash).second)
            return fail(ErrorCode::Unsupported, "{} has the same number as another path. Give it another name", path);
    }
    names.push_back(std::byte{0});
    std::ranges::sort(table, {}, &Entry::hash);
    for (std::size_t i = 0; i < table.size(); ++i)
        table[i]->record = static_cast<std::uint32_t>(i * kRecordSize);

    ByteBuffer namePart;
    put(namePart, static_cast<std::uint32_t>(names.size()));
    namePart.append_range(names);
    scrambleNames(std::span(namePart).subspan(4));
    align(namePart);
    const std::size_t tableSize = (8 + table.size() * kRecordSize + kAlignment - 1) / kAlignment * kAlignment;

    ByteBuffer head;
    head.append_range(asBytes("2KAP"));
    for (const std::uint32_t value : {2u, kAlignment, 0x20u})
        put(head, value);
    put(head, kChunked);
    put(head, static_cast<std::uint16_t>('\\'));
    put(head, std::uint64_t{0});
    put(head, microseconds(std::chrono::system_clock::now()));
    put(head, static_cast<std::uint32_t>(namePart.size()));
    put(head, static_cast<std::uint32_t>(tableSize));
    align(head);

    std::filesystem::path unfinished = target;
    unfinished += ".part";
    std::error_code ignored;
    const auto stopped = [&](ErrorCode code, std::string message) {
        std::filesystem::remove(unfinished, ignored);
        return std::unexpected(Error{code, std::move(message)});
    };
    {
        std::ofstream out(unfinished, std::ios::binary | std::ios::trunc);
        const auto write = [&](ByteSpan data) {
            out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
        };
        write(head);
        write(namePart);
        const std::size_t tableAt = head.size() + namePart.size();
        write(ByteBuffer(tableSize)); // its numbers are only known in the end
        std::uint64_t place = tableAt + tableSize;
        for (auto& [path, entry] : entries) {
            if (!entry.source)
                continue;
            if (progress)
                progress(*entry.source);
            const auto data = entry.source->read();
            if (!data)
                return stopped(data.error().code, std::format("{}: {}", entry.source->path, data.error().message));
            if (data->size() > UINT32_MAX)
                return stopped(ErrorCode::Unsupported, std::format("{} is too big", entry.source->path));
            auto content = packed(*data);
            if (!content)
                return stopped(content.error().code, std::format("{}: {}", entry.source->path, content.error().message));
            entry.size = static_cast<std::uint32_t>(data->size());
            entry.checksum = PakArchive::contentHash(*data);
            entry.packedSize = static_cast<std::uint32_t>(content->size());
            entry.place = static_cast<std::int64_t>(place / kAlignment);
            align(*content);
            write(*content);
            place += content->size();
            if (!out)
                return stopped(ErrorCode::Io, "writing the archive failed. Is the disk full?");
        }

        ByteBuffer records;
        put(records, static_cast<std::uint32_t>(table.size()));
        put(records, static_cast<std::uint32_t>(table.size() * kRecordSize));
        for (const auto* entry : table) {
            const std::string path(cstringAt(names, entry->nameAt));
            put(records, entry->hash);
            put(records, entry->nameAt);
            put(records, path == "\\" ? kNoFolder : entries.at(pakFolderOf(path)).record);
            put(records, entry->size);
            put(records, entry->source ? microseconds(entry->source->modified) : std::uint64_t{0});
            put(records, entry->place);
            put(records, entry->checksum);
            put(records, entry->packedSize);
        }
        out.seekp(static_cast<std::streamoff>(tableAt));
        write(records);
        out.close();
        if (!out)
            return stopped(ErrorCode::Io, "writing the archive failed. Is the disk full?");
    }
    if (const std::error_code error = moveTo(unfinished, target)) // (takes the place of an older one)
        return stopped(ErrorCode::Io, std::format("the archive can't be put in its place: {}", error.message()));
    return {};
}

} // namespace viewer::games::blur
