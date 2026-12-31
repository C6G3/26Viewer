#include "RpfFile.hpp"

#include "KeyFinder.hpp"
#include "Resource.hpp"

#include "viewer/core/Compression.hpp"
#include "viewer/core/FileTypes.hpp"

#include <algorithm>
#include <limits>
#include <mutex>
#include <optional>
#include <ranges>

namespace viewer::games::gta5 {

namespace fs = std::filesystem;
using Kind = RpfRecord::Kind;

namespace {

std::string u8(const fs::path& path)
{
    const auto text = path.u8string();
    return {reinterpret_cast<const char*>(text.data()), text.size()};
}

/// Part of a file; keeps the file open as long as it is used.
class Slice final : public ByteSource {
public:
    Slice(std::shared_ptr<const RandomAccessFile> file, std::uint64_t start, std::uint64_t size)
        : m_file(std::move(file)), m_start(start), m_size(size)
    {
    }
    std::uint64_t size() const noexcept override { return m_size; }
    Result<ByteBuffer> read(std::uint64_t offset, std::size_t count) const override
    {
        if (offset > m_size || count > m_size - offset)
            return fail(ErrorCode::OutOfBounds, "read past the end of the file");
        return m_file->read(m_start + offset, count);
    }

private:
    std::shared_ptr<const RandomAccessFile> m_file;
    std::uint64_t m_start;
    std::uint64_t m_size;
};

/// Runs of blocks that are in use.
class BlockMap {
public:
    void use(std::uint64_t first, std::uint64_t count)
    {
        if (count != 0)
            m_used.emplace_back(first, first + count);
    }
    /// The smallest gap that takes `count` blocks, else the place behind everything.
    [[nodiscard]] std::uint64_t place(std::uint64_t count)
    {
        std::ranges::sort(m_used);
        std::uint64_t best = 0;
        std::uint64_t bestSize = std::numeric_limits<std::uint64_t>::max();
        std::uint64_t end = 0;
        for (const auto& [first, last] : m_used) {
            if (first > end && first - end >= count && first - end < bestSize) {
                best = end;
                bestSize = first - end;
            }
            end = std::max(end, last);
        }
        const std::uint64_t found = best != 0 ? best : end;
        use(found, count);
        return found;
    }

private:
    std::vector<std::pair<std::uint64_t, std::uint64_t>> m_used;
};

std::uint64_t headerBlocks(const RpfDirectory& directory)
{
    return blocksFor(16 + 16 * directory.records.size() + directory.names.size());
}

/// The files open at the moment, by path.
struct OpenFiles {
    std::mutex mutex;
    std::map<fs::path, std::weak_ptr<RpfFile>> files;
};
OpenFiles& openFiles()
{
    static OpenFiles instance;
    return instance;
}

} // namespace

// ---- Reading -----------------------------------------------------------------------------------------------

Result<std::shared_ptr<RpfFile>> RpfFile::open(const fs::path& path)
{
    std::error_code ec;
    const fs::path key = fs::absolute(path, ec).lexically_normal();
    {
        const std::scoped_lock lock(openFiles().mutex);
        if (const auto it = openFiles().files.find(key); it != openFiles().files.end())
            if (auto file = it->second.lock(); file && file->isCurrent())
                return file;
    }
    std::shared_ptr<RpfFile> file(new RpfFile(key));
    if (auto ok = file->load(); !ok)
        return std::unexpected(ok.error());
    const std::scoped_lock lock(openFiles().mutex);
    openFiles().files[key] = file;
    return file;
}

Result<void> RpfFile::load()
{
    auto reader = RandomAccessFile::open(m_path);
    if (!reader)
        return std::unexpected(reader.error());
    m_reader = std::move(*reader);
    rememberStamp();

    const auto head = m_reader->read(0, static_cast<std::size_t>(std::min<std::uint64_t>(m_reader->size(), 16)));
    if (!head)
        return std::unexpected(head.error());
    const GameKeys* gameKeys = nullptr;
    if (startsLikeRpf(*head)) {
        const auto lock = static_cast<RpfLock>(loadScalar<std::uint32_t>(*head, 12));
        if (lock != RpfLock::Open && lock != RpfLock::None) {
            const auto found = keys();
            if (!found)
                return std::unexpected(found.error());
            gameKeys = *found;
        }
    }
    auto directory = readDirectory(*m_reader, 0, m_reader->size(), u8(m_path.filename()), gameKeys);
    if (!directory)
        return std::unexpected(directory.error());
    m_root = std::make_unique<Node>();
    m_root->directory = std::move(*directory);
    ++m_generation;
    return {};
}

bool RpfFile::isCurrent() const
{
    const std::shared_lock lock(m_mutex);
    std::error_code ec;
    return fs::file_size(m_path, ec) == m_fileSize && fs::last_write_time(m_path, ec) == m_fileTime && !ec;
}

void RpfFile::rememberStamp()
{
    std::error_code ec;
    m_fileSize = fs::file_size(m_path, ec);
    m_fileTime = fs::last_write_time(m_path, ec);
}

Result<const GameKeys*> RpfFile::keys() const
{
    if (!m_keys) {
        auto found = keysFor(m_path);
        if (!found)
            return std::unexpected(found.error());
        m_keys = std::move(*found);
    }
    return m_keys.get();
}

Result<RpfFile::Node*> RpfFile::child(Node& node, std::uint32_t number) const
{
    if (const auto it = node.children.find(number); it != node.children.end())
        return it->second.get();
    const RpfRecord& record = node.directory.records[number];
    if (record.kind != Kind::Binary || record.packed || record.locked)
        return fail(ErrorCode::InvalidFormat, "'{}' isn't an archive", node.directory.nameOf(record));
    const std::uint64_t start = node.directory.start + record.block * kRpfBlock;
    const auto head = m_reader->read(start, static_cast<std::size_t>(std::min<std::uint64_t>(record.stored, 16)));
    if (!head)
        return std::unexpected(head.error());
    if (!startsLikeRpf(*head))
        return fail(ErrorCode::InvalidFormat, "'{}' isn't an archive", node.directory.nameOf(record));
    const GameKeys* gameKeys = nullptr;
    const auto lock = static_cast<RpfLock>(loadScalar<std::uint32_t>(*head, 12));
    if (lock != RpfLock::Open && lock != RpfLock::None) {
        const auto found = keys();
        if (!found)
            return std::unexpected(found.error());
        gameKeys = *found;
    }
    auto directory = readDirectory(*m_reader, start, record.stored, std::string(node.directory.nameOf(record)),
                                   gameKeys);
    if (!directory)
        return std::unexpected(directory.error());
    auto made = std::make_unique<Node>();
    made->directory = std::move(*directory);
    made->parent = &node;
    made->record = number;
    return node.children.emplace(number, std::move(made)).first->second.get();
}

Result<RpfFile::Node*> RpfFile::find(const Inner& archive) const
{
    Node* node = m_root.get();
    for (const std::string& step : archive) {
        const auto number = findRecord(node->directory, step);
        if (!number)
            return std::unexpected(number.error());
        const auto next = child(*node, *number);
        if (!next)
            return std::unexpected(next.error());
        node = *next;
    }
    return node;
}

Result<std::uint32_t> RpfFile::findRecord(const RpfDirectory& directory, std::string_view path)
{
    std::uint32_t current = 0;
    for (const auto part : path | std::views::split('/')) {
        const std::string name = toLower(std::string_view(part.begin(), part.end()));
        if (name.empty())
            continue;
        const RpfRecord& folder = directory.records[current];
        std::optional<std::uint32_t> found;
        for (std::uint32_t i = 0; folder.kind == Kind::Folder && i < folder.count && !found; ++i)
            if (toLower(directory.nameOf(directory.records[folder.first + i])) == name)
                found = folder.first + i;
        if (!found)
            return fail(ErrorCode::NotFound, "'{}' isn't in {}", path, directory.name);
        current = *found;
    }
    return current;
}

Result<std::uint32_t> RpfFile::findRecord(const Node& node, const Entry& entry) const
{
    if (entry.generation == m_generation && entry.record < node.directory.records.size())
        return entry.record;
    return findRecord(node.directory, entry.path);
}

Result<RpfFile::Listing> RpfFile::list(const Inner& archive) const
{
    const std::unique_lock lock(m_mutex); // may read a table of contents and keep it
    const auto node = find(archive);
    if (!node)
        return std::unexpected(node.error());
    return Listing{(*node)->directory, m_generation};
}

Result<RpfRecord> RpfFile::record(const Inner& archive, const Entry& entry) const
{
    const std::unique_lock lock(m_mutex);
    const auto node = find(archive);
    if (!node)
        return std::unexpected(node.error());
    const auto number = findRecord(**node, entry);
    if (!number)
        return std::unexpected(number.error());
    return (*node)->directory.records[*number];
}

const RpfFile::Node* RpfFile::findRead(const Inner& archive) const
{
    const Node* node = m_root.get();
    for (const std::string& step : archive) {
        const auto number = findRecord(node->directory, step);
        const auto it = number ? node->children.find(*number) : node->children.end();
        if (it == node->children.end())
            return nullptr;
        node = it->second.get();
    }
    return node;
}

Result<ByteBuffer> RpfFile::read(const Inner& archive, const Entry& entry) const
{
    for (;;) {
        {
            // Several threads read at the same time; a change waits until they are done.
            const std::shared_lock lock(m_mutex);
            if (const Node* node = findRead(archive)) {
                const auto number = findRecord(*node, entry);
                if (!number)
                    return std::unexpected(number.error());
                const RpfRecord& record = node->directory.records[*number];
                if (!record.locked || m_keys)
                    return readRecord(*node, record, node->directory.nameOf(record));
            }
        }
        // Something is missing: a table of contents that hasn't been read yet, or the keys.
        const std::unique_lock lock(m_mutex);
        if (const auto node = find(archive); !node)
            return std::unexpected(node.error());
        if (const auto gameKeys = keys(); !gameKeys)
            if (const Node* node = findRead(archive))
                if (const auto number = findRecord(*node, entry); number && node->directory.records[*number].locked)
                    return std::unexpected(gameKeys.error());
    }
}

Result<std::shared_ptr<const ByteSource>> RpfFile::slice(const Inner& archive, const Entry& entry) const
{
    const std::unique_lock lock(m_mutex);
    const auto node = find(archive);
    if (!node)
        return std::unexpected(node.error());
    const auto number = findRecord(**node, entry);
    if (!number)
        return std::unexpected(number.error());
    const RpfDirectory& directory = (*node)->directory;
    const RpfRecord& record = directory.records[*number];
    if (record.kind != Kind::Binary || record.packed || record.locked)
        return nullptr;
    return std::make_shared<Slice>(m_reader, directory.start + record.block * kRpfBlock, record.stored);
}

Result<ByteBuffer> RpfFile::readRecord(const Node& node, const RpfRecord& record, std::string_view name) const
{
    if (record.kind == Kind::Folder)
        return fail(ErrorCode::InvalidFormat, "'{}' is a folder", name);
    auto data = m_reader->read(node.directory.start + record.block * kRpfBlock, record.stored);
    if (!data)
        return std::unexpected(data.error());

    const bool resource = record.kind == Kind::Resource;
    const std::size_t payload = resource ? std::min<std::size_t>(ResourceHeader::kSize, data->size()) : 0;
    if (record.locked && m_keys) {
        const std::span<std::byte> locked = std::span(*data).subspan(payload);
        // (Mod tools unlock an archive's table but leave its files as they were: those of the game are "NG".)
        if (node.directory.lock == RpfLock::Aes)
            Aes256(m_keys->aes).decrypt(locked);
        else
            m_keys->unlock(locked, name, resource ? record.stored : record.size);
    }
    if (resource) {
        if (data->size() < ResourceHeader::kSize)
            return fail(ErrorCode::InvalidFormat, "'{}' is damaged: too small for a resource", name);
        ResourceHeader{ResourceHeader::versionOf(record.systemFlags, record.graphicsFlags),
                       {record.systemFlags},
                       {record.graphicsFlags}}
            .write(*data);
        return data;
    }
    if (!record.packed)
        return data;
    ByteBuffer out;
    if (auto ok = compression::inflateRawAppend(*data, record.size, out); !ok)
        return std::unexpected(ok.error());
    return out;
}

// ---- Changing ----------------------------------------------------------------------------------------------

/// A file or folder of an archive that is being changed.
struct RpfFile::Item {
    std::string name;
    RpfRecord record;
    std::vector<std::unique_ptr<Item>> items; ///< Folders.
    std::unique_ptr<Node> archive;            ///< An archive in the archive, if it has been read.
    std::optional<ByteBuffer> data;           ///< New contents, as they are stored.

