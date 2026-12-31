// Changes what is in a Blur "2KAP" archive: new contents, files that come and go, other names. How it looks inside:
// PakArchive.cpp and docs/formats/blur.md.
//
// An archive can have hundreds of megabytes, so it isn't written anew for a change. What is new goes into the gaps that
// earlier changes left, or to the end. The names and the table of files are written last: until then everything that the
// old table lists stays where it is, and an interrupted change leaves the archive as it was.
//
// A bank with all the music has hundreds of megabytes by itself. When it only gets longer (FilePatch), it stays where it is, and the new songs are
// written behind it, as long as nothing else begins there.

#include "PakArchive.hpp"
#include "PakWriter.hpp"
#include "SoundGraphs.hpp"

#include "viewer/core/Compression.hpp"
#include "viewer/core/FileTypes.hpp"
#include "viewer/core/Hash.hpp"
#include "viewer/core/WriteProgress.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <format>
#include <fstream>
#include <map>
#include <vector>

namespace viewer::games::blur {

namespace {

constexpr std::uint32_t kChunk = 0x10000;
constexpr std::uint32_t kPlainChunk = 0xFFFFFFFF; ///< In place of a chunk's packed size.
constexpr std::uint32_t kNoFolder = 0xFFFFFFFF;   ///< Of the top folder: there is none around it.
constexpr std::size_t kLongestRecord = 64;        ///< In version 2 they have 40 bytes or 64.
constexpr std::size_t kStep = 4u << 20;           ///< Data is copied in pieces of this size.

std::string u8name(const std::filesystem::path& path)
{
    const auto name = path.filename().u8string();
    return {reinterpret_cast<const char*>(name.data()), name.size()};
}

std::uint64_t pakTimeNow() noexcept
{
    const auto now = std::chrono::system_clock::now().time_since_epoch();
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(now).count());
}

template <typename T>
void put(ByteBuffer& out, T value)
{
    out.resize(out.size() + sizeof(T));
    storeScalar(out, out.size() - sizeof(T), value);
}

bool writeAt(std::ostream& out, std::uint64_t offset, ByteSpan data)
{
    out.seekp(static_cast<std::streamoff>(offset));
    for (std::size_t at = 0; at < data.size() && out; at += kStep) { // (in pieces, so that one sees how far it is)
        const ByteSpan piece = data.subspan(at, std::min(kStep, data.size() - at));
        out.write(reinterpret_cast<const char*>(piece.data()), static_cast<std::streamsize>(piece.size()));
        CountedWriting::wrote(piece.size());
    }
    return static_cast<bool>(out);
}

} // namespace

// ---- Where there is room ---------------------------------------------------------------------

/// The parts of an archive that are in use, in whole units of its alignment.
class PakArchive::Room {
public:
    explicit Room(std::uint64_t unit) : m_unit(unit) {}

    [[nodiscard]] std::uint64_t whole(std::uint64_t size) const noexcept { return (size + m_unit - 1) / m_unit * m_unit; }

    void take(std::uint64_t from, std::uint64_t size)
    {
        if (size == 0)
            return;
        std::uint64_t end = from + whole(size);
        auto it = m_used.upper_bound(from);
        if (it != m_used.begin() && std::prev(it)->second >= from)
            --it;
        while (it != m_used.end() && it->first <= end) { // these become one
            from = std::min(from, it->first);
            end = std::max(end, it->second);
            it = m_used.erase(it);
        }
        m_used.emplace(from, end);
    }

    /// The first gap with room for `size` bytes, or else the end. It is taken from then on.
    [[nodiscard]] std::uint64_t find(std::uint64_t size)
    {
        std::uint64_t place = 0;
        for (const auto& [from, end] : m_used) {
            if (from >= place + whole(size))
                break;
            place = end;
        }
        take(place, size);
        return place;
    }

    [[nodiscard]] std::uint64_t total() const noexcept
    {
        std::uint64_t sum = 0;
        for (const auto& [from, end] : m_used)
            sum += end - from;
        return sum;
    }

private:
    std::uint64_t m_unit;
    std::map<std::uint64_t, std::uint64_t> m_used; ///< Start -> end.
};

