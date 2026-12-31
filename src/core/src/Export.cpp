#include "viewer/core/Export.hpp"

#include "viewer/core/Gltf.hpp"
#include "viewer/core/RandomAccessFile.hpp"

#include <algorithm>
#include <format>
#include <fstream>
#include <map>
#include <set>

namespace viewer::exporting {

namespace fs = std::filesystem;

namespace {

constexpr Format kModels[] = {
    {"glb", "glTF (.glb)", "One file with everything: the names of the parts, their pivots, materials and textures. Best for Blender (File > Import > "
                           "glTF 2.0) and most newer programs."},
    {"obj", "Wavefront (.obj)", "For programs that don't know glTF. Three things that belong together: the shape (.obj), its materials (.mtl) and a folder "
                                "of textures (.png)."},
};
constexpr Format kPictures[] = {
    {"png", "PNG", "Lossless and keeps transparency. Recommended for viewing and editing in any paint program."},
    {"dds", "DDS", "The game's own compressed pixels and mip-maps, unchanged. Best if you want to import the texture again later. Opens in Paint.NET, "
                   "GIMP and Photoshop (with a plug-in)."},
    {"jpg", "JPG", "Small files, but lossy and without transparency."},
    {"bmp", "BMP", "Uncompressed; most programs ignore its transparency."},
};
constexpr Format kDrawings[] = {
    {"svg", "SVG", "Still shapes: sharp at every size, and to be edited in Inkscape or Illustrator. Opens in every web browser."},
    {"png", "PNG", "A picture, 2048 pixels long, with a see-through background."},
    {"jpg", "JPG", "A picture on white."},
    {"bmp", "BMP", "An uncompressed picture."},
};
constexpr Format kFonts[] = {{"ttf", "TrueType (.ttf)", "can be installed, and edited in font programs such as FontForge."}};
constexpr Format kSounds[] = {{"wav", "WAV", "a folder with a .wav file for each sound."}};
constexpr Format kTexts[] = {{"txt", "Text (.txt)", "what the data says."}};

/// Files that other programs open as they are.
bool isOrdinary(std::string_view extension)
{
    static constexpr std::string_view kKnown[] = {
        "png", "jpg",  "jpeg", "tga", "bmp",  "gif", "webp", "tif", "tiff", "svg", "ico", "hdr",  "wav",  "mp3", "ogg",  "flac", "m4a",  "opus", "wma", "aac",
        "mp4", "avi",  "webm", "mkv", "wmv",  "bik", "bk2",  "txt", "csv",  "tsv", "ini", "cfg",  "json", "xml", "yaml", "yml",  "toml", "lua",  "js",  "css",
        "htm", "html", "md",   "log", "bat",  "cmd", "ps1",  "py",  "fx",   "fxh", "hlsl", "glsl", "exe",  "dll", "asi",  "zip",  "7z",   "rar",  "pdf", "ttf",
        "otf", "ttc",  "woff", "woff2", "obj", "mtl", "fbx",  "glb", "gltf", "meta", "bms"};
    return std::ranges::contains(kKnown, extension);
}

std::string utf8(const fs::path& path)
{
    const auto text = path.u8string();
    return {reinterpret_cast<const char*>(text.data()), text.size()};
}

fs::path pathOf(std::string_view utf8Text)
{
    return fs::path(std::u8string_view(reinterpret_cast<const char8_t*>(utf8Text.data()), utf8Text.size()));
}

/// What writes files and remembers them.
struct Output {
    Written done;

    Result<void> add(const fs::path& file, ByteSpan data)
    {
        if (auto ok = writeFile(file, data); !ok)
            return ok;
        done.files.push_back(file);
        return {};
    }

