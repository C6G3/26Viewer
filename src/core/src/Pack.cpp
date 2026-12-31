#include "viewer/core/Pack.hpp"

#include "viewer/core/FileTypes.hpp"
#include "viewer/core/RandomAccessFile.hpp"
#include "viewer/core/Vfs.hpp"

#include <algorithm>
#include <format>
#include <optional>
#include <random>

namespace viewer::pack {

namespace fs = std::filesystem;

namespace {

std::string u8(const fs::path& path)
{
    const auto text = path.generic_u8string();
    return {reinterpret_cast<const char*>(text.data()), text.size()};
}

/// An archive made of a folder, as a file's contents.
Result<ByteBuffer> packed(const fs::path& folder, const ContentRegistry& content)
{
    std::random_device random;
    fs::path file = fs::temp_directory_path() / std::format("26viewer-{:08x}{:08x}", random(), random());
    file += folder.extension();
    const auto made = archive(folder, file, content);
    Result<ByteBuffer> data = made ? readFile(file) : std::unexpected(made.error());
    std::error_code ec;
    fs::remove(file, ec);
    return data;
}

/// Adds what puts a file or folder from the disk at `path`.
Result<void> collect(const fs::path& source, const std::string& path, const ContentRegistry& content,
                     std::vector<ArchiveChange>& out)
{
    std::error_code ec;
    const bool folder = fs::is_directory(source, ec);
    if (!folder || newArchiveFormat(source, content)) {
        auto data = folder ? packed(source, content) : readFile(source);
        if (!data)
            return std::unexpected(data.error());
        out.push_back({.kind = ArchiveChange::Kind::Write, .path = path, .name = {}, .data = std::move(*data)});
        return {};
    }
    std::vector<fs::path> inside;
    for (fs::directory_iterator it(source, ec), end; !ec && it != end; it.increment(ec))
        inside.push_back(it->path());
    if (ec)
        return fail(ErrorCode::Io, "can't read the folder '{}': {}", u8(source), ec.message());
    if (inside.empty() && !path.empty())
        out.push_back({.kind = ArchiveChange::Kind::AddFolder, .path = path, .name = {}, .data = {}});
    std::ranges::sort(inside);
    for (const fs::path& entry : inside)
        if (auto ok = collect(entry, (path.empty() ? path : path + '/') + u8(entry.filename()), content, out); !ok)
            return ok;
    return {};
}

Result<std::unique_ptr<Archive>> openArchive(const fs::path& file, const ContentRegistry& content)
{
    const ArchiveFormat* format = content.findArchiveFormat(file);
    if (!format)
        return fail(ErrorCode::Unsupported, "'{}' can't be opened", u8(file.filename()));
    return format->open(file);
}

/// What is in the file `path` of a folder on the disk (then `archive` is null) or of an archive now; nothing when there is no such file.
std::optional<Result<ByteBuffer>> contentsNow(const fs::path& place, const Archive* archive, const std::string& path)
{
    if (!archive) {
        std::error_code ec;
        const fs::path file = place / sanitizeRelativePath(path);
        return fs::is_regular_file(file, ec) ? std::optional(readFile(file)) : std::nullopt;
    }
    const auto entries = archive->entries();
    const auto found = std::ranges::find(entries, toLower(path), [](const ArchiveEntry& entry) { return toLower(entry.path); });
    return found != entries.end() ? std::optional(archive->read(static_cast<std::size_t>(found - entries.begin()))) : std::nullopt;
}

/// The changes that take these back again.
Result<PlaceChange> inverse(const PlaceChange& change, const ContentRegistry& content)
{
    std::error_code ec;
    const bool isFolder = fs::is_directory(change.place, ec);
    std::unique_ptr<Archive> archive;
    if (!isFolder) {
        auto opened = openArchive(change.place, content);
        if (!opened)
            return std::unexpected(opened.error());
        archive = std::move(*opened);
    }
    const auto read = [&](const std::string& path) { return contentsNow(change.place, archive.get(), path); };
    PlaceChange back{change.place, {}};
    using Kind = ArchiveChange::Kind;
    for (const ArchiveChange& one : change.changes) {
        const std::size_t slash = one.path.rfind('/') + 1;
        ArchiveChange undo{.kind = Kind::Remove, .path = one.path, .name = {}, .data = {}};
        if (one.kind == Kind::Rename) {
            undo = {.kind = Kind::Rename, .path = one.path.substr(0, slash) + one.name, .name = one.path.substr(slash), .data = {}};
        } else if (one.kind != Kind::AddFolder) {
            if (auto data = read(one.path)) {
                if (!*data)
                    return std::unexpected(data->error());
                undo = {.kind = Kind::Write, .path = one.path, .name = {}, .data = std::move(**data)};
            } else if (one.kind == Kind::Remove) {
                continue; // (a folder: too much to keep here)
            }
        }
        back.changes.insert(back.changes.begin(), std::move(undo));
    }
    return back;
}

/// The same changes for those who can't change single places of a file: they get the whole of it.
Result<PlaceChange> withoutPatches(const PlaceChange& change, const Archive* archive)
{
    PlaceChange out{change.place, {}};
    for (const ArchiveChange& one : change.changes) {
        if (one.kind != ArchiveChange::Kind::Patch) {
            out.changes.push_back(one);
            continue;
        }
        auto data = contentsNow(change.place, archive, one.path);
        if (!data)
            return fail(ErrorCode::NotFound, "'{}' isn't there any more", one.path);
        if (!*data)
            return std::unexpected(data->error());
        out.changes.push_back({.kind = ArchiveChange::Kind::Write, .path = one.path, .name = {}, .data = one.patch.appliedTo(std::move(**data))});
    }
    return out;
}
bool hasPatches(const PlaceChange& change)
{
    return std::ranges::contains(change.changes, ArchiveChange::Kind::Patch, &ArchiveChange::kind);
}

/// Changes in a folder on the disk.
Result<void> changeFolder(const PlaceChange& change, std::vector<fs::path>& touched)
{
    using Kind = ArchiveChange::Kind;
    for (const ArchiveChange& one : change.changes) {
        const fs::path path = change.place / sanitizeRelativePath(one.path);
        std::error_code ec;
        switch (one.kind) {
        case Kind::Write: {
            const bool isThere = fs::exists(path, ec);
            std::optional<ScopedWritable> writable; // (game files are often read-only)
            if (isThere)
                writable.emplace(path);
            if (writable && !writable->status())
                return writable->status();
            if (auto written = isThere ? replaceFile(path, one.data) : writeFile(path, one.data); !written)
                return written;
            break;
        }
        case Kind::AddFolder: fs::create_directories(path, ec); break;
        case Kind::Remove: fs::remove_all(path, ec); break;
        case Kind::Patch: return fail(ErrorCode::Unsupported, "'{}' can only be written as a whole", one.path);
        case Kind::Rename:
            touched.push_back(path.parent_path() / sanitizeRelativePath(one.name));
            ec = moveTo(path, touched.back());
            break;
        }
        if (ec)
            return fail(ErrorCode::Io, "couldn't change '{}': {}", u8(path), ec.message());
        touched.push_back(path);
    }
    return {};
}

} // namespace

Result<ReplaceReport> change(const PlaceChange& change, const ContentRegistry& content)
{
    std::error_code ec;
    if (!fs::is_directory(change.place, ec)) {
        const ScopedWritable writable(change.place); // game files are often read-only
        if (!writable.status())
            return std::unexpected(writable.status().error());
        const auto archive = openArchive(change.place, content);
        if (!archive)
            return std::unexpected(archive.error());
        if (!hasPatches(change) || (*archive)->canPatch())
            return (*archive)->change(change.changes);
        const auto whole = withoutPatches(change, archive->get());
        return whole ? (*archive)->change(whole->changes) : std::unexpected(whole.error());
    }
    if (hasPatches(change)) {
        const auto whole = withoutPatches(change, nullptr);
        return whole ? pack::change(*whole, content) : std::unexpected(whole.error());
    }
    ReplaceReport report;
    std::vector<fs::path> touched;
    if (auto done = changeFolder(change, touched); !done)
        return std::unexpected(done.error());
    for (const fs::path& list : content.keepLists(touched, report.warnings))
        report.along.push_back(u8(list.lexically_relative(change.place)));
    return report;
}

Result<ReplaceReport> change(std::span<const PlaceChange> changes, const ContentRegistry& content)
{
    ReplaceReport report;
    std::vector<PlaceChange> done; // how to take them back
    for (const PlaceChange& one : changes) {
        // (Nothing comes after the last one, so it never has to be taken back.)
        auto back = &one != &changes.back() ? inverse(one, content) : Result<PlaceChange>(PlaceChange{one.place, {}});
        auto made = back ? change(one, content) : std::unexpected(back.error());
        if (!made) {
            std::string problem = made.error().message;
            for (std::size_t i = done.size(); i-- > 0;)
                if (const auto undone = change(done[i], content); !undone)
                    problem += std::format(". {} couldn't get back what it had: {}", u8(done[i].place.filename()), undone.error().message);
            return fail(made.error().code, "{}", problem);
        }
        done.push_back(std::move(*back));
        report.storage = made->storage;
        report.storedSize += made->storedSize;
        report.along.append_range(std::move(made->along));
        for (std::string& warning : made->warnings)
            if (!std::ranges::contains(report.warnings, warning))
                report.warnings.push_back(std::move(warning));
    }
    return report;
}

const ArchiveFormat* newArchiveFormat(const fs::path& name, const ContentRegistry& content)
{
    for (const auto& format : content.archiveFormats())
        if (std::ranges::contains(format->extensions(), extensionOf(name)) && format->emptyArchive())
            return format.get();
    return nullptr;
}

Result<std::vector<ArchiveChange>> files(std::span<const fs::path> sources, std::string_view into,
                                         const ContentRegistry& content)
{
    std::vector<ArchiveChange> out;
    for (const fs::path& source : sources)
        if (auto ok = collect(source, (into.empty() ? std::string{} : std::string(into) + '/') + u8(source.filename()), content, out);
            !ok)
            return std::unexpected(ok.error());
    return out;
}

Result<void> archive(const fs::path& folder, const fs::path& target, const ContentRegistry& content)
{
    const ArchiveFormat* format = newArchiveFormat(target, content);
    if (!format)
        return fail(ErrorCode::Unsupported, "no kind of archive that can be made has the extension .{}", extensionOf(target));
    std::error_code ec;
    if (!fs::is_directory(folder, ec))
        return fail(ErrorCode::NotFound, "there is no folder '{}'", u8(folder));
    // The folder's own name may be that of an archive too, so its contents are collected one by one.
    std::vector<fs::path> inside;
    for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec))
        inside.push_back(it->path());
    if (ec)
        return fail(ErrorCode::Io, "can't read the folder '{}': {}", u8(folder), ec.message());
    std::ranges::sort(inside);
    const auto changes = files(inside, {}, content);
    if (!changes)
        return std::unexpected(changes.error());
    if (auto ok = writeFile(target, *format->emptyArchive()); !ok || changes->empty())
        return ok;
    const auto opened = format->open(target);
    if (!opened)
        return std::unexpected(opened.error());
    if (const auto report = (*opened)->change(*changes); !report)
        return std::unexpected(report.error());
    return {};
}