    [[nodiscard]] bool isFolder() const noexcept { return record.kind == Kind::Folder; }
    [[nodiscard]] Item* find(std::string_view wanted) const
    {
        const std::string lower = toLower(wanted);
        const auto it = std::ranges::find_if(items, [&](const auto& item) { return toLower(item->name) == lower; });
        return it == items.end() ? nullptr : it->get();
    }
};

/// Writes changes into the file. In an order that never leaves it broken for long: new data goes to free
/// blocks, and only when it is all there the table of contents is written.
class RpfFile::Writer {
public:
    Writer(RpfFile& file, std::fstream& stream) : m_file(file), m_stream(stream) {}

    /// Unlocks an archive and those around it, the outermost first.
    Result<void> unlock(Node& node);
    Result<void> change(Node& node, std::span<const ArchiveChange> changes, ReplaceReport& report);
    /// Makes the file on the disk as long as its archive says.
    Result<void> finish();

private:
    static std::unique_ptr<Item> itemsOf(Node& node);
    static void itemsBelow(Node& node, std::uint32_t folder, Item& into);
    Result<void> apply(Node& node, Item& top, const ArchiveChange& change, ReplaceReport& report);
    static Result<void> encode(Item& item, ByteSpan data, bool keepPlain, ReplaceReport& report);
    /// Gives a file that is locked with its own name a form that doesn't depend on it.
    Result<void> freeFromName(Node& node, Item& item);
    /// Makes room for an archive of `size` bytes where `node` is, moving things in the archives around it.
    Result<void> grow(Node& node, std::uint64_t size);
    Result<void> copyBlocks(std::uint64_t from, std::uint64_t to, std::uint64_t blocks);
    Result<void> write(std::uint64_t at, ByteSpan data);
    Result<void> writeTable(Node& node, std::uint64_t atLeastBlocks = 0);
    static void moveTo(Node& node, std::uint64_t start);

