// Files that Blur Map Builder and Blur Music Modder write for other players. Each is a .zip:
//
//   .blurcar    car.json, info.json; body/ (its .glb), logo/, icon/ (pictures), sounds/ (.wav)
//   .blurmap    map.json, info.json; picture_N.png (menu picture, minimap), imports/ (.glb, and what the map builder
//               knows about each in .glb.json), sky/, roadpic/ (pictures)
//   .blurskin   skins.json; pictures/ (.png)
//   .blurpowerups  icons.json, info.json; icons/ (.png: "nitro.png", or "nitro.whole.png" with the card behind it)
//   .blurmusic  manifest.json; playlists/00/, menu/, start/ (.mp3, .wav, .flac, .ogg, .m4a)
//
// The formats are defined by the programs' sources (csharp/src/Bmb.Core: Packs.cs, Ui.cs "Share"; BlurMusicModder/blurmusic.py).

#include "MapBuilder.hpp"

#include "TrackRoad.hpp"

#include "viewer/core/FileTypes.hpp"
#include "viewer/core/Gltf.hpp"
#include "viewer/core/RandomAccessFile.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <format>
#include <ranges>

namespace viewer::games::blur {

namespace {

using Kind = MapBuilderFile::Kind;

struct KindInfo {
    std::string_view extension;
    std::string_view name;
    std::string_view content; ///< The file in it that says everything.
};
constexpr std::array<KindInfo, 5> kKinds{{{"blurcar", "Custom car", "car.json"},
                                          {"blurmap", "Custom track", "map.json"},
                                          {"blurskin", "Car skins", "skins.json"},
                                          {"blurpowerups", "Power-up icons", "icons.json"},
                                          {"blurmusic", "Music pack", "manifest.json"}}};

/// What the map builder calls the power-ups, and what players do.
constexpr std::array<std::pair<std::string_view, std::string_view>, 10> kPowerUps{{{"shunt", "Shunt"},
    {"barge", "Barge"}, {"shock", "Shock"}, {"mine", "Mine"}, {"nitro", "Nitro"}, {"shield", "Shield"}, {"repair", "Repair"},
    {"bolt", "Bolt"}, {"bolt2", "Bolt (2 left)"}, {"bolt1", "Bolt (1 left)"}}};

constexpr std::array<std::string_view, 5> kSongs{"mp3", "wav", "flac", "ogg", "m4a"};
/// Music for the start of the game: its place in the description, and in words.
constexpr std::array<std::pair<std::string_view, std::string_view>, 4> kStart{
    {{"opening", "the opening"}, {"press_start", "the start screen"}, {"press_start_fill", "after a key is pressed"}, {"loading", "loading"}}};

const KindInfo& infoOf(Kind kind) noexcept
{
    return kKinds[static_cast<std::size_t>(kind)];
}

std::optional<Kind> kindOf(std::string_view extension) noexcept
{
    const auto it = std::ranges::find(kKinds, extension, &KindInfo::extension);
    return it == kKinds.end() ? std::nullopt : std::optional(static_cast<Kind>(it - kKinds.begin()));
}

Result<json::Value> parseJson(ByteSpan bytes, std::string_view path)
{
    std::string_view text(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    if (text.starts_with("\xEF\xBB\xBF"))
        text.remove_prefix(3);
    auto value = json::parse(text);
    if (!value)
        return fail(ErrorCode::InvalidFormat, "{}: {}", path, value.error().message);
    if (!value->isObject())
        return fail(ErrorCode::InvalidFormat, "{} doesn't describe anything", path);
    return value;
}

Result<json::Value> readJson(const ZipFile& zip, std::string_view path)
{
    const ZipFile::Entry* entry = zip.find(path);
    if (!entry)
        return fail(ErrorCode::NotFound, "{} is missing", path);
    const auto bytes = zip.read(*entry);
    if (!bytes)
        return std::unexpected(bytes.error());
    return parseJson(*bytes, path);
}

std::string fileName(std::string_view path)
{
    return std::string(path.substr(path.find_last_of('/') + 1));
}

std::string stem(std::string_view path)
{
    const std::string name = fileName(path);
    return name.substr(0, name.rfind('.'));
}

// ---- What is worth knowing ------------------------------------------------------------------------------

void addMade(PropertyList& out, const json::Value& info)
{
    if (const std::string made = info["made"].asString(); !made.empty())
        out.push_back({"Made", made});
}

void addPaint(PropertyList& out, std::string name, const json::Value& value)
{
    if (const auto color = colorFrom(value.asString()))
        out.push_back({std::move(name), value.asString(), std::nullopt, color});
}

PropertyList describeCar(const MapBuilderFile& file)
{
    const json::Value& car = file.content;
    PropertyList out;
    if (const double letter = car["class"].asNumber(-1); letter >= 0 && letter <= 3)
        out.push_back({"Class", std::string(1, static_cast<char>('A' + static_cast<int>(letter)))});
    // The most a car of the game has (its table of cars, amax.bin).
    struct Stat {
        std::string_view key;
        std::string_view name;
        int most;
    };
    constexpr Stat kStats[] = {{"speed", "Top speed", 10}, {"acceleration", "Acceleration", 10}, {"drift", "Drift", 5},
                               {"grip", "Grip", 5},        {"strength", "Strength", 5}};
    for (const Stat& stat : kStats)
        if (const json::Value& value = car["stats"][stat.key]; value.isNumber()) {
            const int points = static_cast<int>(std::clamp(value.asNumber(), 0.0, 99.0));
            out.push_back({std::string(stat.name), std::format("{} of {}", points, stat.most),
                           std::min(1.0f, static_cast<float>(points) / static_cast<float>(stat.most))});
        }

    const std::string base = car["base"].asString(), body = car["body_glb"].asString();
    if (const std::string replaced = car["replace"].asString(); !replaced.empty())
        out.push_back({"Takes the place of", carName(replaced)});
    out.push_back({"Body", body.empty() ? carName(base) : "Its own (" + body + ")"});
    if (const std::string own = car["wheel_glb"].asString(); !own.empty())
        out.push_back({"Wheels", "Its own (" + own + ")"});
    else
        out.push_back({"Wheels", carName(car["wheels"].asString(base))});
    if (const std::string own = car["sound_own"].asString(); !own.empty())
        out.push_back({"Engine sound", "Its own (" + own + ")"});
    else
        out.push_back({"Engine sound", carName(car["sound"].asString(base))});
    // An own body keeps the colours of its model, unless it is made to be painted.
    if (body.empty() || car["paint_body"].asBool()) {
        const auto& paint = car["paint"].asArray();
        if (!paint.empty())
            addPaint(out, "Paint", paint[0]);
        if (paint.size() > 1)
            addPaint(out, "Second colour", paint[1]);
    }
    addMade(out, file.info);
    return out;
}

std::string kilometres(double metres)
{
    return metres < 1000 ? std::format("{:.0f} m", metres) : std::format("{:.2f} km", metres / 1000);
}

PropertyList describeTrack(const MapBuilderFile& file)
{
    const json::Value& map = file.content;
    PropertyList out;
    if (const std::string place = file.info["location"].asString(); !place.empty())
        out.push_back({"Location", place});
    if (const auto track = CustomTrack::from(map)) {
        const TrackRoad& road = track->road();
        if (track->laps() > 0)
            out.push_back({"Race", std::format("{} lap{} of {}", track->laps(), track->laps() == 1 ? "" : "s",
                                               kilometres(road.length()))});
        else
            out.push_back({"Race", kilometres(track->raceLength()) + " from start to finish"});
        const auto [narrow, wide] = std::ranges::minmax(road.samples() | std::views::transform(&TrackRoad::Sample::width));
        out.push_back({"Road width", wide - narrow < 1 ? std::format("{:.0f} m", wide)
                                                       : std::format("{:.0f} to {:.0f} m", narrow, wide)});
        if (!track->branches().empty())
            out.push_back({"Branches", std::to_string(track->branches().size())});
        if (!track->splits().empty())
            out.push_back({"Lane splits", std::to_string(track->splits().size())});
        if (const CustomHills hills(map, *track); !hills.empty())
            out.push_back({"Hills", std::format("up to {:.0f} m", std::ranges::max(hills.heights() | std::views::values))});
    }
    if (const auto& objects = map["objects"].asArray(); !objects.empty()) {
        const auto own = std::ranges::count_if(
            objects, [](const json::Value& o) { return o["id"].asString().starts_with("import:"); });
        out.push_back({"Objects", own > 0 ? std::format("{} ({} of its own)", objects.size(), own)
                                          : std::to_string(objects.size())});
    }
    out.push_back({"Power-ups", map["pickups"].isArray() ? std::format("{} placed", map["pickups"].asArray().size())
                                                         : "rows along the road"});
    if (const std::string light = file.info["settings"]["lighting"]["preset"].asString(); !light.empty())
        out.push_back({"Lighting", light});
    addMade(out, file.info);
    return out;
}

PropertyList describeSkins(const MapBuilderFile& file)
{
    PropertyList out; // (the car they are for is its name)
    const auto& pictures = file.content["pictures"].asObject();
    const auto on = std::ranges::count_if(pictures, [](const auto& picture) { return picture.second["on"].asBool(); });
    out.push_back({"Pictures", std::format("{} ({} switched on)", pictures.size(), on)});
    addMade(out, file.content);
    return out;
}

PropertyList describePowerUps(const MapBuilderFile& file)
{
    PropertyList out;
    std::string names;
    for (const auto& [key, name] : kPowerUps)
        if (const json::Value& icon = file.content[key]; icon.isObject())
            names += (names.empty() ? "" : ", ") + std::string(name) + (icon["file"].asString().ends_with(".whole.png") ? " (with its card)" : "");
    out.push_back({"Icons for", names.empty() ? "nothing" : names});
    addMade(out, file.info);
    return out;
}

std::string songs(std::size_t count) { return std::format("{} song{}", count, count == 1 ? "" : "s"); }

PropertyList describeMusic(const MapBuilderFile& file)
{
    const json::Value& pack = file.content;
    PropertyList out;
    if (const std::string author = pack["author"].asString(); !author.empty())
        out.push_back({"By", author});
    for (const json::Value& list : pack["playlists"].asArray()) {
        const std::string name = list["loose"].asBool() ? "Songs without a playlist" : list["name"].asString("Playlist");
        out.push_back({name, list["game_tracks"].asBool() ? "the game's own songs" : songs(list["tracks"].asArray().size())});
    }
    if (const json::Value& menu = pack["menu"]; menu.isObject()) {
        const std::string mode = menu["mode"].asString();
        const std::string count = songs(menu["tracks"].asArray().size());
        out.push_back({"Menu music", mode == "add" ? count + ", besides the game's" : mode == "replace" ? count + " instead of the game's"
                                     : mode == "remove" ? "none" : "the game's own"});
    }
    std::string start;
    for (const auto& [slot, name] : kStart)
        if (pack["start_screen"][slot].isObject())
            start += (start.empty() ? "" : ", ") + std::string(name);
    if (!start.empty())
        out.push_back({"Other music", "for " + start});
    if (const std::string made = pack["created"].asString(); !made.empty())
        out.push_back({"Made", made});
    return out;
}

// ---- Descriptions that list the files ------------------------------------------------------------------

json::Value songAt(const ZipFile::Entry& entry)
{
    return json::Object{{"name", fileName(entry.path)}, {"entry", entry.path}, {"size", entry.size}};
}

/// Blur Music Modder takes a pack only when its description has every song with its right size. So that follows the files: a
/// song that is gone is taken off the list, and a new one is put on the list of the folder it lies in.
json::Value musicInStep(const ZipFile& zip, json::Value pack)
{
    std::vector<std::string> known;
    const auto kept = [&](const json::Array& tracks) {
        json::Array out;
        for (json::Value track : tracks)
            if (const ZipFile::Entry* entry = zip.find(track["entry"].asString()); entry && !track["entry"].asString().empty()) {
                track.set("entry", entry->path);
                track.set("size", entry->size);
                known.push_back(entry->path);
                out.push_back(std::move(track));
            }
        return out;
    };
    json::Array playlists;
    std::vector<std::string> folders;
    for (json::Value list : pack["playlists"].asArray()) {
        const std::string entry = list["tracks"].asArray().empty() ? "" : list["tracks"].asArray().front()["entry"].asString();
        folders.push_back(entry.empty() ? std::format("playlists/{:02}", playlists.size()) : entry.substr(0, entry.rfind('/')));
        list.set("tracks", kept(list["tracks"].asArray()));
        playlists.push_back(std::move(list));
    }
    json::Value menu = pack["menu"], start = pack["start_screen"];
    json::Array menuSongs = kept(menu["tracks"].asArray());
    for (const auto& [slot, name] : kStart)
        if (start[slot].isObject()) {
            const json::Array one = kept({start[slot]});
            start.set(slot, one.empty() ? json::Value() : one.front());
        }

    for (const ZipFile::Entry& entry : zip.entries()) {
        if (std::ranges::contains(known, entry.path) || !std::ranges::contains(kSongs, extensionOf(entry.path)))
            continue;
        const std::string folder = entry.path.substr(0, entry.path.rfind('/')), small = toLower(entry.path);
        if (small.starts_with("menu/")) {
            menuSongs.push_back(songAt(entry));
        } else if (small.starts_with("start/")) {
            if (const std::string slot = stem(small); std::ranges::contains(kStart, slot, &std::pair<std::string_view, std::string_view>::first))
                start.set(slot, songAt(entry));
        } else if (small.starts_with("playlists/")) {
            const auto list = std::ranges::find(folders, folder);
            if (list == folders.end()) {
                folders.push_back(folder);
                playlists.push_back(json::Object{{"name", fileName(folder)}, {"game_tracks", false}, {"loose", false}, {"tracks", json::Array{songAt(entry)}}});
            } else {
                json::Value& to = playlists[static_cast<std::size_t>(list - folders.begin())];
                json::Array tracks = to["tracks"].asArray();
                tracks.push_back(songAt(entry));
                to.set("tracks", std::move(tracks));
                to.set("game_tracks", false);
            }
        }
    }
    std::erase_if(playlists, [](const json::Value& list) { return list["tracks"].asArray().empty() && !list["game_tracks"].asBool(); });
    pack.set("playlists", std::move(playlists));
    const bool hasSongs = !menuSongs.empty();
    if (hasSongs || menu.isObject()) {
        const std::string mode = menu["mode"].asString("keep");
        if (hasSongs != (mode == "add" || mode == "replace"))
            menu.set("mode", hasSongs ? "add" : "keep");
        menu.set("tracks", std::move(menuSongs));
        pack.set("menu", std::move(menu));
    }
    if (start.isObject())
        pack.set("start_screen", std::move(start));
    return pack;
}

/// The map builder takes the pictures that icons.json names.
json::Value powerUpsInStep(const ZipFile& zip, json::Value icons)
{
    json::Object out;
    for (const auto& [key, name] : kPowerUps)
        for (const char* ending : {".png", ".whole.png"})
            if (const std::string file = std::string(key) + ending; zip.find("icons/" + file)) {
                json::Value icon = icons[key];
                if (icon["file"].asString() != file)
                    icon = json::Object{{"file", file}, {"warning", nullptr}};
                std::erase_if(out, [&](const auto& other) { return other.first == key; });
                out.emplace_back(std::string(key), std::move(icon));
            }
    return out;
}

// ---- Pictures ------------------------------------------------------------------------------------------

struct Picture {
    std::string name;
    ByteBuffer file;
    image::PictureSize size;
};

/// Every .png and .jpg in the file, those of its models included.
std::vector<Picture> picturesIn(const MapBuilderFile& file)
{
    std::vector<Picture> out;
    const auto add = [&](std::string name, ByteBuffer bytes) {
        if (const auto size = image::pictureSize(bytes))
            out.push_back({std::move(name), std::move(bytes), *size});
    };
    // Skins are called after the picture of the car that they replace, which can't always be a file's name.
    std::vector<std::pair<std::string, std::string>> names; // path, name
    for (const auto& [slot, about] : file.content["pictures"].asObject())
        names.emplace_back(toLower("pictures/" + packedName(slot) + ".png"), about["on"].asBool() ? slot : slot + " (off)");
    if (file.kind == Kind::PowerUps)
        for (const auto& [key, name] : kPowerUps) {
            names.emplace_back(std::format("icons/{}.png", key), name);
            names.emplace_back(std::format("icons/{}.whole.png", key), std::string(name) + ", with its card");
        }
    if (file.kind == Kind::Track) {
        names.emplace_back(toLower(file.content["picture"].asString()), "Menu picture");
        names.emplace_back(toLower(file.content["minimap"]["image"].asString()), "Minimap");
    }
    for (const ZipFile::Entry& entry : file.zip.entries()) {
        const std::string extension = extensionOf(entry.path);
        if (extension == "png" || extension == "jpg" || extension == "jpeg") {
            const auto named = std::ranges::find(names, toLower(entry.path), &std::pair<std::string, std::string>::first);
            if (auto bytes = file.zip.read(entry))
                add(named != names.end() ? named->second : stem(entry.path), std::move(*bytes));
        } else if (extension == "glb") {
            const auto model = file.zip.read(entry);
            if (auto pictures = model ? mesh::glbPictures(*model) : std::vector<mesh::GlbPicture>{})
                for (mesh::GlbPicture& picture : *pictures)
                    add(std::move(picture.name), std::move(picture.file));
        }
    }
    return out;
}

// ---- Structure -----------------------------------------------------------------------------------------

/// A value of the description with everything in it. Long lists (the heights of hills) are cut.
StructureNode nodeOf(std::string label, const json::Value& value, int depth = 0)
{
    constexpr std::size_t kMost = 200;
    constexpr int kDeepest = 24;
    StructureNode node;
    node.label = std::move(label);
    const auto addAll = [&](std::size_t count, const auto& child) {
        for (std::size_t i = 0; i < std::min(count, kMost) && depth < kDeepest; ++i)
            node.children.push_back(child(i));
        if (count > kMost)
            node.children.push_back({.label = std::format("… and {} more", count - kMost), .detail = {}, .children = {}});
    };
    if (value.isObject()) {
        const auto& members = value.asObject();
        node.detail = std::format("{} value(s)", members.size());
        addAll(members.size(), [&](std::size_t i) { return nodeOf(members[i].first, members[i].second, depth + 1); });
    } else if (value.isArray()) {
        const auto& items = value.asArray();
        node.detail = std::format("{} item(s)", items.size());
        addAll(items.size(), [&](std::size_t i) { return nodeOf(std::to_string(i + 1), items[i], depth + 1); });
    } else {
        node.detail = value.isString() ? value.asString() : json::write(value);
    }
    return node;
}

// ---- The archive ---------------------------------------------------------------------------------------

class MapBuilderArchive final : public Archive {
public:
    MapBuilderArchive(std::filesystem::path path, MapBuilderFile file) : m_path(std::move(path)), m_file(std::move(file))
    {
        for (const ZipFile::Entry& e : m_file.zip.entries())
            m_entries.push_back({.path = e.path,
                                 .size = e.size,
                                 .packedSize = e.packedSize,
                                 .modified = e.modified,
                                 .stamp = e.headerOffset << 32 | e.checksum});
        m_about = blur::describe(m_file);
    }

    std::string_view formatName() const noexcept override { return m_file.kindName(); }
    const std::filesystem::path& path() const noexcept override { return m_path; }
    std::span<const ArchiveEntry> entries() const noexcept override { return m_entries; }

    Result<ByteBuffer> read(std::size_t index) const override
    {
        if (index >= m_entries.size())
            return fail(ErrorCode::NotFound, "there is no file #{} in {}", index + 1, m_path.filename().string());
        return m_file.zip.read(m_file.zip.entries()[index]);
    }

    PropertyList describeEntry(std::size_t index) const override
    {
        if (index >= m_entries.size())
            return {};
        const ZipFile::Entry& e = m_file.zip.entries()[index];
        return {{"Storage", ZipFile::methodName(e)}, {"CRC-32", std::format("{:08x}", e.checksum)}};
    }

    PropertyList describe() const override
    {
        PropertyList all{{"Kind", std::string(m_file.kindName())}};
        if (const std::string name = m_file.name(); !name.empty())
            all.push_back({"Name", name});
        all.append_range(m_about);
        return all;
    }

    std::span<const std::string> emptyFolders() const noexcept override { return m_file.zip.emptyFolders(); }

    // ---- Changing it: the whole file is written anew, so nothing is left over in it. ----

    bool canReplace() const noexcept override { return true; }
    bool canChange() const noexcept override { return true; }

    std::string refusal(std::size_t index, ByteSpan data) const override
    {
        return index < m_entries.size() ? refusal(writing(index, data)) : std::string();
    }

    Result<ReplaceReport> replace(std::size_t index, ByteSpan data) const override
    {
        if (index >= m_entries.size())
            return fail(ErrorCode::NotFound, "there is no file #{} in {}", index + 1, m_path.filename().string());
        const ArchiveChange change = writing(index, data);
        return this->change(std::span(&change, 1));
    }

    Result<ReplaceReport> change(std::span<const ArchiveChange> changes) const override
    {
        for (const ArchiveChange& change : changes)
            if (std::string why = refusal(change); !why.empty())
                return fail(ErrorCode::InvalidFormat, "{}", why);
        auto changed = m_file.zip.changed(changes);
        if (!changed)
            return std::unexpected(changed.error());
        // The old file only goes once the new one is known to open.
        auto opened = MapBuilderFile::open(ByteSpan(*changed), infoOf(m_file.kind).extension);
        if (!opened)
            return std::unexpected(opened.error());
        if (const auto text = listInStep(*opened, changes)) {
            const ArchiveChange list{.kind = ArchiveChange::Kind::Write, .path = std::string(infoOf(m_file.kind).content), .name = {}, .data = *text};
            changed = opened->zip.changed(std::span(&list, 1));
            if (!changed)
                return std::unexpected(changed.error());
            opened = MapBuilderFile::open(ByteSpan(*changed), infoOf(m_file.kind).extension);
            if (!opened)
                return std::unexpected(opened.error());
        }
        if (auto ok = replaceFile(m_path, *changed); !ok)
            return std::unexpected(ok.error());
        ReplaceReport report;
        const ZipFile::Entry* written = changes.empty() ? nullptr : opened->zip.find(changes.back().path);
        report.storage = written ? ZipFile::methodName(*written) : "a .zip";
        report.storedSize = written ? written->packedSize : 0;
        return report;
    }

    bool isBundle() const noexcept override { return true; }

    ByteBuffer emblem() const override
    {
        const json::Value& c = m_file.content;
        std::optional<ByteBuffer> picture;
        if (m_file.kind == Kind::Car)
            picture = m_file.readNamed("logo", c["logo"].asString())
                          .or_else([&] { return m_file.readNamed("icon", c["mini_pic"].asString()); });
        else if (m_file.kind == Kind::Track)
            picture = m_file.read(c["picture"].asString())
                          .or_else([&] { return m_file.read(c["minimap"]["image"].asString()); });
        else if (m_file.kind == Kind::PowerUps && !c.asObject().empty())
            picture = m_file.read("icons/" + c.asObject().front().second["file"].asString());
        return std::move(picture).value_or(ByteBuffer{});
    }

private:
    ArchiveChange writing(std::size_t index, ByteSpan data) const
    {
        return {.kind = ArchiveChange::Kind::Write, .path = m_entries[index].path, .name = {},
                .data = ByteBuffer(data.begin(), data.end())};
    }

    /// The description of music and icons as it has to be after `changes`, or nothing when it is right.
    static std::optional<ByteBuffer> listInStep(const MapBuilderFile& file, std::span<const ArchiveChange> changes)
    {
        if (file.kind != Kind::Music && file.kind != Kind::PowerUps)
            return std::nullopt;
        json::Value list = file.content;
        // A song that has another name now stays where it is in its playlist.
        for (const ArchiveChange& change : changes) {
            if (file.kind != Kind::Music || change.kind != ArchiveChange::Kind::Rename)
                continue;
            const std::string before = normalizeArchivePath(change.path), after = before.substr(0, before.rfind('/') + 1) + change.name;
            const auto renamed = [&](json::Value& track) {
                const std::string entry = track["entry"].asString();
                if (toLower(entry) == toLower(before)) {
                    track.set("entry", after);
                    track.set("name", change.name);
                } else if (toLower(entry).starts_with(toLower(before) + "/")) {
                    track.set("entry", after + entry.substr(before.size()));
                }
            };
            const auto renameAll = [&](json::Value& holder) {
                json::Array tracks = holder["tracks"].asArray();
                std::ranges::for_each(tracks, renamed);
                holder.set("tracks", std::move(tracks));
            };
            json::Array playlists = list["playlists"].asArray();
            std::ranges::for_each(playlists, renameAll);
            list.set("playlists", std::move(playlists));
            if (json::Value menu = list["menu"]; menu.isObject()) {
                renameAll(menu);
                list.set("menu", std::move(menu));
            }
        }
        list = file.kind == Kind::Music ? musicInStep(file.zip, std::move(list)) : powerUpsInStep(file.zip, std::move(list));
        if (json::write(list) == json::write(file.content))
            return std::nullopt;
        const std::string text = json::writeIndented(list);
        const ByteSpan bytes = asBytes(text);
        return ByteBuffer(bytes.begin(), bytes.end());
    }

    /// Without its description this isn't a car or a track any more, and neither the game's tools nor this one open it.
    std::string refusal(const ArchiveChange& change) const
    {
        const std::string_view content = infoOf(m_file.kind).content;
        if (toLower(normalizeArchivePath(change.path)) != content || change.kind == ArchiveChange::Kind::AddFolder)
            return {};
        if (change.kind != ArchiveChange::Kind::Write)
            return std::format("{} says what is in the file. Without it, or under another name, the file can't be used",
                               content);
        const auto parsed = parseJson(change.data, content);
        return parsed ? std::string() : "The text isn't complete. " + parsed.error().message;
    }

    std::filesystem::path m_path;
    MapBuilderFile m_file;
    std::vector<ArchiveEntry> m_entries;
    PropertyList m_about;
};

} // namespace

// ---- MapBuilderFile ------------------------------------------------------------------------------------

Result<MapBuilderFile> MapBuilderFile::open(std::shared_ptr<const ByteSource> source, std::string_view extension)
{
    const auto kind = kindOf(extension);
    if (!kind)
        return fail(ErrorCode::Unsupported, "a .{} file isn't one of Blur Map Builder's", extension);
    auto zip = ZipFile::open(std::move(source));
    if (!zip)
        return std::unexpected(zip.error());
    MapBuilderFile file;
    file.kind = *kind;
    file.zip = std::move(*zip);
    auto content = readJson(file.zip, infoOf(*kind).content);
    if (!content)
        return fail(content.error().code, "this isn't a {} for Blur: {}", toLower(infoOf(*kind).name),
                    content.error().message);
    file.content = std::move(*content);
    if (*kind == Kind::Music && file.content["format"].asString() != "blurmusic")
        return fail(ErrorCode::InvalidFormat, "this isn't a music pack for Blur");
    if (auto info = readJson(file.zip, "info.json"))
        file.info = std::move(*info);
    return file;
}

Result<MapBuilderFile> MapBuilderFile::open(ByteSpan file, std::string_view extension)
{
    return open(memorySource(ByteBuffer(file.begin(), file.end())), extension);
}

std::string_view MapBuilderFile::kindName() const noexcept
{
    return infoOf(kind).name;
}

std::string MapBuilderFile::name() const
{
    if (kind == Kind::Skins)
        return carName(content["car"].asString());
    if (kind == Kind::PowerUps)
        return {}; // (they have none)
    return content["name"].asString(info["name"].asString());
}

std::optional<ByteBuffer> MapBuilderFile::read(std::string_view path) const
{
    const ZipFile::Entry* entry = path.empty() ? nullptr : zip.find(path);
    auto bytes = entry ? zip.read(*entry) : Result<ByteBuffer>(std::unexpected(Error{}));
    return bytes ? std::optional(std::move(*bytes)) : std::nullopt;
}

std::optional<ByteBuffer> MapBuilderFile::readNamed(std::string_view folder, std::string_view name) const
{
    if (name.empty())
        return std::nullopt;
    const std::string start = std::string(folder) + '/';
    if (auto bytes = read(start + packedName(name)))
        return bytes;
    const auto isInside = [&](const ZipFile::Entry& e) { return toLower(e.path).starts_with(start); };
    if (std::ranges::count_if(zip.entries(), isInside) != 1)
        return std::nullopt;
    return read(std::ranges::find_if(zip.entries(), isInside)->path);
}

bool isMapBuilderFile(std::string_view extension, ByteSpan header) noexcept
{
    return kindOf(extension).has_value() && looksLikeZip(header);
}

PropertyList describe(const MapBuilderFile& file)
{
    switch (file.kind) {
    case Kind::Car: return describeCar(file);
    case Kind::Track: return describeTrack(file);
    case Kind::Skins: return describeSkins(file);
    case Kind::PowerUps: return describePowerUps(file);
    case Kind::Music: return describeMusic(file);
    }
    return {};
}

std::string packedName(std::string_view name)
{
    // Letters and digits of any language stay; of the rest only what is safe in a file's name. (Bytes above 7F are
    // parts of letters nearly always.)
    std::string out;
    for (const char c : name.substr(name.find_last_of("/\\") + 1)) {
        const auto byte = static_cast<unsigned char>(c);
        out += byte >= 0x80 || std::isalnum(byte) || std::string_view("-_. ()").contains(c) ? c : '_';
    }
    while (out.starts_with(' '))
        out.erase(0, 1);
    while (out.ends_with(' '))
        out.pop_back();
    if (out.size() > 80) { // (counted in letters there, which only differs for names that long)
        const std::size_t dot = out.rfind('.');
        out = out.substr(0, 60) + (dot == std::string::npos ? "" : out.substr(dot));
    }
    return out;
}

std::string carName(std::string_view engineName)
{
    const auto isUpper = [](char c) { return c >= 'A' && c <= 'Z'; };
    const auto isLower = [](char c) { return c >= 'a' && c <= 'z'; };
    const auto isDigit = [](char c) { return c >= '0' && c <= '9'; };
    std::vector<std::string> parts;
    for (const auto range : std::views::split(engineName, '_')) {
        const std::string_view part(range.begin(), range.end());
        if (part.empty())
            continue;
        std::string words;
        for (std::size_t i = 0; i < part.size(); ++i) {
            const char c = part[i], before = i > 0 ? part[i - 1] : ' ', next = i + 1 < part.size() ? part[i + 1] : ' ';
            const bool begins = (isUpper(c) && isLower(before))                     // Astra|Extreme
                                || (isUpper(c) && isUpper(before) && isLower(next)) // Z|Tune
                                || (isDigit(c) && isLower(before))                  // Venom|1000
                                || (isUpper(c) && isDigit(before) && next != ' ');  // R8|V10, but 350Z
            if (begins)
                words += ' ';
            words += i == 0 && isLower(c) ? static_cast<char>(c - 'a' + 'A') : c;
        }
        constexpr std::string_view kNumerals[] = {"i", "ii", "iii", "iv", "v", "vi", "vii", "viii", "ix", "x"};
        if (std::ranges::contains(kNumerals, part))
            for (char& c : words)
                c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        parts.push_back(std::move(words));
    }
    if (parts.size() > 1 && toLower(parts.back()) == "stock") // the ordinary one of its kind
        parts.pop_back();
    std::string out;
    for (const std::string& part : parts)
        out += (out.empty() ? "" : " ") + part;
    return out;
}

std::optional<std::uint32_t> colorFrom(std::string_view text) noexcept
{
    if (text.size() != 7 || text[0] != '#')
        return std::nullopt;
    std::uint32_t color = 0;
    const char* const end = text.data() + text.size();
    const auto read = std::from_chars(text.data() + 1, end, color, 16);
    return read.ec == std::errc{} && read.ptr == end ? std::optional(color) : std::nullopt;
}

// ---- As archives, pictures, structure ------------------------------------------------------------------

bool MapBuilderFormat::probe(ByteSpan header, const std::filesystem::path& path) const
{
    return isMapBuilderFile(extensionOf(path), header);
}

Result<std::unique_ptr<Archive>> MapBuilderFormat::open(const std::filesystem::path& path) const
{
    auto source = fileSource(path);
    if (!source)
        return std::unexpected(source.error());
    auto file = MapBuilderFile::open(std::move(*source), extensionOf(path));
    if (!file)
        return std::unexpected(file.error());
    return std::make_unique<MapBuilderArchive>(path, std::move(*file));
}

bool MapBuilderPictures::canRead(std::string_view extension, ByteSpan data) const
{
    return extension != infoOf(Kind::Music).extension && isMapBuilderFile(extension, data);
}

namespace {

/// The decoders below aren't told which kind of file it is; its description says so.
Result<MapBuilderFile> openAny(ByteSpan data)
{
    auto zip = ZipFile::open(memorySource(ByteBuffer(data.begin(), data.end())));
    if (!zip)
        return std::unexpected(zip.error());
    for (const KindInfo& kind : kKinds)
        if (zip->find(kind.content))
            return MapBuilderFile::open(data, kind.extension);
    return fail(ErrorCode::InvalidFormat, "nothing in this file says what it is");
}

} // namespace

Result<std::vector<DictionaryTexture>> MapBuilderPictures::list(ByteSpan data) const
{
    const auto file = openAny(data);
    if (!file)
        return std::unexpected(file.error());
    std::vector<DictionaryTexture> out;
    for (Picture& p : picturesIn(*file))
        out.push_back({std::move(p.name), image::PixelFormat::A8B8G8R8, p.size.width, p.size.height, 1});
    return out;
}

Result<image::Surfaces> MapBuilderPictures::surfaces(ByteSpan data, std::size_t index) const
{
    const auto file = openAny(data);
    if (!file)
        return std::unexpected(file.error());
    const auto pictures = picturesIn(*file);
    if (index >= pictures.size())
        return fail(ErrorCode::NotFound, "there is no picture #{} in this file ({} pictures)", index + 1, pictures.size());
    return image::pictureSurfaces(pictures[index].file);
}

std::vector<Result<image::Surfaces>> MapBuilderPictures::allSurfaces(ByteSpan data) const
{
    std::vector<Result<image::Surfaces>> out;
    if (const auto file = openAny(data))
        for (const Picture& picture : picturesIn(*file))
            out.push_back(image::pictureSurfaces(picture.file));
    return out;
}

Result<ByteBuffer> MapBuilderPictures::replace(ByteSpan, std::size_t, const image::Surfaces&) const
{
    return fail(ErrorCode::Unsupported, "go into the file and replace the picture itself, or that of the model it belongs to");
}

bool MapBuilderStructure::canParse(std::string_view extension, ByteSpan data) const
{
    return isMapBuilderFile(extension, data);
}

Result<StructureNode> MapBuilderStructure::parse(ByteSpan data) const
{
    const auto file = openAny(data);
    if (!file)
        return std::unexpected(file.error());
    StructureNode root{.label = std::string(file->kindName()), .detail = file->name(), .children = {}};
    root.size = data.size();
    for (const ZipFile::Entry& entry : file->zip.entries()) {
        StructureNode node{.label = entry.path,
                           .detail = std::format("{}, {}", formatSize(entry.size), ZipFile::methodName(entry)),
                           .children = {}};
        node.offset = file->zip.dataOffset(entry).value_or(entry.headerOffset);
        node.size = entry.packedSize;
        if (toLower(entry.path) == infoOf(file->kind).content)
            node.children = nodeOf({}, file->content).children;
        else if (toLower(entry.path) == "info.json")
            node.children = nodeOf({}, file->info).children;
        root.children.push_back(std::move(node));
    }
    return root;
}

} // namespace viewer::games::blur
