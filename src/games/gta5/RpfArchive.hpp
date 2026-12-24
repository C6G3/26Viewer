#pragma once

#include "RpfFile.hpp"

#include "viewer/core/Archive.hpp"

#include <memory>
#include <vector>

namespace viewer::games::gta5 {

/// GTA V's archives (.rpf), as 26Viewer browses them. Archives inside archives are opened in place.
class RpfArchive final : public Archive {
public:
    static Result<std::unique_ptr<RpfArchive>> open(std::shared_ptr<RpfFile> file, RpfFile::Inner inner = {});

    std::string_view formatName() const noexcept override { return "GTA V RPF"; }
    const std::filesystem::path& path() const noexcept override { return m_file->path(); }
    std::span<const ArchiveEntry> entries() const noexcept override { return m_entries; }
    std::span<const std::string> emptyFolders() const noexcept override { return m_emptyFolders; }
    Result<ByteBuffer> read(std::size_t index) const override;
    Result<std::shared_ptr<const ByteSource>> openEntry(std::size_t index) const override;
    Result<std::unique_ptr<Archive>> openNested(std::size_t index) const override;
    PropertyList describeEntry(std::size_t index) const override;
    PropertyList describe() const override;

    bool canReplace() const noexcept override { return true; }
    Result<ReplaceReport> replace(std::size_t index, ByteSpan data) const override;
    bool canChange() const noexcept override { return true; }
    Result<ReplaceReport> change(std::span<const ArchiveChange> changes) const override;
    std::uint64_t wastedBytes() const override { return m_file->wasted(); }
    Result<ReplaceReport> compact() const override { return m_file->compact(); }
    std::string changeWarning() const override;

private:
    RpfArchive(std::shared_ptr<RpfFile> file, RpfFile::Inner inner) : m_file(std::move(file)), m_inner(std::move(inner))
    {
    }
    [[nodiscard]] RpfFile::Entry entry(std::size_t index) const
    {
        return {m_records[index], m_generation, m_entries[index].path};
    }

    std::shared_ptr<RpfFile> m_file;
    RpfFile::Inner m_inner;
    RpfLock m_lock = RpfLock::Open;
    std::uint64_t m_size = 0;
    std::size_t m_folders = 0;
    std::uint64_t m_generation = 0; ///< Of m_records.
    std::vector<ArchiveEntry> m_entries;
    std::vector<std::uint32_t> m_records; ///< Of each entry, its number in the table of contents.
    std::vector<std::string> m_emptyFolders;
};

class RpfFormat final : public ArchiveFormat {
public:
    std::string_view name() const noexcept override { return "GTA V RPF"; }
    std::vector<std::string> extensions() const override { return {"rpf"}; }
    bool probe(ByteSpan header, const std::filesystem::path& path) const override;
    Result<std::unique_ptr<Archive>> open(const std::filesystem::path& path) const override;
    std::optional<ByteBuffer> emptyArchive() const override { return emptyRpf(); }
};

} // namespace viewer::games::gta5