PakArchive::Room PakArchive::usedRoom() const
{
    Room room(m_alignment);
    room.take(0, headSize());
    for (std::size_t i = 0; i < m_slots.size(); ++i)
        room.take(m_slots[i].dataOffset, m_entries[i].packedSize);
    return room;
}

std::uint64_t PakArchive::wastedBytes() const
{
    const std::uint64_t used = usedRoom().total();
    return m_file->size() > used ? m_file->size() - used : 0;
}

// ---- Data ------------------------------------------------------------------------------------

Result<ByteBuffer> PakArchive::encode(ByteSpan data) const
{
    if (m_storage == Storage::Zlib) {
        auto packed = compression::deflateZlib(data);
        if (!packed || m_version >= 2)
            return packed;
        ByteBuffer out;
        put(out, static_cast<std::uint32_t>(packed->size()));
        out.append_range(*packed);
        return out;
    }
    ByteBuffer out;
    put(out, kChunk);
    for (std::size_t at = 0; at < data.size(); at += kChunk) {
        const ByteSpan piece = data.subspan(at, std::min<std::size_t>(kChunk, data.size() - at));
        ByteBuffer packed;
        if (auto ok = compression::deflateRawAppend(piece, packed); !ok)
            return std::unexpected(ok.error());
        const bool plain = packed.size() >= kChunk; // the game has no room for more
        put(out, plain ? kPlainChunk : static_cast<std::uint32_t>(packed.size()));
        out.append_range(plain ? piece : ByteSpan(packed));
        if (plain)
            out.resize(out.size() + kChunk - piece.size());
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

/// Writes `data` the way this archive stores its files, where there is room for it, and notes that in `record`.
Result<std::uint64_t> PakArchive::store(std::ostream& out, Room& room, ByteSpan data, std::span<std::byte> record) const
{
    if (data.size() > UINT32_MAX)
        return fail(ErrorCode::Unsupported, "Blur archives cannot hold files of 4 GiB or more");
    ByteBuffer packed;
    if (m_storage != Storage::Stored) {
        auto encoded = encode(data);
        if (!encoded)
            return std::unexpected(encoded.error());
        packed = std::move(*encoded);
    }
    const ByteSpan stored = m_storage == Storage::Stored ? data : ByteSpan(packed);
    const std::uint64_t place = stored.empty() ? 0 : room.find(stored.size()); // (nothing of an empty file is read)
    const ByteBuffer rest(static_cast<std::size_t>(room.whole(stored.size()) - stored.size()));
    if (!writeAt(out, place, stored) || !writeAt(out, place + stored.size(), ByteSpan(rest)))
        return fail(ErrorCode::Io, "write failed in '{}' (disk full?)", u8name(path()));

    storeScalar(record, 12, static_cast<std::uint32_t>(data.size()));
    storeScalar(record, 16, pakTimeNow());
    storeScalar(record, 24, static_cast<std::int64_t>(place / m_alignment));
    if (m_version >= 2) {
        storeScalar(record, 32, contentHash(data));
        storeScalar(record, 36, static_cast<std::uint32_t>(stored.size()));
        if (m_entryStride == 64) {
            const auto digest = hash::sha1(stored);
            std::ranges::copy(asBytes(std::string_view(reinterpret_cast<const char*>(digest.data()), digest.size())),
                              record.begin() + 44);
        }
    }
    return stored.size();
}

void PakArchive::warnOfSignature(ReplaceReport& report) const
{
    auto signature = path();
    signature.replace_extension(".sig");
    std::error_code ec;
    if (std::filesystem::exists(signature, ec))
        report.warnings.push_back(std::format("{} is signed ({}), and that doesn't fit any more. In its folder cache, Blur closes itself with a "
                                              "changed copy of such an archive",
                                              u8name(path()), u8name(signature)));
}

Result<hash::Sha1Digest> PakArchive::digestOfHead(const RandomAccessFile& file) const
{
    const auto head = file.read(0, static_cast<std::size_t>(headSize()));
    if (!head)
        return std::unexpected(head.error());
    return hash::sha1(*head);
}

Result<void> PakArchive::checkUnchanged() const
{
    const auto now = RandomAccessFile::open(path()); // (m_file can still be the file that lay here before)
    if (!now)
        return std::unexpected(now.error());
    if ((*now)->size() == m_file->size())
        if (const auto head = digestOfHead(**now); head && *head == m_head)
            return {};
    return fail(ErrorCode::Io, "'{}' has changed on the disk since it was read, so nothing was written. Try it again", u8name(path()));
}

/// Opens the archive for changing, runs `job` and closes it. Without success the file gets its old length back.
Result<void> PakArchive::write(const std::function<Result<void>(std::fstream&)>& job) const
{
    if (auto ok = checkUnchanged(); !ok)
        return ok;
    std::fstream file(path(), std::ios::in | std::ios::out | std::ios::binary);
    if (!file)
        return fail(ErrorCode::Io, "cannot open '{}' for writing (read-only, or in use by the game?)", u8name(path()));
    const std::uint64_t before = m_file->size();
    auto done = job(file);
    file.close();
    if (done && !file)
        done = fail(ErrorCode::Io, "write failed in '{}' (disk full?)", u8name(path()));
    if (!done) {
        std::error_code ec;
        if (std::filesystem::file_size(path(), ec) > before && !ec)
            std::filesystem::resize_file(path(), before, ec);
    }
    return done;
}

// ---- What is in it --------------------------------------------------------------------------

/// What is in an archive while it is being changed, by its paths ("\\models\\a.model").
struct PakArchive::Contents {
    struct Item {
        std::size_t index = 0;            ///< The entry it is…
        const ByteBuffer* data = nullptr; ///< …unless it is new.
        const FilePatch* patch = nullptr; ///< What is different in the entry.
    };
    std::map<std::string, Item> files;
    std::map<std::string, std::uint64_t> folders{{"\\", 0}}; ///< With the date in their record, see m_folders.

    void addFoldersOf(std::string path)
    {
        while (path.size() > 1) {
            path = pakFolderOf(path);
            folders.try_emplace(path);
        }
    }
    /// The first of the folders around `path` that is a file; empty when it can be there.
    [[nodiscard]] std::string fileInTheWay(std::string path) const
    {
        for (path = pakFolderOf(path); path.size() > 1; path = pakFolderOf(path))
            if (files.contains(path))
                return path;
        return {};
    }
    /// Takes `path` and everything in it out and gives it back, with the paths it had.
    [[nodiscard]] Contents takeOut(const std::string& path)
    {
        Contents taken;
        taken.folders.clear();
        const auto move = [&path](auto& from, auto& to) {
            for (auto it = from.begin(); it != from.end();) {
                const auto current = it++;
                if (current->first == path || current->first.starts_with(path + "\\"))
                    to.insert(from.extract(current));
            }
        };
        move(files, taken.files);
        move(folders, taken.folders);
        return taken;
    }
};

std::map<std::string, ByteBuffer> PakArchive::listsAlong(const Contents& contents) const
{
    // The graphs that are new, other ones than before, or gone, by their folder.
    std::map<std::string, std::map<std::string, std::optional<ByteBuffer>>> graphs;
    const auto note = [&graphs](const std::string& path, std::optional<ByteBuffer> graph) {
        graphs[pakFolderOf(path)][path.substr(path.rfind('\\') + 1)] = std::move(graph);
    };
    for (const ArchiveEntry& entry : m_entries)
        if (const std::string path = pakPath(entry.path); isGraphPath(path) && !contents.files.contains(path))
            note(path, std::nullopt);
    for (const auto& [path, item] : contents.files) {
        if (!isGraphPath(path))
            continue;
        if (item.data)
            note(path, *item.data);
        else if (pakPath(m_entries[item.index].path) != path)
            if (auto graph = read(item.index))
                note(path, std::move(*graph));
    }
    std::map<std::string, ByteBuffer> lists;
    for (const auto& [folder, changed] : graphs)
        for (const auto& [path, item] : contents.files) {
            if (item.data || !isListPath(path) || pakFolderOf(path) != pakFolderOf(folder)) // (one that comes along is as it should be)
                continue;
            const auto list = read(item.index);
            if (auto fresh = list ? listFollowing(*list, changed) : std::nullopt)
                lists.emplace(path, std::move(*fresh));
        }
    return lists;
}

// ---- Other contents for one file -----------------------------------------------------------------

Result<ReplaceReport> PakArchive::replace(std::size_t index, ByteSpan data) const
{
    if (index >= m_entries.size())
        return fail(ErrorCode::NotFound, "entry {} out of range", index);
    if (const std::string why = m_lock.empty() ? refusal(index, data) : m_lock; !why.empty())
        return fail(ErrorCode::Unsupported, "{}", why);

    ReplaceReport report;
    report.storage = storageName();
    std::vector<std::pair<std::size_t, ByteSpan>> files{{index, data}};
    std::map<std::string, ByteBuffer> lists;
    if (isGraphPath(m_entries[index].path)) {
        Contents contents;
        for (std::size_t i = 0; i < m_entries.size(); ++i)
            contents.files.try_emplace(pakPath(m_entries[i].path), Contents::Item{.index = i, .data = nullptr});
        const ByteBuffer graph(data.begin(), data.end());
        contents.files[pakPath(m_entries[index].path)].data = &graph;
        lists = listsAlong(contents);
        for (const auto& [path, list] : lists) {
            files.emplace_back(contents.files[path].index, list);
            report.along.push_back(m_entries[contents.files[path].index].path);
        }
    }
    const auto done = write([&](std::fstream& file) -> Result<void> {
        Room room = usedRoom();
        std::vector<ByteBuffer> records;
        for (const auto& [i, contents] : files) {
            auto record = m_file->read(m_slots[i].entryOffset, m_entryStride);
            if (!record)
                return std::unexpected(record.error());
            const auto stored = store(file, room, contents, *record);
            if (!stored)
                return std::unexpected(stored.error());
            if (i == index)
                report.storedSize = *stored;
            records.push_back(std::move(*record));
        }
        file.flush();
        // Last of all, so that an interrupted change leaves the archive pointing at the old data. The names stay, and
        // with them the places in the table.
        for (std::size_t i = 0; i < files.size(); ++i)
            if (!writeAt(file, m_slots[files[i].first].entryOffset, ByteSpan(records[i])))
                return fail(ErrorCode::Io, "could not update the file table of '{}'", u8name(path()));
        return {};
    });
    if (!done)
        return std::unexpected(done.error());
    warnOfSignature(report);
    return report;
}

// ---- Files that come and go --------------------------------------------------------------------

Result<void> PakArchive::apply(Contents& contents, const ArchiveChange& change) const
{
    const std::string path = pakPath(change.path);
    const auto isThere = [&](const std::string& other) { return contents.files.contains(other) || contents.folders.contains(other); };
    if (path.size() < 2)
        return fail(ErrorCode::InvalidFormat, "a change needs a path");
    if (const std::string problem = pakPathProblem(change.path + change.name); !problem.empty())
        return fail(ErrorCode::Unsupported, "{}: {}", change.path, problem);
    using Kind = ArchiveChange::Kind;
    if (change.kind == Kind::Write || change.kind == Kind::AddFolder) {
        if (const std::string file = contents.fileInTheWay(path); !file.empty())
            return fail(ErrorCode::InvalidFormat, "{} is a file, not a folder", normalizeArchivePath(file));
        if (contents.folders.contains(path) || (change.kind == Kind::AddFolder && isThere(path)))
            return fail(ErrorCode::InvalidFormat, "'{}' is there already", change.path);
        contents.addFoldersOf(path);
        if (change.kind == Kind::AddFolder) {
            contents.folders.emplace(path, pakTimeNow());
        } else {
            if (const std::string why = refusalOf(normalizeArchivePath(path)); !why.empty())
                return fail(ErrorCode::Unsupported, "{}", why);
            contents.files[path] = {.index = 0, .data = &change.data};
        }
        return {};
    }
    if (!isThere(path))
        return fail(ErrorCode::NotFound, "'{}' isn't in this archive", change.path);
    if (change.kind == Kind::Remove) {
        (void)contents.takeOut(path);
        return {};
    }
    if (change.kind == Kind::Patch) {
        const auto file = contents.files.find(path);
        if (file == contents.files.end() || file->second.data || file->second.patch)
            return fail(ErrorCode::Unsupported, "'{}' can only be changed as a whole", change.path);
        file->second.patch = &change.patch;
        return {};
    }
    if (change.name.empty() || change.name.find_first_of("/\\:*?\"<>|") != std::string::npos)
        return fail(ErrorCode::InvalidFormat, "'{}' can't be a file name", change.name);
    const std::string folder = pakFolderOf(path);
    const std::string renamed = pakPath((folder.size() > 1 ? folder + "\\" : folder) + change.name);
    if (renamed == path) // (capitals make no difference to the game)
        return {};
    if (isThere(renamed))
        return fail(ErrorCode::InvalidFormat, "'{}' is there already", change.name);
    const Contents taken = contents.takeOut(path);
    for (const auto& [old, item] : taken.files)
        contents.files.emplace(renamed + old.substr(path.size()), item);
    for (const auto& [old, date] : taken.folders)
        contents.folders.emplace(renamed + old.substr(path.size()), date);
    return {};
}

Result<ReplaceReport> PakArchive::change(std::span<const ArchiveChange> changes) const
{
    if (!m_lock.empty())
        return fail(ErrorCode::Unsupported, "{}", m_lock);
    if (!canChange())
        return Archive::change(changes);

    Contents contents;
    for (std::size_t i = 0; i < m_entries.size(); ++i) {
        const std::string path = pakPath(m_entries[i].path);
        if (!contents.files.emplace(path, Contents::Item{.index = i, .data = nullptr}).second)
            return fail(ErrorCode::Unsupported, "'{}' has {} twice: files can't be added to it", u8name(this->path()), m_entries[i].path);
        contents.addFoldersOf(path);
    }
    for (const auto& [folder, date] : m_folders) {
        contents.addFoldersOf(pakPath(folder));
        contents.folders[pakPath(folder)] = date;
    }
    for (const ArchiveChange& change : changes)
        if (auto ok = apply(contents, change); !ok)
            return std::unexpected(ok.error());
    const std::map<std::string, ByteBuffer> lists = listsAlong(contents);
    for (const auto& [path, list] : lists)
        contents.files[path].data = &list;

    // The names, and the table's order: the game searches it by halves, sorted by hash.
    struct Row {
        std::string path;
        const Contents::Item* item = nullptr; ///< Null for a folder…
        std::uint64_t date = 0;               ///< …which has this instead.
        std::uint32_t hash = 0;
        std::uint32_t nameAt = 0;
    };
    std::vector<Row> rows;
    for (const auto& [path, item] : contents.files)
        rows.push_back({path, &item, 0, nameHash(path)});
    for (const auto& [path, date] : contents.folders)
        rows.push_back({path, nullptr, date, nameHash(path)});
    std::ranges::sort(rows, {}, &Row::path);
    ByteBuffer names(1);
    for (Row& row : rows) {
        row.nameAt = static_cast<std::uint32_t>(names.size());
        names.append_range(asBytes(row.path));
        names.push_back(std::byte{0});
    }
    names.push_back(std::byte{0});
    std::ranges::sort(rows, {}, &Row::hash);
    std::map<std::string, std::uint32_t> places; // of the folders' records in the table
    for (std::size_t i = 0; i < rows.size(); ++i) {
        if (i > 0 && rows[i].hash == rows[i - 1].hash)
            return fail(ErrorCode::Unsupported, "{} and {} have the same number, and the game can't tell them apart. Give one another name",
                        normalizeArchivePath(rows[i - 1].path), normalizeArchivePath(rows[i].path));
        if (!rows[i].item)
            places.emplace(rows[i].path, static_cast<std::uint32_t>(i * m_entryStride));
    }

    // The new beginning of the file, with the table still empty.
    Room room = usedRoom();
    auto head = m_file->read(0, static_cast<std::size_t>(m_namesOffset - (m_namesOffset > 0x3C ? 4 : 0)));
    if (!head)
        return std::unexpected(head.error());
    if (m_namesOffset > 0x3C)
        put(*head, static_cast<std::uint32_t>(names.size()));
    else
        storeScalar(*head, 0x38, static_cast<std::uint32_t>(names.size()));
    head->append_range(names);
    scrambleNames(std::span(*head).subspan(static_cast<std::size_t>(m_namesOffset)));
    head->resize(static_cast<std::size_t>(room.whole(head->size())));
    const std::size_t table = head->size();
    put(*head, static_cast<std::uint32_t>(rows.size()));
    put(*head, static_cast<std::uint32_t>(rows.size() * m_entryStride));
    head->resize(static_cast<std::size_t>(room.whole(head->size() + rows.size() * m_entryStride)));
    if (m_namesOffset > 0x3C) {
        storeScalar(*head, 0x24, static_cast<std::uint32_t>(table - m_alignment));
        storeScalar(*head, 0x28, static_cast<std::uint32_t>(head->size() - table));
    }
    room.take(0, head->size());

    ReplaceReport report;
    report.storage = storageName();
    for (const auto& [path, list] : lists)
        report.along.push_back(normalizeArchivePath(path));
    for (const Row& row : rows) {
        if (row.item && row.item->data)
            CountedWriting::expect(row.item->data->size());
        else if (row.item && row.item->patch)
            for (const FilePatch::Piece& piece : row.item->patch->pieces)
                CountedWriting::expect(piece.data.size());
    }
    const auto done = write([&](std::fstream& file) -> Result<void> {
        const auto failed = [this] { return fail(ErrorCode::Io, "write failed in '{}' (disk full?)", u8name(this->path())); };
        std::vector<FilePatch::Piece> last; // changes in the middle of data that the old table still lists
        for (std::size_t i = 0; i < rows.size(); ++i) {
            const Row& row = rows[i];
            std::array<std::byte, kLongestRecord> bytes{};
            const auto record = std::span(bytes).first(m_entryStride);
            if (!row.item) {
                storeScalar(record, 16, row.date);
                storeScalar(record, 24, std::int64_t{-1});
            } else if (row.item->data) {
                const auto stored = store(file, room, *row.item->data, record);
                if (!stored)
                    return std::unexpected(stored.error());
                report.storedSize += *stored;
            } else {
                const Slot& slot = m_slots[row.item->index];
                if (auto ok = m_file->readAt(slot.entryOffset, record); !ok)
                    return ok;
                const std::uint64_t size = m_entries[row.item->index].packedSize;
                bool isPatched = false;
                if (const FilePatch* patch = row.item->patch) {
                    if (slot.dataOffset >= head->size()) {
                        const auto stays = patchInPlace(file, room, row.item->index, *patch, record, last);
                        if (!stays)
                            return std::unexpected(stays.error());
                        isPatched = *stays;
                    }
                    if (!isPatched) { // it goes to where there is room for all of it
                        auto whole = read(row.item->index);
                        if (!whole)
                            return std::unexpected(whole.error());
                        const ByteBuffer changed = patch->appliedTo(std::move(*whole));
                        CountedWriting::expect(changed.size());
                        const auto stored = store(file, room, changed, record);
                        if (!stored)
                            return std::unexpected(stored.error());
                        isPatched = true;
                    }
                    for (const FilePatch::Piece& piece : patch->pieces)
                        report.storedSize += piece.data.size();
                }
                if (!isPatched && slot.dataOffset < head->size() && size > 0) { // the longer table needs the place
                    const std::uint64_t place = room.find(size);
                    if (auto ok = copyData(file, slot.dataOffset, place, size); !ok)
                        return ok;
                    storeScalar(record, 24, static_cast<std::int64_t>(place / m_alignment));
                }
            }
            storeScalar(record, 0, row.hash);
            storeScalar(record, 4, row.nameAt);
            storeScalar(record, 8, row.path == "\\" ? kNoFolder : places.at(pakFolderOf(row.path)));
            std::ranges::copy(record, head->begin() + static_cast<std::ptrdiff_t>(table + 8 + i * m_entryStride));
        }
        file.flush();
        if (!file)
            return failed();
        std::vector<FilePatch::Piece> before; // to put it back when the disk lets us down in the middle of it
        for (const FilePatch::Piece& piece : last) {
            auto old = m_file->read(piece.at, piece.data.size());
            if (!old)
                return std::unexpected(old.error());
            before.push_back({piece.at, std::move(*old)});
        }
        bool fine = std::ranges::all_of(last, [&file](const FilePatch::Piece& piece) { return writeAt(file, piece.at, piece.data); });
        if (fine && writeAt(file, 0, ByteSpan(*head)))
            return {};
        file.clear();
        for (const FilePatch::Piece& piece : before)
            writeAt(file, piece.at, piece.data);
        return failed();
    });
    if (!done)
        return std::unexpected(done.error());
    warnOfSignature(report);
    return report;
}

std::optional<std::uint64_t> PakArchive::roomBehind(std::size_t index) const
{
    const std::uint64_t place = m_slots[index].dataOffset;
    std::uint64_t next = UINT64_MAX;
    for (std::size_t i = 0; i < m_slots.size(); ++i) {
        if (i == index || m_entries[i].packedSize == 0)
            continue;
        const std::uint64_t other = m_slots[i].dataOffset;
        if (other == place || (other < place && other + m_entries[i].packedSize > place))
            return std::nullopt;
        if (other > place)
            next = std::min(next, other);
    }
    return next;
}

Result<std::uint32_t> PakArchive::patchedHash(std::size_t index, const FilePatch& patch) const
{
    constexpr std::uint64_t kBlock = 32 * 1024; // see contentHash()
    const std::uint64_t old = m_entries[index].size;
    std::uint32_t sum = m_slots[index].hash;
    const auto touched = [&](std::uint64_t from, std::uint64_t to) {
        return to > std::min(old, patch.size) || std::ranges::any_of(patch.pieces, [&](const FilePatch::Piece& piece) { return piece.at < to && piece.at + piece.data.size() > from; });
    };
    for (std::uint64_t from = 0; from < std::max(old, patch.size); from += kBlock) {
        const std::uint64_t to = std::min(from + kBlock, std::max(old, patch.size));
        if (!touched(from, to))
            continue;
        ByteBuffer block;
        if (from < old) {
            auto before = m_file->read(m_slots[index].dataOffset + from, static_cast<std::size_t>(std::min(old, from + kBlock) - from));
            if (!before)
                return std::unexpected(before.error());
            block = std::move(*before);
            sum -= contentHash(block);
        }
        if (from >= patch.size)
            continue;
        block.resize(static_cast<std::size_t>(std::min(patch.size, from + kBlock) - from));
        for (const FilePatch::Piece& piece : patch.pieces) {
            const std::uint64_t first = std::max(from, piece.at), last = std::min(from + block.size(), piece.at + piece.data.size());
            if (first < last)
                std::ranges::copy(ByteSpan(piece.data).subspan(static_cast<std::size_t>(first - piece.at), static_cast<std::size_t>(last - first)),
                                  block.begin() + static_cast<std::ptrdiff_t>(first - from));
        }
        sum += contentHash(block);
    }
    return sum;
}

Result<bool> PakArchive::patchInPlace(std::ostream& out, Room& room, std::size_t index, const FilePatch& patch, std::span<std::byte> record,
                                      std::vector<FilePatch::Piece>& last) const
{
    const Slot& slot = m_slots[index];
    const std::uint64_t old = m_entries[index].size;
    const auto behind = roomBehind(index);
    // (Records with 64 bytes hold a number that is worked out from the whole file.)
    if (m_storage != Storage::Stored || m_entryStride == 64 || patch.size > UINT32_MAX || !behind || slot.dataOffset + room.whole(patch.size) > *behind)
        return false;
    const auto hash = patchedHash(index, patch);
    if (!hash)
        return std::unexpected(hash.error());
    room.take(slot.dataOffset, patch.size);

    // Behind the old end lies nothing that anybody reads, but maybe something old: zeros go there as well.
    const auto put = [&](std::uint64_t at, ByteSpan data) { return writeAt(out, slot.dataOffset + at, data); };
    const std::uint64_t end = room.whole(patch.size);
    std::uint64_t at = old;
    const auto zerosUpTo = [&](std::uint64_t to) {
        const bool fine = at >= to || put(at, ByteBuffer(static_cast<std::size_t>(to - at)));
        at = std::max(at, to);
        return fine;
    };
    bool fine = true;
    for (const FilePatch::Piece& piece : patch.pieces) {
        const std::uint64_t inside = piece.at < old ? std::min<std::uint64_t>(old - piece.at, piece.data.size()) : 0;
        if (inside > 0)
            last.push_back({slot.dataOffset + piece.at, ByteBuffer(piece.data.begin(), piece.data.begin() + static_cast<std::ptrdiff_t>(inside))});
        if (inside == piece.data.size())
            continue;
        const std::uint64_t from = piece.at + inside;
        const ByteSpan rest = ByteSpan(piece.data).subspan(static_cast<std::size_t>(inside));
        fine = fine && zerosUpTo(from) && put(from, rest);
        at = from + rest.size();
    }
    if (patch.size > old)
        fine = fine && zerosUpTo(end);
    if (!fine)
        return fail(ErrorCode::Io, "write failed in '{}' (disk full?)", u8name(path()));
    storeScalar(record, 12, static_cast<std::uint32_t>(patch.size));
    storeScalar(record, 16, pakTimeNow());
    storeScalar(record, 32, *hash);
    storeScalar(record, 36, static_cast<std::uint32_t>(patch.size));
    return true;
}

/// Copies a file's data to another place, with zeros up to the end of its last unit.
Result<void> PakArchive::copyData(std::ostream& out, std::uint64_t from, std::uint64_t to, std::uint64_t size) const
{
    ByteBuffer piece;
    for (std::uint64_t done = 0; done < size; done += piece.size()) {
        piece.resize(static_cast<std::size_t>(std::min<std::uint64_t>(kStep, size - done)));
        if (auto ok = m_file->readAt(from + done, piece); !ok)
            return ok;
        if (!writeAt(out, to + done, ByteSpan(piece)))
            return fail(ErrorCode::Io, "write failed in '{}' (disk full?)", u8name(path()));
    }
    const ByteBuffer rest(static_cast<std::size_t>((m_alignment - size % m_alignment) % m_alignment));
    if (!writeAt(out, to + size, ByteSpan(rest)))
        return fail(ErrorCode::Io, "write failed in '{}' (disk full?)", u8name(path()));
    return {};
}

// ---- Without the gaps ----------------------------------------------------------------------------

Result<ReplaceReport> PakArchive::compact() const
{
    if (!m_lock.empty())
        return fail(ErrorCode::Unsupported, "{}", m_lock);
    if (auto ok = checkUnchanged(); !ok)
        return std::unexpected(ok.error());
    const std::uint64_t used = usedRoom().total();
    std::error_code ec;
    if (const auto space = std::filesystem::space(path().parent_path(), ec); !ec && space.available < used + (64u << 20))
        return fail(ErrorCode::Io, "tidying up needs {} of free space on the disk", formatSize(used));
    CountedWriting::expect(used);

    auto head = m_file->read(0, static_cast<std::size_t>(headSize()));
    if (!head)
        return std::unexpected(head.error());
    Room room(m_alignment);
    head->resize(static_cast<std::size_t>(room.whole(headSize())));
    room.take(0, head->size());
    std::vector<std::size_t> order;
    for (std::size_t i = 0; i < m_slots.size(); ++i)
        if (m_entries[i].packedSize > 0)
            order.push_back(i);
    std::ranges::sort(order, {}, [this](std::size_t i) { return m_slots[i].dataOffset; });

    std::filesystem::path fresh = path();
    fresh += ".new";
    const auto writeAll = [&]() -> Result<void> {
        std::ofstream out(fresh, std::ios::binary | std::ios::trunc);
        if (!out)
            return fail(ErrorCode::Io, "cannot create '{}'", u8name(fresh));
        std::map<std::uint64_t, std::uint64_t> moved; // (files with the same data can share it)
        for (const std::size_t i : order) {
            const std::uint64_t size = m_entries[i].packedSize;
            auto [known, isNew] = moved.try_emplace(m_slots[i].dataOffset);
            if (isNew) {
                known->second = room.find(size);
                if (auto ok = copyData(out, m_slots[i].dataOffset, known->second, size); !ok)
                    return ok;
            }
            storeScalar(*head, static_cast<std::size_t>(m_slots[i].entryOffset + 24), static_cast<std::int64_t>(known->second / m_alignment));
        }
        writeAt(out, 0, ByteSpan(*head));
        out.close();
        return out ? Result<void>{} : fail(ErrorCode::Io, "writing failed (disk full?)");
    };
    if (auto ok = writeAll(); !ok) {
        std::filesystem::remove(fresh, ec);
        return std::unexpected(ok.error());
    }
    const std::uint64_t now = std::filesystem::file_size(fresh, ec);
    if (auto ok = checkUnchanged(); !ok) { // (writing it took a while)
        std::filesystem::remove(fresh, ec);
        return std::unexpected(ok.error());
    }
    if (auto ok = takePlace(fresh, path()); !ok)
        return std::unexpected(ok.error());
    ReplaceReport report;
    report.storage = std::format("{} smaller", formatSize(m_file->size() > now ? m_file->size() - now : 0));
    report.storedSize = now;
    return report;
}

} // namespace viewer::games::blur
