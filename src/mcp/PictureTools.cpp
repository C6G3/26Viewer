#include "PictureTools.hpp"

#include "Place.hpp"

#include "viewer/core/Export.hpp"
#include "viewer/core/Pack.hpp"
#include "viewer/core/RandomAccessFile.hpp"

#include <algorithm>
#include <format>
#include <optional>
#include <ranges>

namespace viewer::mcp {

namespace fs = std::filesystem;

namespace {

constexpr std::size_t kMostNames = 20; ///< Suggested when a name isn't there.

/// A picture from disk.
struct Source {
    Image image;
    std::optional<image::Surfaces> stored; ///< A .dds file's own pixels.
};

Result<Source> readSource(const fs::path& file)
{
    const auto data = readFile(file);
    if (!data)
        return std::unexpected(data.error());
    const std::string ext = extensionOf(file);
    if (ext == "png") {
        auto image = image::decodePng(*data);
        if (!image)
            return std::unexpected(image.error());
        return Source{std::move(*image), std::nullopt};
    }
    if (ext == "dds") {
        auto stored = image::readDds(*data);
        if (!stored)
            return std::unexpected(stored.error());
        auto image = image::decodeLevel(*stored, 0, 0);
        if (!image)
            return std::unexpected(image.error());
        return Source{std::move(*image), std::move(*stored)};
    }
    return fail(ErrorCode::Unsupported, "a .png or .dds picture is needed (.{} given)", ext);
}

bool seeThrough(const Image& image)
{
    for (std::size_t alpha = 3; alpha < image.rgba.size(); alpha += 4)
        if (image.rgba[alpha] != 255)
            return true;
    return false;
}

/// `source` in the size, format and levels `original` has.
Result<image::Surfaces> fit(const Source& source, const image::Surfaces& original)
{
    if (original.layers != 1)
        return fail(ErrorCode::Unsupported, "only flat pictures can be replaced, not cube maps");
    if (const auto& stored = source.stored;
        stored && stored->format == original.format && stored->width == original.width
        && stored->height == original.height && stored->layers == 1 && stored->mipCount >= original.mipCount) {
        image::Surfaces same = *stored; // already right: not packed a second time
        same.mipCount = original.mipCount;
        same.data.resize(image::chainSize(same.format, same.width, same.height, same.mipCount));
        return same;
    }
    if (!image::canEncode(original.format))
        return fail(ErrorCode::Unsupported, "it is stored as {}, which can't be written yet",
                    image::pixelFormatName(original.format));
    Image image = source.image;
    while (image.width > original.width && image.height > original.height && image.width % 2 == 0
           && image.height % 2 == 0)
        image = image::halfSize(image);
    if (image.width != original.width || image.height != original.height)
        return fail(ErrorCode::InvalidFormat,
                    "the new picture is {}x{}; it has to be {}x{}, or 2, 4, 8… times as big both ways",
                    source.image.width, source.image.height, original.width, original.height);
    return image::encodeSurfaces(image, original.format, original.mipCount);
}

/// `source` in its own size, for files that are written anew. A .dds stays as it is.
Result<image::Surfaces> asTexture(const Source& source, std::optional<image::PixelFormat> inPlaceOf)
{
    if (source.stored && source.stored->layers == 1)
        return *source.stored;
    return pack::texture(source.image, inPlaceOf ? pack::formatInPlaceOf(*inPlaceOf, source.image)
                                                 : pack::usualFormat(source.image));
}

} // namespace

Result<PictureFile> PictureFile::open(const ContentRegistry& content, std::string_view name, ByteBuffer data)
{
    PictureFile file;
    file.m_name = name;
    file.m_data = std::move(data);
    const std::string ext = extensionOf(name);
    if ((file.m_dictionary = content.findTextureDictionary(ext, file.m_data))) {
        if (auto ok = file.readEntries(); !ok)
            return std::unexpected(ok.error());
    } else if ((file.m_texture = content.findImageDecoder(ext, file.m_data))) {
        const auto image = file.m_texture->decode(file.m_data);
        if (!image)
            return std::unexpected(image.error());
        file.m_entries.push_back({utf8(pathOf(name).stem()), image->format, image->width, image->height,
                                  image->mipCount});
    }
    if (file.m_entries.empty())
        return fail(ErrorCode::Unsupported, "{} holds no pictures that can be read", name);
    return file;
}

Result<void> PictureFile::readEntries()
{
    m_entries.clear();
    m_surfaces.clear();
    const auto textures = m_dictionary->list(m_data);
    if (!textures)
        return std::unexpected(textures.error());
    for (const DictionaryTexture& t : *textures)
        m_entries.push_back({t.name, std::string(image::pixelFormatName(t.format)), t.width, t.height, t.mipCount});
    return {};
}

Result<image::Surfaces> PictureFile::surfaces(std::size_t index) const
{
    if (!m_dictionary)
        return m_texture->surfaces(m_data);
    if (m_surfaces.empty())
        m_surfaces = m_dictionary->allSurfaces(m_data);
    if (index >= m_surfaces.size())
        return fail(ErrorCode::NotFound, "{} has no picture #{}", m_name, index + 1);
    return m_surfaces[index];
}

Result<Image> PictureFile::picture(std::size_t index) const
{
    if (m_texture)
        return m_texture->decode(m_data);
    const auto stored = surfaces(index);
    if (!stored)
        return std::unexpected(stored.error());
    return image::decodeLevel(*stored, 0, 0);
}

Result<std::vector<NamedTexture>> PictureFile::textures() const
{
    std::vector<NamedTexture> all;
    for (std::size_t i = 0; i < m_entries.size(); ++i) {
        auto stored = surfaces(i);
        if (!stored)
            return std::unexpected(stored.error());
        all.push_back({m_entries[i].name, std::move(*stored)});
    }
    return all;
}

Result<void> PictureFile::rebuild(const std::vector<NamedTexture>& textures)
{
    auto changed = m_dictionary->rebuild(m_data, textures);
    if (!changed)
        return std::unexpected(changed.error());
    m_data = std::move(*changed);
    return readEntries();
}

std::vector<std::size_t> PictureFile::matching(std::string_view filter) const
{
    std::vector<std::size_t> found;
    for (std::size_t i = 0; i < m_entries.size(); ++i)
        if (passes(m_entries[i].name, filter))
            found.push_back(i);
    return found;
}

std::string PictureFile::list(std::string_view filter) const
{
    const auto found = matching(filter);
    const std::string chosen = filter.empty() ? "" : std::format(", {} with '{}' in the name", found.size(), filter);
    std::string out = std::format("{}: {} picture(s){}\n", m_name, m_entries.size(), chosen);
    for (const std::size_t i : found) {
        const Entry& e = m_entries[i];
        out += std::format("  {}  {}x{} {}, {} level(s)\n", e.name, e.width, e.height, e.format, e.levels);
    }
    return out;
}

Result<std::string> PictureFile::save(const fs::path& folder, std::string_view filter) const
{
    const auto found = matching(filter);
    if (found.empty())
        return fail(ErrorCode::NotFound, "no picture in {} has '{}' in its name", m_name, filter);
    std::string out;
    std::size_t written = 0;
    std::vector<DictionaryTexture> chosen; // (some have the same name)
    for (const std::size_t i : found)
        chosen.push_back({.name = m_entries[i].name});
    const auto names = exporting::fileNames(chosen);
    for (std::size_t n = 0; n < found.size(); ++n) {
        const std::size_t i = found[n];
        const Entry& e = m_entries[i];
        const fs::path file = folder / pathOf(names[n] + ".png");
        const auto image = picture(i);
        const auto png = image ? image::encodePng(*image) : Result<ByteBuffer>(std::unexpected(image.error()));
        const auto ok = png ? writeFile(file, *png) : Result<void>(std::unexpected(png.error()));
        written += ok ? 1 : 0;
        out += ok ? std::format("\n  {}  {}x{} {}, {} level(s)", utf8(file), e.width, e.height, e.format, e.levels)
                  : std::format("\n  {}: {}", e.name, ok.error().message);
    }
    return std::format("wrote {} picture(s) of {}{}", written, m_name, out);
}

Result<std::vector<std::size_t>> PictureFile::called(std::string_view name) const
{
    if (name.empty() && m_entries.size() == 1)
        return std::vector<std::size_t>{0};
    std::vector<std::size_t> found;
    for (std::size_t i = 0; i < m_entries.size(); ++i)
        if (toLower(m_entries[i].name) == toLower(name))
            found.push_back(i);
    if (!found.empty())
        return found;

    auto others = matching(name);
    if (others.empty())
        others = matching({});
    std::string names;
    for (const std::size_t i : others | std::views::take(kMostNames))
        names += (names.empty() ? "" : ", ") + m_entries[i].name;
    return fail(ErrorCode::NotFound, "{} has no picture called '{}'; there are {}, such as: {}", m_name, name,
                m_entries.size(), names);
}

Result<std::string> PictureFile::replace(std::string_view name, const fs::path& source)
{
    const auto places = called(name);
    if (!places)
        return std::unexpected(places.error());
    const auto given = readSource(source);
    if (!given)
        return std::unexpected(given.error());
    const Entry before = m_entries[places->front()];
    const bool free = isFree();
    auto all = free ? textures() : Result<std::vector<NamedTexture>>();
    if (!all)
        return std::unexpected(all.error());
    bool wasSeeThrough = false;
    for (const std::size_t i : *places) {
        const auto original = surfaces(i);
        if (!original)
            return std::unexpected(original.error());
        if (m_texture && !std::ranges::contains(m_texture->importFormats(m_data), original->format))
            return fail(ErrorCode::Unsupported, "pictures can't be put into {} yet", m_name);
        if (const auto old = picture(i))
            wasSeeThrough = wasSeeThrough || seeThrough(*old);
        auto fitted = free ? asTexture(*given, original->format) : fit(*given, *original);
        if (!fitted)
            return fail(fitted.error().code, "{}: {}", before.name, fitted.error().message);
        if (free) {
            (*all)[i].surfaces = std::move(*fitted);
            continue;
        }
        auto changed = m_dictionary ? m_dictionary->replace(m_data, i, *fitted) : m_texture->rebuild(m_data, *fitted);
        if (!changed)
            return std::unexpected(changed.error());
        m_data = std::move(*changed);
        if (m_dictionary)
            if (auto ok = readEntries(); !ok)
                return std::unexpected(ok.error());
    }
    if (free)
        if (auto ok = rebuild(*all); !ok)
            return std::unexpected(ok.error());
    const Entry& entry = m_entries[places->front()];
    std::string out = std::format("{} is now {} ({}x{} {}, {} level(s){})", entry.name, utf8(source.filename()),
                                  entry.width, entry.height, entry.format, entry.levels,
                                  places->size() > 1 ? std::format("; in {} places", places->size()) : "");
    if (given->image.width != entry.width)
        out += std::format("\nnote: shrunk from {}x{}", given->image.width, given->image.height);
    if (before.width != entry.width || before.height != entry.height || before.format != entry.format)
        out += std::format("\nnote: it was {}x{} {}", before.width, before.height, before.format);
    const bool isSeeThrough = seeThrough(given->image);
    if (isSeeThrough != wasSeeThrough)
        out += isSeeThrough ? "\nnote: the new picture is see-through in places; the old one was solid everywhere"
                            : "\nnote: the new picture is solid everywhere; the old one was see-through in places";
    if (isSeeThrough && entry.format == image::pixelFormatName(image::PixelFormat::BC1))
        out += "\nnote: DXT1 keeps only fully see-through or fully solid pixels";
    return out;
}

Result<std::string> PictureFile::add(std::string_view name, const fs::path& source)
{
    if (!isFree())
        return fail(ErrorCode::Unsupported, "{} can't take new pictures, only other ones in the place of its own", m_name);
    const std::string wanted = name.empty() ? utf8(source.stem()) : std::string(name);
    if (std::ranges::any_of(m_entries, [&](const Entry& e) { return toLower(e.name) == toLower(wanted); }))
        return fail(ErrorCode::InvalidFormat, "{} has a picture called '{}' already; leave out \"add\" to replace it",
                    m_name, wanted);
    const auto given = readSource(source);
    if (!given)
        return std::unexpected(given.error());
    auto made = asTexture(*given, std::nullopt);
    if (!made)
        return std::unexpected(made.error());
    auto all = textures();
    if (!all)
        return std::unexpected(all.error());
    all->push_back({wanted, std::move(*made)});
    if (auto ok = rebuild(*all); !ok)
        return std::unexpected(ok.error());
    return std::format("added {} ({}x{}); {} holds {} pictures now", wanted, given->image.width, given->image.height,
                       m_name, m_entries.size());
}

} // namespace viewer::mcp
