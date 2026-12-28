#include "AddOns.hpp"

#include "GameFiles.hpp"
#include "PakArchive.hpp"
#include "PakWriter.hpp"

#include "viewer/core/FileTypes.hpp"
#include "viewer/core/RandomAccessFile.hpp"

#include <algorithm>
#include <format>
#include <fstream>
#include <map>

namespace viewer::games::blur {

namespace {

namespace fs = std::filesystem;

constexpr std::string_view kSettings = "bluraddons.ini", kOldSettings = "addon.ini"; ///< The second one until BlurAddOns 0.10.

std::string text(const fs::path& path)
{
    const auto letters = path.u8string();
    return {reinterpret_cast<const char*>(letters.data()), letters.size()};
}

/// Files with a _ in front of their name are switched off, and those with a . belong to other programs.
bool isLeftOut(const fs::path& inside)
{
    return std::ranges::any_of(inside, [](const fs::path& part) { return text(part).starts_with('_') || text(part).starts_with('.'); });
}

Result<ByteBuffer> readFile(const fs::path& path)
{
    const auto file = RandomAccessFile::open(path);
    if (!file)
        return std::unexpected(file.error());
    return (*file)->read(0, static_cast<std::size_t>((*file)->size()));
}

/// An add-on's files, wherever they are.
class Source {
public:
    static std::optional<Source> open(const fs::path& place)
    {
        Source source;
        std::error_code error;
        if (fs::is_directory(place, error)) {
            for (fs::recursive_directory_iterator entry(place, fs::directory_options::skip_permission_denied, error), end; !error && entry != end; entry.increment(error))
                if (entry->is_regular_file(error)) {
                    const fs::path inside = entry->path().lexically_relative(place);
                    (isLeftOut(inside) ? source.m_leftOut : source.m_files).push_back({text(inside.generic_u8string()), entry->path(), entry->file_size(error), 0});
                }
            std::ranges::sort(source.m_files, {}, &File::path);
            return source;
        }
        if (extensionOf(place) != "pak")
            return std::nullopt;
        auto archive = PakArchive::open(place);
        if (!archive)
            return std::nullopt;
        for (std::size_t i = 0; i < (*archive)->entries().size(); ++i)
            source.m_files.push_back({(*archive)->entries()[i].path, {}, (*archive)->entries()[i].size, i});
        source.m_archive = std::move(*archive);
        return source;
    }

    struct File {
        std::string path; ///< With /.
        fs::path onDisk;
        std::uint64_t size = 0;
        std::size_t entry = 0;
    };
    [[nodiscard]] const std::vector<File>& files() const noexcept { return m_files; }
    [[nodiscard]] const std::vector<File>& leftOut() const noexcept { return m_leftOut; }
    [[nodiscard]] Result<ByteBuffer> read(const File& file) const { return m_archive ? m_archive->read(file.entry) : readFile(file.onDisk); }

