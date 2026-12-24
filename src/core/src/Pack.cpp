#include "viewer/core/Pack.hpp"

#include "viewer/core/FileTypes.hpp"
#include "viewer/core/RandomAccessFile.hpp"

#include <algorithm>
#include <format>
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

} // namespace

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
