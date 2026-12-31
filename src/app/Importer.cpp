#include "Importer.hpp"

#include "QtConvert.hpp"
#include "SoundBanks.hpp"

#include "viewer/core/FontImport.hpp"
#include "viewer/core/Pack.hpp"
#include "viewer/core/RandomAccessFile.hpp"
#include "viewer/core/Vfs.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QImage>
#include <QImageReader>

#include <algorithm>
#include <bit>
#include <cstring>
#include <map>
#include <set>

namespace viewer::app {

namespace {

QString tr(const char* text)
{
    return QCoreApplication::translate("Importer", text);
}

Result<ByteBuffer> head(const Session& session, const VfsNode& node)
{
    return session.vfs.readStart(node);
}

QImage toQImage(const Image& img)
{
    return QImage(img.rgba.data(), static_cast<int>(img.width), static_cast<int>(img.height),
                  static_cast<qsizetype>(img.width) * 4, QImage::Format_RGBA8888);
}

/// A texture's file, its decoder and its stored pixels.
struct LoadedTexture {
    ByteBuffer data;
    const ImageDecoder* decoder = nullptr;
    image::Surfaces surfaces;
};

Result<LoadedTexture> loadTexture(const Session& session, const VfsNode& node)
{
    LoadedTexture t;
    auto data = session.vfs.read(node);
    if (!data)
        return std::unexpected(data.error());
    t.data = std::move(*data);
    t.decoder = session.content.findImageDecoder(extensionOf(node.name()), t.data);
    if (!t.decoder || !t.decoder->canRebuild())
        return fail(ErrorCode::Unsupported, "pictures can't be imported into {} yet", node.name());
    auto s = t.decoder->surfaces(t.data);
    if (!s)
        return std::unexpected(s.error());
    t.surfaces = std::move(*s);
    return t;
}

} // namespace

ImportKind importKind(const Session& session, const VfsNode& node, const QStringList& files)
{
    if (!node.isFile() || !Vfs::canReplace(node))
        return ImportKind::None;
    const auto h = head(session, node);
    if (!h)
        return ImportKind::None;
    if (const SoundBankFormat* format = bankFormat(session, node); format && format->canRebuild())
        return ImportKind::SoundBank;
    if (const ImageDecoder* decoder = session.content.findImageDecoder(extensionOf(node.name()), *h);
        decoder && decoder->canRebuild())
        return ImportKind::Texture;
    if (textureDictionary(session, node)) {
        const bool areFonts = !files.isEmpty() && std::ranges::all_of(files, [](const QString& file) { return mediaKindOf(file) == MediaKind::Font; });
        return areFonts && fonts::importTarget(session.vfs, session.content, node) ? ImportKind::SheetFonts : ImportKind::TextureDictionary;
    }
    if (const auto target = fonts::importTarget(session.vfs, session.content, node))
        return target->sheets ? ImportKind::SheetFonts : ImportKind::Font;
    return ImportKind::None;
}

MediaKind mediaFor(ImportKind kind)
{
    switch (kind) {
    case ImportKind::SoundBank: return MediaKind::Sound;
    case ImportKind::Texture:
    case ImportKind::TextureDictionary: return MediaKind::Picture;
    case ImportKind::Font:
    case ImportKind::SheetFonts: return MediaKind::Font;
    case ImportKind::None: break;
    }
    return MediaKind::Other;
}

QList<MediaKind> importMedia(const Session& session, const VfsNode& node)
{
    const ImportKind kind = importKind(session, node);
    QList<MediaKind> media{mediaFor(kind)};
    if (kind == ImportKind::TextureDictionary && fonts::importTarget(session.vfs, session.content, node))
        media << MediaKind::Font;
    return media;
}

Result<TextureTarget> textureTarget(const Session& session, const VfsNode& node)
{
    auto t = loadTexture(session, node);
    if (!t)
        return std::unexpected(t.error());
    TextureTarget target;
    target.format = t->surfaces.format;
    target.width = t->surfaces.width;
    target.height = t->surfaces.height;
    target.mipCount = t->surfaces.mipCount;
    target.formats = t->decoder->importFormats(t->data);
    if (target.formats.empty())
        return fail(ErrorCode::Unsupported, "{}",
                    tr("Only flat textures can be imported so far (not cube maps or volume textures).").toStdString());
    return target;
}

Result<Picture> loadPicture(const std::filesystem::path& file)
{
    Picture picture;
    if (toLower(file.extension().string()) == ".dds") {
        auto bytes = readFile(file);
        if (!bytes)
            return std::unexpected(bytes.error());
        auto s = image::readDds(*bytes);
        if (!s)
            return std::unexpected(s.error());
        auto img = image::decodeSurface(s->data, s->format, s->width, s->height);
        if (!img)
            return std::unexpected(img.error());
        picture.image = std::move(*img);
        picture.dds = std::move(*s);
    } else {
        QImageReader reader(toQString(file));
        reader.setAutoTransform(true);
        const QImage loaded = reader.read();
        if (loaded.isNull())
            return fail(ErrorCode::InvalidFormat, "{}", reader.errorString().toStdString());
        const QImage rgba = loaded.convertToFormat(QImage::Format_RGBA8888);
        picture.image.width = static_cast<std::uint32_t>(rgba.width());
        picture.image.height = static_cast<std::uint32_t>(rgba.height());
        picture.image.rgba.resize(static_cast<std::size_t>(rgba.width()) * rgba.height() * 4);
        const auto row = static_cast<std::size_t>(rgba.width()) * 4;
        for (int y = 0; y < rgba.height(); ++y)
            std::memcpy(picture.image.rgba.data() + row * static_cast<std::size_t>(y), rgba.constScanLine(y), row);
    }
    for (std::size_t i = 3; i < picture.image.rgba.size(); i += 4) {
        if (picture.image.rgba[i] != 255) {
            picture.translucent = true;
            break;
        }
    }
    return picture;
}

Result<ByteBuffer> buildTextureImport(const Session& session, const VfsNode& node, const Picture& picture,
                                      image::PixelFormat format, QStringList& notes)
{
    auto t = loadTexture(session, node);
    if (!t)
        return std::unexpected(t.error());
    if (!std::ranges::contains(t->decoder->importFormats(t->data), format))
        return fail(ErrorCode::Unsupported, "{} can't be stored as {}", node.name(), image::pixelFormatName(format));

    const std::uint32_t w = picture.image.width, h = picture.image.height;
    const QString size = QStringLiteral("%1×%2").arg(w).arg(h);
    if (w > 8192 || h > 8192)
        return fail(ErrorCode::Unsupported, "{}",
                    tr("The picture is %1; the largest texture the game can use is 8192×8192.").arg(size).toStdString());
    if (image::isCompressed(format) && (w % 4 || h % 4))
        return fail(ErrorCode::Unsupported, "{}",
                    tr("DXT textures need a width and height that divide by 4 — the picture is %1. "
                       "Resize it (to a power of two such as 512 or 1024) and import again.")
                        .arg(size)
                        .toStdString());

    const image::Surfaces& original = t->surfaces;
    if (w != original.width || h != original.height)
        notes << tr("Size changes from %1×%2 to %3.").arg(original.width).arg(original.height).arg(size);
    if (!std::has_single_bit(w) || !std::has_single_bit(h))
        notes << tr("%1 isn't a power of two (256, 512, 1024…); the game may not show it correctly.").arg(size);
    if (format == image::PixelFormat::BC1 && picture.translucent)
        notes << tr("DXT1 keeps transparency only as on/off: pixels under 50% become fully see-through.");

    // Mip-maps (smaller copies for distant surfaces) the way the original has them.
    const std::uint32_t mips = original.mipCount > 1 ? image::fullMipCount(w, h) : 1;
    image::Surfaces surfaces;
    if (picture.dds && picture.dds->format == format && picture.dds->layers == 1 && picture.dds->mipCount >= mips) {
        // Already in the right format: the .dds's own pixels and mip-maps, not re-compressed.
        surfaces = *picture.dds;
        surfaces.mipCount = mips;
        surfaces.data.resize(image::chainSize(format, w, h, mips));
        notes << tr("The .dds is already %1, so its pixels are used as they are.")
                     .arg(toQString(image::pixelFormatName(format)));
    } else {
        auto encoded = image::encodeSurfaces(picture.image, format, mips);
        if (!encoded)
            return std::unexpected(encoded.error());
        surfaces = std::move(*encoded);
        notes << (mips > 1 ? tr("Converted to %1 with %2 mip-map levels.")
                                 .arg(toQString(image::pixelFormatName(format)))
                                 .arg(mips)
                           : tr("Converted to %1 (no mip-maps, like the original).")
                                 .arg(toQString(image::pixelFormatName(format))));
    }
    return t->decoder->rebuild(t->data, surfaces);
}

// ---- Texture dictionaries ---------------------------------------------------------------

const TextureDictionaryFormat* textureDictionary(const Session& session, const VfsNode& node)
{
    if (!node.isReadable())
        return nullptr;
    const auto h = head(session, node);
    return h ? session.content.findTextureDictionary(extensionOf(node.name()), *h) : nullptr;
}

namespace {

struct LoadedDictionary {
    const TextureDictionaryFormat* format = nullptr;
    ByteBuffer data;
    std::vector<DictionaryTexture> textures;
};

Result<LoadedDictionary> loadDictionary(const Session& session, const VfsNode& node)
{
    LoadedDictionary d;
    d.format = textureDictionary(session, node);
    if (!d.format)
        return fail(ErrorCode::Unsupported, "{} holds no textures that can be replaced", node.name());
    auto data = session.vfs.read(node);
    if (!data)
        return std::unexpected(data.error());
    d.data = std::move(*data);
    auto list = d.format->list(d.data);
    if (!list)
        return std::unexpected(list.error());
    d.textures = std::move(*list);
    if (d.textures.empty())
        return fail(ErrorCode::NotFound, "{} holds no textures", node.name());
    return d;
}

/// `picture` as texture `t` will store it: its size, format and mip levels.
Result<image::Surfaces> fitPicture(const Picture& picture, const DictionaryTexture& t, QStringList& notes)
{
    const QString name = toQString(t.name);
    if (picture.dds && picture.dds->format == t.format && picture.dds->width == t.width
        && picture.dds->height == t.height && picture.dds->layers == 1 && picture.dds->mipCount >= t.mipCount) {
        // Already right: the .dds's own pixels, not re-compressed.
        image::Surfaces s = *picture.dds;
        s.mipCount = t.mipCount;
        s.data.resize(image::chainSize(t.format, t.width, t.height, t.mipCount));
        notes << tr("%1: the .dds is already %2, used as it is.").arg(name, toQString(image::pixelFormatName(t.format)));
        return s;
    }
    if (!image::canEncode(t.format))
        return fail(ErrorCode::Unsupported, "{} is stored as {}, which can't be written yet", t.name,
                    image::pixelFormatName(t.format));
    Image img = picture.image;
    if (img.width != t.width || img.height != t.height) {
        const QImage scaled = toQImage(img).scaled(static_cast<int>(t.width), static_cast<int>(t.height),
                                                   Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                                  .convertToFormat(QImage::Format_RGBA8888);
        notes << tr("%1: the picture (%2×%3) is scaled to the texture's %4×%5.")
                     .arg(name)
                     .arg(img.width)
                     .arg(img.height)
                     .arg(t.width)
                     .arg(t.height);
        img.width = t.width;
        img.height = t.height;
        img.rgba.assign(scaled.constBits(), scaled.constBits() + scaled.sizeInBytes());
    }
    if (t.format == image::PixelFormat::BC1 && picture.translucent)
        notes << tr("%1: DXT1 keeps transparency only as on/off.").arg(name);
    return image::encodeSurfaces(img, t.format, t.mipCount);
}

/// `picture` as a texture of its own size, for files that are written anew. `old` is the texture it replaces.
Result<image::Surfaces> freeTexture(const Picture& picture, const DictionaryTexture* old, const QString& name,
                                    QStringList& notes)
{
    const std::uint32_t w = picture.image.width, h = picture.image.height;
    if (old && (old->width != w || old->height != h))
        notes << tr("%1: %2×%3 → %4×%5").arg(name).arg(old->width).arg(old->height).arg(w).arg(h);
    if (!std::has_single_bit(w) || !std::has_single_bit(h))
        notes << tr("%1: %2×%3 isn't a power of two (512, 1024, 2048…); the game may not show it correctly.")
                     .arg(name)
                     .arg(w)
                     .arg(h);
    if (picture.dds && picture.dds->layers == 1) {
        if (picture.dds->mipCount == 1 && std::max(w, h) > 64 && (!old || old->mipCount > 1))
            notes << tr("%1: the .dds has no smaller copies (mip-maps), so it will flicker in the distance.").arg(name);
        return *picture.dds;
    }
    const image::PixelFormat format = old ? pack::formatInPlaceOf(old->format, picture.image) : pack::usualFormat(picture.image);
    if (w % 4 == 0 && h % 4 == 0)
        return pack::texture(picture.image, format);
    const std::uint32_t wide = (w + 3) / 4 * 4, high = (h + 3) / 4 * 4;
    notes << tr("%1: scaled to %2×%3, because a texture's sides have to divide by 4.").arg(name).arg(wide).arg(high);
    return pack::texture(image::resized(picture.image, wide, high), format);
}

/// The textures of a file that can be written anew, with their pixels.
Result<std::vector<NamedTexture>> takeOut(const LoadedDictionary& d)
{
    std::vector<NamedTexture> all;
    for (auto& surfaces : d.format->allSurfaces(d.data)) {
        if (!surfaces)
            return std::unexpected(surfaces.error());
        all.push_back({d.textures[all.size()].name, std::move(*surfaces)});
    }
    return all;
}

/// loadDictionary() and takeOut() for a change that needs the file to be written anew.
Result<std::pair<LoadedDictionary, std::vector<NamedTexture>>> openForRebuild(const Session& session, const VfsNode& node)
{
    auto d = loadDictionary(session, node);
    if (!d)
        return std::unexpected(d.error());
    if (!d->format->canRebuild(d->data))
        return fail(ErrorCode::Unsupported, "{}",
                    tr("The textures of %1 can be replaced, but not renamed, added or removed.")
                        .arg(toQString(node.name()))
                        .toStdString());
    auto textures = takeOut(*d);
    if (!textures)
        return std::unexpected(textures.error());
    return std::pair(std::move(*d), std::move(*textures));
}

/// planDictionaryImport() for files that can be written anew.
Result<DictionaryImport> importFreely(const LoadedDictionary& d, const std::vector<std::filesystem::path>& pictures)
{
    auto textures = takeOut(d);
    if (!textures)
        return std::unexpected(textures.error());
    DictionaryImport result;
    std::set<std::string> done; // lower-case names
    for (const std::filesystem::path& path : pictures) {
        const QString file = toQString(path.filename());
        const std::string name = toQString(path.stem()).toStdString();
        if (!done.insert(toLower(name)).second) {
            result.failed << tr("%1: another picture for this texture was used").arg(file);
            continue;
        }
        const auto there = std::ranges::find_if(*textures, [&](const NamedTexture& t) { return toLower(t.name) == toLower(name); });
        const std::size_t index = static_cast<std::size_t>(there - textures->begin());
        const DictionaryTexture* old = index < d.textures.size() ? &d.textures[index] : nullptr;
        auto picture = loadPicture(path);
        auto surfaces = picture ? freeTexture(*picture, old, toQString(name), result.notes)
                                : Result<image::Surfaces>(std::unexpected(picture.error()));
        if (!surfaces) {
            result.failed << QStringLiteral("%1: %2").arg(file, toQString(surfaces.error().message));
            continue;
        }
        if (there != textures->end()) {
            there->surfaces = std::move(*surfaces);
            ++result.replaced;
        } else {
            textures->push_back({name, std::move(*surfaces)});
            ++result.added;
        }
    }
    result.kept = static_cast<int>(d.textures.size()) - result.replaced;
    if (result.replaced + result.added == 0)
        return fail(ErrorCode::NotFound, "{}",
                    result.failed.isEmpty() ? tr("There are no pictures.").toStdString()
                                            : result.failed.join(QStringLiteral("\n")).toStdString());
    auto data = d.format->rebuild(d.data, *textures);
    if (!data)
        return std::unexpected(data.error());
    result.data = std::move(*data);
    return result;
}

} // namespace

Result<DictionaryImport> planDictionaryReplace(const Session& session, const VfsNode& node, std::size_t index,
                                               const Picture& picture)
{
    auto d = loadDictionary(session, node);
    if (!d)
        return std::unexpected(d.error());
    if (index >= d->textures.size())
        return fail(ErrorCode::NotFound, "no texture #{} in {}", index + 1, node.name());
    DictionaryImport result;
    const DictionaryTexture& old = d->textures[index];
    const bool free = d->format->canRebuild(d->data);
    auto surfaces = free ? freeTexture(picture, &old, toQString(old.name), result.notes)
                         : fitPicture(picture, old, result.notes);
    if (!surfaces)
        return std::unexpected(surfaces.error());
    Result<ByteBuffer> data;
    if (free) {
        auto textures = takeOut(*d);
        if (!textures)
            return std::unexpected(textures.error());
        (*textures)[index].surfaces = std::move(*surfaces);
        data = d->format->rebuild(d->data, *textures);
    } else {
        data = d->format->replace(d->data, index, *surfaces);
    }
    if (!data)
        return std::unexpected(data.error());
    result.data = std::move(*data);
    result.replaced = 1;
    result.kept = static_cast<int>(d->textures.size()) - 1;
    return result;
}

Result<DictionaryImport> planDictionaryImport(const Session& session, const VfsNode& node, const QStringList& files)
{
    auto d = loadDictionary(session, node);
    if (!d)
        return std::unexpected(d.error());
    std::vector<std::filesystem::path> pictures;
    for (const QString& file : files)
        pictures.push_back(toPath(file));
    if (d->format->canRebuild(d->data))
        return importFreely(*d, pictures);
    std::map<std::string, std::size_t> byName; // lower-case texture name -> index
    for (std::size_t i = 0; i < d->textures.size(); ++i)
        byName.try_emplace(toLower(d->textures[i].name), i);

    DictionaryImport result;
    result.data = std::move(d->data);
    std::vector<bool> done(d->textures.size(), false);
    for (const std::filesystem::path& path : pictures) {
        const QString file = toQString(path.filename());
        const auto it = byName.find(toLower(toQString(path.stem()).toStdString()));
        if (it == byName.end()) {
            result.unmatched << file;
            continue;
        }
        if (done[it->second]) {
            result.failed << tr("%1: another picture for this texture was used").arg(file);
            continue;
        }
        auto picture = loadPicture(path);
        if (!picture) {
            result.failed << QStringLiteral("%1: %2").arg(file, toQString(picture.error().message));
            continue;
        }
        auto surfaces = fitPicture(*picture, d->textures[it->second], result.notes);
        if (!surfaces) {
            result.failed << QStringLiteral("%1: %2").arg(file, toQString(surfaces.error().message));
            continue;
        }
        auto data = d->format->replace(result.data, it->second, *surfaces);
        if (!data) {
            result.failed << QStringLiteral("%1: %2").arg(file, toQString(data.error().message));
            continue;
        }
        result.data = std::move(*data);
        done[it->second] = true;
        ++result.replaced;
    }
    result.kept = static_cast<int>(std::ranges::count(done, false));
    if (result.replaced == 0 && result.failed.isEmpty())
        return fail(ErrorCode::NotFound, "{}",
                    tr("No picture is named after a texture of %1 (e.g. %2.png).")
                        .arg(toQString(node.name()), toQString(d->textures.front().name))
                        .toStdString());
    return result;
}

Result<DictionaryImport> planDictionaryRename(const Session& session, const VfsNode& node, std::size_t index,
                                              const std::string& name)
{
    auto open = openForRebuild(session, node);
    if (!open)
        return std::unexpected(open.error());
    auto& [d, textures] = *open;
    if (index >= textures.size())
        return fail(ErrorCode::NotFound, "no texture #{} in {}", index + 1, node.name());
    for (std::size_t i = 0; i < textures.size(); ++i)
        if (i != index && toLower(textures[i].name) == toLower(name))
            return fail(ErrorCode::InvalidFormat, "{}",
                        tr("There is a texture called %1 already.").arg(toQString(name)).toStdString());
    textures[index].name = name;
    auto data = d.format->rebuild(d.data, textures);
    if (!data)
        return std::unexpected(data.error());
    DictionaryImport result;
    result.data = std::move(*data);
    result.kept = static_cast<int>(textures.size());
    return result;
}

Result<DictionaryImport> planDictionaryRemove(const Session& session, const VfsNode& node,
                                              const std::vector<int>& indices)
{
    auto open = openForRebuild(session, node);
    if (!open)
        return std::unexpected(open.error());
    auto& [d, textures] = *open;
    std::vector<NamedTexture> kept;
    for (std::size_t i = 0; i < textures.size(); ++i)
        if (!std::ranges::contains(indices, static_cast<int>(i)))
            kept.push_back(std::move(textures[i]));
    if (kept.empty())
        return fail(ErrorCode::InvalidFormat, "{}",
                    tr("A texture file needs at least one texture. Delete the whole file instead.").toStdString());
    auto data = d.format->rebuild(d.data, kept);
    if (!data)
        return std::unexpected(data.error());
    DictionaryImport result;
    result.data = std::move(*data);
    result.removed = static_cast<int>(textures.size() - kept.size());
    result.kept = static_cast<int>(kept.size());
    return result;
}

// ---- Folders -----------------------------------------------------------------------------------

namespace {

/// "a/b/logo.png" -> "a/b/logo".
QString withoutExtension(const QString& path)
{
    const qsizetype dot = path.lastIndexOf(QLatin1Char('.'));
    return dot > path.lastIndexOf(QLatin1Char('/')) ? path.first(dot) : path;
}

/// The files in a folder whose place a picture or a font can take, by where they are ("a/b/logo", in small letters).
std::map<QString, const VfsNode*> targetsIn(const Session& session, const VfsNode& folder, MediaKind kind)
{
    const bool isFont = kind == MediaKind::Font;
    std::map<QString, const VfsNode*> targets;
    for (const VfsNode* file : Vfs::collectFiles(folder)) {
        const FileTypeInfo* type = session.content.fileTypes().find(extensionOf(file->name()));
        if (type && type->category == (isFont ? FileCategory::Font : FileCategory::Texture)
            && importKind(session, *file) == (isFont ? ImportKind::Font : ImportKind::Texture))
            targets.emplace(withoutExtension(toQString(file->pathRelativeTo(&folder))).toLower(), file);
    }
    return targets;
}

/// `picture` stored like `like`, in the same pixel format if that is good for it.
Result<ByteBuffer> textureLike(const Session& session, const VfsNode& like, const Picture& picture, QStringList& notes)
{
    const auto target = textureTarget(session, like);
    if (!target)
        return std::unexpected(target.error());
    image::PixelFormat format = pack::formatInPlaceOf(target->format, picture.image);
    if (!std::ranges::contains(target->formats, format))
        format = target->formats.front();
    return buildTextureImport(session, like, picture, format, notes);
}

/// The font in `file` in the place of `like`, or as a new one that is stored as `like` is.
Result<ByteBuffer> fontLike(const Session& session, const VfsNode& like, const std::filesystem::path& file, bool isNew, QStringList& notes)
{
    fonts::Import made;
    const auto keepNotes = [&] {
        for (const std::string& note : made.notes)
            notes << toQString(note);
    };
    if (isNew) {
        auto data = fonts::newFont(session.vfs, session.content, like, file, made.notes);
        keepNotes();
        return data;
    }
    auto import = fonts::importFont(session.vfs, session.content, {&like, nullptr, {}}, file);
    if (!import)
        return std::unexpected(import.error());
    made = std::move(*import);
    keepNotes();
    return std::move(made.files.front().second);
}

} // namespace

FolderImport planFolderImport(const Session& session, const VfsNode& folder, const QStringList& paths, Progress& progress)
{
    constexpr MediaKind kKinds[] = {MediaKind::Picture, MediaKind::Font};
    FolderImport result;
    std::map<MediaKind, std::map<QString, const VfsNode*>> targets;
    for (const MediaKind kind : kKinds)
        if (std::ranges::any_of(paths, [kind](const QString& path) { return hasMedia(path, kind); }))
            targets[kind] = targetsIn(session, folder, kind);
    struct Source {
        QString file;
        MediaKind kind = MediaKind::Other;
        QString place;         ///< Where it belongs in the folder, without its extension.
        bool isPicked = false; ///< By itself, not with a folder around it.
    };
    std::vector<Source> sources;
    for (const QString& path : paths) {
        const QFileInfo info(path);
        if (!info.isDir()) {
            if (const MediaKind kind = mediaKindOf(path); targets.contains(kind))
                sources.push_back({path, kind, info.completeBaseName(), true});
            else
                result.asTheyAre << path;
            continue;
        }
        for (const MediaKind kind : {MediaKind::Other, MediaKind::Sound})
            result.leftOut += static_cast<int>(mediaFiles({path}, kind).size());
        // Laid out like the folder here, or like one that is in it.
        for (const MediaKind kind : kKinds)
            for (const QString& file : mediaFiles({path}, kind)) {
                const QString place = withoutExtension(QDir(path).relativeFilePath(file));
                const QString within = info.fileName() + QLatin1Char('/') + place;
                sources.push_back({file, kind, targets[kind].contains(within.toLower()) ? within : place, false});
            }
    }
    progress.total = static_cast<int>(sources.size());
    std::set<std::pair<MediaKind, QString>> done;
    for (const Source& source : sources) {
        if (progress.isCancelled)
            return {};
        ++progress.done;
        const QString name = QFileInfo(source.file).fileName();
        const auto& known = targets[source.kind];
        const auto there = known.find(source.place.toLower());
        const bool isNew = there == known.end();
        // Something new is stored the way the others in this folder are.
        const VfsNode* like = !isNew ? there->second : nullptr;
        if (isNew && source.isPicked)
            for (const auto& [place, file] : known)
                if (!like && !place.contains(QLatin1Char('/')))
                    like = file;
        if (!like) {
            if (source.isPicked)
                result.asTheyAre << source.file;
            else
                ++result.leftOut;
            continue;
        }
        if (!done.insert({source.kind, source.place.toLower()}).second) {
            result.failed << tr("%1: another file for this one was used").arg(name);
            continue;
        }
        QStringList notes;
        const auto convert = [&]() -> Result<ByteBuffer> {
            if (source.kind == MediaKind::Font)
                return fontLike(session, *like, toPath(source.file), isNew, notes);
            const auto picture = loadPicture(toPath(source.file));
            return picture ? textureLike(session, *like, *picture, notes) : std::unexpected(picture.error());
        };
        auto data = convert();
        if (!data) {
            result.failed << QStringLiteral("%1: %2").arg(name, toQString(data.error().message));
            continue;
        }
        if (!isNew || source.kind == MediaKind::Font) // (a new texture isn't a change of `like`)
            for (const QString& note : notes)
                result.notes << QStringLiteral("%1: %2").arg(name, note);
        const QString path = isNew ? source.place + QLatin1Char('.') + toQString(extensionOf(like->name())) : toQString(like->pathRelativeTo(&folder));
        (isNew ? result.added : result.replaced) << QStringLiteral("%1 → %2").arg(name, path);
        result.changes.push_back({.kind = ArchiveChange::Kind::Write, .path = path.toStdString(), .name = {}, .data = std::move(*data)});
    }
    return result;
}

} // namespace viewer::app