    /// By name, in any capitals.
    [[nodiscard]] const File* find(std::string_view path) const
    {
        const auto found = std::ranges::find_if(m_files, [&](const File& file) { return toLower(file.path) == path; });
        return found != m_files.end() ? &*found : nullptr;
    }

private:
    std::vector<File> m_files, m_leftOut;
    std::unique_ptr<PakArchive> m_archive;
};

/// What the cars in it are called.
std::string carsIn(const Source& source)
{
    std::map<std::uint32_t, std::string> texts;
    for (const Source::File& file : source.files())
        if (toLower(file.path).starts_with("loc/") && toLower(file.path).ends_with(".loc"))
            if (const auto data = source.read(file))
                if (const auto table = readLocTable(*data))
                    for (const LocString& entry : table->strings)
                        if (!entry.texts.empty())
                            texts.emplace(entry.id, entry.texts.front());
    std::string names;
    for (const Source::File& file : source.files()) {
        if (!isAddOnTable(file.path) || file.size > 4'000'000)
            continue;
        const auto data = source.read(file);
        const auto pack = data ? readFlask(*data) : Result<FlaskPack>(fail(ErrorCode::NotFound, ""));
        if (!pack)
            continue;
        for (const FlaskPack::Record& record : pack->records) {
            if (record.block == 0xFFFF || pack->types[record.type].name != "AmaxVehicle")
                continue;
            const auto values = flaskValues(*pack, record);
            const auto name = values ? texts.find(static_cast<std::uint32_t>((*values)["LocString"].asNumber())) : texts.end();
            const std::string found = name != texts.end() ? name->second : flaskText(*pack, record, "Name").value_or("");
            if (!found.empty())
                names += (names.empty() ? "" : ", ") + found;
        }
    }
    return names;
}

std::optional<AddOn> addOnAt(const fs::path& place)
{
    std::error_code ignored;
    if (fs::is_directory(place, ignored)) {
        // Without looking further: it can be any folder, one with a million files in it, too.
        bool isPossible = false, isGame = false;
        for (const fs::directory_entry& entry : fs::directory_iterator(place, fs::directory_options::skip_permission_denied, ignored)) {
            const std::string name = toLower(text(entry.path().filename()));
            isPossible = isPossible || name == kSettings || name == kOldSettings || name.ends_with(".bin");
            isGame = isGame || name == "blur.exe";
        }
        if (!isPossible || isGame)
            return std::nullopt;
    }
    const auto source = Source::open(place);
    if (!source)
        return std::nullopt;
    const bool isAddOn = source->find(kSettings) || source->find(kOldSettings)
                         || std::ranges::any_of(source->files(), [&](const Source::File& file) {
                                if (!isAddOnTable(file.path))
                                    return false;
                                const auto data = source->read(file);
                                return data && data->size() >= 4 && loadScalar<std::uint32_t>(*data, 0) == 0x464C534B; // "KSLF"
                            });
    if (!isAddOn)
        return std::nullopt;
    AddOn addOn{.path = place, .name = text(place.filename()), .about = carsIn(*source)};
    addOn.isPacked = !fs::is_directory(place, ignored);
    if (addOn.isPacked)
        addOn.name = text(place.stem());
    addOn.isOff = addOn.name.starts_with('_');
    addOn.files = source->files().size() + source->leftOut().size();
    for (const auto* files : {&source->files(), &source->leftOut()})
        for (const Source::File& file : *files)
            addOn.size += file.size;
    return addOn;
}

/// Where a new add-on goes: `made` first, and `target` when it is complete.
struct Place {
    fs::path made, target;
};

/// The add-ons that are under this name already: the game would take both, the folder and the .pak.
std::vector<fs::path> othersAt(const fs::path& target, bool isPacked, const fs::path& source)
{
    fs::path other = target;
    if (isPacked)
        other.replace_extension();
    else
        other += ".pak";
    std::vector<fs::path> out;
    for (const fs::path& there : {target, other})
        if (std::error_code ignored; fs::exists(there, ignored) && !fs::equivalent(there, source, ignored))
            out.push_back(there);
    return out;
}

/// `source` is what it is made from, if that is an add-on.
Result<Place> placeFor(const std::string& name, const AddOnTarget& to, const fs::path& source = {})
{
    std::error_code error;
    fs::create_directories(to.folder, error);
    if (!fs::is_directory(to.folder, error))
        return fail(ErrorCode::Io, "there is no folder {}", text(to.folder));
    const auto called = [&](const std::string& file) { return to.folder / fs::path(std::u8string(file.begin(), file.end())); };
    Place place{called("_" + name + ".part"), called(name)}; // (the game leaves out what begins with a _)
    if (to.packed)
        place.target += ".pak";
    if (const auto others = othersAt(place.target, to.packed, source); !others.empty() && !to.replace)
        return fail(ErrorCode::Exists, "{} is there already", text(others.front().filename()));
    fs::remove_all(place.made, error);
    return place;
}

/// The new one is complete: what was there under its name goes, and it takes the place.
Result<void> finish(const Place& place, const AddOnTarget& to, const fs::path& source = {})
{
    std::error_code error, ignored;
    for (const fs::path& other : othersAt(place.target, to.packed, source))
        if (const std::string problem = to.replace(other); !problem.empty()) {
            fs::remove_all(place.made, ignored);
            return fail(ErrorCode::Io, "{} can't be replaced: {}", text(other.filename()), problem);
        }
    fs::rename(place.made, place.target, error);
    if (error) {
        fs::remove_all(place.made, ignored);
        return fail(ErrorCode::Io, "{} can't be written: {}", text(place.target.filename()), error.message());
    }
    return {};
}

Result<void> writeFile(const fs::path& path, ByteSpan data)
{
    std::error_code ignored;
    fs::create_directories(path.parent_path(), ignored);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
    out.close();
    if (!out)
        return fail(ErrorCode::Io, "{} can't be written. Is the disk full?", text(path.filename()));
    return {};
}

/// Whether everything is in the archive that was put into it.
Result<void> check(const fs::path& file, std::span<const PakSource> sources)
{
    const auto archive = PakArchive::open(file);
    if (!archive)
        return std::unexpected(archive.error());
    std::map<std::string, std::size_t> entries;
    for (std::size_t i = 0; i < (*archive)->entries().size(); ++i)
        entries.emplace((*archive)->entries()[i].path, i);
    if (entries.size() != sources.size())
        return fail(ErrorCode::InvalidFormat, "the file doesn't hold everything");
    for (const PakSource& source : sources) {
        const auto entry = entries.find(toLower(source.path));
        const auto wanted = source.read();
        const auto packed = entry != entries.end() ? (*archive)->read(entry->second) : Result<ByteBuffer>(fail(ErrorCode::NotFound, "it is missing"));
        if (!wanted || !packed || *wanted != *packed)
            return fail(ErrorCode::InvalidFormat, "{} isn't the same in the file", source.path);
    }
    return {};
}

Result<void> writePacked(const Place& place, std::span<const PakSource> files, const AddOnTools::Progress& progress)
{
    auto done = writePak(place.made, files, [&](const PakSource& file) {
        if (progress)
            progress(file.path);
    });
    if (done && progress)
        progress("checking");
    if (done)
        done = check(place.made, files);
    if (!done) {
        std::error_code ignored;
        fs::remove(place.made, ignored);
    }
    return done;
}

Result<AddOnResult> packed(const fs::path& from, const AddOnTarget& to, const AddOnTools::Progress& progress)
{
    const auto source = Source::open(from);
    if (!source || source->files().empty())
        return fail(ErrorCode::NotFound, "there is no add-on in {}", text(from));
    const AddOnTarget asFile{to.folder, true, to.replace};
    const auto place = placeFor(text(from.filename()), asFile, from);
    if (!place)
        return std::unexpected(place.error());

    AddOnResult result{place->target, {}};
    std::vector<PakSource> files;
    for (const Source::File& file : source->files()) {
        if (toLower(file.path).starts_with("gamedata/")) {
            result.notes.push_back(std::format("{} was left out: the game doesn't take data of its own from an add-on", file.path));
            continue;
        }
        if (const std::string problem = pakPathProblem(file.path); !problem.empty())
            return fail(ErrorCode::Unsupported, "{}: {}", file.path, problem);
        std::error_code ignored;
        files.push_back({file.path, [&source, &file] { return source->read(file); },
                         std::chrono::clock_cast<std::chrono::system_clock>(fs::last_write_time(file.onDisk, ignored))});
    }
    if (!source->leftOut().empty()) {
        std::string names;
        for (const Source::File& file : source->leftOut())
            names += (names.empty() ? "" : ", ") + file.path;
        result.notes.push_back(std::format("What is switched off with a _ isn't in the file: {}", names));
        result.isComplete = false;
    }
    if (auto done = writePacked(*place, files, progress); !done)
        return std::unexpected(done.error());
    if (auto done = finish(*place, asFile, from); !done)
        return std::unexpected(done.error());
    return result;
}

Result<AddOnResult> unpacked(const fs::path& from, const AddOnTarget& to, const AddOnTools::Progress& progress)
{
    const auto source = Source::open(from);
    if (!source || source->files().empty())
        return fail(ErrorCode::NotFound, "there is no add-on in {}", text(from));
    const AddOnTarget asFolder{to.folder, false, to.replace};
    const auto place = placeFor(text(from.stem()), asFolder, from);
    if (!place)
        return std::unexpected(place.error());
    const auto stopped = [&](Error error) {
        std::error_code ignored;
        fs::remove_all(place->made, ignored);
        return std::unexpected(std::move(error));
    };
    for (const Source::File& file : source->files()) {
        if (progress)
            progress(file.path);
        const std::string name = usualName(file.path);
        const fs::path inside = fs::path(std::u8string(name.begin(), name.end())).lexically_normal();
        if (inside.empty() || inside.is_absolute() || inside.has_root_name() || *inside.begin() == "..")
            return stopped({ErrorCode::InvalidFormat, std::format("{} leads out of the add-on", file.path)});
        const auto data = source->read(file);
        if (!data)
            return stopped({data.error().code, std::format("{}: {}", file.path, data.error().message)});
        if (auto written = writeFile(place->made / inside, *data); !written)
            return stopped(written.error());
        if (const auto back = readFile(place->made / inside); !back || *back != *data)
            return stopped({ErrorCode::Io, std::format("{} isn't the same on the disk", name)});
    }
    if (auto done = finish(*place, asFolder, from); !done)
        return std::unexpected(done.error());
    return AddOnResult{place->target, {}};
}

} // namespace

Result<AddOnFiles> readAddOn(const fs::path& place)
{
    const auto source = Source::open(place);
    if (!source || source->files().empty())
        return fail(ErrorCode::NotFound, "there is nothing in it that can be read");
    AddOnFiles out;
    for (const Source::File& file : source->files()) {
        auto data = source->read(file);
        if (!data)
            return fail(data.error().code, "{} can't be read: {}", file.path, data.error().message);
        out.files.emplace_back(usualName(file.path), std::move(*data));
    }
    return out;
}

bool isAddOnTable(const std::string& path) { return !path.contains('/') && toLower(path).ends_with(".bin"); }

Result<fs::path> changeAddOnFiles(const fs::path& install, const fs::path& place, const AddOnFiles& changed, bool keepsOld)
{
    std::error_code error;
    const auto lastOf = [](const fs::path& path) { return path.has_filename() ? path : path.parent_path(); };
    const fs::path inGame = install.empty() ? fs::path() : fs::relative(place, install, error);
    const fs::path root = inGame.empty() || *inGame.begin() == ".." || inGame.is_absolute() ? lastOf(place).parent_path() : install;
    fs::path kept;
    const auto keep = [&](const fs::path& file) -> Result<void> {
        if (!keepsOld)
            return {};
        auto backup = ensureBackup(file, root);
        if (backup && kept.empty())
            kept = *backup;
        return backup ? Result<void>() : std::unexpected(backup.error());
    };

    if (fs::is_directory(place, error)) {
        for (const auto& [path, data] : changed.files) {
            const fs::path file = place / fs::path(std::u8string(path.begin(), path.end()));
            if (!fs::exists(file, error)) {
                if (auto written = writeFile(file, data); !written)
                    return std::unexpected(written.error());
                continue;
            }
            if (auto done = keep(file); !done)
                return std::unexpected(done.error());
            const ScopedWritable writable(file);
            const auto written = writable.status() ? replaceFile(file, data) : writable.status();
            if (!written)
                return fail(written.error().code, "{} can't be written: {}", path, written.error().message);
        }
        return kept;
    }
    std::vector<std::size_t> entries;
    {
        const auto archive = PakArchive::open(place);
        if (!archive)
            return std::unexpected(archive.error());
        for (const auto& [path, data] : changed.files) {
            const auto entry = std::ranges::find((*archive)->entries(), toLower(path), &ArchiveEntry::path);
            if (entry == (*archive)->entries().end())
                return fail(ErrorCode::Unsupported, "{} would be new in {}. Unpack that first", path, text(place.filename()));
            entries.push_back(static_cast<std::size_t>(entry - (*archive)->entries().begin()));
        }
    }
    if (auto done = keep(place); !done)
        return std::unexpected(done.error());
    const ScopedWritable writable(place);
    if (!writable.status())
        return std::unexpected(writable.status().error());
    for (std::size_t i = 0; i < entries.size(); ++i) {
        const auto archive = PakArchive::open(place); // (each change moves what comes after)
        const auto done = archive ? (*archive)->replace(entries[i], changed.files[i].second) : Result<ReplaceReport>(std::unexpected(archive.error()));
        if (!done)
            return std::unexpected(done.error());
    }
    return kept;
}

std::string usualName(std::string_view path)
{
    constexpr std::array<std::string_view, 7> kNames{"BlurAddOns.ini", "BlurAdvancedCamera.ini", "BlurTriggers.ini", "BlurCef.ini",
                                                     "BlurScriptHook.ini", "BlurCef", "README.txt"};
    std::string out;
    while (!path.empty()) {
        const std::size_t end = path.find('/');
        const std::string_view part = path.substr(0, end);
        const auto known = std::ranges::find_if(kNames, [&](std::string_view name) { return toLower(name) == toLower(part); });
        out += known != kNames.end() ? *known : part;
        if (end == std::string_view::npos)
            break;
        out += '/';
        path = path.substr(end + 1);
    }
    return out;
}

std::string plainAddOnName(std::string_view name)
{
    std::string out;
    for (const char c : name) {
        const auto code = static_cast<unsigned char>(c);
        if (code >= 0xC0 || (code < 0x80 && (code < ' ' || code == 0x7F || std::string_view("<>:\"/\\|?*").contains(c))))
            out += '_';
        else if (code < 0x80)
            out += c;
    }
    while (!out.empty() && (out.front() == ' ' || out.front() == '_' || out.front() == '.')) // (it would be switched off)
        out.erase(out.begin());
    while (!out.empty() && (out.back() == ' ' || out.back() == '.'))
        out.pop_back();
    if (out.size() > 60)
        out.resize(60);
    return out;
}

bool BlurAddOnTools::isAddOn(const std::vector<std::string>& names) const
{
    bool hasTable = false, hasFolder = false;
    for (const std::string& name : names) {
        const std::string small = toLower(name);
        if (small == kSettings || small == kOldSettings)
            return true;
        hasTable = hasTable || small.ends_with(".bin");
        hasFolder = hasFolder || small == "models" || small == "loc" || small == "ui";
    }
    return hasTable && hasFolder;
}

std::optional<AddOn> BlurAddOnTools::look(const fs::path& place) const
{
    const auto found = guarded([&]() -> Result<std::optional<AddOn>> { return addOnAt(place); });
    return found ? *found : std::nullopt;
}

std::vector<AddOn> BlurAddOnTools::list(const fs::path& install) const
{
    std::vector<AddOn> out;
    std::error_code error;
    for (const fs::directory_entry& entry : fs::directory_iterator(folder(install), error)) {
        const std::string name = toLower(text(entry.path().filename()));
        if (name == "_cache") // cars of other players
            continue;
        if (entry.is_directory(error) || extensionOf(entry.path()) == "pak")
            if (auto addOn = look(entry.path()))
                out.push_back(std::move(*addOn));
    }
    std::ranges::sort(out, {}, [](const AddOn& addOn) { return toLower(addOn.name); });
    return out;
}

Result<AddOnResult> BlurAddOnTools::pack(const fs::path& from, const AddOnTarget& to, const Progress& progress) const
{
    return guarded([&] { return packed(from, to, progress); });
}

Result<AddOnResult> BlurAddOnTools::unpack(const fs::path& from, const AddOnTarget& to, const Progress& progress) const
{
    return guarded([&] { return unpacked(from, to, progress); });
}

Result<void> hasRoom(const std::string& name, const AddOnTarget& to)
{
    const auto place = placeFor(name, to);
    return place ? Result<void>() : std::unexpected(place.error());
}

Result<AddOnResult> writeAddOn(const AddOnFiles& files, const std::string& name, const AddOnTarget& to)
{
    const auto place = placeFor(name, to);
    if (!place)
        return std::unexpected(place.error());
    if (to.packed) {
        std::vector<PakSource> sources;
        for (const auto& [path, data] : files.files)
            sources.push_back({path, [&data]() -> Result<ByteBuffer> { return data; }, std::chrono::system_clock::now()});
        if (auto done = writePacked(*place, sources, {}); !done)
            return std::unexpected(done.error());
    } else {
        for (const auto& [path, data] : files.files)
            if (auto written = writeFile(place->made / fs::path(std::u8string(path.begin(), path.end())), data); !written) {
                std::error_code ignored;
                fs::remove_all(place->made, ignored);
                return std::unexpected(written.error());
            }
    }
    if (auto done = finish(*place, to); !done)
        return std::unexpected(done.error());
    return AddOnResult{place->target, files.notes};
}

} // namespace viewer::games::blur
