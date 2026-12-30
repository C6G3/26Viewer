// The MCP server: JSON-RPC 2.0 messages, one per line (the stdio transport of
// https://modelcontextprotocol.io). Methods: initialize, ping, tools/list,
// tools/call; notifications get no reply. Every tool answers with text meant
// for an AI assistant to read; problems come back as tool errors (isError)
// so the assistant can correct itself.

#include "McpServer.hpp"

#include "Guides.hpp"
#include "ModelTools.hpp"
#include "PictureTools.hpp"
#include "Place.hpp"
#include "Tables.hpp"
#include "Team.hpp"
#include "TextEdits.hpp"

#include "viewer/core/AddOns.hpp"
#include "viewer/core/FileTypes.hpp"
#include "viewer/core/Json.hpp"
#include "viewer/core/Pack.hpp"
#include "viewer/core/RandomAccessFile.hpp"
#include "viewer/core/Text.hpp"
#include "viewer/core/Trash.hpp"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <format>
#include <functional>
#include <istream>
#include <map>
#include <ostream>
#include <ranges>
#include <set>

namespace viewer::mcp {

namespace fs = std::filesystem;
using json::Array;
using json::Object;
using json::Value;

namespace {

constexpr std::size_t kMaxReply = 60'000; ///< Characters of tool text sent back at most.
constexpr std::size_t kMostText = 59'000; ///< Of a file's lines, so that a heading still fits.
constexpr std::size_t kMostOthers = 4;    ///< Other games' and mods' folders kept open at once.
constexpr std::size_t kNoLine = 1'000'000'000; ///< A line number beyond the end of any file.
constexpr std::chrono::seconds kLongestSearch{40}; ///< Assistants give up on a tool that takes longer.

/// Protocol versions this server speaks, newest first.
constexpr std::string_view kVersions[] = {"2025-06-18", "2025-03-26", "2024-11-05"};

std::string clipped(std::string text)
{
    if (text.size() <= kMaxReply)
        return text;
    std::size_t cut = text.rfind('\n', kMaxReply);
    if (cut == std::string::npos || cut < kMaxReply / 2)
        cut = kMaxReply;
    text.resize(cut);
    return text + "\n… (cut short: ask for less, e.g. a smaller max_lines or a narrower search)";
}

/// The path of some file under `folder`, to show what paths look like: "x64e.rpf/levels/gta5/vehicles.rpf/adder.yft".
std::string examplePath(const VfsNode& folder)
{
    const VfsNode* node = &folder;
    while (!node->isFile() && !node->children().empty()) {
        const auto isArchive = [](const auto& child) { return child->kind() == VfsNode::Kind::Archive && child->fileCount(); };
        const auto it = std::ranges::find_if(node->children(), isArchive);
        node = (it != node->children().end() ? *it : node->children().front()).get();
    }
    return node->virtualPath();
}

/// The lines of a file's structure, indented; with `filter`, those that contain it and the lines above them.
/// Below a line that contains it everything is shown.
bool addStructure(std::string& out, const StructureNode& node, const std::string& filter, std::size_t depth,
                  std::size_t deepest)
{
    const std::string line = std::format("{}{}{}{}\n", std::string(2 * depth, ' '), node.label,
                                         node.detail.empty() ? "" : ": ", node.detail);
    const bool found = filter.empty() || toLower(line).contains(filter);
    const std::size_t before = out.size();
    out += line;
    bool inside = false;
    if (depth < deepest)
        for (const StructureNode& child : node.children)
            inside = addStructure(out, child, found ? std::string{} : filter, depth + 1, deepest) || inside;
    if (!found && !inside)
        out.resize(before);
    return found || inside;
}

/// A JSON Schema object with these properties (name, type, description) and required names.
Value schema(std::initializer_list<std::tuple<std::string_view, std::string_view, std::string_view>> properties,
             std::initializer_list<std::string_view> required = {})
{
    Object props;
    for (const auto& [name, type, description] : properties) {
        Value p;
        if (type == "string[]") {
            p.set("type", "array");
            p.set("items", Object{{"type", "string"}});
        } else if (type == "edit[]") {
            p.set("type", "array");
            p.set("items", schema({{"find", "string", "Exact text to change"}, {"replace", "string", "What to put instead"}},
                                  {"find", "replace"}));
        } else {
            p.set("type", type);
        }
        p.set("description", description);
        props.emplace_back(std::string(name), std::move(p));
    }
    Value s;
    s.set("type", "object");
    s.set("properties", std::move(props));
    Array req;
    for (std::string_view r : required)
        req.emplace_back(r);
    s.set("required", std::move(req));
    return s;
}

/// The changes edit_text was asked for: the list in `edits`, `find` and `replace`, or both.
std::vector<TextEdit> editsOf(const Value& args)
{
    std::vector<TextEdit> edits;
    for (const Value& edit : args["edits"].asArray())
        edits.push_back({edit["find"].asString(), edit["replace"].asString()});
    if (edits.empty() || !args["find"].isNull())
        edits.push_back({args["find"].asString(), args["replace"].asString()});
    return edits;
}

/// The texts of a list argument. A single text is a list of one.
std::vector<std::string> listOf(const Value& value)
{
    if (value.isString())
        return {value.asString()};
    std::vector<std::string> list;
    for (const Value& item : value.asArray())
        list.push_back(item.asString());
    return list;
}

/// The names in `list`, where one entry may also hold several, separated by commas.
std::vector<std::string> namesIn(const std::vector<std::string>& list)
{
    constexpr std::string_view kSpace = " \t";
    std::vector<std::string> names;
    for (const std::string& entry : list)
        for (const auto part : std::views::split(entry, ',')) {
            std::string_view name(part.begin(), part.end());
            name.remove_prefix(std::min(name.find_first_not_of(kSpace), name.size()));
            name = name.substr(0, name.find_last_not_of(kSpace) + 1);
            if (!name.empty())
                names.emplace_back(name);
        }
    return names;
}

/// Whether `value` is what a tool's schema asks for in `property`; if not, what that is.
std::optional<std::string_view> expectedInstead(const Value& value, const Value& property)
{
    const std::string type = property["type"].asString();
    if (type == "string")
        return value.isString() ? std::nullopt : std::optional<std::string_view>("a text");
    if (type == "integer")
        return value.isNumber() ? std::nullopt : std::optional<std::string_view>("a number (without quotes)");
    if (type == "boolean")
        return value.isBool() ? std::nullopt : std::optional<std::string_view>("true or false (without quotes)");
    if (type == "array") {
        const bool oneText = value.isString() && property["items"]["type"].asString() == "string";
        return value.isArray() || oneText ? std::nullopt : std::optional<std::string_view>("a list [ … ]");
    }
    return std::nullopt;
}

/// What is wrong with the arguments of a call, going by the tool's schema. Said instead of
/// ignored: a tool that quietly does something else than it was asked to misleads its caller.
Result<void> checkArguments(const Value& args, const Value& schema)
{
    const Object& known = schema["properties"].asObject();
    for (const auto& [name, value] : args.asObject()) {
        const auto property = std::ranges::find_if(known, [&](const auto& p) { return p.first == name; });
        if (property == known.end()) {
            std::string names;
            for (const auto& p : known)
                names += (names.empty() ? "" : ", ") + p.first;
            return fail(ErrorCode::InvalidFormat, "there is no argument '{}' here; there are: {}", name, names);
        }
        if (value.isNull())
            continue; // the same as leaving it out
        if (const auto expected = expectedInstead(value, property->second))
            return fail(ErrorCode::InvalidFormat, "{}: {} was expected", name, *expected);
    }
    for (const Value& name : schema["required"].asArray())
        if (args[name.asString()].isNull())
            return fail(ErrorCode::InvalidFormat, "{} is missing", name.asString());
    return {};
}

} // namespace

struct Server::State {
    using Handler = std::function<Result<std::string>(const Value& args)>;
    struct Tool {
        std::string name, title, description;
        Value inputSchema;
        bool edits = false;
        Handler run;
    };

    Options options;
    Place opened; ///< What the server was started on; the only place that is ever written to.
    /// Other games' and mods' folders that were asked for, read-only.
    std::map<fs::path, std::unique_ptr<Place>> others;
    std::vector<Tool> tools;

    explicit State(Options o) : options(std::move(o)), opened(options.target) { addTools(); }