Result<image::Surfaces> texture(const Image& picture, image::PixelFormat format)
{
    if (picture.width % 4 != 0 || picture.height % 4 != 0 || picture.width == 0 || picture.height == 0)
        return fail(ErrorCode::Unsupported, "a picture of {}x{} can't become a texture: its sides must be multiples of 4 "
                                            "(best 256, 512, 1024, 2048)",
                    picture.width, picture.height);
    std::uint32_t levels = 1;
    while (std::min(picture.width, picture.height) >> levels >= 4)
        ++levels;
    return image::encodeSurfaces(picture, format, levels);
}

image::PixelFormat usualFormat(const Image& picture) noexcept
{
    for (std::size_t i = 3; i < picture.rgba.size(); i += 4)
        if (picture.rgba[i] != 255)
            return image::PixelFormat::BC3;
    return image::PixelFormat::BC1;
}

image::PixelFormat formatInPlaceOf(image::PixelFormat old, const Image& picture) noexcept
{
    const image::PixelFormat usual = usualFormat(picture);
    return !image::canEncode(old) || (old == image::PixelFormat::BC1 && usual != old) ? usual : old;
}

Result<std::vector<NamedTexture>> textures(const fs::path& folder)
{
    std::vector<fs::path> found;
    std::error_code ec;
    for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec))
        if (const std::string extension = extensionOf(it->path()); extension == "dds" || extension == "png")
            found.push_back(it->path());
    if (ec)
        return fail(ErrorCode::Io, "can't read the folder '{}': {}", u8(folder), ec.message());
    std::ranges::sort(found);
    std::vector<NamedTexture> out;
    for (const fs::path& file : found) {
        const auto data = readFile(file);
        if (!data)
            return std::unexpected(data.error());
        Result<image::Surfaces> surfaces = std::unexpected(Error{});
        if (extensionOf(file) == "dds") {
            surfaces = image::readDds(*data);
        } else if (const auto picture = image::decodePng(*data)) {
            surfaces = texture(*picture, usualFormat(*picture));
        } else {
            surfaces = std::unexpected(picture.error());
        }
        if (!surfaces)
            return fail(surfaces.error().code, "{}: {}", u8(file.filename()), surfaces.error().message);
        out.push_back({u8(file.stem()), std::move(*surfaces)});
    }
    if (out.empty())
        return fail(ErrorCode::NotFound, "there is no .dds or .png in '{}'", u8(folder));
    return out;
}

} // namespace viewer::pack
