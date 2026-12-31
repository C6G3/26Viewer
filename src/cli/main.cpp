// 26viewer-cli — scriptable front-end over the same core + game modules the
// GUI uses. Handy for bulk extraction, CI checks and format research.

#include "McpServer.hpp"
#include "games/GameModules.hpp"
#include "viewer/core/Export.hpp"
#include "viewer/core/FontImport.hpp"
#include "viewer/core/GameRegistry.hpp"
#include "viewer/core/Mesh.hpp"
#include "viewer/core/Pack.hpp"
#include "viewer/core/RandomAccessFile.hpp"
#include "viewer/core/Trash.hpp"
#include "viewer/core/Vfs.hpp"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <format>
#include <ranges>
#include <iostream>
#include <filesystem>
#include <map>
#include <print>
#include <string>
#include <vector>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#include <shellapi.h>
#endif

namespace fs = std::filesystem;
using namespace viewer;

namespace {

std::vector<std::string> utf8Arguments([[maybe_unused]] int argc, [[maybe_unused]] char** argv)
{
    std::vector<std::string> args;
#ifdef _WIN32
    // argv is in the ANSI code page on Windows; fetch the real UTF-16 command line.
    int count = 0;
    if (LPWSTR* wide = ::CommandLineToArgvW(::GetCommandLineW(), &count)) {
        for (int i = 0; i < count; ++i) {
            const int len = ::WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, nullptr, 0, nullptr, nullptr);
            std::string s(static_cast<std::size_t>(std::max(0, len - 1)), '\0');
            ::WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, s.data(), len, nullptr, nullptr);
            args.push_back(std::move(s));
        }
        ::LocalFree(wide);
        return args;
    }
#endif
    for (int i = 0; i < argc; ++i)
        args.emplace_back(argv[i]);
    return args;
}

