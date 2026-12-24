#include "RpfArchive.hpp"

#include "KeyFinder.hpp"
#include "Names.hpp"
#include "Resource.hpp"

#include "viewer/core/FileTypes.hpp"

#include <algorithm>
#include <format>

namespace viewer::games::gta5 {

Result<std::unique_ptr<RpfArchive>> RpfArchive::open(std::shared_ptr<RpfFile> file, RpfFile::Inner inner)
{
    auto listing = file->list(inner);
    if (!listing)
        return std::unexpected(listing.error());
    const RpfDirectory& directory = listing->directory;
    std::unique_ptr<RpfArchive> out(new RpfArchive(std::move(file), std::move(inner)));
    out->m_lock = directory.lock;
    out->m_size = directory.size;
    out->m_generation = listing->generation;

    struct Open {
        std::uint32_t record;
        std::string path; ///< With a slash behind it, or empty for the top.
    };
    std::vector<Open> open{{0, {}}};
    std::vector<std::string> stems; // other files name them by their hash
    while (!open.empty()) {
        const Open current = std::move(open.back());
        open.pop_back();
        const RpfRecord& folder = directory.records[current.record];
        for (std::uint32_t i = folder.first; i < folder.first + folder.count; ++i) {
            const RpfRecord& record = directory.records[i];
            std::string path = current.path + std::string(directory.nameOf(record));
            if (record.kind == RpfRecord::Kind::Folder) {
                ++out->m_folders;
                if (record.count == 0)
                    out->m_emptyFolders.push_back(std::move(path));
                else
                    open.push_back({i, path + '/'});
                continue;
            }
            const std::string_view name = directory.nameOf(record);
            stems.emplace_back(name.substr(0, name.rfind('.')));
            if (extensionOf(name) == "awc") // the channels of a long sound are often called after its file
                for (const char* channel : {"_left", "_right", ".l", ".r", ".c"})
                    stems.push_back(std::string(name.substr(0, name.rfind('.'))) + channel);
            const std::uint64_t size = record.kind == RpfRecord::Kind::Resource ? record.stored : record.size;
            out->m_entries.push_back({std::move(path), size, record.stored, std::nullopt, record.block});
            out->m_records.push_back(i);
        }
    }
    names::learn(stems);
    return out;
}

Result<ByteBuffer> RpfArchive::read(std::size_t index) const
{
    if (index >= m_entries.size())
        return fail(ErrorCode::NotFound, "entry {} out of range", index);
    return m_file->read(m_inner, entry(index));
}

Result<std::shared_ptr<const ByteSource>> RpfArchive::openEntry(std::size_t index) const
{
    if (index >= m_entries.size())
        return fail(ErrorCode::NotFound, "entry {} out of range", index);
    auto slice = m_file->slice(m_inner, entry(index));
    if (!slice || *slice)
        return slice;
    return Archive::openEntry(index);
}

Result<std::unique_ptr<Archive>> RpfArchive::openNested(std::size_t index) const
{
    if (index >= m_entries.size())
        return fail(ErrorCode::NotFound, "entry {} out of range", index);
    if (extensionOf(m_entries[index].path) != "rpf")
        return nullptr;
    RpfFile::Inner inner = m_inner;
    inner.push_back(m_entries[index].path);
    auto archive = open(m_file, std::move(inner));
    if (!archive)
        return std::unexpected(archive.error());
    return std::move(*archive);
}

PropertyList RpfArchive::describe() const
{
    PropertyList out{
        {"Format", "RPF7 (Grand Theft Auto V)"},
        {"Locked with", std::string(lockName(m_lock))},
        {"Files", std::to_string(m_entries.size())},
        {"Folders", std::to_string(m_folders)},
        {"Size", formatSize(m_size)},
    };
    if (m_inner.empty())
        if (const std::uint64_t wasted = m_file->wasted(); wasted > 0)
            out.push_back({"Gaps", std::format("{} left over from changes (Tidy Up Archive removes them)", formatSize(wasted))});
    if (!m_inner.empty()) {
        std::string place = reinterpret_cast<const char*>(m_file->path().filename().u8string().c_str());
        for (const std::string& step : m_inner)
            place += '/' + step;
        out.push_back({"Inside", place});
    }
    return out;
}

PropertyList RpfArchive::describeEntry(std::size_t index) const
{
    if (index >= m_entries.size())
        return {};
    const auto record = m_file->record(m_inner, entry(index));
    if (!record)
        return {};
    PropertyList out;
    if (record->kind == RpfRecord::Kind::Resource) {
        const PageFlags system{record->systemFlags};
        const PageFlags graphics{record->graphicsFlags};
        out.push_back({"Kind", std::format("Resource, version {}",
                                           ResourceHeader::versionOf(record->systemFlags, record->graphicsFlags))});
        out.push_back({"In memory", std::format("{} + {} for the graphics card", formatSize(system.size()),
                                                formatSize(graphics.size()))});
        out.push_back({"Pages", std::format("{} + {}", system.pages().size(), graphics.pages().size())});
        out.push_back({"Flags", std::format("0x{:08X}, 0x{:08X}", record->systemFlags, record->graphicsFlags)});
    } else {
        out.push_back({"Kind", record->packed ? "Compressed file" : "Uncompressed file"});
    }
    out.push_back({"Encrypted", record->locked ? "yes" : "no"});
    out.push_back({"Place in archive", std::format("0x{:X}", record->block * kRpfBlock)});
    return out;
}

Result<ReplaceReport> RpfArchive::replace(std::size_t index, ByteSpan data) const
{
    if (index >= m_entries.size())
        return fail(ErrorCode::NotFound, "entry {} out of range", index);
    ArchiveChange change;
    change.path = m_entries[index].path;
    change.data.assign(data.begin(), data.end());
    return m_file->change(m_inner, std::span(&change, 1));
}

Result<ReplaceReport> RpfArchive::change(std::span<const ArchiveChange> changes) const
{
    return m_file->change(m_inner, changes);
}

std::string RpfArchive::changeWarning() const
{
    if (!m_file->isLocked()) // made by a mod tool, or changed by one before
        return {};
    const std::filesystem::path game = gameFolderAbove(m_file->path());
    if (game.empty())
        return {};
    const auto inside = m_file->path().lexically_relative(game);
    if (!inside.empty() && toLower(std::string_view(reinterpret_cast<const char*>(inside.begin()->u8string().c_str())))
                               == "mods")
        return {};
    return "This is one of the game's own archives. A changed one stops the game from starting without a mod loader, "
           "and online it can get you banned. Work on a copy in the game's \"mods\" folder instead.";
}

bool RpfFormat::probe(ByteSpan header, const std::filesystem::path&) const
{
    return startsLikeRpf(header);
}

Result<std::unique_ptr<Archive>> RpfFormat::open(const std::filesystem::path& path) const
{
    auto file = RpfFile::open(path);
    if (!file)
        return std::unexpected(file.error());
    auto archive = RpfArchive::open(std::move(*file));
    if (!archive)
        return std::unexpected(archive.error());
    return std::move(*archive);
}

} // namespace viewer::games::gta5
