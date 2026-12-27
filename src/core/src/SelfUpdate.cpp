#include "viewer/core/SelfUpdate.hpp"

#include "viewer/core/ByteSource.hpp"
#include "viewer/core/FileTypes.hpp"
#include "viewer/core/Zip.hpp"

#include <algorithm>
#include <fstream>
#include <set>
#include <string>
#include <vector>

namespace viewer::selfupdate {

namespace {

namespace fs = std::filesystem;

fs::path pathOf(std::string_view text) { return fs::path(std::u8string(text.begin(), text.end())); }

std::string nameOf(const fs::path& path)
{
    const auto text = path.filename().u8string();
    return {text.begin(), text.end()};
}

/// The paths in a list. One that leads out of the folder isn't taken.
std::vector<std::string> pathsIn(std::string_view list)
{
    std::vector<std::string> out;
    while (!list.empty()) {
        const std::size_t end = std::min(list.find('\n'), list.size());
        std::string line(list.substr(0, end));
        list.remove_prefix(std::min(end + 1, list.size()));
        while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
            line.pop_back();
        const fs::path path = pathOf(line).lexically_normal();
        if (!line.empty() && path.is_relative() && !path.has_root_path() && *path.begin() != "..")
            out.push_back(line);
    }
    return out;
}

/// The files of the program in a folder.
Result<std::vector<std::string>> pathsOf(const fs::path& folder)
{
    const auto source = fileSource(folder / kFileList);
    const auto list = source ? (*source)->read(0, static_cast<std::size_t>((*source)->size())) : Result<ByteBuffer>(std::unexpected(source.error()));
    if (!list)
        return fail(ErrorCode::NotFound, "{} is missing in {}, which says what belongs to the program", kFileList, nameOf(folder));
    auto paths = pathsIn({reinterpret_cast<const char*>(list->data()), list->size()});
    if (!std::ranges::contains(paths, kFileList))
        paths.emplace_back(kFileList);
    return paths;
}

/// Files that change places, and back again when it doesn't work out.
class Moves {
public:
    ~Moves()
    {
        std::error_code ignored;
        for (auto move = m_done.rbegin(); move != m_done.rend(); ++move)
            fs::rename(move->second, move->first, ignored);
    }

    Result<void> move(const fs::path& from, const fs::path& to)
    {
        std::error_code error, ignored;
        fs::create_directories(to.parent_path(), ignored);
        fs::rename(from, to, error);
        if (error)
            return fail(ErrorCode::Io, "{} can't be moved: {}", nameOf(from), error.message());
        m_done.emplace_back(from, to);
        return {};
    }

    void keep() { m_done.clear(); }

private:
    std::vector<std::pair<fs::path, fs::path>> m_done;
};

/// Unpacks everything beside the list into `target`. Returns the paths.
Result<std::vector<std::string>> unpack(const fs::path& zip, const fs::path& target, const std::function<void(double)>& progress)
{
    const auto source = fileSource(zip);
    const auto file = source ? ZipFile::open(*source) : Result<ZipFile>(std::unexpected(source.error()));
    if (!file)
        return std::unexpected(file.error());
    const auto list = std::ranges::find_if(file->entries(), [](const ZipFile::Entry& entry) { return pathOf(entry.path).filename() == kFileList; });
    if (list == file->entries().end())
        return fail(ErrorCode::InvalidFormat, "{} isn't a version of this program", nameOf(zip));
    const std::string folder = list->path.substr(0, list->path.size() - std::string_view(kFileList).size()); // "26Viewer/"
    std::uint64_t all = 0, done = 0;
    for (const ZipFile::Entry& entry : file->entries())
        all += entry.size;
    std::set<std::string> there;
    for (const ZipFile::Entry& entry : file->entries()) {
        if (!entry.path.starts_with(folder))
            continue;
        const std::string path = entry.path.substr(folder.size());
        const auto data = file->read(entry);
        if (!data)
            return fail(data.error().code, "{} is damaged: {}", nameOf(zip), data.error().message);
        std::error_code ignored;
        fs::create_directories((target / pathOf(path)).parent_path(), ignored);
        std::ofstream out(target / pathOf(path), std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(data->data()), static_cast<std::streamsize>(data->size()));
        out.close();
        if (!out)
            return fail(ErrorCode::Io, "{} can't be written. Is the disk full, or the folder read-only?", path);
        there.insert(path);
        done += entry.size;
        if (progress && all)
            progress(0.95 * static_cast<double>(done) / static_cast<double>(all));
    }
    const auto text = file->read(*list);
    if (!text)
        return std::unexpected(text.error());
    auto paths = pathsIn({reinterpret_cast<const char*>(text->data()), text->size()});
    for (const std::string& path : paths)
        if (!there.contains(path))
            return fail(ErrorCode::InvalidFormat, "{} isn't complete: {} is missing", nameOf(zip), path);
    if (!std::ranges::contains(paths, kFileList))
        paths.emplace_back(kFileList);
    return paths;
}

} // namespace

Result<void> replaceProgram(const fs::path& folder, const fs::path& zip, const std::function<void(double)>& progress)
{
    const auto before = pathsOf(folder);
    if (!before)
        return std::unexpected(before.error());
    const fs::path work = folder / kWorkFolder, unpacked = work / "new", old = work / "old";
    std::error_code ignored;
    fs::remove_all(work, ignored);
    if (fs::exists(old, ignored))
        return fail(ErrorCode::Io, "the version before the last one is still in use. Restart the PC and try again");
    const auto now = unpack(zip, unpacked, progress);
    if (!now) {
        fs::remove_all(work, ignored);
        return std::unexpected(now.error());
    }

    Moves moves;
    for (const std::string& path : *before)
        if (fs::exists(folder / pathOf(path), ignored))
            if (auto done = moves.move(folder / pathOf(path), old / pathOf(path)); !done)
                return done;
    for (const std::string& path : *now) {
        const fs::path target = folder / pathOf(path);
        if (fs::exists(target, ignored)) // the user's own, under the same name
            if (auto done = moves.move(target, old / pathOf(path)); !done)
                return done;
        if (auto done = moves.move(unpacked / pathOf(path), target); !done)
            return done;
    }
    moves.keep();

    // Folders that only the version before had.
    std::set<fs::path, std::greater<>> folders;
    for (const std::string& path : *before)
        for (fs::path at = pathOf(path).parent_path(); !at.empty(); at = at.parent_path())
            folders.insert(at);
    for (const fs::path& one : folders) // (the inner ones first)
        fs::remove(folder / one, ignored); // stays when there is something in it
    fs::remove_all(unpacked, ignored);
    if (progress)
        progress(1);
    return {};
}

bool cleanUp(const fs::path& folder)
{
    std::error_code ignored;
    const fs::path work = folder / kWorkFolder;
    fs::remove_all(work, ignored);
    return !fs::exists(work, ignored);
}

} // namespace viewer::selfupdate