fs::path toPath(const std::string& utf8)
{
    return fs::path(std::u8string(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
}

std::string toUtf8(const fs::path& p)
{
    auto s = p.u8string();
    return {reinterpret_cast<const char*>(s.data()), s.size()};
}

int usage()
{
    std::println(stderr, R"(26viewer-cli — game archive tool

Usage:
  26viewer-cli games                              List compiled-in game modules
  26viewer-cli info    <archive>                  Show archive properties
  26viewer-cli list    <archive|game dir> [filter] List files (optional substring filter)
  26viewer-cli verify  <archive|game dir>         Decompress every file and report errors
  26viewer-cli extract <archive|game dir> <out> [filter]
                                                  Extract files, keeping folder structure
  26viewer-cli replace <archive> <entry path> <new file>
                                                  Replace one file inside an archive (keeps its name);
                                                  a .txt from `decompile` (edited) is compiled back first
  26viewer-cli font    <archive> <path> [<font file> [name]]
                                                  Give one of the game's fonts the letters of a .ttf, .otf…
                                                  (Blur: a .pf, or ui_font_eur.dat with its sheets: all fonts
                                                  in that, or the one with this name). Without a font file it
                                                  lists what there is
  26viewer-cli add     <archive> <file or folder> [folder in the archive]
                                                  Put files into an archive (replacing those with the
                                                  same name); archives inside it are part of the path
  26viewer-cli remove  <archive> <path>           Take a file or folder out
  26viewer-cli rename  <archive> <path> <new name>
  26viewer-cli mkdir   <archive> <path>           Make an empty folder in an archive
  26viewer-cli create  <new archive>              Make an empty archive (of the kind its extension says),
                                                  on the disk or, as <archive>/<path>, inside another
  26viewer-cli compact <archive>                  Write an archive anew without the gaps changes leave
                                                  add --anyway to change one of the game's own archives
  26viewer-cli pack    <folder> <new archive>     Make an archive of a folder; folders in it that are called
                                                  like archives (x64/vehicles.rpf) become archives in it
  26viewer-cli copy-to-mods <file of the game>    Copy one of the game's own archives to where a mod
                                                  loader looks first (GTA V: the "mods" folder)
  26viewer-cli textures <folder> <new file>       Make a texture file (.ytd) of the .dds and .png in a
                                                  folder
  26viewer-cli addon   list|pack|unpack|convert|cars|new|picture <game dir> ...
                                                  Add-ons for a game's plugin (Blur: BlurAddOns).
                                                  `addon` alone explains them
  26viewer-cli backup  <file>                     Save the original in the game's backup folder
                                                  (<game>/backup/...; once, never overwritten)
  26viewer-cli media   <archive|game dir> [filter] [out]
                                                  Decode every audio bank and model (sanity check);
                                                  with <out>, also write sounds as .wav and models as .obj
  26viewer-cli export <archive|game dir> <out> [filter] [--as glb|obj|png|dds|jpg|bmp|svg]...
                                                  Convert files for other programs, as Export in the app
                                                  does: models, textures, texture packs, drawings, fonts,
                                                  sounds and data. The rest is copied as it is
  26viewer-cli decompile <archive|game dir> [filter] [out]
                                                  Turn binary data files into readable text:
                                                  printed, or written as .txt files under <out>
  26viewer-cli hash <archive|game dir> <name or number>
                                                  The game's numbers for a name (text ids, archive
                                                  path hashes), or the names behind a number
  26viewer-cli mcp <archive|game dir> [--allow-edits] [--guides <folder>]
                                                  Run as an MCP server for AI assistants (Claude,
                                                  VS Code, Cursor…) over stdin/stdout; read-only
                                                  unless --allow-edits. Its guides for bigger jobs
                                                  come from the "agents" folder beside this program,
                                                  or from --guides)");
    return 2;
}

struct Session {
    GameRegistry games;
    ContentRegistry content;
    Vfs vfs;
    const Game* game = nullptr;
};

/// The install folder of the game `file` belongs to (the nearest folder above
/// it that a game recognises), or empty: where its backup folder goes.
fs::path gameFolderOf(const GameRegistry& games, const fs::path& file)
{
    std::error_code ec;
    for (fs::path dir = fs::absolute(file, ec).parent_path(); !dir.empty(); dir = dir.parent_path()) {
        if (games.detect(dir))
            return dir;
        if (dir == dir.parent_path())
            break;
    }
    return {};
}

/// Loads every game's handlers (the CLI doesn't know which game a lone
/// archive belongs to) and mounts the target.
Result<const VfsNode*> mount(Session& s, const fs::path& target)
{
    registerBuiltinGames(s.games);
    registerBuiltinContent(s.content);

    std::error_code ec;
    if (fs::is_directory(target, ec)) {
        s.game = s.games.detect(target);
        if (s.game) {
            s.game->registerContent(s.content);
        } else {
            for (const auto& g : s.games.games())
                g->registerContent(s.content);
        }
        MountOptions options;
        if (s.game) {
            options.ignoredDirectories = s.game->ignoredDirectories();
            options.loadOrder = [game = s.game](std::string_view path) { return game->loadOrder(path); };
        }
        auto report = s.vfs.mountDirectory(target, s.content, options);
        for (const auto& w : report.warnings)
            std::println(stderr, "warning: {}", w.message);
        return &s.vfs.root();
    }
    for (const auto& g : s.games.games())
        g->registerContent(s.content);
    if (const fs::path game = gameFolderOf(s.games, target); !game.empty())
        s.vfs.setBackupRoot(game); // an archive of a game install: backups go in the game's backup folder
    return s.vfs.mountArchive(target, s.content);
}

bool matches(const VfsNode& node, const std::string& filter)
{
    return filter.empty() || toLower(node.virtualPath()).find(toLower(filter)) != std::string::npos;
}

int cmdGames()
{
    GameRegistry games;
    registerBuiltinGames(games);
    for (const auto& g : games.games()) {
        const auto& i = g->info();
        std::println("{:<10} {} ({}, {}) — {}", i.id, i.title, i.developer, i.year, i.description);
    }
    return 0;
}

int cmdInfo(const fs::path& target)
{
    Session s;
    auto node = mount(s, target);
    if (!node) {
        std::println(stderr, "error: {}", node.error().message);
        return 1;
    }
    const Archive* archive = (*node)->archive();
    if (!archive) {
        std::println(stderr, "error: not an archive");
        return 1;
    }
    for (const auto& p : archive->describe())
        std::println("{:<20} {}", p.name, p.value);
    std::println("{:<20} {}", "Unpacked size", formatSize((*node)->size()));
    return 0;
}

int cmdList(const fs::path& target, const std::string& filter)
{
    Session s;
    auto node = mount(s, target);
    if (!node) {
        std::println(stderr, "error: {}", node.error().message);
        return 1;
    }
    std::size_t shown = 0;
    for (const VfsNode* f : Vfs::collectFiles(**node)) {
        if (!matches(*f, filter))
            continue;
        std::println("{:>12} {:>12}  {}", f->size(), f->packedSize(), f->virtualPath());
        ++shown;
    }
    std::println(stderr, "{} file(s)", shown);
    return 0;
}

int cmdVerify(const fs::path& target)
{
    Session s;
    auto node = mount(s, target);
    if (!node) {
        std::println(stderr, "error: {}", node.error().message);
        return 1;
    }
    const auto start = std::chrono::steady_clock::now();
    std::size_t ok = 0, failed = 0;
    std::uint64_t bytes = 0;
    for (const VfsNode* f : Vfs::collectFiles(**node)) {
        if (!f->archive())
            continue; // only packed files need verifying
        auto data = s.vfs.read(*f);
        if (data && data->size() == f->size()) {
            ++ok;
            bytes += data->size();
        } else {
            ++failed;
            std::println(stderr, "FAIL {}: {}", f->virtualPath(),
                         data ? std::format("size {} != {}", data->size(), f->size()) : data.error().message);
        }
    }
    const auto secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    std::println("{} ok, {} failed, {} decompressed in {:.2f}s", ok, failed, formatSize(bytes), secs);
    return failed == 0 ? 0 : 1;
}

int cmdExtract(const fs::path& target, const fs::path& outDir, const std::string& filter)
{
    Session s;
    auto node = mount(s, target);
    if (!node) {
        std::println(stderr, "error: {}", node.error().message);
        return 1;
    }
    std::size_t done = 0, failed = 0;
    for (const VfsNode* f : Vfs::collectFiles(**node)) {
        if (!matches(*f, filter))
            continue;
        const fs::path dest = outDir / sanitizeRelativePath(f->pathRelativeTo(*node));
        auto data = s.vfs.read(*f);
        auto written = data ? writeFile(dest, *data) : Result<void>(std::unexpected(data.error()));
        if (written) {
            ++done;
        } else {
            ++failed;
            std::println(stderr, "FAIL {}: {}", f->virtualPath(), written.error().message);
        }
    }
    std::println("extracted {} file(s) to {}{}", done, toUtf8(outDir),
                 failed ? std::format(", {} failed", failed) : "");
    return failed == 0 ? 0 : 1;
}

/// A path in an archive as somebody typed it: without the archive's own name in front, which `list` shows with it.
std::string pathInside(const VfsNode& top, std::string_view typed)
{
    std::string path = normalizeArchivePath(typed);
    const std::string own = toLower(top.name()) + '/';
    if (toLower(path).starts_with(own) && !top.child(top.name()))
        path.erase(0, own.size());
    return path;
}

int cmdReplace(const fs::path& archive, const std::string& entryPath, const fs::path& newFile, bool anyway)
{
    Session s;
    auto node = mount(s, archive);
    if (!node) {
        std::println(stderr, "error: {}", node.error().message);
        return 1;
    }
    const std::string wanted = toLower(pathInside(**node, entryPath));
    const VfsNode* target = nullptr;
    for (const VfsNode* f : Vfs::collectFiles(**node))
        if (toLower(f->pathRelativeTo(*node)) == wanted)
            target = f;
    if (!target) {
        std::println(stderr, "error: '{}' not found in the archive", entryPath);
        return 1;
    }
    if (const std::string lock = Vfs::lockReason(*target); !lock.empty()) {
        std::println(stderr, "error: {}", lock);
        return 1;
    }
    if (const std::string warning = target->archive() ? target->archive()->changeWarning() : std::string{};
        !warning.empty() && !anyway) {
        std::println(stderr, "error: {} (--anyway changes it all the same; copy-to-mods makes the copy)", warning);
        return 1;
    }
    // A .txt for a file shown decompiled (game tables…): compile its values back.
    const bool compile = extensionOf(newFile) == "txt" && extensionOf(target->name()) != "txt";
    if (!compile && extensionOf(target->name()) != extensionOf(newFile)) {
        std::println(stderr, "error: file types differ (.{} vs .{})", extensionOf(target->name()), extensionOf(newFile));
        return 1;
    }
    auto data = readFile(newFile);
    if (!data) {
        std::println(stderr, "error: {}", data.error().message);
        return 1;
    }
    if (compile) {
        auto original = s.vfs.read(*target);
        if (!original) {
            std::println(stderr, "error: {}", original.error().message);
            return 1;
        }
        const TextDecompiler* decompiler = s.content.findDecompiler(extensionOf(target->name()), *original);
        if (!decompiler || !decompiler->canRecompile()) {
            std::println(stderr, "error: '{}' can't be made from text", target->name());
            return 1;
        }
        const std::string text(reinterpret_cast<const char*>(data->data()), data->size());
        auto compiled = decompiler->recompile(*original, text, s.vfs.decompileContext(*target));
        if (!compiled) {
            std::println(stderr, "error: {}: {}", toUtf8(newFile), compiled.error().message);
            return 1;
        }
        if (*compiled == *original) {
            std::println("no values changed; {} left as it is", target->virtualPath());
            return 0;
        }
        data = std::move(*compiled);
    }
    auto report = s.vfs.replace(*target, *data);
    if (!report) {
        std::println(stderr, "error: {}", report.error().message);
        return 1;
    }
    std::println("replaced {} ({} -> {} bytes, stored as {}, {} bytes)", target->virtualPath(), target->size(),
                 data->size(), report->storage, report->storedSize);
    if (report->backup.empty())
        std::println(stderr, "note: no backup exists; run `26viewer-cli backup <archive>` before editing to keep the original");
    else
        std::println("backup: {}", toUtf8(report->backup));
    for (const auto& file : report->along)
        std::println("{} follows", file);
    for (const auto& w : report->warnings)
        std::println(stderr, "note: {}", w);
    return 0;
}

/// The node at `path` below `top` (archives inside archives included), or null.
const VfsNode* nodeAt(const VfsNode& top, std::string_view path)
{
    const VfsNode* node = &top;
    const std::string clean = normalizeArchivePath(path);
    for (std::size_t at = 0; node && at < clean.size();) {
        const std::size_t end = std::min(clean.find('/', at), clean.size());
        node = node->child(clean.substr(at, end - at));
        at = end + 1;
    }
    return node;
}

/// The deepest folder or archive on the way to `path` that is there, and what is left of the path.
std::pair<const VfsNode*, std::string> folderFor(const VfsNode& top, std::string_view path)
{
    const VfsNode* node = &top;
    std::string rest = normalizeArchivePath(path);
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

int reportChange(const Result<ReplaceReport>& report, std::string_view done)
{
    if (!report) {
        std::println(stderr, "error: {}", report.error().message);
        return 1;
    }
    std::println("{}", done);
    for (const auto& file : report->along)
        std::println("{} follows", file);
    if (report->backup.empty())
        std::println(stderr, "note: there is no backup of this archive");
    for (const auto& w : report->warnings)
        std::println(stderr, "note: {}", w);
    return 0;
}

/// Puts the letters of a font that people have into one of the game's. Without a file, says which fonts there are.
int cmdFont(const fs::path& archive, const std::string& path, const fs::path& file, const std::string& name)
{
    Session s;
    const auto top = mount(s, archive);
    const VfsNode* node = top ? nodeAt(**top, pathInside(**top, path)) : nullptr;
    if (!node) {
        std::println(stderr, "error: {}", top ? std::format("'{}' isn't in the archive", path) : top.error().message);
        return 1;
    }
    const auto target = fonts::importTarget(s.vfs, s.content, *node);
    if (!target) {
        std::println(stderr, "error: a font can't go into {}", node->name());
        return 1;
    }
    if (file.empty()) {
        std::println("{}{}", target->file->virtualPath(), target->sheets ? std::format(", with its sheets in {}", target->sheets->name()) : "");
        for (const auto& font : target->fonts)
            std::println("  {:<24} {}", font.name, font.about);
        return 0;
    }
    std::vector<std::size_t> which;
    for (std::size_t i = 0; i < target->fonts.size(); ++i)
        if (name.empty() || toLower(target->fonts[i].name) == toLower(name))
            which.push_back(i);
    auto made = fonts::importFont(s.vfs, s.content, *target, file, which);
    if (!made) {
        std::println(stderr, "error: {}", made.error().message);
        return 1;
    }
    for (const std::string& note : made->notes)
        std::println("note: {}", note);
    std::vector<ArchiveChange> changes;
    for (auto& [changed, data] : made->files) {
        if (!changed->container()) { // on the disk itself
            if (const int code = reportChange(s.vfs.replace(*changed, data), std::format("wrote {}", changed->name())))
                return code;
            continue;
        }
        changes.push_back({.kind = ArchiveChange::Kind::Write, .path = changed->name(), .name = {}, .data = std::move(data)});
    }
    if (changes.empty())
        return 0;
    return reportChange(s.vfs.change(*target->file->parent(), std::move(changes)), std::format("{} has the letters of {}", target->file->name(), toUtf8(file.filename())));
}

/// add, remove, rename, mkdir, create (inside an archive): one change to an archive.
int cmdChange(const std::string& command, const std::vector<std::string>& args, bool anyway)
{
    // create: the archive is the part of the path that is a file already.
    fs::path archive = toPath(args[0]);
    std::string inner = args.size() > 1 ? args[1] : std::string{};
    if (command == "create") {
        std::error_code ec;
        fs::path rest = archive.filename();
        for (archive = archive.parent_path(); !archive.empty() && !fs::is_regular_file(archive, ec);
             archive = archive.parent_path()) {
            rest = archive.filename() / rest;
            if (archive == archive.parent_path())
                break;
        }
        inner = toUtf8(rest);
        std::ranges::replace(inner, '\\', '/');
    }
    Session s;
    auto top = mount(s, archive);
    if (!top) {
        std::println(stderr, "error: {}", top.error().message);
        return 1;
    }
    if (const std::string warning = (*top)->archive() ? (*top)->archive()->changeWarning() : std::string{};
        !warning.empty() && !anyway) {
        std::println(stderr, "error: {} (--anyway changes it all the same; copy-to-mods makes the copy)", warning);
        return 1;
    }
    inner = pathInside(**top, inner);
    if (command == "add") {
        const std::string into = args.size() > 2 ? pathInside(**top, args[2]) : std::string{};
        const auto [folder, rest] = folderFor(**top, into);
        const fs::path source = toPath(args[1]);
        auto changes = pack::files(std::span(&source, 1), rest, s.content);
        if (!changes) {
            std::println(stderr, "error: {}", changes.error().message);
            return 1;
        }
        const std::size_t count = changes->size();
        return reportChange(s.vfs.change(*folder, std::move(*changes)), std::format("added {} file(s)", count));
    }
    if (command == "mkdir" || command == "create") {
        const auto [folder, rest] = folderFor(**top, inner);
        if (rest.empty()) {
            std::println(stderr, "error: '{}' is there already", inner);
            return 1;
        }
        ArchiveChange change{.kind = ArchiveChange::Kind::AddFolder, .path = rest, .name = {}, .data = {}};
        if (command == "create") {
            if (const ArchiveFormat* format = pack::newArchiveFormat(toPath(rest), s.content))
                change = {.kind = ArchiveChange::Kind::Write, .path = rest, .name = {}, .data = *format->emptyArchive()};
            if (change.data.empty()) {
                std::println(stderr, "error: no kind of archive that can be made is called '{}'", rest);
                return 1;
            }
        }
        return reportChange(s.vfs.change(*folder, {std::move(change)}), std::format("made {}", inner));
    }
    const VfsNode* node = nodeAt(**top, inner);
    if (!node || node == *top) {
        std::println(stderr, "error: '{}' isn't in the archive", inner);
        return 1;
    }
    if (command == "remove")
        return reportChange(s.vfs.change(*node->parent(), {Vfs::removing(*node)}), std::format("removed {}", inner));
    return reportChange(s.vfs.change(*node->parent(), {Vfs::renaming(*node, args[2])}), std::format("renamed {} to {}", inner, args[2]));
}

int cmdCreate(const fs::path& target)
{
    std::error_code ec;
    if (fs::exists(target, ec)) {
        std::println(stderr, "error: {} is there already", toUtf8(target));
        return 1;
    }
    Session s;
    registerBuiltinGames(s.games);
    for (const auto& g : s.games.games())
        g->registerContent(s.content);
    if (const ArchiveFormat* format = pack::newArchiveFormat(target, s.content)) {
        if (auto ok = writeFile(target, *format->emptyArchive()); !ok) {
            std::println(stderr, "error: {}", ok.error().message);
            return 1;
        }
        std::println("made {} ({})", toUtf8(target), format->name());
        return 0;
    }
    std::println(stderr, "error: no kind of archive that can be made has the extension .{}", extensionOf(target));
    return 1;
}

int cmdPack(const fs::path& folder, const fs::path& target)
{
    std::error_code ec;
    if (fs::exists(target, ec)) {
        std::println(stderr, "error: {} is there already", toUtf8(target));
        return 1;
    }
    Session s;
    registerBuiltinGames(s.games);
    for (const auto& g : s.games.games())
        g->registerContent(s.content);
    if (const auto ok = pack::archive(folder, target, s.content); !ok) {
        std::println(stderr, "error: {}", ok.error().message);
        return 1;
    }
    std::println("made {} ({})", toUtf8(target), formatSize(fs::file_size(target, ec)));
    return 0;
}

int addOnUsage()
{
    std::println(stderr, R"(26viewer-cli addon — add-ons for a game's plugin (Blur: BlurAddOns)

  addon list    <game dir>                    What lies in the game's folder for add-ons
  addon pack    <game dir> <name or path>     Make a single file (.pak) of an add-on's folder
  addon unpack  <game dir> <name or path>     Make a folder of an add-on's file
  addon convert <game dir> <file.blurcar>...  Make an add-on of each car for Blur Map Builder
  addon cars    <game dir>                    What a new add-on can start as: the cars of the game and of its add-ons
  addon new     <game dir> <car> <name>       Start a new add-on: that car under another name. <car> can also be the
                                              path of an add-on: its folder or its .pak
  addon picture <game dir> <name or path>     Take its picture for the menus again, and put it into the add-on
        [picture.png]                         or into this file
  addon sound   <game dir> <name or path>     Make another sound for the showroom and put it into the add-on: of its own
        [<car, add-on or .wav>]               engine, or of a car of the game, another add-on or a recording

  --silhouette          convert, picture: its blue outline, as the game has one of each of its cars
  --paint <rrggbb>      convert, picture: the colour of the car in its picture (1db6ff). Without this, its own
  --reflections <what>  convert, picture: what the car mirrors there. outdoors (the usual), studio, or a picture:
                        a panorama or a photo of a mirror ball (.hdr, .png, .jpg, .dds)
  --rev <how>           sound: once, twice or full, made of what the engine plays in a race, or as-is: the finished sound
                        that is there already. The usual one: once for its own engine, as-is for all others
  --save <file.wav>     sound: into this file instead
  --folder              convert: as a folder instead of a single file (.pak)
  --pak                 new: as a single file instead of a folder
  --to <folder>         convert, new: where it goes. Without this, into the game's folder for add-ons
  --replace             one that is there under the same name goes into the Recycle Bin

pack and unpack put the original into the Recycle Bin if it was in the game's folder for add-ons; one from anywhere
else stays where it is.)");
    return 2;
}

int cmdAddOn(std::vector<std::string> args)
{
    const bool wantsFile = std::erase(args, "--pak") > 0, wantsFolder = std::erase(args, "--folder") > 0, replace = std::erase(args, "--replace") > 0,
               wantsOutline = std::erase(args, "--silhouette") > 0;
    // What follows an option. Nothing: the option isn't there.
    const auto valueOf = [&](std::string_view option) -> std::optional<std::string> {
        const auto at = std::ranges::find(args, option);
        if (at == args.end())
            return std::nullopt;
        std::string value = at + 1 != args.end() ? *(at + 1) : std::string();
        args.erase(at, at + (at + 1 != args.end() ? 2 : 1));
        return value;
    };
    const auto destination = valueOf("--to"), colour = valueOf("--paint"), reflections = valueOf("--reflections"), revving = valueOf("--rev"),
               soundFile = valueOf("--save");
    PortraitStyle style;
    style.kind = wantsOutline ? PortraitKind::Silhouette : PortraitKind::Photo;
    if (colour) {
        const std::string_view digits = std::string_view(*colour).substr(colour->starts_with('#') ? 1 : 0);
        std::uint32_t value = 0;
        if (digits.size() != 6 || std::from_chars(digits.data(), digits.data() + digits.size(), value, 16).ptr != digits.data() + digits.size())
            return addOnUsage();
        style.paint = value;
    }
    if (args.size() < 2 || (destination && destination->empty()) || (reflections && reflections->empty()))
        return addOnUsage();
    if (reflections) {
        auto around = Environment::named(toPath(*reflections));
        if (!around) {
            std::println(stderr, "error: {} can't be mirrored: {}", *reflections, around.error().message);
            return 1;
        }
        style.around = std::move(*around);
    }
    const std::string& what = args[0];
    const fs::path install = toPath(args[1]);
    GameRegistry games;
    registerBuiltinGames(games);
    const Game* game = games.detect(install);
    const AddOnTools* tools = game ? game->addOnTools() : nullptr;
    if (!tools) {
        std::println(stderr, "error: {} is not the folder of a game that has add-ons", args[1]);
        return 1;
    }
    const auto remove = [](const fs::path& path) {
        const auto done = moveToTrash(path);
        return done ? std::string() : done.error().message;
    };
    const auto progress = [](const std::string& step) { std::println(stderr, "  {}", step); };
    const AddOnTarget to{destination ? fs::absolute(toPath(*destination)) : tools->folder(install), what == "convert" ? !wantsFolder : wantsFile,
                         replace ? AddOnRemover(remove) : AddOnRemover()};

    if (what == "list" && args.size() == 2) {
        const auto addOns = tools->list(install);
        for (const AddOn& addOn : addOns)
            std::println("{:<6} {:>10}  {}{}{}", addOn.isPacked ? "file" : "folder", formatSize(addOn.size), addOn.name,
                         addOn.about.empty() ? "" : "  (" + addOn.about + ")", addOn.isOff ? "  [switched off]" : "");
        std::println(stderr, "{} add-on(s) in {}", addOns.size(), toUtf8(tools->folder(install)));
        return 0;
    }
    if (what == "cars" && args.size() == 2) {
        const auto starts = tools->starts(install);
        if (!starts) {
            std::println(stderr, "error: {}", starts.error().message);
            return 1;
        }
        for (const AddOnStart& start : *starts)
            std::println("{:<38} {:<8} {}", start.id, start.group, start.name);
        return 0;
    }
    // One of the game's by its name, or any by its path.
    const auto placeOf = [&](const std::string& name) {
        std::error_code ec;
        fs::path place = toPath(name);
        if (!fs::exists(place, ec))
            place = tools->folder(install) / toPath(name);
        if (!fs::exists(place, ec))
            place += "." + tools->packedExtension();
        return fs::absolute(place, ec);
    };
    if (what == "sound" && (args.size() == 3 || args.size() == 4)) {
        const std::vector<std::pair<std::string_view, RevStyle>> styles{
            {"as-is", RevStyle::AsIs}, {"once", RevStyle::Once}, {"twice", RevStyle::Twice}, {"full", RevStyle::Full}};
        const auto way = std::ranges::find(styles, revving.value_or(args.size() == 3 ? "once" : "as-is"), &std::pair<std::string_view, RevStyle>::first);
        if (way == styles.end())
            return addOnUsage();
        std::error_code ec;
        const fs::path place = placeOf(args[2]), other = args.size() == 4 ? placeOf(args[3]) : place;
        const auto rev = tools->rev(install, place);
        const auto sound = rev ? tools->revOf(install, fs::exists(other, ec) ? toUtf8(other) : args[3], way->second) : std::unexpected(rev.error());
        if (!sound) {
            std::println(stderr, "error: {}", sound.error().message);
            return 1;
        }
        const auto done = soundFile ? writeFile(toPath(*soundFile), audio::encodeWav(*sound)) : (*rev)->save(*sound);
        if (!done) {
            std::println(stderr, "error: {}", done.error().message);
            return 1;
        }
        if (soundFile)
            std::println("made {} ({:.1f} s)", *soundFile, sound->seconds());
        else
            std::println("{} has a new sound ({:.1f} s)", toUtf8(place), sound->seconds());
        return 0;
    }
    if (what == "picture" && (args.size() == 3 || args.size() == 4)) {
        const fs::path place = placeOf(args[2]);
        const auto portrait = tools->portrait(install, place);
        if (!portrait) {
            std::println(stderr, "error: {}", portrait.error().message);
            return 1;
        }
        const Image picture = (*portrait)->take(style);
        if (args.size() == 4) {
            const auto png = image::encodePng(picture);
            const auto written = png ? writeFile(toPath(args[3]), *png) : std::unexpected(png.error());
            if (!written) {
                std::println(stderr, "error: {}", written.error().message);
                return 1;
            }
            std::println("made {}", args[3]);
            return 0;
        }
        if (const auto done = (*portrait)->save(picture); !done) {
            std::println(stderr, "error: {}", done.error().message);
            return 1;
        }
        std::println("{} has a new picture", toUtf8(place));
        return 0;
    }
    const auto tell = [](const AddOnResult& made) {
        std::println("made {}", toUtf8(made.path));
        for (const std::string& note : made.notes)
            std::println("  {}", note);
    };
    if (what == "convert" && args.size() >= 3) {
        const std::size_t all = args.size() - 2;
        std::size_t done = 0;
        for (std::size_t i = 0; i < all; ++i) {
            if (all > 1)
                std::println(stderr, "{} of {}: {}", i + 1, all, args[i + 2]);
            if (const auto made = tools->convert(install, toPath(args[i + 2]), to, style, progress)) {
                tell(*made);
                ++done;
            } else {
                std::println(stderr, "error: {}{}", all > 1 ? args[i + 2] + ": " : "", made.error().message);
            }
        }
        if (all > 1)
            std::println(stderr, "{} of {} made", done, all);
        return done == all ? 0 : 1;
    }
    Result<AddOnResult> made = fail(ErrorCode::Unsupported, "");
    if ((what == "pack" || what == "unpack") && args.size() == 3) {
        fs::path place = toPath(args[2]);
        std::error_code ec;
        if (!fs::exists(place, ec)) // one of the game's, by its name
            place = tools->folder(install) / toPath(args[2] + (what == "unpack" && !args[2].ends_with(".pak") ? ".pak" : ""));
        const auto addOn = tools->look(place);
        if (!addOn || addOn->isPacked != (what == "unpack")) {
            std::println(stderr, "error: {} is no add-on in a {}", toUtf8(place), what == "pack" ? "folder" : "file");
            return 1;
        }
        made = changeForm(*tools, install, place, replace, remove, progress);
    } else if (what == "new" && args.size() == 4) {
        std::error_code ec;
        const fs::path base = toPath(args[2]);
        made = tools->create(install, fs::exists(base, ec) ? toUtf8(fs::absolute(base)) : args[2], args[3], to, progress);
    } else {
        return addOnUsage();
    }
    if (!made) {
        std::println(stderr, "error: {}", made.error().message);
        return 1;
    }
    tell(*made);
    return 0;
}

int cmdCompact(const fs::path& target)
{
    Session s;
    auto top = mount(s, target);
    if (!top || !(*top)->archive()) {
        std::println(stderr, "error: {}", top ? "not an archive" : top.error().message);
        return 1;
    }
    const std::uint64_t wasted = (*top)->archive()->wastedBytes();
    if (wasted == 0) {
        std::println("nothing to tidy up");
        return 0;
    }
    const auto report = (*top)->archive()->compact();
    if (!report) {
        std::println(stderr, "error: {}", report.error().message);
        return 1;
    }
    std::println("{}: {}", toUtf8(target), report->storage);
    return 0;
}

int cmdCopyToMods(const fs::path& file)
{
    GameRegistry games;
    registerBuiltinGames(games);
    std::error_code ec;
    const fs::path source = fs::absolute(file, ec).lexically_normal();
    const fs::path install = gameFolderOf(games, source);
    const Game* game = install.empty() ? nullptr : games.detect(install);
    const auto copy = game ? game->modCopyOf(install, source) : std::nullopt;
    if (!copy) {
        std::println(stderr, "error: there is no other place for a changed copy of {}", toUtf8(source));
        return 1;
    }
    if (fs::exists(*copy, ec)) {
        std::println("there is a copy already: {}", toUtf8(*copy));
        return 0;
    }
    fs::create_directories(copy->parent_path(), ec);
    if (!fs::copy_file(source, *copy, ec)) {
        std::println(stderr, "error: copying failed: {}", ec.message());
        return 1;
    }
    fs::permissions(*copy, fs::perms::owner_write, fs::perm_options::add, ec); // game files are often read-only
    std::println("copied to {}", toUtf8(*copy));
    return 0;
}

int cmdTextures(const fs::path& folder, const fs::path& target)
{
    ContentRegistry content;
    GameRegistry games;
    registerBuiltinGames(games);
    for (const auto& g : games.games())
        g->registerContent(content);
    auto textures = pack::textures(folder);
    if (!textures) {
        std::println(stderr, "error: {}", textures.error().message);
        return 1;
    }
    std::string problem = std::format("no kind of texture file that can be made has the extension .{}", extensionOf(target));
    for (const auto& format : content.textureDictionaries()) {
        auto file = format->rebuild({}, *textures);
        if (!file) {
            if (file.error().code != ErrorCode::Unsupported || problem.empty())
                problem = file.error().message;
            continue;
        }
        if (!format->canRead(extensionOf(target), *file))
            continue;
        if (auto ok = writeFile(target, *file); !ok) {
            std::println(stderr, "error: {}", ok.error().message);
            return 1;
        }
        std::println("{}: {} texture(s), {}", toUtf8(target), textures->size(), formatSize(file->size()));
        return 0;
    }
    std::println(stderr, "error: {}", problem);
    return 1;
}

int cmdBackup(const fs::path& file)
{
    GameRegistry games;
    registerBuiltinGames(games);
    const fs::path root = gameFolderOf(games, file);
    const bool existed = !findBackup(file, root).empty();
    auto backup = ensureBackup(file, root);
    if (!backup) {
        std::println(stderr, "error: {}", backup.error().message);
        return 1;
    }
    std::println("{} {}", existed ? "backup already exists:" : "backed up to", toUtf8(*backup));
    return 0;
}

int cmdDecompile(const fs::path& target, const std::string& filter, const fs::path& outDir)
{
    Session s;
    auto root = mount(s, target);
    if (!root) {
        std::println(stderr, "error: {}", root.error().message);
        return 1;
    }
    std::size_t done = 0, failures = 0;
    for (const VfsNode* node : Vfs::collectFiles(**root)) {
        if (!matches(*node, filter))
            continue;
        auto data = s.vfs.read(*node);
        if (!data) {
            ++failures;
            std::println(stderr, "FAIL {}: {}", node->virtualPath(), data.error().message);
            continue;
        }
        const TextDecompiler* decompiler = s.content.findDecompiler(extensionOf(node->name()), *data);
        if (!decompiler)
            continue;
        auto text = decompiler->decompileWith(*data, s.vfs.decompileContext(*node));
        if (!text) {
            ++failures;
            std::println(stderr, "FAIL {}: {}", node->virtualPath(), text.error().message);
            continue;
        }
        ++done;
        if (outDir.empty()) {
            std::print("{}", *text);
            continue;
        }
        const fs::path dest = textPath(*node, outDir / sanitizeRelativePath(node->virtualPath()));
        if (auto ok = writeFile(dest, asBytes(*text)); !ok) {
            ++failures;
            std::println(stderr, "FAIL {}: {}", node->virtualPath(), ok.error().message);
        }
    }
    std::println(stderr, "{} file(s) decompiled, {} failure(s)", done, failures);
    return failures ? 1 : 0;
}

int cmdHash(const fs::path& target, const std::string& query)
{
    Session s;
    auto root = mount(s, target);
    if (!root) {
        std::println(stderr, "error: {}", root.error().message);
        return 1;
    }
    const HashTool* tool = s.content.hashTool();
    if (!tool) {
        std::println(stderr, "error: this game has no hash tool");
        return 1;
    }
    const auto matches = tool->lookup(query, s.vfs.hashToolContext());
    for (const HashMatch& m : matches)
        std::println("{:<24} {:<34} {}", m.kind, m.value, m.note);
    return matches.empty() ? 1 : 0;
}

/// The folder with the guides for AI assistants ("agents", in the project "private/agents"):
/// beside this program, or above it when it runs from a build folder. Empty when there is none.
fs::path agentsFolder()
{
    std::error_code ec;
#ifdef _WIN32
    std::wstring name(32'768, L'\0');
    name.resize(::GetModuleFileNameW(nullptr, name.data(), static_cast<DWORD>(name.size())));
    fs::path folder = fs::path(name).parent_path();
#else
    fs::path folder = fs::read_symlink("/proc/self/exe", ec).parent_path();
#endif
    for (int level = 0; level < 6 && !folder.empty(); ++level, folder = folder.parent_path())
        for (const fs::path& guides : {folder / "agents", folder / "private" / "agents"})
            if (fs::exists(guides / "README.md", ec))
                return guides;
    return {};
}

int cmdMcp(const fs::path& target, bool allowEdits, const fs::path& guides)
{
#ifdef _WIN32
    // Messages are UTF-8 lines: no CR/LF translation of the text mode.
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    std::println(stderr, "26viewer MCP server on {} ({}); waiting for a client on stdin", toUtf8(target),
                 allowEdits ? "edits allowed" : "read-only");
    mcp::Server server({target, allowEdits, VIEWER_VERSION, guides});
    server.run(std::cin, std::cout);
    return 0;
}

/// Converts files for other programs, as the Export button of the app does. `wanted`: "obj", "dds"..., for the kinds that have it.
int cmdExport(const fs::path& target, const fs::path& outDir, const std::string& filter, const std::vector<std::string>& wanted)
{
    using exporting::Kind;
    Session s;
    auto root = mount(s, target);
    if (!root) {
        std::println(stderr, "error: {}", root.error().message);
        return 1;
    }
    exporting::Formats formats;
    for (const std::string& key : wanted) {
        bool isKnown = false;
        for (const Kind kind : exporting::kKinds)
            if (std::ranges::contains(exporting::formatsOf(kind), key, &exporting::Format::key)) {
                formats.set(kind, key);
                isKnown = true;
            }
        if (!isKnown) {
            std::println(stderr, "error: nothing can be exported as .{}", key);
            return 2;
        }
    }
    std::vector<exporting::Item> items;
    for (const VfsNode* node : Vfs::collectReadable(**root))
        if (matches(*node, filter))
            items.push_back({node, node->virtualPath(), exporting::look(s.vfs, s.content, *node), {}});
    exporting::leaveOutDoubles(items);
    exporting::setTargets(items, formats);
    struct Sum {
        int converted = 0, copied = 0, failed = 0;
    };
    std::map<std::string, Sum> sums; // by extension
    for (const exporting::Item& item : items) {
        Sum& sum = sums[extensionOf(item.node->name())];
        const auto written = exporting::write(s.vfs, s.content, item, outDir, formats);
        if (!written) {
            ++sum.failed;
            std::println(stderr, "FAIL {}: {}", item.node->virtualPath(), written.error().message);
            continue;
        }
        ++(written->isConverted ? sum.converted : sum.copied);
        for (const std::string& problem : written->problems)
            std::println(stderr, "note {}: {}", item.node->virtualPath(), problem);
    }
    int failed = 0;
    for (const auto& [extension, sum] : sums) {
        std::println(".{:<14} {:>5} converted {:>5} copied as they are {:>5} failed", extension, sum.converted, sum.copied, sum.failed);
        failed += sum.failed;
    }
    return failed ? 1 : 0;
}

int cmdMedia(const fs::path& target, const std::string& filter, const fs::path& outDir)
{
    Session s;
    auto root = mount(s, target);
    if (!root) {
        std::println(stderr, "error: {}", root.error().message);
        return 1;
    }
    std::size_t banks = 0, sounds = 0, models = 0, triangles = 0, failures = 0;
    double seconds = 0;
    const auto start = std::chrono::steady_clock::now();
    for (const VfsNode* node : Vfs::collectReadable(**root)) {
        if (!matches(*node, filter))
            continue;
        const std::string ext = extensionOf(node->name());
        auto report = [&](const std::string& what) {
            ++failures;
            std::println(stderr, "FAIL {}: {}", node->virtualPath(), what);
        };
        auto source = Vfs::source(*node);
        if (!source) {
            report(source.error().message);
            continue;
        }
        const auto headerSize = static_cast<std::size_t>(std::min<std::uint64_t>((*source)->size(), 4096));
        auto header = (*source)->read(0, headerSize);
        if (!header) {
            report(header.error().message);
            continue;
        }
        if (const SoundBankFormat* format = s.content.findSoundBankFormat(ext, *header)) {
            auto bank = format->open(*source);
            if (!bank) {
                report(bank.error().message);
                continue;
            }
            ++banks;
            const auto infos = (*bank)->sounds();
            const auto names = audio::soundFileNames(infos);
            for (std::size_t i = 0; i < infos.size(); ++i) {
                auto clip = (*bank)->decode(i);
                if (!clip) {
                    report(std::format("{}: {}", infos[i].name, clip.error().message));
                    continue;
                }
                if (clip->frames() != infos[i].frames)
                    report(std::format("{}: decoded {} frames, header says {}", infos[i].name, clip->frames(),
                                       infos[i].frames));
                ++sounds;
                seconds += clip->seconds();
                if (!outDir.empty()) {
                    const fs::path dest = outDir / sanitizeRelativePath(node->virtualPath()) / toPath(names[i] + ".wav");
                    if (auto ok = writeFile(dest, audio::encodeWav(*clip)); !ok)
                        report(ok.error().message);
                }
            }
        } else if (const MeshDecoder* decoder = s.content.findMeshDecoder(ext, *header)) {
            auto data = s.vfs.read(*node);
            auto mesh = data ? decoder->decodeWith(*data, s.vfs.decompileContext(*node))
                             : Result<Mesh>(std::unexpected(data.error()));
            if (!mesh) {
                report(mesh.error().message);
                continue;
            }
            ++models;
            triangles += mesh->triangleCount();
            if (mesh->emptyBuffers)
                report(std::format("{} vertex or index buffer(s) with nothing in them, which the game can't load",
                                   mesh->emptyBuffers));
            if (!outDir.empty())
                if (const auto ok = exporting::writeModel(*mesh, mesh::objPath(outDir / sanitizeRelativePath(node->virtualPath())), "obj"); !ok)
                    report(ok.error().message);
        }
    }
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start);
    std::println("{} bank(s), {} sound(s), {:.0f} min of audio; {} model(s), {} triangles; {} failure(s) in {:.1f}s",
                 banks, sounds, seconds / 60.0, models, triangles, failures, ms.count() / 1000.0);
    return failures ? 1 : 0;
}

} // namespace

int main(int argc, char** argv)
{
    const auto args = utf8Arguments(argc, argv);
    if (args.size() < 2)
        return usage();
    const std::string& cmd = args[1];
    auto arg = [&](std::size_t i) { return i < args.size() ? args[i] : std::string{}; };

    if (cmd == "games")
        return cmdGames();
    if (cmd == "addon")
        return cmdAddOn({args.begin() + 2, args.end()});
    if (args.size() < 3)
        return usage();
    if (cmd == "info")
        return cmdInfo(toPath(args[2]));
    if (cmd == "list")
        return cmdList(toPath(args[2]), arg(3));
    if (cmd == "verify")
        return cmdVerify(toPath(args[2]));
    if (cmd == "extract" && args.size() >= 4)
        return cmdExtract(toPath(args[2]), toPath(args[3]), arg(4));
    if (cmd == "backup")
        return cmdBackup(toPath(args[2]));
    std::vector<std::string> plain(args.begin() + 2, args.end());
    const bool anyway = std::erase(plain, "--anyway") > 0;
    if ((cmd == "add" || cmd == "remove" || cmd == "mkdir") && plain.size() >= 2)
        return cmdChange(cmd, plain, anyway);
    if (cmd == "rename" && plain.size() == 3)
        return cmdChange(cmd, plain, anyway);
    if (cmd == "create") {
        // "<archive on the disk>/<path>": inside that one.
        std::error_code ec;
        for (fs::path above = toPath(plain[0]).parent_path(); !above.empty(); above = above.parent_path()) {
            if (fs::is_regular_file(above, ec))
                return cmdChange(cmd, plain, anyway);
            if (above == above.parent_path())
                break;
        }
        return cmdCreate(toPath(plain[0]));
    }
    if (cmd == "compact")
        return cmdCompact(toPath(plain[0]));
    if (cmd == "copy-to-mods")
        return cmdCopyToMods(toPath(plain[0]));
    if (cmd == "pack" && plain.size() == 2)
        return cmdPack(toPath(plain[0]), toPath(plain[1]));
    if (cmd == "textures" && plain.size() == 2)
        return cmdTextures(toPath(plain[0]), toPath(plain[1]));
    if (cmd == "decompile")
        return cmdDecompile(toPath(args[2]), arg(3), args.size() >= 5 ? toPath(args[4]) : fs::path{});
    if (cmd == "export" && plain.size() >= 2) {
        std::vector<std::string> wanted;
        for (auto as = std::ranges::find(plain, "--as"); as != plain.end(); as = std::ranges::find(plain, "--as")) {
            if (as + 1 == plain.end())
                return usage();
            wanted.push_back(toLower(as[1]));
            plain.erase(as, as + 2);
        }
        return plain.size() < 2 ? usage() : cmdExport(toPath(plain[0]), toPath(plain[1]), plain.size() > 2 ? plain[2] : std::string{}, wanted);
    }
    if (cmd == "media")
        return cmdMedia(toPath(args[2]), arg(3), args.size() >= 5 ? toPath(args[4]) : fs::path{});
    if (cmd == "mcp") {
        bool allowEdits = false;
        fs::path guides = agentsFolder();
        for (std::size_t i = 3; i < args.size(); ++i) {
            if (args[i] == "--allow-edits")
                allowEdits = true;
            else if (args[i] == "--guides" && i + 1 < args.size())
                guides = toPath(args[++i]);
            else
                return usage();
        }
        return cmdMcp(toPath(args[2]), allowEdits, guides);
    }
    if (cmd == "hash" && args.size() >= 4)
        return cmdHash(toPath(args[2]), args[3]);
    if (cmd == "font" && args.size() >= 4)
        return cmdFont(toPath(args[2]), args[3], args.size() >= 5 ? toPath(args[4]) : fs::path{}, arg(5));
    if (cmd == "replace" && args.size() >= 5)
        return cmdReplace(toPath(args[2]), args[3], toPath(args[4]), std::ranges::contains(args, "--anyway"));
    return usage();
}