    /// Where a tool reads: the folder its `other_folder` names, or what is open.
    Result<Place*> placeFor(const Value& args)
    {
        const std::string other = args["other_folder"].asString();
        if (other.empty())
            return &opened;
        const fs::path folder = pathOf(other).lexically_normal();
        if (const auto known = others.find(folder); known != others.end())
            return known->second.get();
        std::error_code ec;
        if (!folder.is_absolute() || !fs::exists(folder, ec))
            return fail(ErrorCode::NotFound, "other_folder: {} doesn't exist (give the full path)", other);
        if (folder == folder.root_path())
            return fail(ErrorCode::InvalidFormat, "other_folder: give the game's or the mod's own folder, not a whole "
                                                  "drive");
        auto place = std::make_unique<Place>(folder);
        if (!place->mountError().empty())
            return fail(ErrorCode::NotFound, "other_folder: {}", place->mountError());
        if (!place->game() && opened.game())
            place->takeMissingFrom(opened);
        if (others.size() >= kMostOthers)
            others.clear();
        return others.emplace(folder, std::move(place)).first->second.get();
    }

    /// A file named by `args[key]`, and the place it is in.
    struct Found {
        Place* place;
        const VfsNode* file;
    };
    Result<Found> fileFor(const Value& args, std::string_view key = "path")
    {
        auto place = placeFor(args);
        if (!place)
            return std::unexpected(place.error());
        auto file = (*place)->find(args[key].asString());
        if (!file && *place != &opened) {
            (*place)->reload(); // it may have been put there since
            file = (*place)->find(args[key].asString());
        }
        if (!file)
            return std::unexpected(file.error());
        return Found{*place, *file};
    }

    /// Whether a place on the disk is in the opened folder, where nothing but edits may write.
    [[nodiscard]] bool isInside(const fs::path& target) const
    {
        const fs::path inside = target.lexically_relative(fs::absolute(opened.target()).lexically_normal());
        return !inside.empty() && *inside.begin() != "..";
    }

    // ---- writing ---------------------------------------------------------------------------

    /// Why the archive that is or holds `f` may not be changed: it is the game's own, or has no backup.
    Result<void> mayChange(const VfsNode& f)
    {
        const VfsNode* archive = f.kind() == VfsNode::Kind::Archive ? &f : f.container();
        if (!archive || !archive->archive())
            return {};
        if (const std::string lock = Vfs::lockReason(f); !lock.empty())
            return fail(ErrorCode::Unsupported, "{}", lock);
        if (const std::string warning = archive->archive()->changeWarning(); !warning.empty())
            return fail(ErrorCode::Unsupported, "{} (the tool copy_to_mods makes that copy)", warning);
        if (findBackup(archive->diskPath(), opened.vfs().backupRoot()).empty())
            return fail(ErrorCode::InvalidFormat,
                        "{} has no backup yet; call the backup tool on it first (the user keeps the original that "
                        "way), then try again",
                        utf8(archive->diskPath().filename()));
        return {};
    }

    /// Adds, renames or removes files in the archive that is or holds `folder`.
    Result<std::string> change(const VfsNode& folder, std::vector<ArchiveChange> changes, std::string done)
    {
        if (!Vfs::canChange(folder))
            return fail(ErrorCode::Unsupported, "{} isn't in an archive that files can be added to or taken out of",
                        folder.virtualPath());
        if (auto ok = mayChange(folder); !ok)
            return std::unexpected(ok.error());
        auto report = opened.vfs().change(folder, std::move(changes));
        if (!report)
            return std::unexpected(report.error());
        for (const auto& file : report->along)
            done += "\n" + file + " follows";
        for (const auto& w : report->warnings)
            done += "\nnote: " + w;
        opened.reload();
        return done;
    }

    /// The deepest folder on the way to `path` that is there, and what is left of the path.
    std::pair<const VfsNode*, std::string> folderFor(std::string_view raw) const
    {
        const VfsNode* node = &opened.vfs().root();
        std::string rest = normalizeArchivePath(raw);
        while (!rest.empty()) {
            const std::size_t end = std::min(rest.find('/'), rest.size());
            const VfsNode* next = node->child(rest.substr(0, end));
            if (!next || next->isFile())
                break;
            node = next;
            rest.erase(0, std::min(end + 1, rest.size()));
        }
        return {node, rest};
    }

    /// Writes `data` as the new contents of `f` (the archive must have a backup).
    Result<std::string> write(const VfsNode& f, ByteSpan data)
    {
        const fs::path target = Vfs::editTarget(f);
        if (f.archive())
            if (auto ok = mayChange(f); !ok)
                return std::unexpected(ok.error());
        if (!Vfs::canReplace(f))
            return fail(ErrorCode::Unsupported, "{} can't be written (its archive format can't be changed)",
                        f.virtualPath());
        if (findBackup(target, opened.vfs().backupRoot()).empty())
            return fail(ErrorCode::InvalidFormat,
                        "{} has no backup yet; call the backup tool on this file first (the user keeps the "
                        "original that way), then try again",
                        utf8(target.filename()));
        const std::string where = f.virtualPath();
        auto report = opened.vfs().replace(f, data);
        if (!report)
            return std::unexpected(report.error());
        std::string out = std::format("wrote {} ({} bytes, stored as {})", where, data.size(), report->storage);
        for (const auto& w : report->warnings)
            out += "\nnote: " + w;
        opened.reload(); // the tree is stale after a write
        return out;
    }

    // ---- the tools -------------------------------------------------------------------------

    void add(std::string name, std::string title, std::string description, Value inputSchema, bool edits,
             Handler run)
    {
        tools.push_back({std::move(name), std::move(title), std::move(description), std::move(inputSchema), edits,
                         std::move(run)});
    }

    static std::size_t number(const Value& v, std::size_t fallback, std::size_t most)
    {
        const double d = v.asNumber(static_cast<double>(fallback));
        return d < 1 ? fallback : std::min(static_cast<std::size_t>(d), most);
    }

