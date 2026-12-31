#include "viewer/core/FontImport.hpp"

#include "viewer/core/RandomAccessFile.hpp"

#include <algorithm>
#include <format>

namespace viewer::fonts {

namespace {

std::string utf8(const std::filesystem::path& path)
{
    const auto text = path.u8string();
    return {reinterpret_cast<const char*>(text.data()), text.size()};
}

/// The font in a file of the user's.
Result<Font> load(const ContentRegistry& content, const std::filesystem::path& file)
{
    const auto data = readFile(file);
    if (!data)
        return std::unexpected(data.error());
    const FontDecoder* reader = content.findFontDecoder(extensionOf(file), *data);
    if (!reader)
        return fail(ErrorCode::InvalidFormat, "{} isn't a font that can be read", utf8(file.filename()));
    auto font = reader->decode(*data);
    return font ? std::move(font) : fail(font.error().code, "{}: {}", utf8(file.filename()), font.error().message);
}

} // namespace

std::optional<ImportTarget> importTarget(const Vfs& vfs, const ContentRegistry& content, const VfsNode& node)
{
    if (!node.isFile())
        return std::nullopt;
    const auto start = vfs.readStart(node);
    if (!start)
        return std::nullopt;
    const std::string extension = extensionOf(node.name());
    if (const FontDecoder* format = content.findFontDecoder(extension, *start); format && !format->writes().empty())
        return ImportTarget{&node, nullptr, {}};
    if (!node.parent())
        return std::nullopt;
    if (const SheetFontFormat* format = content.findSheetFontFormat(extension, *start)) {
        const VfsNode* sheets = node.parent()->child(format->sheetsOf(node.name()));
        const auto table = sheets && sheets->isFile() ? vfs.read(node) : fail(ErrorCode::NotFound, "there are no sheets");
        const auto fonts = table ? format->list(*table) : Result<std::vector<SheetFontFormat::Entry>>(std::unexpected(table.error()));
        return fonts ? std::optional(ImportTarget{&node, sheets, *fonts}) : std::nullopt;
    }
    // The sheets themselves? Their table is called like them.
    const std::string stem = toLower(node.name().substr(0, node.name().rfind('.')));
    for (const auto& other : node.parent()->children()) {
        if (other.get() == &node || !other->isFile() || toLower(other->name().substr(0, other->name().rfind('.'))) != stem)
            continue;
        const auto beginning = vfs.readStart(*other);
        const SheetFontFormat* format = beginning ? content.findSheetFontFormat(extensionOf(other->name()), *beginning) : nullptr;
        if (format && toLower(format->sheetsOf(other->name())) == toLower(node.name()))
            return importTarget(vfs, content, *other);
    }
    return std::nullopt;
}

Result<Import> importFont(const Vfs& vfs, const ContentRegistry& content, const ImportTarget& target, const std::filesystem::path& file, std::span<const std::size_t> which)
{
    const auto font = load(content, file);
    if (!font)
        return std::unexpected(font.error());
    auto theirs = vfs.read(*target.file);
    if (!theirs)
        return std::unexpected(theirs.error());
    const std::string extension = extensionOf(target.file->name());
    Import out;
    out.notes = font->notes;
    if (!target.sheets) {
        const FontDecoder* format = content.findFontDecoder(extension, *theirs);
        if (!format || format->writes().empty())
            return fail(ErrorCode::Unsupported, "fonts can't be put into {} yet", target.file->name());
        auto data = format->rebuild(*theirs, *font, {}, out.notes);
        if (!data)
            return std::unexpected(data.error());
        out.files.emplace_back(target.file, std::move(*data));
        return out;
    }
    const SheetFontFormat* format = content.findSheetFontFormat(extension, *theirs);
    auto sheets = vfs.read(*target.sheets);
    if (!format || !sheets)
        return format ? std::unexpected(sheets.error()) : fail(ErrorCode::InvalidFormat, "{} isn't a table of fonts", target.file->name());
    if (which.empty())
        return fail(ErrorCode::NotFound, "none of the fonts in {} was chosen", target.file->name());
    for (const std::size_t index : which) {
        std::vector<std::string> notes;
        auto files = format->rebuild(*theirs, *sheets, index, *font, notes);
        if (!files)
            return std::unexpected(files.error());
        theirs = std::move(files->table);
        sheets = std::move(files->sheets);
        for (const std::string& note : notes)
            out.notes.push_back(which.size() > 1 && index < target.fonts.size() ? std::format("{}: {}", target.fonts[index].name, note) : note);
    }
    out.files.emplace_back(target.file, std::move(*theirs));
    out.files.emplace_back(target.sheets, std::move(*sheets));
    return out;
}

Result<ByteBuffer> newFont(const Vfs& vfs, const ContentRegistry& content, const VfsNode& like, const std::filesystem::path& file, std::vector<std::string>& notes)
{
    const auto font = load(content, file);
    if (!font)
        return std::unexpected(font.error());
    const auto start = vfs.readStart(like);
    const FontDecoder* format = start ? content.findFontDecoder(extensionOf(like.name()), *start) : nullptr;
    if (!format || format->writes().empty())
        return fail(ErrorCode::Unsupported, "fonts can't be made for {} yet", like.name());
    notes.insert(notes.end(), font->notes.begin(), font->notes.end());
    return format->rebuild({}, *font, utf8(file.stem()), notes);
}

} // namespace viewer::fonts