    RpfFile& m_file;
    std::fstream& m_stream;
};

void RpfFile::Writer::moveTo(Node& node, std::uint64_t start)
{
    node.directory.start = start;
    for (const auto& [number, child] : node.children)
        moveTo(*child, start + node.directory.records[number].block * kRpfBlock);
}

Result<void> RpfFile::Writer::write(std::uint64_t at, ByteSpan data)
{
    m_stream.seekp(static_cast<std::streamoff>(at));
    m_stream.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
    if (!m_stream)
        return fail(ErrorCode::Io, "writing to '{}' failed (disk full?)", u8(m_file.m_path.filename()));
    return {};
}

Result<void> RpfFile::Writer::copyBlocks(std::uint64_t from, std::uint64_t to, std::uint64_t blocks)
{
    ByteBuffer buffer(4 << 20);
    std::uint64_t left = blocks * kRpfBlock;
    const std::uint64_t fileSize = m_file.m_reader->size();
    while (left > 0) {
        const auto step = static_cast<std::size_t>(std::min<std::uint64_t>(left, buffer.size()));
        // The last file of an archive may end before its block does.
        const std::uint64_t there = from < fileSize ? std::min<std::uint64_t>(step, fileSize - from) : 0;
        std::ranges::fill(std::span(buffer).first(step), std::byte{0});
        m_stream.seekg(static_cast<std::streamoff>(from));
        m_stream.read(reinterpret_cast<char*>(buffer.data()), static_cast<std::streamsize>(step));
        if (m_stream.gcount() < static_cast<std::streamsize>(there))
            return fail(ErrorCode::Io, "reading from '{}' failed", u8(m_file.m_path.filename()));
        m_stream.clear();
        if (auto ok = write(to, ByteSpan(buffer).first(step)); !ok)
            return ok;
        from += step;
        to += step;
        left -= step;
    }
    return {};
}

Result<void> RpfFile::Writer::writeTable(Node& node, std::uint64_t atLeastBlocks)
{
    auto table = writeDirectory(node.directory);
    if (!table)
        return std::unexpected(table.error());
    if (table->size() < atLeastBlocks * kRpfBlock)
        table->resize(static_cast<std::size_t>(atLeastBlocks * kRpfBlock));
    if (auto ok = write(node.directory.start, *table); !ok)
        return ok;
    m_stream.flush();
    return m_stream ? Result<void>{} : fail(ErrorCode::Io, "writing to '{}' failed", u8(m_file.m_path.filename()));
}

Result<void> RpfFile::Writer::unlock(Node& node)
{
    if (node.parent)
        if (auto ok = unlock(*node.parent); !ok)
            return ok;
    RpfDirectory& directory = node.directory;
    if (directory.lock == RpfLock::Open || directory.lock == RpfLock::None)
        return {};
    if (directory.lock == RpfLock::Aes) {
        // Its locked files would be taken for "NG" ones afterwards: unlock them, too.
        for (RpfRecord& record : directory.records) {
            if (!record.locked || record.kind != Kind::Binary)
                continue;
            const std::uint64_t at = directory.start + record.block * kRpfBlock;
            auto data = m_file.m_reader->read(at, record.stored);
            if (!data)
                return std::unexpected(data.error());
            Aes256(m_file.m_keys->aes).decrypt(*data);
            if (auto ok = write(at, *data); !ok)
                return ok;
            record.locked = false;
        }
    }
    const std::uint64_t blocks = headerBlocks(directory);
    directory.lock = RpfLock::Open;
    return writeTable(node, blocks);
}

void RpfFile::Writer::itemsBelow(Node& node, std::uint32_t folder, Item& into)
{
    const RpfRecord& record = node.directory.records[folder];
    for (std::uint32_t i = record.first; i < record.first + record.count; ++i) {
        auto item = std::make_unique<Item>();
        item->record = node.directory.records[i];
        item->name = std::string(node.directory.nameOf(item->record));
        if (const auto it = node.children.find(i); it != node.children.end())
            item->archive = std::move(it->second);
        if (item->isFolder())
            itemsBelow(node, i, *item);
        into.items.push_back(std::move(item));
    }
}

std::unique_ptr<RpfFile::Item> RpfFile::Writer::itemsOf(Node& node)
{
    auto top = std::make_unique<Item>();
    top->record = node.directory.records.front();
    itemsBelow(node, 0, *top);
    node.children.clear();
    return top;
}

Result<void> RpfFile::Writer::encode(Item& item, ByteSpan data, bool keepPlain, ReplaceReport& report)
{
    if (data.size() > std::numeric_limits<std::uint32_t>::max())
        return fail(ErrorCode::Unsupported, "an archive can't hold files of 4 GiB or more");
    const auto size = static_cast<std::uint32_t>(data.size());
    RpfRecord record;
    ByteBuffer stored;
    if (ResourceHeader::startsLikeOne(data)) {
        const auto header = ResourceHeader::read(data);
        record.kind = Kind::Resource;
        record.stored = size;
        record.systemFlags = header->system.value;
        record.graphicsFlags = header->graphics.value;
        stored.assign(data.begin(), data.end());
        if (size >= 0xFFFFFF) // the table has no room for its size: it goes into the header
            for (const auto& [place, shift] : {std::pair{7, 0}, std::pair{14, 8}, std::pair{5, 16}, std::pair{2, 24}})
                stored[static_cast<std::size_t>(place)] = static_cast<std::byte>(size >> shift);
        report.storage = "resource";
    } else {
        record.kind = Kind::Binary;
        record.size = size;
        if (!keepPlain) {
            if (auto ok = compression::deflateRawAppend(data, stored); !ok)
                return ok;
            record.packed = stored.size() < data.size() && stored.size() <= 0xFFFFFF;
        }
        if (!record.packed)
            stored.assign(data.begin(), data.end());
        record.stored = static_cast<std::uint32_t>(stored.size());
        report.storage = record.packed ? "deflate" : "uncompressed";
    }
    report.storedSize += stored.size();
    item.record = record;
    item.data = std::move(stored);
    item.archive.reset();
    return {};
}

Result<void> RpfFile::Writer::freeFromName(Node& node, Item& item)
{
    if (item.isFolder())
        return {};
    if (item.record.kind == Kind::Resource && item.record.locked)
        return fail(ErrorCode::Unsupported, "'{}' can't be renamed: it is locked with its name", item.name);
    if (item.record.locked && !item.data) {
        auto data = m_file.readRecord(node, item.record, item.name);
        if (!data)
            return std::unexpected(data.error());
        ReplaceReport ignored;
        return encode(item, *data, !item.record.packed, ignored);
    }
    if (extensionOf(item.name) == "rpf" && !item.data && !item.record.packed) {
        // An archive's key depends on its name as well.
        const std::uint64_t start = node.directory.start + item.record.block * kRpfBlock;
        if (!item.archive) {
            auto directory = readDirectory(*m_file.m_reader, start, item.record.stored, item.name, m_file.m_keys.get());
            if (!directory)
                return {}; // not an archive after all
            item.archive = std::make_unique<Node>();
            item.archive->directory = std::move(*directory);
        }
        if (item.archive->directory.lock != RpfLock::Open && item.archive->directory.lock != RpfLock::None) {
            item.archive->parent = nullptr; // (those around it are unlocked already)
            return unlock(*item.archive);
        }
    }
    return {};
}

Result<void> RpfFile::Writer::apply(Node& node, Item& top, const ArchiveChange& change, ReplaceReport& report)
{
    std::vector<std::string> parts;
    for (const auto part : change.path | std::views::split('/'))
        if (!part.empty())
            parts.emplace_back(part.begin(), part.end());
    if (parts.empty())
        return fail(ErrorCode::InvalidFormat, "a change needs a path");
    const bool makesFolders = change.kind == ArchiveChange::Kind::Write || change.kind == ArchiveChange::Kind::AddFolder;

    Item* folder = &top;
    for (std::size_t i = 0; i + 1 < parts.size(); ++i) {
        Item* next = folder->find(parts[i]);
        if (!next && makesFolders) {
            folder->items.push_back(std::make_unique<Item>());
            next = folder->items.back().get();
            next->name = parts[i];
        }
        if (!next || !next->isFolder())
            return fail(ErrorCode::NotFound, "'{}' isn't a folder of this archive", parts[i]);
        folder = next;
    }
    const std::string& name = parts.back();
    Item* item = folder->find(name);

    switch (change.kind) {
    case ArchiveChange::Kind::Write: {
        if (item && item->isFolder())
            return fail(ErrorCode::InvalidFormat, "'{}' is a folder", change.path);
        const std::string extension = extensionOf(name);
        // Archives and sounds are read in place and never packed; the rest stays as it was.
        bool keepPlain = extension == "rpf" || extension == "awc";
        if (item)
            keepPlain = keepPlain || (item->record.kind == Kind::Binary && !item->record.packed && item->record.size > 0);
        if (!item) {
            folder->items.push_back(std::make_unique<Item>());
            item = folder->items.back().get();
            item->name = name;
        }
        return encode(*item, change.data, keepPlain, report);
    }
    case ArchiveChange::Kind::AddFolder:
        if (item)
            return fail(ErrorCode::InvalidFormat, "'{}' is there already", change.path);
        folder->items.push_back(std::make_unique<Item>());
        folder->items.back()->name = name;
        return {};
    case ArchiveChange::Kind::Remove:
        if (!item)
            return fail(ErrorCode::NotFound, "'{}' isn't in this archive", change.path);
        std::erase_if(folder->items, [&](const auto& other) { return other.get() == item; });
        return {};
    case ArchiveChange::Kind::Rename:
        if (!item)
            return fail(ErrorCode::NotFound, "'{}' isn't in this archive", change.path);
        if (change.name.empty() || change.name.find_first_of("/\\:*?\"<>|") != std::string::npos)
            return fail(ErrorCode::InvalidFormat, "'{}' can't be a file name", change.name);
        if (Item* other = folder->find(change.name); other && other != item)
            return fail(ErrorCode::InvalidFormat, "'{}' is there already", change.name);
        if (auto ok = freeFromName(node, *item); !ok)
            return ok;
        item->name = change.name;
        return {};
    case ArchiveChange::Kind::Patch: return fail(ErrorCode::Unsupported, "'{}' can only be written as a whole", change.path);
    }
    return {};
}

Result<void> RpfFile::Writer::grow(Node& node, std::uint64_t size)
{
    if (size <= node.directory.size)
        return {};
    if (!node.parent) {
        node.directory.size = size;
        return {};
    }
    if (size > std::numeric_limits<std::uint32_t>::max())
        return fail(ErrorCode::Unsupported, "'{}' would get bigger than the 4 GiB an inner archive can have",
                    node.directory.name);
    Node& around = *node.parent;
    auto& records = around.directory.records;
    const std::uint64_t needed = blocksFor(size);
    const std::uint64_t first = records[node.record].block;
    const auto isInTheWay = [&](const RpfRecord& other) {
        return other.kind != Kind::Folder && other.block > first && other.block < first + needed;
    };
    BlockMap map;
    map.use(0, headerBlocks(around.directory));
    std::uint64_t inTheWay = 0;
    for (const RpfRecord& other : records) {
        if (other.kind == Kind::Folder)
            continue;
        map.use(other.block, blocksFor(other.stored));
        if (isInTheWay(other))
            inTheWay += blocksFor(other.stored);
    }

    const std::uint64_t own = blocksFor(records[node.record].stored);
    std::uint64_t end = first + needed;
    if (inTheWay <= own) {
        // Move the files behind it out of the way.
        map.use(first, needed);
        for (std::uint32_t i = 0; i < records.size(); ++i) {
            if (!isInTheWay(records[i]))
                continue;
            const std::uint64_t blocks = blocksFor(records[i].stored);
            const std::uint64_t to = map.place(blocks);
            if (auto ok = grow(around, (to + blocks) * kRpfBlock); !ok)
                return ok;
            const std::uint64_t base = around.directory.start;
            if (auto ok = copyBlocks(base + records[i].block * kRpfBlock, base + to * kRpfBlock, blocks); !ok)
                return ok;
            records[i].block = static_cast<std::uint32_t>(to);
            if (const auto it = around.children.find(i); it != around.children.end())
                moveTo(*it->second, base + to * kRpfBlock);
        }
        if (auto ok = grow(around, end * kRpfBlock); !ok)
            return ok;
    } else {
        // Moving the archive itself is less work.
        const std::uint64_t to = map.place(needed);
        end = to + needed;
        if (auto ok = grow(around, end * kRpfBlock); !ok)
            return ok;
        const std::uint64_t base = around.directory.start;
        if (auto ok = copyBlocks(base + first * kRpfBlock, base + to * kRpfBlock, own); !ok)
            return ok;
        records[node.record].block = static_cast<std::uint32_t>(to);
        moveTo(node, base + to * kRpfBlock);
    }
    records[node.record].size = records[node.record].stored = static_cast<std::uint32_t>(size);
    node.directory.size = size;
    return writeTable(around);
}

Result<void> RpfFile::Writer::change(Node& node, std::span<const ArchiveChange> changes, ReplaceReport& report)
{
    // Until the new table of contents is written, everything the old one lists must stay where it is.
    BlockMap map;
    map.use(0, headerBlocks(node.directory));
    for (const RpfRecord& record : node.directory.records)
        if (record.kind != Kind::Folder)
            map.use(record.block, blocksFor(record.stored));

    const auto top = itemsOf(node);
    for (const ArchiveChange& change : changes)
        if (auto ok = apply(node, *top, change, report); !ok)
            return ok;

    // The new table. The files of a folder stand together, sorted by name: the game looks them up that way.
    RpfDirectory table;
    table.name = node.directory.name;
    table.start = node.directory.start;
    table.size = node.directory.size;
    table.lock = node.directory.lock;
    table.records.push_back(top->record);
    table.names = std::string(1, '\0');
    std::vector<Item*> order{top.get()};
    std::vector<std::uint32_t> open{0};
    while (!open.empty()) {
        const std::uint32_t number = open.back();
        open.pop_back();
        auto& items = order[number]->items;
        std::ranges::sort(items, {}, [](const auto& item) -> const std::string& { return item->name; });
        table.records[number].first = static_cast<std::uint32_t>(table.records.size());
        table.records[number].count = static_cast<std::uint32_t>(items.size());
        for (const auto& item : items) {
            RpfRecord record = item->record;
            record.name = static_cast<std::uint32_t>(table.names.size());
            table.names += item->name;
            table.names += '\0';
            if (item->isFolder())
                open.push_back(static_cast<std::uint32_t>(table.records.size()));
            table.records.push_back(record);
            order.push_back(item.get());
        }
    }
    if (auto ok = writeDirectory(table); !ok) // puts the names in their final form
        return std::unexpected(ok.error());

    // Find room: for new data, and for files the longer table would cover.
    const std::uint64_t header = headerBlocks(table);
    map.use(0, header);
    struct Move {
        std::uint32_t record;
        std::uint64_t from;
    };
    std::vector<Move> moves;
    std::uint64_t end = header;
    for (std::uint32_t i = 0; i < table.records.size(); ++i) {
        RpfRecord& record = table.records[i];
        if (record.kind == Kind::Folder)
            continue;
        const std::uint64_t blocks = blocksFor(record.stored);
        if (order[i]->data) {
            record.block = static_cast<std::uint32_t>(map.place(blocks));
        } else if (record.block < header && blocks != 0) {
            moves.push_back({i, record.block});
            record.block = static_cast<std::uint32_t>(map.place(blocks));
        }
        if (record.block > 0xFFFFFF || (record.kind == Kind::Resource && record.block > 0x7FFFFF))
            return fail(ErrorCode::Unsupported, "'{}' is as big as an archive can get", table.name);
        end = std::max(end, record.block + blocks);
    }
    if (auto ok = grow(node, end * kRpfBlock); !ok)
        return ok;
    table.start = node.directory.start;
    table.size = node.directory.size;

    for (const Move& move : moves) {
        const RpfRecord& record = table.records[move.record];
        if (auto ok = copyBlocks(table.start + move.from * kRpfBlock, table.start + record.block * kRpfBlock,
                                 blocksFor(record.stored));
            !ok)
            return ok;
    }
    for (std::size_t i = 0; i < order.size(); ++i) {
        if (!order[i]->data)
            continue;
        ByteBuffer& data = *order[i]->data;
        data.resize(static_cast<std::size_t>(blocksFor(data.size()) * kRpfBlock));
        if (auto ok = write(table.start + table.records[i].block * kRpfBlock, data); !ok)
            return ok;
    }
    m_stream.flush();

    node.directory = std::move(table);
    if (auto ok = writeTable(node); !ok)
        return ok;
    for (std::uint32_t i = 0; i < order.size(); ++i) {
        if (!order[i]->archive)
            continue;
        Node& child = *order[i]->archive;
        child.parent = &node;
        child.record = i;
        child.directory.name = order[i]->name;
        moveTo(child, node.directory.start + node.directory.records[i].block * kRpfBlock);
        node.children.emplace(i, std::move(order[i]->archive));
    }
    return {};
}

Result<void> RpfFile::Writer::finish()
{
    m_stream.seekp(0, std::ios::end);
    const auto length = static_cast<std::uint64_t>(m_stream.tellp());
    const std::uint64_t wanted = m_file.m_root->directory.size;
    if (length < wanted)
        if (auto ok = write(length, ByteBuffer(static_cast<std::size_t>(wanted - length))); !ok)
            return ok;
    m_stream.flush();
    return {};
}

Result<ReplaceReport> RpfFile::change(const Inner& archive, std::span<const ArchiveChange> changes)
{
    const std::unique_lock lock(m_mutex);
    const auto node = find(archive);
    if (!node)
        return std::unexpected(node.error());
    ReplaceReport report;
    for (const Node* n = *node; n; n = n->parent) {
        if (n->directory.lock == RpfLock::Open || n->directory.lock == RpfLock::None)
            continue;
        report.warnings.push_back(std::format("{} was one of the game's locked archives and is unlocked now: the game "
                                              "opens it with a mod loader only (OpenIV.asi, OpenRPF…)",
                                              n->directory.name));
    }

    std::fstream stream(m_path, std::ios::in | std::ios::out | std::ios::binary);
    if (!stream)
        return fail(ErrorCode::Io, "cannot open '{}' for writing (read-only, or in use by the game?)",
                    u8(m_path.filename()));
    Writer writer(*this, stream);
    auto done = writer.unlock(**node);
    if (done)
        done = writer.change(**node, changes, report);
    if (done)
        done = writer.finish();
    stream.close();
    ++m_generation;
    if (!done) {
        // What is in memory may not be what is on the disk any more: read it again.
        const Error error = done.error();
        if (auto ok = load(); !ok)
            return std::unexpected(ok.error());
        return std::unexpected(error);
    }
    auto reader = RandomAccessFile::open(m_path); // (knows the file's new size)
    if (!reader)
        return std::unexpected(reader.error());
    m_reader = std::move(*reader);
    rememberStamp();
    return report;
}

// ---- Writing anew ------------------------------------------------------------------------------------------

std::uint64_t RpfFile::compactSize(const Node& node)
{
    std::uint64_t blocks = headerBlocks(node.directory);
    for (std::uint32_t i = 0; i < node.directory.records.size(); ++i) {
        const RpfRecord& record = node.directory.records[i];
        if (record.kind == Kind::Folder)
            continue;
        const auto it = node.children.find(i);
        const bool unlocked = it != node.children.end()
                              && (it->second->directory.lock == RpfLock::Open || it->second->directory.lock == RpfLock::None);
        blocks += blocksFor(unlocked ? compactSize(*it->second) : record.stored);
    }
    return blocks * kRpfBlock;
}

void RpfFile::readInner(Node& node) const
{
    for (std::uint32_t i = 0; i < node.directory.records.size(); ++i)
        if (extensionOf(node.directory.nameOf(node.directory.records[i])) == "rpf")
            if (const auto inner = child(node, i))
                readInner(**inner);
}

bool RpfFile::isLocked() const
{
    const std::shared_lock lock(m_mutex);
    const RpfLock kind = m_root->directory.lock;
    return kind == RpfLock::Aes || kind == RpfLock::Ng;
}

std::uint64_t RpfFile::wasted() const
{
    const std::unique_lock lock(m_mutex);
    readInner(*m_root); // there can be gaps in the inner archives as well
    const std::uint64_t compacted = compactSize(*m_root);
    return m_fileSize > compacted ? m_fileSize - compacted : 0;
}

Result<void> RpfFile::writeCompact(Node& node, std::ofstream& out, std::uint64_t start) const
{
    RpfDirectory table = node.directory;
    std::uint64_t next = headerBlocks(table);
    std::vector<std::uint32_t> order;
    for (std::uint32_t i = 0; i < table.records.size(); ++i)
        if (table.records[i].kind != Kind::Folder)
            order.push_back(i);
    std::ranges::sort(order, {}, [&](std::uint32_t i) { return node.directory.records[i].block; });
    ByteBuffer buffer;
    for (const std::uint32_t i : order) {
        RpfRecord& record = table.records[i];
        const std::uint64_t from = node.directory.start + record.block * kRpfBlock;
        record.block = static_cast<std::uint32_t>(next);
        const auto it = node.children.find(i);
        if (it != node.children.end()
            && (it->second->directory.lock == RpfLock::Open || it->second->directory.lock == RpfLock::None)) {
            const std::uint64_t size = compactSize(*it->second);
            if (auto ok = writeCompact(*it->second, out, start + next * kRpfBlock); !ok)
                return ok;
            record.size = record.stored = static_cast<std::uint32_t>(size);
        } else {
            out.seekp(static_cast<std::streamoff>(start + next * kRpfBlock));
            constexpr std::uint64_t kStep = 8 << 20;
            for (std::uint64_t done = 0; done < record.stored; done += kStep) {
                buffer.resize(static_cast<std::size_t>(std::min(kStep, record.stored - done)));
                if (auto ok = m_reader->readAt(from + done, buffer); !ok)
                    return ok;
                out.write(reinterpret_cast<const char*>(buffer.data()), static_cast<std::streamsize>(buffer.size()));
            }
        }
        next += blocksFor(record.stored);
    }
    table.size = next * kRpfBlock;
    auto header = writeDirectory(table);
    if (!header)
        return std::unexpected(header.error());
    out.seekp(static_cast<std::streamoff>(start));
    out.write(reinterpret_cast<const char*>(header->data()), static_cast<std::streamsize>(header->size()));
    return out ? Result<void>{} : fail(ErrorCode::Io, "writing failed (disk full?)");
}

Result<ReplaceReport> RpfFile::compact()
{
    const std::unique_lock lock(m_mutex);
    if (m_root->directory.lock != RpfLock::Open && m_root->directory.lock != RpfLock::None)
        return fail(ErrorCode::Unsupported, "'{}' is one of the game's locked archives: there is nothing to tidy up",
                    u8(m_path.filename()));
    readInner(*m_root);
    const std::uint64_t before = m_fileSize;
    fs::path fresh = m_path;
    fresh += ".new";
    std::error_code ec;
    const std::uint64_t size = compactSize(*m_root);
    if (const auto space = fs::space(m_path.parent_path(), ec); !ec && space.available < size + (64 << 20))
        return fail(ErrorCode::Io, "tidying up needs {} of free space on the disk", formatSize(size));
    {
        std::ofstream out(fresh, std::ios::binary | std::ios::trunc);
        auto done = out ? writeCompact(*m_root, out, 0) : fail(ErrorCode::Io, "cannot create '{}'", u8(fresh.filename()));
        if (done) {
            out.seekp(0, std::ios::end);
            const auto length = static_cast<std::uint64_t>(out.tellp());
            if (length < size) { // the last block isn't full
                const ByteBuffer zeros(static_cast<std::size_t>(size - length));
                out.write(reinterpret_cast<const char*>(zeros.data()), static_cast<std::streamsize>(zeros.size()));
            }
            out.flush();
            if (!out)
                done = fail(ErrorCode::Io, "writing failed (disk full?)");
        }
        if (!done) {
            out.close();
            fs::remove(fresh, ec);
            return std::unexpected(done.error());
        }
    }
    m_reader.reset();
    ec = viewer::moveTo(fresh, m_path); // takes the old file's place
    const bool replaced = !ec;
    if (!replaced)
        fs::remove(fresh, ec);
    if (auto ok = load(); !ok)
        return std::unexpected(ok.error());
    if (!replaced)
        return fail(ErrorCode::Io, "'{}' is in use: close the game and other programs that have it open",
                    u8(m_path.filename()));
    ReplaceReport report;
    report.storage = std::format("{} smaller", formatSize(before > m_fileSize ? before - m_fileSize : 0));
    report.storedSize = m_fileSize;
    return report;
}

} // namespace viewer::games::gta5