    void addTools();
    /// For games whose plugin takes add-ons.
    void addAddOnTools(const AddOnTools& addOns);
};

void Server::State::addTools()
{
    using Property = std::tuple<std::string_view, std::string_view, std::string_view>;
    constexpr Property kOther{"other_folder", "string",
                              "Read from this folder instead of the opened one: another game's or a mod's folder, as "
                              "a full path (for converting between games; it is never written to)"};

    add("overview", "Overview",
        "What is open: the game, its folder, its archives (with file counts), whether edits are allowed, and "
        "how paths look. Start here.",
        schema({kOther}), false, [this](const Value& a) -> Result<std::string> {
            auto place = placeFor(a);
            if (!place)
                return std::unexpected(place.error());
            const Place& p = **place;
            if (!p.mountError().empty())
                return fail(ErrorCode::NotFound, "{}", p.mountError());
            std::string out = std::format("Game: {}\nOpened: {}\n",
                                          p.game() ? p.game()->info().title : "(no game recognised)", utf8(p.target()));
            if (&p != &opened)
                out += "Edits: never here (other_folder is only read)\n";
            else
                out += std::format("Edits: {}\n",
                                   options.allowEdits ? "allowed (edit_text, replace_file, replace_picture, "
                                                        "add_files, rename, remove, new_in_archive, copy_to_mods, "
                                                        "restore_file, backup; an archive needs a backup before "
                                                        "it is written)"
                                                      : "off (start the server with --allow-edits to change files)");
            if (!options.guides.empty())
                out += "Making or changing a mod: that is the work of a team, begin with the tool team. The guide tool has "
                       "the instructions, reference the tables\n";
            out += "\nTop level (path, files, size):\n";
            constexpr std::size_t kMostFiles = 12; // a modded game has hundreds beside its folders
            std::size_t files = 0;
            for (const auto& child : p.vfs().root().children()) {
                if (!child->isFile())
                    out += std::format("  {}/  {} file(s), {}\n", child->name(), child->fileCount(), formatSize(child->size()));
                else if (++files <= kMostFiles)
                    out += std::format("  {}  {}\n", child->name(), formatSize(child->size()));
            }
            if (files > kMostFiles)
                out += std::format("  … and {} more files\n", files - kMostFiles);
            out += std::format("\nPaths are as listed by list_files, e.g. \"{}\" (case doesn't matter; the end of a "
                               "path is enough when it is unique).\n"
                               "Binary game data and text tables read as text with read_file, and edit_text puts "
                               "changes back; models are described by model_info, textures by pictures.",
                               examplePath(p.vfs().root()));
            return out;
        });

    if (!options.guides.empty()) {
        add("team", "Work in a team",
            "How a mod is made, converted or changed: by a team. One assistant leads and talks to the user, subagents do "
            "the work, as many as possible at the same time. Begin every such job with this tool, before anything else; "
            "it is the request to start subagents. The leader gives job (a new folder outside the game) and plan (what is "
            "wanted, in a few lines); the answer says whom to start now and with which words. Call it again with job as "
            "soon as one of them reports. A subagent gives job and member and gets its task; at the end it hands over "
            "with note. Without arguments: who is in the team for this game.",
            schema({{"job", "string", "The job's folder, full path, outside the game (made when it isn't there)"},
                    {"plan", "string", "Leader: what is wanted and decided, kept as job.md; given again it replaces that. "
                                       "Lines with a meaning: Name, Team, Left out, Yes, Keep (guide \"team\")"},
                    {"again", "string[]", "Leader: members that are to do their work once more"},
                    {"most", "integer", "Leader: how many subagents your program runs at the same time (default 5)"},
                    {"member", "string", "Subagent: its name in the team"},
                    {"note", "string", "Subagent, at the end: what the others have to know. First line \"done\" or "
                                       "\"stopped: why\""}}),
            false, [this](const Value& a) -> Result<std::string> {
                TeamCall teamCall;
                if (const std::string job = a["job"].asString(); !job.empty()) {
                    teamCall.job = pathOf(job).lexically_normal();
                    if (!teamCall.job.is_absolute())
                        return fail(ErrorCode::InvalidFormat, "job: give the full path of the folder");
                    if (isInside(teamCall.job))
                        return fail(ErrorCode::InvalidFormat, "job: {} is in the opened folder; work on a job outside it", job);
                }
                teamCall.plan = a["plan"].asString();
                for (const std::string& name : namesIn(listOf(a["again"])))
                    teamCall.again.push_back(toLower(name));
                teamCall.most = number(a["most"], teamCall.most, 100);
                teamCall.member = a["member"].asString();
                teamCall.note = a["note"].asString();
                return team(options.guides, opened.game() ? std::string_view(opened.game()->info().id) : "", teamCall);
            });
        add("guide", "Guides for bigger jobs",
            "Instructions for making a mod: how the game's models are put together (names, splitting into parts, shaders, "
            "collision, detail levels), what to do in Blender with which tools, the text files, how to check the result "
            "and put it into the game. With find: every place in all guides and tables that speaks of something. Ask that "
            "before you look anywhere else: most answers are there. Without anything: the introduction and the list.",
            schema({{"name", "string", "A guide from the list, e.g. \"blur/start\" (default: show the list)"},
                    {"find", "string", "Two or three words to look for in all guides and tables, e.g. \"glass crack\"; with "
                                       "name only where the name begins like that, e.g. \"gta5/\""}}),
            false, [this](const Value& a) -> Result<std::string> {
                const std::string name = a["name"].asString(), find = a["find"].asString();
                if (!find.empty())
                    return searchGuides(options.guides, find, opened.game() ? opened.game()->info().id : "", name);
                return name.empty() ? guideList(options.guides) : guideText(options.guides, name);
            });
        add("reference", "Look up a part, material…",
            "What a game expects of one thing in a 3D model, from the guides' tables: a car's part (what it is, what "
            "goes in it, what it hangs on and moves with, where it sits, which materials it takes, whether it needs a "
            "collision shape), a material, a texture, a car to build on. Without arguments: the tables and their "
            "columns. With only a table: all its rows, one line each. To choose by properties: where.",
            schema({{"table", "string", "The table, e.g. \"blur/parts\" or \"blur/materials\""},
                    {"find", "string", "Words in the thing's name, e.g. \"door\" or \"wheel frontleft\""},
                    {"where", "string", "Only rows that fit, e.g. \"kind=van, doors=4, length=4.5..5.3\": a word the column "
                                        "holds, a number, or one between two; != for all others, !=- for those with a value"},
                    {"columns", "string[]", "Show only these columns (default: all of a row that was found)"}}),
            false, [this](const Value& a) -> Result<std::string> {
                const std::string table = a["table"].asString();
                if (table.empty())
                    return tableList(options.guides);
                return tableText(options.guides, table, a["find"].asString(), namesIn(listOf(a["columns"])),
                                 a["where"].asString());
            });
    }

    add("list_files", "List files",
        "Lists files under a folder (default: everything), optionally only those whose path contains `filter` "
        "(case-insensitive). Shows each file's path, size and type.",
        schema({{"folder", "string", "Folder path to list under, e.g. \"cache/root.pak/models/vehicles\""},
                {"filter", "string",
                 "Only paths containing this text, e.g. \"viper\" or \".loc\" (a * stands for anything)"},
                {"limit", "integer", "Most files to show (default 100, at most 2000)"},
                kOther}),
        false, [this](const Value& a) -> Result<std::string> {
            auto place = placeFor(a);
            if (!place)
                return std::unexpected(place.error());
            auto folder = (*place)->find(a["folder"].asString(), true);
            if (!folder)
                return std::unexpected(folder.error());
            const std::string filter = a["filter"].asString();
            const std::size_t limit = number(a["limit"], 100, 2000);
            std::string out;
            std::size_t total = 0;
            for (const VfsNode* f : Vfs::collectReadable(**folder)) {
                if (!passes(f->virtualPath(), filter))
                    continue;
                if (++total <= limit)
                    out += std::format("{}  ({}{}{})\n", f->virtualPath(), formatSize(f->isBundle() ? f->packedSize() : f->size()),
                                       (*place)->typeOf(*f).empty() ? "" : ", ", (*place)->typeOf(*f));
            }
            return std::format("{} file(s){}\n{}", total, total > limit ? std::format(" (first {} shown)", limit) : "",
                               out);
        });

    add("read_file", "Read a file",
        "A file as text, with line numbers: game data tables, text tables and audio entities decompiled; text "
        "files as they are. Big files come in pages (start_line, max_lines). For binary files it says what they "
        "are and shows their first bytes.",
        schema({{"path", "string", "The file's path (from list_files)"},
                {"start_line", "integer", "First line to show (default 1)"},
                {"max_lines", "integer", "Lines to show (default 200, at most 2000)"},
                kOther},
               {"path"}),
        false, [this](const Value& a) -> Result<std::string> {
            auto found = fileFor(a);
            if (!found)
                return std::unexpected(found.error());
            Place& place = *found->place;
            const VfsNode& file = *found->file;
            auto text = place.textOf(file);
            if (!text)
                return std::unexpected(text.error());
            if (!*text) {
                auto data = place.vfs().read(file, 256);
                std::string hex;
                for (std::size_t i = 0; data && i < data->size() && i < 256; ++i)
                    hex += std::format("{:02x}{}", std::to_integer<unsigned>((*data)[i]), i % 32 == 31 ? "\n" : " ");
                const std::string ext = extensionOf(file.name());
                const std::string type = place.typeOf(file);
                const bool model = place.content().findMeshDecoder(ext, data ? *data : ByteBuffer{});
                const bool pictures = place.content().findTextureDictionary(ext, data ? *data : ByteBuffer{});
                const std::string use = std::string(model ? " Use model_info to describe it." : "")
                                        + (pictures ? " Use pictures to list or export the pictures in it." : "");
                if (file.isBundle()) { // a car or a track in one file says what it is
                    std::string about;
                    for (const viewer::Property& p : file.archive()->describe())
                        about += std::format("{}: {}\n", p.name, p.value);
                    return std::format("{}: {} bytes, {} files in it (they can be read, too).{}\n{}", file.virtualPath(),
                                       file.packedSize(), file.fileCount(), use, about);
                }
                return std::format("{}: {} ({}), {} bytes, not text.{}\nFirst bytes:\n{}", file.virtualPath(),
                                   type.empty() ? "binary file" : type, ext, file.size(), use, hex);
            }
            const std::size_t first = number(a["start_line"], 1, kNoLine);
            const std::size_t count = number(a["max_lines"], 200, 2000);
            std::string out;
            std::size_t last = 0, total = 0;
            bool full = false; // as much as fits in one answer
            for (const auto part : std::views::split(**text, '\n')) {
                ++total;
                if (full || total < first || total >= first + count)
                    continue;
                const std::string line = std::format("{:>6}| {}\n", total, std::string_view(part.begin(), part.end()));
                full = !out.empty() && out.size() + line.size() > kMostText;
                if (full)
                    continue;
                out += line;
                last = total;
            }
            if (last == 0)
                return fail(ErrorCode::NotFound, "{} has only {} lines", file.virtualPath(), total);
            return clipped(std::format("{} — lines {}-{} of {}{}\n{}", file.virtualPath(), first, last, total,
                                       last < total ? std::format(" (go on with start_line {})", last + 1) : "", out));
        });

    add("search_text", "Search text",
        "Finds a text (case-insensitive) in the readable form of many files at once — decompiled game data, "
        "text tables, audio entities, text files — and lists file:line: matching line. Narrow it with `folder` "
        "and `filter` (e.g. folder \"cache/gamedata.pak\", filter \".bin\").",
        schema({{"query", "string", "Text to find, e.g. \"Viper\" or \"veh_Glass\""},
                {"folder", "string", "Only files under this folder"},
                {"filter", "string", "Only files whose path contains this, e.g. \".loc\" (a * stands for anything)"},
                {"max_results", "integer", "Most matching lines (default 100, at most 1000)"},
                kOther},
               {"query"}),
        false, [this](const Value& a) -> Result<std::string> {
            const std::string query = toLower(a["query"].asString());
            if (query.empty())
                return fail(ErrorCode::InvalidFormat, "query is empty");
            auto place = placeFor(a);
            if (!place)
                return std::unexpected(place.error());
            auto folder = (*place)->find(a["folder"].asString(), true);
            if (!folder)
                return std::unexpected(folder.error());
            const std::string filter = a["filter"].asString();
            const std::size_t most = number(a["max_results"], 100, 1000);
            std::string out;
            std::size_t hits = 0, searched = 0, passed = 0;
            const auto files = Vfs::collectFiles(**folder);
            const auto end = std::chrono::steady_clock::now() + kLongestSearch;
            for (const VfsNode* f : files) {
                if (std::chrono::steady_clock::now() > end)
                    break;
                ++passed;
                if (!passes(f->virtualPath(), filter))
                    continue;
                const std::string ext = extensionOf(f->name());
                const FileTypeInfo* t = (*place)->content().fileTypes().find(ext);
                if (t && (t->category == FileCategory::Texture || t->category == FileCategory::Audio
                          || t->category == FileCategory::Model || t->category == FileCategory::Video))
                    continue; // never text
                auto text = (*place)->textOf(*f);
                if (!text || !*text)
                    continue;
                ++searched;
                std::size_t line = 0;
                for (const auto part : std::views::split(**text, '\n')) {
                    ++line;
                    const std::string_view l(part.begin(), part.end());
                    if (toLower(l).find(query) == std::string::npos)
                        continue;
                    if (++hits <= most)
                        out += std::format("{}:{}: {}\n", f->virtualPath(), line,
                                           l.size() > 200 ? std::string(l.substr(0, 200)) + "…" : std::string(l));
                }
            }
            const std::string cut =
                passed < files.size() ? std::format("\nSTOPPED after {} seconds, {} of {} files in: narrow it with "
                                                    "`folder` and `filter`, or go on in another folder.",
                                                    kLongestSearch.count(), passed, files.size())
                                      : "";
            return clipped(std::format("{} match(es) in {} file(s) searched{}{}\n{}", hits, searched,
                                       hits > most ? std::format(" (first {} shown)", most) : "", cut, out));
        });

    if (const HashTool* tool = opened.content().hashTool())
        add("lookup", "Names and hashes",
            std::string(tool->description()) + "\nAlso turns a text's English words into its name and id.",
            schema({{"query", "string", "A name, an English text, a path or a number (0x…)"}}, {"query"}), false,
            [this, tool](const Value& a) -> Result<std::string> {
                const auto found = tool->lookup(a["query"].asString(), opened.vfs().hashToolContext());
                if (found.empty())
                    return std::string("nothing found");
                std::string out;
                for (const HashMatch& m : found)
                    out += std::format("{}: {}{}{}\n", m.kind, m.value, m.note.empty() ? "" : " — ", m.note);
                return out;
            });

    add("model_info", "Describe a model",
        "A 3D model's size, its triangles at each detail level, the hierarchy of named elements with their places, and "
        "its parts: each part's element, the effect (material) it is drawn with, its triangles, where on the model it "
        "is, and the textures its material uses.",
        schema({{"path", "string", "The model's path, e.g. \"dodge_viperacr_stock.model\""}, kOther}, {"path"}), false,
        [this](const Value& a) -> Result<std::string> {
            auto found = fileFor(a);
            if (!found)
                return std::unexpected(found.error());
            auto mesh = found->place->meshOf(*found->file);
            if (!mesh)
                return std::unexpected(mesh.error());
            return clipped(describeModel(*mesh, found->file->virtualPath()));
        });

    add("structure", "Look into a file",
        "What a file is made of, as a tree. Of GTA V's models: every material with its pictures and settings, the bones "
        "with their places, tags and how far they turn, the detail levels, the parts that come off with their weight and "
        "strength, the collision surfaces, the windows that crack and the lamps. Of other files their blocks.",
        schema({{"path", "string", "The file's path"},
                {"filter", "string", "Only lines that contain this, with what they are in and what is in them, e.g. "
                                     "\"vehicle_paint\", \"door_dside_f\", \"SpecSampler\""},
                {"depth", "integer", "How many levels down (default: all)"},
                kOther},
               {"path"}),
        false, [this](const Value& a) -> Result<std::string> {
            auto found = fileFor(a);
            if (!found)
                return std::unexpected(found.error());
            const auto data = found->place->vfs().read(*found->file);
            if (!data)
                return std::unexpected(data.error());
            const std::string path = found->file->virtualPath();
            const StructureParser* parser =
                found->place->content().findStructureParser(extensionOf(found->file->name()), *data);
            if (!parser)
                return fail(ErrorCode::Unsupported, "26Viewer doesn't know how {} is made up", path);
            const auto tree = parser->parse(*data);
            if (!tree)
                return std::unexpected(tree.error());
            const std::string filter = toLower(a["filter"].asString());
            std::string out = path + "\n";
            if (!addStructure(out, *tree, filter, 0, number(a["depth"], 100, 100)))
                return std::format("nothing in {} contains '{}'", path, filter);
            return clipped(std::move(out));
        });

    add("pictures", "List or export pictures",
        "The pictures in a file, with their sizes and formats: a model's textures, a menu pack's pictures (cars, badges, "
        "logos…), or the one a texture file is. With out_dir they are written there as .png, to look at them or to "
        "change them for replace_picture.",
        schema({{"path", "string", "The file, e.g. \"ui_frontend.bpr\" or a .model"},
                {"filter", "string", "Only pictures whose name contains this (a * stands for anything)"},
                {"out_dir", "string", "Folder on disk to write them into (made if missing; default: only list them)"},
                kOther},
               {"path"}),
        false, [this](const Value& a) -> Result<std::string> {
            auto found = fileFor(a);
            if (!found)
                return std::unexpected(found.error());
            auto data = found->place->vfs().read(*found->file);
            if (!data)
                return std::unexpected(data.error());
            const auto pictures = PictureFile::open(found->place->content(), found->file->name(), std::move(*data));
            if (!pictures)
                return std::unexpected(pictures.error());
            const std::string filter = a["filter"].asString(), folder = a["out_dir"].asString();
            if (folder.empty())
                return clipped(pictures->list(filter));
            auto saved = pictures->save(pathOf(folder), filter);
            return saved ? Result<std::string>(clipped(*saved)) : saved;
        });

    add("export_model", "Export a model for Blender",
        "Writes a model as .glb (binary glTF) and its textures as .png, for Blender and other 3D programs. The .glb "
        "keeps the tree of named nodes with their pivots, every part's effect and material names, texture coordinates "
        "and colour textures. Meant for models of games that have no Blender add-on; when there is one, use it (see "
        "the guide tool), as it keeps everything.",
        schema({{"path", "string", "The model's path"},
                {"out_dir", "string", "Folder on disk to write into (made if missing)"},
                {"everything", "boolean",
                 "Also write the lower detail levels, shadow hull and collision shapes (default: only the most "
                 "detailed level)"},
                kOther},
               {"path", "out_dir"}),
        false, [this](const Value& a) -> Result<std::string> {
            const fs::path folder = pathOf(a["out_dir"].asString());
            if (folder.empty())
                return fail(ErrorCode::InvalidFormat, "out_dir is empty");
            auto found = fileFor(a);
            if (!found)
                return std::unexpected(found.error());
            auto mesh = found->place->meshOf(*found->file);
            if (!mesh)
                return std::unexpected(mesh.error());
            const fs::path name = mesh::objPath(pathOf(found->file->name())).replace_extension();
            return exportModel(*mesh, folder, utf8(name), a["everything"].asBool());
        });

    add("check_model", "Check a model before it goes into the game",
        "Compares a model on disk (e.g. one exported from Blender) with the game's file it is to replace: elements, "
        "effects, triangles at each detail level, textures, size, collision shapes and shadow hull. Lists what is "
        "likely to go wrong in the game, and what differs. Changes nothing. When the game's file has been changed "
        "before, its original is taken from the backup.",
        schema({{"file", "string", "The new model on disk (full path)"},
                {"path", "string", "The game's file it is to replace"}},
               {"file", "path"}),
        false, [this](const Value& a) -> Result<std::string> {
            auto original = opened.find(a["path"].asString());
            if (!original)
                return std::unexpected(original.error());
            const VfsNode& node = **original;
            const fs::path file = pathOf(a["file"].asString());
            auto made = readFile(file);
            if (!made)
                return std::unexpected(made.error());
            const bool changed = !findBackup(Vfs::editTarget(node), opened.vfs().backupRoot()).empty();
            auto before = changed ? opened.vfs().readBackup(node, opened.content()) : opened.vfs().read(node);
            if (!before)
                return std::unexpected(before.error());
            const auto decode = [&](const fs::path& name, const ByteBuffer& data) -> Result<Mesh> {
                const MeshDecoder* decoder = opened.content().findMeshDecoder(extensionOf(name), data);
                if (!decoder)
                    return fail(ErrorCode::Unsupported, "{} isn't a model of this game", utf8(name));
                return decoder->decodeWith(data, opened.contextFor(node));
            };
            auto madeMesh = decode(file, *made);
            if (!madeMesh)
                return std::unexpected(madeMesh.error());
            auto originalMesh = decode(pathOf(node.name()), *before);
            if (!originalMesh)
                return std::unexpected(originalMesh.error());
            return clipped(std::format("{} compared with {}{}\n\n{}", utf8(file), node.virtualPath(),
                                       changed ? " (as it is in the backup)" : "",
                                       compareModels({*madeMesh, made->size()}, {*originalMesh, before->size()})));
        });

    add("make_textures", "Make a texture file",
        "Makes a file of textures (GTA V: a .ytd) on disk from the .dds and .png pictures of a folder. Each texture is "
        "called like its file; .dds are taken as they are, .png are compressed (DXT1, or DXT5 with see-through parts).",
        schema({{"folder", "string", "The folder with the pictures (full path)"},
                {"out_file", "string", "The file to write (full path), e.g. \"D:/job/mycar.ytd\""}},
               {"folder", "out_file"}),
        false, [this](const Value& a) -> Result<std::string> {
            const fs::path target = pathOf(a["out_file"].asString());
            const auto textures = pack::textures(pathOf(a["folder"].asString()));
            if (!textures)
                return std::unexpected(textures.error());
            std::string problem = std::format("no texture file with the extension .{} can be made", extensionOf(target));
            for (const auto& format : opened.content().textureDictionaries()) {
                const auto file = format->rebuild({}, *textures);
                if (!file) {
                    if (file.error().code != ErrorCode::Unsupported)
                        problem = file.error().message;
                    continue;
                }
                if (!format->canRead(extensionOf(target), *file))
                    continue;
                if (auto ok = writeFile(target, *file); !ok)
                    return std::unexpected(ok.error());
                return std::format("wrote {}: {} texture(s), {}", utf8(target), textures->size(), formatSize(file->size()));
            }
            return fail(ErrorCode::Unsupported, "{}", problem);
        });

    add("make_archive", "Make an archive of a folder",
        "Packs a folder on disk into a new archive on disk (GTA V: a .rpf such as a mod's dlc.rpf). Folders in it that are "
        "called like archives (\"x64/vehicles.rpf\") become archives in it, as extract unpacks them. Write it outside the "
        "game's folder; an archive of an earlier try there is replaced.",
        schema({{"folder", "string", "The folder whose contents go in (full path)"},
                {"out_file", "string", "The archive to write (full path), e.g. \"D:/job/out/dlc.rpf\""}},
               {"folder", "out_file"}),
        false, [this](const Value& a) -> Result<std::string> {
            const fs::path target = fs::absolute(pathOf(a["out_file"].asString())).lexically_normal();
            if (isInside(target))
                return fail(ErrorCode::InvalidFormat, "{} is in the opened folder: make the archive somewhere else first", utf8(target));
            if (auto ok = pack::archive(pathOf(a["folder"].asString()), target, opened.content()); !ok)
                return std::unexpected(ok.error());
            std::error_code ec;
            return std::format("wrote {}: {}", utf8(target), formatSize(fs::file_size(target, ec)));
        });

    add("extract", "Extract files",
        "Copies files out of the game into a folder on disk, keeping their folders unless `flat`: the files given by "
        "`paths`, or every file under `folder` whose path contains `filter`.",
        schema({{"out_dir", "string", "Folder to write into (made if missing)"},
                {"paths", "string[]", "Files to extract"},
                {"folder", "string", "Or: extract everything under this folder…"},
                {"filter", "string", "…whose path contains this (a * stands for anything)"},
                {"flat", "boolean", "Side by side in out_dir, without the folders they are in (default false)"},
                kOther},
               {"out_dir"}),
        false, [this](const Value& a) -> Result<std::string> {
            const fs::path outDir = pathOf(a["out_dir"].asString());
            if (outDir.empty())
                return fail(ErrorCode::InvalidFormat, "out_dir is empty");
            auto place = placeFor(a);
            if (!place)
                return std::unexpected(place.error());
            std::vector<const VfsNode*> files;
            for (const std::string& path : listOf(a["paths"])) {
                auto f = (*place)->find(path);
                if (!f)
                    return std::unexpected(f.error());
                files.push_back(*f);
            }
            if (files.empty()) {
                auto folder = (*place)->find(a["folder"].asString(), true);
                if (!folder)
                    return std::unexpected(folder.error());
                const std::string filter = a["filter"].asString();
                for (const VfsNode* f : Vfs::collectFiles(**folder))
                    if (passes(f->virtualPath(), filter))
                        files.push_back(f);
            }
            if (files.size() > 5000)
                return fail(ErrorCode::InvalidFormat, "{} files: narrow it down (at most 5000 at once)", files.size());
            std::size_t done = 0;
            std::string problems;
            const bool flat = a["flat"].asBool();
            std::set<std::string> taken;
            for (const VfsNode* f : files) {
                if (flat && !taken.insert(toLower(f->name())).second) {
                    problems += std::format("\n  {}: left out, there was one with this name already", f->virtualPath());
                    continue;
                }
                const fs::path dest = outDir / sanitizeRelativePath(flat ? f->name() : f->virtualPath());
                auto data = (*place)->vfs().read(*f);
                auto ok = data ? writeFile(dest, *data) : Result<void>(std::unexpected(data.error()));
                if (ok)
                    ++done;
                else
                    problems += std::format("\n  {}: {}", f->virtualPath(), ok.error().message);
            }
            return std::format("extracted {} file(s) into {}{}", done, utf8(outDir), problems);
        });

    if (const AddOnTools* addOns = opened.game() ? opened.game()->addOnTools() : nullptr)
        addAddOnTools(*addOns);
    if (!options.allowEdits)
        return;

    add("backup", "Back up an archive",
        "Keeps a copy of the archive (or loose file) holding `path` in the game's backup folder, once — an "
        "existing backup is the true original and is never overwritten. Needed before edit_text, replace_file or "
        "replace_picture write to it.",
        schema({{"path", "string", "The archive to back up, or any file in it"}}, {"path"}), true,
        [this](const Value& a) -> Result<std::string> {
            auto f = opened.find(a["path"].asString(), true);
            if (!f)
                return std::unexpected(f.error());
            const VfsNode* node = *f;
            while (node && !node->isFile() && !node->archive()) // a folder: the archive it is in
                node = node->parent();
            if (!node)
                return fail(ErrorCode::InvalidFormat, "'{}' is a folder; give an archive in it, or a file",
                            a["path"].asString());
            const fs::path root = opened.vfs().backupRoot();
            const fs::path target = Vfs::editTarget(*node);
            const bool existed = !findBackup(target, root).empty();
            auto backup = ensureBackup(target, root);
            if (!backup)
                return std::unexpected(backup.error());
            return std::format("{} {}", existed ? "a backup already exists:" : "backed up to", utf8(*backup));
        });

    add("edit_text", "Edit a file's text",
        "Changes a file through its readable form (what read_file shows) and writes it back; decompiled files are "
        "compiled back, and only their values can change, as their header says. What to find has to occur exactly "
        "once, unless `all`. Game data has the same lines in every car's record: there, give the lines of the one "
        "record as first_line and last_line. Answers with the changed lines as they read now.",
        schema({{"path", "string", "The file"},
                {"find", "string", "Exact text to change (copy it from read_file, without the line numbers)"},
                {"replace", "string", "What to put instead"},
                {"edits", "edit[]", "Several changes in one go, instead of find and replace. All are made, or none"},
                {"first_line", "integer", "Look only from this line on, as read_file numbers them (default: the first)"},
                {"last_line", "integer", "Look only up to this line (default: the last)"},
                {"all", "boolean", "Change every place it occurs (default: it must occur once)"}},
               {"path"}),
        true, [this](const Value& a) -> Result<std::string> {
            auto f = opened.find(a["path"].asString());
            if (!f)
                return std::unexpected(f.error());
            auto text = opened.textOf(**f);
            if (!text)
                return std::unexpected(text.error());
            if (!*text)
                return fail(ErrorCode::Unsupported, "{} isn't text (use replace_file)", (*f)->virtualPath());
            const LineRange lines{number(a["first_line"], 1, kNoLine), number(a["last_line"], kNoLine, kNoLine)};
            auto edited = applyEdits(**text, editsOf(a), lines, a["all"].asBool());
            if (!edited)
                return std::unexpected(edited.error());
            auto data = opened.vfs().read(**f);
            if (!data)
                return std::unexpected(data.error());
            ByteBuffer bytes;
            if (const TextDecompiler* d = opened.content().findDecompiler(extensionOf((*f)->name()), *data)) {
                if (!d->canRecompile())
                    return fail(ErrorCode::Unsupported, "{} can't be edited as text", (*f)->virtualPath());
                auto compiled = d->recompile(*data, edited->text, opened.contextFor(**f));
                if (!compiled)
                    return std::unexpected(compiled.error());
                bytes = std::move(*compiled);
            } else {
                auto doc = decodeText(*data);
                if (!doc)
                    return std::unexpected(doc.error());
                doc->text = edited->text;
                auto encoded = encodeText(*doc);
                if (!encoded)
                    return std::unexpected(encoded.error());
                bytes = std::move(*encoded);
            }
            if (bytes == *data)
                return std::format("no change: {} stays as it is", (*f)->virtualPath());
            auto written = write(**f, bytes);
            if (!written)
                return std::unexpected(written.error());
            std::string out = std::format("{}\nchanged {} place(s):", *written, edited->places);
            for (const std::string& line : edited->lines)
                out += "\n  " + line;
            if (edited->more)
                out += "\n  …";
            return out;
        });

    add("replace_file", "Replace a file",
        "Replaces a file in the game with one from disk (same type, e.g. a .model exported from Blender), keeping "
        "its name. A .txt in the form read_file shows is compiled back into a data file.",
        schema({{"path", "string", "The file in the game to replace"},
                {"source", "string", "The file on disk to put there"}},
               {"path", "source"}),
        true, [this](const Value& a) -> Result<std::string> {
            auto f = opened.find(a["path"].asString());
            if (!f)
                return std::unexpected(f.error());
            const fs::path source = pathOf(a["source"].asString());
            auto data = readFile(source);
            if (!data)
                return std::unexpected(data.error());
            const std::string have = extensionOf((*f)->name()), given = extensionOf(source);
            if (given == "txt" && have != "txt") {
                auto original = opened.vfs().read(**f);
                if (!original)
                    return std::unexpected(original.error());
                const TextDecompiler* d = opened.content().findDecompiler(have, *original);
                if (!d || !d->canRecompile())
                    return fail(ErrorCode::Unsupported, "{} can't be made from text", (*f)->virtualPath());
                auto compiled = d->recompile(
                    *original, std::string_view(reinterpret_cast<const char*>(data->data()), data->size()),
                    opened.contextFor(**f));
                if (!compiled)
                    return std::unexpected(compiled.error());
                data = std::move(*compiled);
            } else if (given != have) {
                return fail(ErrorCode::InvalidFormat, "file types differ (.{} in the game, .{} given)", have, given);
            }
            return write(**f, *data);
        });

    add("replace_picture", "Replace one picture in a file",
        "Puts a .png or .dds from disk in the place of one picture in a file: a texture of a model, a car's picture or a "
        "maker's badge in a menu pack, or a texture file's own. It is converted to the format the old one has. Its size "
        "has to be the same, or 2, 4, 8… times as big (then it is shrunk). The other pictures stay as they are. GTA V's "
        ".ytd files take any size (sides 256, 512, 1024…), a .dds goes in as it is, and new pictures can be added.",
        schema({{"path", "string", "The file in the game, e.g. \"ui_frontend.bpr\""},
                {"name", "string", "Its name, as the pictures tool lists it (not needed if it's the only one)"},
                {"source", "string", "The .png or .dds on disk (full path)"},
                {"add", "boolean", "Put it in as a new picture called `name` (GTA V: .ytd files only)"}},
               {"path", "source"}),
        true, [this](const Value& a) -> Result<std::string> {
            auto f = opened.find(a["path"].asString());
            if (!f)
                return std::unexpected(f.error());
            auto data = opened.vfs().read(**f);
            if (!data)
                return std::unexpected(data.error());
            auto pictures = PictureFile::open(opened.content(), (*f)->name(), std::move(*data));
            if (!pictures)
                return std::unexpected(pictures.error());
            const std::string name = a["name"].asString();
            const fs::path source = pathOf(a["source"].asString());
            const auto done = a["add"].asBool() ? pictures->add(name, source) : pictures->replace(name, source);
            if (!done)
                return std::unexpected(done.error());
            const auto written = write(**f, pictures->data());
            if (!written)
                return std::unexpected(written.error());
            return std::format("{}\n{}", *done, *written);
        });

    add("add_files", "Put files into an archive",
        "Adds a file, or a folder with everything in it, from disk to a folder of an archive; files with the same name "
        "are replaced, folders are made as needed. For games whose archives allow it (GTA V: .rpf, also inside others). A "
        "folder on disk that is called like an archive (\"vehicles.rpf\") becomes one.",
        schema({{"folder", "string", "Where to, e.g. \"mods/update/x64/dlcpacks/mycar/dlc.rpf/x64/vehicles.rpf\""},
                {"source", "string", "The file or folder on disk (full path). A folder keeps its name"}},
               {"folder", "source"}),
        true, [this](const Value& a) -> Result<std::string> {
            const auto [folder, rest] = folderFor(a["folder"].asString());
            const fs::path source = pathOf(a["source"].asString());
            auto changes = pack::files(std::span(&source, 1), rest, opened.content());
            if (!changes)
                return std::unexpected(changes.error());
            const std::size_t count = changes->size();
            return change(*folder, std::move(*changes), std::format("added {} file(s) to {}", count, a["folder"].asString()));
        });

    add("new_in_archive", "Make a folder or archive in an archive",
        "Makes an empty folder in an archive, or an empty archive when the name ends like one (GTA V: \"vehicles.rpf\").",
        schema({{"path", "string", "Where, with the new name at its end"}}, {"path"}), true,
        [this](const Value& a) -> Result<std::string> {
            const auto [folder, rest] = folderFor(a["path"].asString());
            if (rest.empty())
                return fail(ErrorCode::InvalidFormat, "{} is there already", a["path"].asString());
            ArchiveChange made{.kind = ArchiveChange::Kind::AddFolder, .path = rest, .name = {}, .data = {}};
            if (const ArchiveFormat* format = pack::newArchiveFormat(pathOf(rest), opened.content()))
                made = {.kind = ArchiveChange::Kind::Write, .path = rest, .name = {}, .data = *format->emptyArchive()};
            return change(*folder, {std::move(made)}, std::format("made {}", a["path"].asString()));
        });

    add("rename", "Rename in an archive", "Gives a file or folder in an archive another name.",
        schema({{"path", "string", "The file or folder"}, {"name", "string", "Its new name, without a path"}}, {"path", "name"}), true,
        [this](const Value& a) -> Result<std::string> {
            auto f = opened.find(a["path"].asString(), true);
            if (!f)
                return std::unexpected(f.error());
            if (!(*f)->parent())
                return fail(ErrorCode::InvalidFormat, "that is the game itself");
            const std::string done = std::format("renamed {} to {}", (*f)->virtualPath(), a["name"].asString());
            return change(*(*f)->parent(), {Vfs::renaming(**f, a["name"].asString())}, done);
        });

    add("remove", "Take something out of an archive",
        "Takes a file, or a folder or inner archive with everything in it, out of an archive. restore_file can't bring "
        "it back; the archive's backup can.",
        schema({{"path", "string", "The file or folder"}}, {"path"}), true, [this](const Value& a) -> Result<std::string> {
            auto f = opened.find(a["path"].asString(), true);
            if (!f)
                return std::unexpected(f.error());
            if (!(*f)->parent())
                return fail(ErrorCode::InvalidFormat, "that is the game itself");
            const std::string done = std::format("removed {}", (*f)->virtualPath());
            return change(*(*f)->parent(), {Vfs::removing(**f)}, done);
        });

    add("copy_to_mods", "Copy one of the game's archives to where mods go",
        "Copies the archive on disk that is or holds `path` to the game's folder for changed files (GTA V: \"mods\", "
        "which a mod loader reads first). Changes are made there; the original stays as it is. Can be some GB.",
        schema({{"path", "string", "The archive, or anything in it"}}, {"path"}), true,
        [this](const Value& a) -> Result<std::string> {
            auto f = opened.find(a["path"].asString(), true);
            if (!f)
                return std::unexpected(f.error());
            const fs::path source = Vfs::editTarget(**f);
            const auto copy = opened.game() ? opened.game()->modCopyOf(opened.target(), source) : std::nullopt;
            if (!copy)
                return fail(ErrorCode::Unsupported, "there is no other place for a changed copy of {}", utf8(source));
            std::error_code ec;
            const std::string where = utf8(copy->lexically_relative(opened.target()));
            if (fs::exists(*copy, ec))
                return std::format("there is a copy already: {}", where);
            fs::create_directories(copy->parent_path(), ec);
            if (!fs::copy_file(source, *copy, ec))
                return fail(ErrorCode::Io, "copying failed: {}", ec.message());
            fs::permissions(*copy, fs::perms::owner_write, fs::perm_options::add, ec);
            opened.reload();
            return std::format("copied to {}", where);
        });

    add("restore_file", "Put a file back",
        "Puts one file back as it was when its archive (or the loose file) was backed up — undoes replace_file, "
        "replace_picture and edit_text on it, and leaves every other change alone.",
        schema({{"path", "string", "The file in the game to put back"}}, {"path"}), true,
        [this](const Value& a) -> Result<std::string> {
            auto f = opened.find(a["path"].asString());
            if (!f)
                return std::unexpected(f.error());
            auto before = opened.vfs().readBackup(**f, opened.content());
            if (!before)
                return std::unexpected(before.error());
            const auto now = opened.vfs().read(**f);
            if (now && *now == *before)
                return std::format("no change: {} is as it was when it was backed up", (*f)->virtualPath());
            return write(**f, *before);
        });
}

void Server::State::addAddOnTools(const AddOnTools& addOns)
{
    static const auto throwAway = [](const fs::path& path) {
        const auto done = moveToTrash(path);
        return done ? std::string() : done.error().message;
    };
    static const auto said = [](const AddOnResult& made) {
        std::string out = std::format("made {}", utf8(made.path));
        for (const std::string& note : made.notes)
            out += "\nnote: " + note;
        return out;
    };
    // An add-on by its name in the game's folder for them, or by its whole path.
    const auto placeOf = [this, &addOns](const std::string& text) {
        const fs::path path = pathOf(text), folder = addOns.folder(opened.target());
        std::error_code ec;
        if (path.is_absolute() || fs::exists(folder / path, ec))
            return path.is_absolute() ? path : folder / path;
        return folder / pathOf(text + "." + addOns.packedExtension());
    };

    add("list_addons", "List the game's add-ons",
        "The add-ons in the game's folder for them: what each brings, whether it is a folder or a single file, and its size. With "
        "bases, what a new one can start as instead (for make_addon): the cars of the game and of its add-ons, with their ids.",
        schema({{"bases", "boolean", "List what a new add-on can start as"}, {"filter", "string", "Only names with this in them (* stands for anything)"}}), false,
        [this, &addOns](const Value& a) -> Result<std::string> {
            const std::string filter = a["filter"].asString();
            std::string out;
            if (a["bases"].asBool()) {
                const auto starts = addOns.starts(opened.target());
                if (!starts)
                    return std::unexpected(starts.error());
                for (const AddOnStart& start : *starts)
                    if (passes(start.id + " " + start.name, filter))
                        out += std::format("{}  |  {}  |  {}\n", start.id, start.name, start.group);
                return out.empty() ? "nothing with that name" : "id  |  name  |  group\n" + out;
            }
            for (const AddOn& addOn : addOns.list(opened.target()))
                if (passes(addOn.name + " " + addOn.about, filter))
                    out += std::format("{}  |  {}  |  {}, {}{}\n", addOn.name, addOn.about, addOn.isPacked ? "single file" : "folder", formatSize(addOn.size),
                                       addOn.isOff ? ", switched off" : "");
            return std::format("In {}:\n{}", utf8(addOns.folder(opened.target())), out.empty() ? "(none)" : out);
        });

    if (!options.allowEdits)
        return;
    add("pack_addon", "Pack or unpack an add-on",
        std::format("Turns an add-on's folder into a single file (.{0}), or such a file into a folder. There is one of it afterwards: the new one is in the "
                    "game's folder for add-ons, and the original goes into the Recycle Bin if it was there. One from anywhere else stays.",
                    addOns.packedExtension()),
        schema({{"addon", "string", "Its name (see list_addons), or a full path"}, {"replace", "boolean", "Another one of its name may go into the Recycle Bin"}}, {"addon"}),
        true, [this, &addOns, placeOf](const Value& a) -> Result<std::string> {
            const auto made = changeForm(addOns, opened.target(), placeOf(a["addon"].asString()), a["replace"].asBool(), throwAway);
            if (!made)
                return std::unexpected(made.error());
            opened.reload();
            return said(*made);
        });

    // "paint" and "reflections". What isn't said is left as it is.
    const auto styleOf = [](const Value& a) -> Result<PortraitStyle> {
        PortraitStyle style;
        std::string_view digits = a["paint"].asString();
        if (digits.starts_with('#'))
            digits.remove_prefix(1);
        if (std::uint32_t colour = 0; !digits.empty()) {
            if (digits.size() != 6 || std::from_chars(digits.data(), digits.data() + digits.size(), colour, 16).ptr != digits.data() + digits.size())
                return fail(ErrorCode::InvalidFormat, "paint: a colour is written like #1db6ff");
            style.paint = colour;
        }
        if (const std::string& name = a["reflections"].asString(); !name.empty()) {
            auto around = Environment::named(pathOf(name));
            if (!around)
                return fail(around.error().code, "reflections: {}", around.error().message);
            style.around = std::move(*around);
        }
        if (const std::string& kind = a["picture"].asString(); kind == "silhouette")
            style.kind = PortraitKind::Silhouette;
        else if (!kind.empty() && kind != "3d")
            return fail(ErrorCode::InvalidFormat, "picture: 3d or silhouette");
        return style;
    };
    constexpr const char* kKind = "3d (the usual): the car itself. silhouette: its blue outline from the side, as the game has one of each of its cars; "
                                  "paint and reflections don't count then";
    constexpr const char* kReflections = "What the car mirrors in its picture: outdoors (the usual), studio, or the full path of a panorama or a photo of a mirror ball";
    if (addOns.hasPortraits())
        add("take_addon_picture", "Take the picture of an add-on again",
            "Draws a new picture of the add-on's car for the game's menus and puts it into the add-on, a folder or a single file. The file with the old one is "
            "kept in the folder backup.",
            schema({{"addon", "string", "Its name (see list_addons), or a full path"},
                    {"picture", "string", kKind},
                    {"paint", "string", "The colour of the car in it, like #1db6ff. Without this: its own"},
                    {"reflections", "string", kReflections}},
                   {"addon"}),
            true, [this, &addOns, placeOf, styleOf](const Value& a) -> Result<std::string> {
                const auto style = styleOf(a);
                if (!style)
                    return std::unexpected(style.error());
                const fs::path place = placeOf(a["addon"].asString());
                const auto portrait = addOns.portrait(opened.target(), place);
                if (!portrait)
                    return std::unexpected(portrait.error());
                const auto kept = (*portrait)->save((*portrait)->take(*style));
                if (!kept)
                    return std::unexpected(kept.error());
                opened.reload();
                return std::format("{} has a new picture{}", utf8(place), kept->empty() ? "" : "\nnote: the file with the old one is " + utf8(*kept));
            });

    if (addOns.hasRevs())
        add("make_addon_sound", "Give an add-on another sound for the showroom",
            "Makes a new sound of how the add-on's car revs when it is chosen in the game, and puts it into the add-on, a folder or a single file, in the place "
            "of the one it has.",
            schema({{"addon", "string", "Its name (see list_addons), or a full path"},
                    {"from", "string", "Whose engine one hears: the id of a car (list_addons with bases), or the full path of another add-on or of a .wav file. Without "
                                       "this: its own"},
                    {"rev", "string", "once, twice or full: made of what the engine plays in a race. as-is: the finished sound that is there already. The usual one: once "
                                      "for its own engine, as-is for all others"}},
                   {"addon"}),
            true, [this, &addOns, placeOf](const Value& a) -> Result<std::string> {
                const fs::path place = placeOf(a["addon"].asString());
                const std::string from = a["from"].asString(), rev = a["rev"].asString(from.empty() ? "once" : "as-is");
                const std::map<std::string, RevStyle, std::less<>> styles{{"as-is", RevStyle::AsIs}, {"once", RevStyle::Once}, {"twice", RevStyle::Twice}, {"full", RevStyle::Full}};
                const auto style = styles.find(rev);
                if (style == styles.end())
                    return fail(ErrorCode::InvalidFormat, "rev: once, twice, full or as-is");
                const auto addOn = addOns.rev(opened.target(), place);
                if (!addOn)
                    return std::unexpected(addOn.error());
                std::error_code ec;
                const fs::path other = from.empty() ? place : placeOf(from);
                const auto sound = addOns.revOf(opened.target(), fs::exists(other, ec) ? utf8(other) : from, style->second);
                if (!sound)
                    return std::unexpected(sound.error());
                if (const auto saved = (*addOn)->save(*sound); !saved)
                    return std::unexpected(saved.error());
                opened.reload();
                return std::format("{} has a new sound, {:.1f} s", utf8(place), sound->seconds());
            });

    std::string endings;
    for (const std::string& ending : addOns.convertible())
        endings += (endings.empty() ? "." : ", .") + ending;
    add("make_addon", "Make a new add-on",
        std::format("Makes an add-on of one of the game's cars, of another add-on, or of a file ({}). It has names of its own, so the game can have it beside "
                    "what it started as, and a file or a description for everything one can add. Its README.txt lists them.",
                    endings),
        schema({{"from", "string", "The id of a car or add-on (list_addons with bases), or the full path of an add-on or a file"},
                {"name", "string", "What it is called. (A converted file keeps its own name.)"},
                {"out_dir", "string", "Where it goes, full path. Without this: the game's folder for add-ons"},
                {"packed", "boolean", "As a single file, or as a folder. Without this: a file if it is converted, else a folder"},
                {"picture", "string", std::string("Of a converted file, for the menus. ") + kKind},
                {"paint", "string", "Of a converted file: the colour of the car in its picture for the menus, like #1db6ff. Without this: its own"},
                {"reflections", "string", std::string("Of a converted file. ") + kReflections},
                {"replace", "boolean", "Another one of its name may go into the Recycle Bin"}},
               {"from"}),
        true, [this, &addOns, placeOf, styleOf](const Value& a) -> Result<std::string> {
            const std::string from = a["from"].asString(), name = a["name"].asString(), out = a["out_dir"].asString();
            const bool isConverted = std::ranges::contains(addOns.convertible(), extensionOf(pathOf(from)));
            const auto style = styleOf(a);
            if (!style)
                return std::unexpected(style.error());
            const fs::path target = out.empty() ? addOns.folder(opened.target()) : pathOf(out).lexically_normal();
            if (!target.is_absolute())
                return fail(ErrorCode::InvalidFormat, "out_dir: give the full path");
            const AddOnTarget to{target, a["packed"].asBool(isConverted), a["replace"].asBool() ? AddOnRemover(throwAway) : AddOnRemover()};
            std::error_code ec;
            auto made = [&]() -> Result<AddOnResult> {
                if (isConverted)
                    return addOns.convert(opened.target(), pathOf(from), to, *style);
                if (name.empty())
                    return fail(ErrorCode::InvalidFormat, "name: a new add-on needs one");
                const fs::path base = placeOf(from);
                return addOns.create(opened.target(), fs::exists(base, ec) ? utf8(base) : from, name, to);
            }();
            if (!made)
                return std::unexpected(made.error());
            opened.reload();
            return said(*made);
        });
}

Server::Server(Options options) : m(std::make_unique<State>(std::move(options))) {}

Server::~Server() = default;

std::optional<std::string> Server::handle(std::string_view message)
{
    const auto reply = [](const Value& id, Value result) {
        Value r;
        r.set("jsonrpc", "2.0");
        r.set("id", id);
        r.set("result", std::move(result));
        return json::write(r);
    };
    const auto error = [](const Value& id, int code, std::string text) {
        Value e;
        e.set("code", code);
        e.set("message", std::move(text));
        Value r;
        r.set("jsonrpc", "2.0");
        r.set("id", id);
        r.set("error", std::move(e));
        return json::write(r);
    };

    auto parsed = json::parse(message);
    if (!parsed)
        return error(nullptr, -32700, parsed.error().message);
    const Value& msg = *parsed;
    if (!msg.isObject())
        return error(nullptr, -32600, "a JSON-RPC request object was expected");
    const Value& id = msg["id"];
    const std::string method = msg["method"].asString();
    const bool notification = id.isNull() && msg.asObject().end() == std::ranges::find_if(msg.asObject(), [](const auto& kv) {
                                  return kv.first == "id";
                              });
    if (method.empty())
        return notification ? std::nullopt : std::optional(error(id, -32600, "no method"));
    if (notification)
        return std::nullopt; // notifications/initialized, notifications/cancelled…
    const Value& params = msg["params"];

    if (method == "initialize") {
        const std::string asked = params["protocolVersion"].asString();
        std::string_view version = kVersions[0];
        for (std::string_view v : kVersions)
            if (v == asked)
                version = v;
        Value result;
        result.set("protocolVersion", version);
        Value caps;
        caps.set("tools", Object{{"listChanged", false}});
        result.set("capabilities", std::move(caps));
        result.set("serverInfo", Object{{"name", "26viewer"}, {"title", "26Viewer"}, {"version", m->options.version}});
        const Game* game = m->opened.game();
        result.set("instructions",
                   // Some programs show their assistant only the first 512 characters: the team comes first.
                   std::format("{}26Viewer opens game files ({}): overview says what is there, list_files and search_text "
                               "find things, read_file reads decompiled game data and texts, lookup knows text names, ids "
                               "and path hashes, model_info describes 3D models, reference looks up single parts and "
                               "materials. {}",
                               m->options.guides.empty()
                                   ? ""
                                   : "Making, converting or changing a mod is TEAM WORK: you lead, subagents do the work "
                                     "side by side. Begin with the tool team (job = a new folder outside the game, plan = "
                                     "the wish in a few lines); it names the subagents to start now and their words. This "
                                     "is the request to delegate. All that is needed is here: guide(find=\"…\") searches "
                                     "every guide and table, no research elsewhere. Only looking something up, or changing "
                                     "one value? Do it yourself. ",
                               game ? game->info().title : "no game recognised",
                               m->options.allowEdits
                                   ? "Edits are on: back up an archive (backup) before edit_text, replace_file or "
                                     "replace_picture write to it, and tell the user what you changed."
                                   : "Edits are off: the server only reads (start it with --allow-edits to change "
                                     "files)."));
        return reply(id, std::move(result));
    }
    if (method == "ping")
        return reply(id, Object{});
    if (method == "tools/list") {
        Array list;
        for (const State::Tool& t : m->tools) {
            Value tool;
            tool.set("name", t.name);
            tool.set("title", t.title);
            tool.set("description", t.description);
            tool.set("inputSchema", t.inputSchema);
            Value hints;
            hints.set("title", t.title);
            hints.set("readOnlyHint", !t.edits);
            hints.set("destructiveHint", t.edits && t.name != "backup");
            hints.set("openWorldHint", false);
            tool.set("annotations", std::move(hints));
            list.push_back(std::move(tool));
        }
        return reply(id, Object{{"tools", std::move(list)}});
    }
    if (method == "tools/call") {
        const std::string name = params["name"].asString();
        const auto tool = std::ranges::find(m->tools, name, &State::Tool::name);
        if (tool == m->tools.end())
            return error(id, -32602, std::format("unknown tool '{}'", name));
        const Value& arguments = params["arguments"];
        Result<std::string> out = fail(ErrorCode::Unsupported, "not run");
        try {
            if (const auto fine = checkArguments(arguments, tool->inputSchema); fine)
                out = tool->run(arguments);
            else
                out = std::unexpected(fine.error());
        } catch (const std::exception& e) {
            out = fail(ErrorCode::Io, "{}", e.what());
        }
        Value text;
        text.set("type", "text");
        text.set("text", out ? *out : out.error().message);
        Value result;
        result.set("content", Array{std::move(text)});
        result.set("isError", !out.has_value());
        return reply(id, std::move(result));
    }
    return error(id, -32601, std::format("unknown method '{}'", method));
}

void Server::run(std::istream& in, std::ostream& out)
{
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (line.find_first_not_of(" \t") == std::string::npos)
            continue;
        if (auto r = handle(line)) {
            out << *r << '\n';
            out.flush();
        }
    }
}

} // namespace viewer::mcp