    /// Piece by piece: a bank with all the music, or a video, can be larger than the memory.
    Result<void> copy(const fs::path& file, const ByteSource& source)
    {
        static constexpr std::uint64_t kPiece = 16ull << 20;
        const auto piece = [&source](std::uint64_t at) { return source.read(at, static_cast<std::size_t>(std::min(kPiece, source.size() - at))); };
        auto part = piece(0);
        if (!part)
            return std::unexpected(part.error());
        if (auto ok = add(file, *part); !ok || part->size() == source.size())
            return ok;
        std::ofstream out(file, std::ios::binary | std::ios::app);
        for (std::uint64_t at = part->size(); out && part && at < source.size(); at += part->size())
            if ((part = piece(at)))
                out.write(reinterpret_cast<const char*>(part->data()), static_cast<std::streamsize>(part->size()));
        out.close();
        if (out && part)
            return {};
        std::error_code ec;
        fs::remove(file, ec);
        done.files.pop_back();
        return part ? fail(ErrorCode::Io, "write failed for '{}' (is the disk full?)", utf8(file)) : std::unexpected(part.error());
    }
};

Result<void> writeSounds(const SoundBankFormat& format, const VfsNode& node, const fs::path& folder, Output& out)
{
    auto source = Vfs::source(node);
    if (!source)
        return std::unexpected(source.error());
    auto bank = format.open(*source);
    if (!bank)
        return std::unexpected(bank.error());
    const auto names = audio::soundFileNames((*bank)->sounds());
    for (std::size_t i = 0; i < names.size(); ++i) {
        const auto clip = (*bank)->decode(i);
        if (!clip)
            out.done.problems.push_back(std::format("{}: {}", names[i], clip.error().message));
        else if (auto ok = out.add(folder / pathOf(names[i] + ".wav"), audio::encodeWav(*clip)); !ok)
            return ok;
    }
    return {};
}

/// A texture's stored pixels in the wanted format: `target` without its extension. Cube maps and layers get a file each.
Result<void> writeSurfaces(const image::Surfaces& s, const fs::path& target, std::string_view format, Output& out)
{
    if (format == "dds") {
        auto dds = image::writeDds(s);
        if (!dds) { // (a kind of pixels that .dds files of that age don't know)
            const auto picture = image::decodeLevel(s, 0, 0);
            const auto plain = picture ? image::encodeSurfaces(*picture, image::PixelFormat::A8R8G8B8, 1) : Result<image::Surfaces>(std::unexpected(picture.error()));
            if (!plain)
                return std::unexpected(plain.error());
            dds = image::writeDds(*plain);
            if (!dds)
                return std::unexpected(dds.error());
        }
        return out.add(target, *dds);
    }
    for (std::uint32_t layer = 0; layer < std::max(s.layers, 1u); ++layer) {
        const auto picture = image::decodeLevel(s, layer, 0);
        const auto file = picture ? encode(*picture, format) : Result<ByteBuffer>(std::unexpected(picture.error()));
        if (!file)
            return std::unexpected(file.error());
        fs::path path = target;
        if (s.layers > 1)
            path.replace_filename(pathOf(std::format("{}_{}.{}", utf8(target.stem()), layer + 1, format)));
        if (auto ok = out.add(path, *file); !ok)
            return ok;
    }
    return {};
}

Result<void> writePicture(const ImageDecoder& decoder, ByteSpan data, std::string_view extension, const fs::path& target, std::string_view format, Output& out)
{
    if (extension == format) { // already one
        out.done.isConverted = false;
        return out.add(target, data);
    }
    if (const auto surfaces = decoder.surfaces(data); surfaces && (format == "dds" || surfaces->layers > 1))
        return writeSurfaces(*surfaces, target, format, out);
    const auto picture = decoder.decode(data);
    if (!picture)
        return std::unexpected(picture.error());
    if (format == "dds") {
        const auto plain = image::encodeSurfaces(*picture, image::PixelFormat::A8R8G8B8, 1);
        return plain ? writeSurfaces(*plain, target, format, out) : std::unexpected(plain.error());
    }
    const auto file = encode(*picture, format);
    return file ? out.add(target, *file) : std::unexpected(file.error());
}

Result<void> writePictures(const TextureDictionaryFormat& pack, ByteSpan data, const fs::path& folder, std::string_view format, Output& out)
{
    const auto list = pack.list(data);
    if (!list)
        return std::unexpected(list.error());
    if (list->empty())
        return fail(ErrorCode::NotFound, "there are no textures in it");
    const auto all = pack.allSurfaces(data);
    const auto names = fileNames(*list);
    for (std::size_t i = 0; i < all.size() && i < list->size(); ++i) {
        const auto ok = all[i] ? writeSurfaces(*all[i], folder / pathOf(std::format("{}.{}", names[i], format)), format, out)
                               : Result<void>(std::unexpected(all[i].error()));
        if (!ok)
            out.done.problems.push_back(std::format("{}: {}", (*list)[i].name, ok.error().message));
    }
    if (out.done.files.empty())
        return fail(ErrorCode::InvalidFormat, "none of its {} textures could be written: {}", list->size(), out.done.problems.front());
    return {};
}

/// Where what becomes of an item goes.
fs::path targetFor(const Item& item, const Formats& formats, bool keepExtension)
{
    const fs::path source = sanitizeRelativePath(item.relativePath);
    const Kind kind = item.found.kind;
    if (kind == Kind::Plain)
        return source;
    if (kind == Kind::Text)
        return textPath(*item.node, source);
    fs::path out = source;
    const std::string extension = extensionOf(source);
    // The files of a level have one name and different extensions: they always keep those.
    if (keepExtension || (kind == Kind::Model && extension.starts_with("level")))
        out = pathOf(utf8(source) + ".x");
    if (kind == Kind::Sounds || kind == Kind::Pictures) { // a folder
        out.replace_extension();
        // An archive that is a pack may lie beside a folder with its name.
        return keepExtension ? pathOf(utf8(source) + "_" + (kind == Kind::Sounds ? "sounds" : "textures")) : out;
    }
    out.replace_extension(pathOf("." + formats.of(kind)));
    return out;
}

} // namespace

std::span<const Format> formatsOf(Kind kind) noexcept
{
    switch (kind) {
    case Kind::Model: return kModels;
    case Kind::Picture:
    case Kind::Pictures: return kPictures;
    case Kind::Drawing: return kDrawings;
    case Kind::Font: return kFonts;
    case Kind::Sounds: return kSounds;
    case Kind::Text: return kTexts;
    case Kind::Plain: break;
    }
    return {};
}

const std::string& Formats::of(Kind kind) const noexcept
{
    static const std::string kNone; // (not thread_local: MinGW frees the memory of such an object before it ends)
    switch (kind) {
    case Kind::Model: return models;
    case Kind::Picture:
    case Kind::Pictures: return pictures;
    case Kind::Drawing: return drawings;
    case Kind::Font: return fonts;
    default: return kNone;
    }
}

void Formats::set(Kind kind, std::string_view key)
{
    switch (kind) {
    case Kind::Model: models = key; break;
    case Kind::Picture:
    case Kind::Pictures: pictures = key; break;
    case Kind::Drawing: drawings = key; break;
    case Kind::Font: fonts = key; break;
    default: break;
    }
}

Found look(const Vfs& vfs, const ContentRegistry& content, const VfsNode& node)
{
    const std::string extension = extensionOf(node.name());
    const Found plain{Kind::Plain, isOrdinary(extension)};
    if (plain.isOrdinary)
        return plain;
    const auto start = vfs.readStart(node);
    if (!start)
        return plain;
    const ByteSpan data(*start);
    // In this order, as some files are two things: a car has textures in it, but is a model.
    if (content.findSoundBankFormat(extension, data))
        return {Kind::Sounds};
    if (const auto* decoder = content.findMeshDecoder(extension, data))
        return {Kind::Model, false, decoder->sameAs(node.name())};
    if (content.findImageDecoder(extension, data))
        return {Kind::Picture};
    if (content.findDrawingDecoder(extension, data))
        return {Kind::Drawing};
    if (content.findTextureDictionary(extension, data))
        return {Kind::Pictures};
    if (content.findFontDecoder(extension, data))
        return {Kind::Font};
    if (content.findDecompiler(extension, data))
        return {Kind::Text};
    return {Kind::Plain, looksLikeText(data)};
}

void leaveOutDoubles(std::vector<Item>& items)
{
    std::set<std::pair<const VfsNode*, std::string>> models; // by folder and name
    for (const Item& item : items)
        if (item.found.kind == Kind::Model)
            models.emplace(item.node->parent(), toLower(item.node->name()));
    std::erase_if(items, [&models](const Item& item) {
        return !item.found.sameAs.empty() && models.contains({item.node->parent(), toLower(item.found.sameAs)});
    });
}

void setTargets(std::vector<Item>& items, const Formats& formats)
{
    const auto key = [](const fs::path& path) { return toLower(path.generic_string<char, std::char_traits<char>>()); };
    std::map<std::string, int> wanted;
    for (Item& item : items) {
        item.target = targetFor(item, formats, false);
        ++wanted[key(item.target)];
    }
    std::set<std::string> taken;
    for (Item& item : items) {
        if (wanted[key(item.target)] > 1 && item.found.kind != Kind::Plain && item.found.kind != Kind::Text)
            item.target = targetFor(item, formats, true);
        const fs::path first = item.target;
        for (int n = 2; !taken.insert(key(item.target)).second; ++n)
            item.target.replace_filename(pathOf(std::format("{}_{}{}", utf8(first.stem()), n, utf8(first.extension()))));
    }
}

Result<ByteBuffer> encode(const Image& picture, std::string_view format)
{
    if (format == "png")
        return image::encodePng(picture);
    if (format == "jpg")
        return image::encodeJpeg(picture);
    if (format == "bmp")
        return image::encodeBmp(picture);
    return fail(ErrorCode::Unsupported, "pictures can't be written as .{}", format);
}

Result<std::vector<fs::path>> writeTexture(const image::Surfaces& texture, const fs::path& target, std::string_view format)
{
    Output out;
    if (auto ok = writeSurfaces(texture, target, format, out); !ok)
        return std::unexpected(ok.error());
    return std::move(out.done.files);
}

std::vector<std::string> fileNames(std::span<const DictionaryTexture> textures)
{
    std::vector<std::string> names;
    std::set<std::string> taken;
    for (std::size_t i = 0; i < textures.size(); ++i) {
        const std::string& own = textures[i].name;
        const std::string first = utf8(sanitizeRelativePath(own.empty() ? std::format("texture_{}", i + 1) : own).filename());
        names.push_back(first);
        for (int n = 2; !taken.insert(toLower(names.back())).second; ++n)
            names.back() = std::format("{}_{}", first, n);
    }
    return names;
}

Result<std::vector<fs::path>> writeModel(const Mesh& mesh, const fs::path& target, std::string_view format)
{
    Output out;
    if (mesh.positions.empty() || mesh.triangleCount() == 0)
        return fail(ErrorCode::NotFound, "there is nothing to see in it (no triangles)");
    if (format == "glb") {
        const auto glb = mesh::toGlb(mesh);
        if (!glb)
            return std::unexpected(glb.error());
        if (auto ok = out.add(target, *glb); !ok)
            return std::unexpected(ok.error());
        return std::move(out.done.files);
    }
    if (format != "obj")
        return fail(ErrorCode::Unsupported, "models can't be written as .{}", format);
    // The files name each other, and many programs read names only up to a space.
    std::string name = utf8(target.stem());
    std::ranges::replace(name, ' ', '_');
    const mesh::ObjModel model = mesh::toObj(mesh, name);
    const fs::path folder = target.parent_path();
    if (auto ok = out.add(target, asBytes(model.obj)); !ok)
        return std::unexpected(ok.error());
    if (auto ok = out.add(folder / pathOf(name + ".mtl"), asBytes(model.mtl)); !ok)
        return std::unexpected(ok.error());
    for (const auto& [texture, file] : model.pictures) {
        const auto picture = mesh::textureImage(mesh.textures[texture]);
        const auto png = picture ? image::encodePng(*picture) : Result<ByteBuffer>(std::unexpected(picture.error()));
        if (!png)
            return std::unexpected(png.error());
        if (auto ok = out.add(folder / pathOf(file), *png); !ok)
            return std::unexpected(ok.error());
    }
    return std::move(out.done.files);
}

Result<Written> write(const Vfs& vfs, const ContentRegistry& content, const Item& item, const fs::path& folder, const Formats& formats)
{
    const VfsNode& node = *item.node;
    const std::string extension = extensionOf(node.name());
    const fs::path target = folder / item.target;
    const std::string& format = formats.of(item.found.kind);
    Output out;
    out.done.isConverted = item.found.kind != Kind::Plain;
    Result<void> ok;

    if (item.found.kind == Kind::Sounds) { // (read piece by piece: some are larger than the memory)
        const auto start = vfs.readStart(node);
        const SoundBankFormat* bank = start ? content.findSoundBankFormat(extension, *start) : nullptr;
        ok = bank ? writeSounds(*bank, node, target, out) : fail(ErrorCode::InvalidFormat, "it can't be read as sounds");
        if (!ok)
            return std::unexpected(ok.error());
        if (out.done.files.empty() && !out.done.problems.empty())
            return fail(ErrorCode::InvalidFormat, "none of its sounds could be read: {}", out.done.problems.front());
        return std::move(out.done);
    }

    if (item.found.kind == Kind::Plain) {
        const auto source = Vfs::source(node);
        if (!source)
            return std::unexpected(source.error());
        if (ok = out.copy(target, **source); !ok)
            return std::unexpected(ok.error());
        return std::move(out.done);
    }

    auto data = vfs.read(node);
    if (!data)
        return std::unexpected(data.error());
    const auto unreadable = [&](std::string_view what) { return fail(ErrorCode::InvalidFormat, "it can't be read as {}", what); };
    switch (item.found.kind) {
    case Kind::Model: {
        const MeshDecoder* decoder = content.findMeshDecoder(extension, *data);
        if (!decoder)
            return unreadable("a model");
        const auto mesh = decoder->decodeWith(*data, vfs.decompileContext(node));
        if (!mesh)
            return std::unexpected(mesh.error());
        auto files = writeModel(*mesh, target, format);
        if (!files)
            return std::unexpected(files.error());
        out.done.files = std::move(*files);
        break;
    }
    case Kind::Picture: {
        const ImageDecoder* decoder = content.findImageDecoder(extension, *data);
        ok = decoder ? writePicture(*decoder, *data, extension, target, format, out) : unreadable("a picture");
        break;
    }
    case Kind::Pictures: {
        const TextureDictionaryFormat* pack = content.findTextureDictionary(extension, *data);
        ok = pack ? writePictures(*pack, *data, target, format, out) : unreadable("a pack of textures");
        break;
    }
    case Kind::Drawing: {
        const DrawingDecoder* decoder = content.findDrawingDecoder(extension, *data);
        if (!decoder)
            return unreadable("a drawing");
        const auto drawing = decoder->decode(*data);
        if (!drawing)
            return std::unexpected(drawing.error());
        if (format == "svg") {
            ok = out.add(target, asBytes(drawing::toSvg(*drawing)));
        } else {
            const auto file = encode(drawing::toImage(*drawing, drawing->labels.empty() ? 2048 : 4096), format);
            ok = file ? out.add(target, *file) : std::unexpected(file.error());
        }
        break;
    }
    case Kind::Font: {
        const FontDecoder* decoder = content.findFontDecoder(extension, *data);
        if (!decoder)
            return unreadable("a font");
        const auto font = decoder->decode(*data);
        const auto file = font ? fonts::toTrueType(*font) : Result<ByteBuffer>(std::unexpected(font.error()));
        ok = file ? out.add(target, *file) : std::unexpected(file.error());
        break;
    }
    case Kind::Text: {
        const TextDecompiler* decompiler = content.findDecompiler(extension, *data);
        if (!decompiler)
            return unreadable("text");
        const auto text = decompiler->decompileWith(*data, vfs.decompileContext(node));
        ok = text ? out.add(target, asBytes(*text)) : std::unexpected(text.error());
        break;
    }
    case Kind::Plain:
    case Kind::Sounds: break; // (above)
    }
    if (!ok)
        return std::unexpected(ok.error());
    return std::move(out.done);
}

} // namespace viewer::exporting
