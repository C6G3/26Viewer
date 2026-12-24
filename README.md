# 26Viewer

A modern, modular **game archive viewer** for Windows, written in C++23 with Qt 6.
Pick a game, point it at the install folder, and browse every packed and loose
file — with texture previews, a hex view, chunk-structure inspection
and bulk extraction.

Supported are **Blur** (Bizarre Creations, 2010) and **Grand Theft Auto V** (Rockstar
Games, 2015) with its archives, models, textures, sounds and data. The code is split
so that everything not specific to one game — archive abstractions, the virtual file
system, image decoders, the UI — is shared by every game module.

| Dark (follows Windows) | Light |
|---|---|
| ![Dark mode](docs/images/screenshot-dark.png) | ![Light mode](docs/images/screenshot-light.png) |

## Features

- **Game picker** at start-up: choose a game, browse to its folder, the app
  checks it really is that game's install (the game then shows its own icon)
  and remembers it.
- **Explorer-style browsing**: the tree on the left
  shows the install (with the game's own icon) and every archive opens like a
  folder; the list on the right shows what's inside the selected folder or
  archive. **Double-click** (or `Enter`) enters a folder or opens a file;
  **Backspace** goes up. The path bar above the list is clickable, and **search**
  (`Ctrl+F`) finds files anywhere below the open folder. *View ▸ Go to Path…*
  (`Ctrl+L`) jumps to a path you type or paste, with suggestions as you type.
  *File ▸ Open Recent* lists the last games, archives and folders. *View ▸ Show
  Files in Tree* switches the tree between everything and folders/archives only.
- **Always up to date**: when another program adds, changes, renames or deletes something in the
  open folders, the tree, the list and the open windows follow within a moment. Only the place where
  it happened is read again, not the whole game. A model you export from Blender again shows up in its
  preview with the camera where you left it. The round arrow above the list (`F5`) refreshes the
  open folder by hand; *View ▸ Refresh Automatically* turns the rest off.
- **Preview windows**: each file opens in its own window (several at once, any
  monitor) with Preview / Structure / Hex / Properties tabs and a toolbar for
  per-file tools (Show in List, Extract, Replace — or drop a file on the window).
- **Open alongside the game**: *Open Archive…* and *Open Folder…* add archives of
  that game, or any folder (a mod workspace, say), as extra entries at the top
  of the tree. Each game remembers its extras for next time; right-click one ▸
  *Close* to remove it.
- **Previews**: textures (DDS, BC1–BC5, BC7, raw D3D formats, Blur `.texture`, GTA V `.ytd`) with
  R/G/B/A channel toggles, mip level and cube face pickers and Save PNG. Packs of textures show as a
  *Grid*, whose tiles keep the size you set however many there are, or as a *List* with size, format and
  memory; double-click one to see it large. *Checkerboard* puts a pattern behind what is see-through. Text,
  a fast hex view (select and copy as hex / C array / text, go to offset, find
  bytes or text, the 8/16/32-bit and float value at the cursor), a **Structure** tab for chunked formats, and a **Properties**
  tab (compression, offsets, hashes…).
  - **3D models** (Blur `.model`, GTA V `.yft` `.ydr` `.ydd` `.ybn`): orbit/pan/zoom, a parts tree to switch parts on
    and off, solid / wireframe / grid / ground shadow, and a level-of-detail picker.
    *Materials* shades parts like the game's effects (car paint in a colour you pick,
    see-through glass, lights, chrome); the textures stored in the model are listed
    (double-click to view) and exported with the `.obj` (which has UVs and normals).
    *Collision* draws the shapes the game's physics uses, see-through over the model
    (a car's wheels, doors and bumpers; a prop's boxes and cylinders).
    For GTA V the **texture packs** a model asks for (`adder.ytd`, `vehshare.ytd`…) stand at the bottom
    right, with how many of its textures come from each and what is missing; a click opens one.
  - **Whole levels** (Blur `levels/<track>/Level.levelrender` or `.levelstream`): the
    track, buildings and every placed prop in 3D (Brighton: 4.7 million triangles),
    textured as in the game (roads, buildings, signs; see-through fences and fading
    painted lines), grouped by scene node in the parts tree.
  - **Level collision** (Blur `.levelphysics`): the track, walls and each route's
    barriers in 3D, coloured by surface (tarmac, grass, sand, water, armco…).
  - **Audio banks** (Blur `.baf`): list every sound, play / loop / seek, export WAV,
    and (in Edit Mode) *Replace Sound…* with a `.wav` of your own.
  - **Videos** (Bink `.bik`): playback with an audio-track picker.
  - **Blur audio entities** (`audio/dat/*.dat`): decompiled to readable text — the
    game's sound logic (inputs, curves, rolloffs, sounds and their waves, mixers)
    with links resolved to component names; the Structure tab lists the components.
  - **Blur game data** (`gamedata/xt/*.bin`, `levels/*/actorpack.xt`): every table the
    game is tuned with as readable text — car handling (`racingphysics.bin`), vehicles,
    career, multiplayer, pickups, UI… — with text ids shown by their name and English
    text (`LocString = VEH_MOD_VIPERACR /* "Viper ACR" */`; type another name, or an id,
    to change one); `.loc` text tables with all five languages, where new texts can be
    added (a name line and its texts; 26Viewer gives it an id).
  - **GTA V** (`.rpf`): the whole install with all archives in archives, 400,000 files in
    a few seconds. Vehicles and props in 3D with their textures (also those in shared files),
    collision and detail levels; the Structure tab lists every material with its settings, the
    bones with their limits, the parts that come off, windows and lamps. Game data
    (`.ymt`, `.ymap`, `.meta`…) as XML whose values can be changed, texts (`.gxt2`), sounds
    (`.awc`) to play, export and replace.
  - **Editing decompiled files**: *Edit* on a decompiled view (game data, texts,
    audio entities, the UI font table) opens its text; change the values and *Save*
    compiles them back into the file (through Edit Mode). Names and brackets must
    stay; in game data tables lists can also get more or fewer items. A note above
    the text says what can change, and a mistake names its line.
  - **Hashes…** (Tools menu, `Ctrl+Shift+H`, or the preview toolbar): the game's names
    and numbers both ways — a text's name or English text → its id, an id → its name,
    an archive path → its `.pak` name hash and back.
  - **Text** with line numbers, find, and colour coding (XML, INI, CSV, JSON, Lua,
    shaders, QuickBMS). *Edit* opens a text editor; saving goes through Edit Mode.
- **Extraction** of a selection or everything, on a background thread with
  progress and cancel; paths are sanitised so archives can never write outside
  the chosen folder.
- **Export** (`Ctrl+Alt+E`) writes *converted* copies: sound banks → a folder of
  `.wav` files, models → `.obj` (other 3D files keep their extension:
  `Level.levelphysics.obj`), textures → `.png`, `.dds`, `.jpg` or `.bmp`
  (you choose; `.dds` keeps the game's own compressed pixels for re-importing).
- **Edit Mode**: off at every start; turning it on (`Ctrl+M`)
  asks for confirmation and shows a red **EDIT MODE** badge. Only then can you:
  - **Replace assets** with your own files — *Edit ▸ Replace…* (`Ctrl+R`), the
    toolbar button, or drag a file from Explorer onto an item. The file type must
    match; the name inside the archive never changes.
  - **Replace from Folder** (`Ctrl+Shift+R`) — many files at once: pick a folder
    laid out like the selected folder or archive (e.g. an extracted copy you
    edited); each file replaces the one at the same path. Files that are
    unchanged are left alone, and files that don't decode like the original are
    skipped and listed.
  - **Import** (`Ctrl+I`) — the reverse of Export: a folder of `.wav` files
    rebuilds a sound bank (files are matched to sounds by name; missing ones stay
    as they were), and a `.png` / `.dds` / `.jpg` / `.bmp` picture becomes a
    texture, compressed to the DXT version you pick (the game's original is the
    default) with mip-maps made like the original's.
  - **Change what an archive holds** (GTA V's `.rpf`, also inside others) — *Add Files…*,
    *Add Folder…* or drag them in from Explorer, *New Folder…*, *New Archive…*, *Rename…*
    (`F2`), *Delete…* (`Del`), and *Tidy Up Archive…* to get rid of the gaps that changes
    leave. *Save Archive As…* takes a whole archive out as one file.
  - **Leave the game's own archives alone**: before one of GTA V's is changed, 26Viewer offers a
    copy in the game's `mods` folder, where a mod loader looks first, and goes on there.
  - **Textures…** of a `.ytd`: add, rename and remove textures, and replace them with pictures
    of another size.
  - **Back up** explicitly: items in an archive without a backup show a red
    *"not backed up"* banner with a **Back Up Now** button (copies the archive
    into a `backup` folder in the game folder, e.g. `BLUR\backup\cache\root.pak`).
    Replacing offers *Back Up & Replace*; nothing is backed up behind your back.
  - **Restore Original** from the backup: on a file inside an archive it puts back
    just that file (other changes in the archive stay); on an archive or loose
    file, the whole thing.
- **Picks up where you left off**: the last game (and open folder or file) reopens at
  start-up. Toggle with *File ▸ Reopen Last Game at Startup*.
- **Settings** (*Edit ▸ Settings*, `Ctrl+,`): theme, reopen at start-up, the
  folder Extract / Export dialogs start in, how many files are extracted or
  exported at once (several in parallel by default) and the preview size
  limits. Settings live in `%APPDATA%\26Viewer\26Viewer.ini`.
- **Modern Windows UI**: Windows 11 style, light/dark mode that follows the OS
  *live* (or forced via *View ▸ Theme*), Fluent icons, dark title bar,
  per-monitor high-DPI.
- **CLI** (`26viewer-cli`) for scripted listing, verification, extraction,
  `decompile` (game data, texts, audio entities → text), `replace` (an edited
  `.txt` from `decompile` is compiled back) and `hash` (a name's ids and hashes, or
  the names behind a number).
- **AI assistant access (MCP)**: `26viewer-cli mcp` lets Claude, VS Code's
  Copilot agent mode, Cursor and other MCP clients browse, read, search and
  (only when you allow it) edit the game — see [Using it with an AI assistant](#using-it-with-an-ai-assistant-mcp).

## Supported games

| Game | Archives | Previews |
|---|---|---|
| Blur (PC) | `cache/*.pak` (2KAP v1 & v2: stored, zlib, chunked deflate) — read **and replace** | `.texture`, `.dds`, text, chunk structure of `.model`/`.level`/`.font`… |
| Grand Theft Auto V (PC, Legacy) | `.rpf` (RPF7: open, AES and NG, archives in archives) — read, **replace, add, rename, delete, make new ones** | `.yft` `.ydr` `.ydd` `.ybn` models and collision, `.ytd` textures (also changed and made), `.ymt` `.ymap` `.ytyp` `.meta` data, `.gxt2` texts, `.awc` sounds. Not yet: animations, paths, scripts, shaders, sound settings, and models of the Enhanced edition |

Format notes live in [docs/formats/](docs/formats/). GTA V support stands on the shoulders of
[CodeWalker](https://github.com/dexyfex/CodeWalker) — see [Credits](#credits). The keys for its archives are
found in your own copy of the game; 26Viewer contains none.

## Quick start

**Just use it:** the [Releases](https://github.com/C6G3/26Viewer/releases) page has two files; one is enough.

- `26Viewer-…-setup.exe` installs it for you: no administrator needed, a Start menu entry, and it can be uninstalled like
  any other program.
- `26Viewer-….zip` has the same without installing: unpack it anywhere and start `26Viewer.exe`.

Windows may say that it doesn't know the program, because it isn't signed: *More info ▸ Run anyway*.

**Build it yourself:** this requires [MSYS2](https://www.msys2.org/) (UCRT64). Full instructions, including
the one-line package install, are in [docs/BUILDING.md](docs/BUILDING.md).

```bash
cmake --preset release
cmake --build --preset release
ctest --preset release
cmake --install build/release      # self-contained app in dist/release/
```

Run `build/release/bin/26Viewer.exe` (or `dist/release/26Viewer.exe`).

### Command line

```bash
26viewer-cli games
26viewer-cli info    "F:/Games/BLUR/cache/root.pak"
26viewer-cli list    "F:/Games/BLUR" texture
26viewer-cli verify  "F:/Games/BLUR"
26viewer-cli extract "F:/Games/BLUR/cache/root.pak" out/ graphics/textures
26viewer-cli backup  "F:/Games/BLUR/cache/root.pak"
26viewer-cli replace "F:/Games/BLUR/cache/root.pak" graphics/textures/flags/amboyflag.texture my_flag.texture
26viewer-cli hash    "F:/Games/BLUR" VEH_MOD_VIPERACR
26viewer-cli mcp     "F:/Games/BLUR"
```

GTA V's archives can also be filled and changed (paths go on inside archives: `dlc.rpf/x64/vehicles.rpf`):

```bash
26viewer-cli create "mods/update/x64/dlcpacks/mycar/dlc.rpf"
26viewer-cli create "mods/update/x64/dlcpacks/mycar/dlc.rpf/x64/vehicles.rpf"
26viewer-cli add    "mods/update/x64/dlcpacks/mycar/dlc.rpf" mycar.yft x64/vehicles.rpf
26viewer-cli rename "dlc.rpf" x64/vehicles.rpf/mycar.yft mycar_hi.yft
26viewer-cli remove "dlc.rpf" x64/vehicles.rpf/old.yft
26viewer-cli compact "dlc.rpf"
26viewer-cli pack   "my mod" dlc.rpf              # a folder; x64/vehicles.rpf in it becomes an archive in it
26viewer-cli textures "my pictures" mycar.ytd
26viewer-cli copy-to-mods "G:/Grand Theft Auto V/x64e.rpf"
```

> **Modding note (Blur):** replaced files are written with the same checksums
> the game computes. Changed models and menu pictures (`root.pak`) work in the
> game. `gamedata*.pak` (names, colours, handling) are signed (`.sig`), and
> version 1.2 checks that signature: as far as its program can be read, it
> refuses a changed one. *Restore Original* undoes a change.

The GUI also accepts a path (`26Viewer.exe F:\Games\BLUR`), and
`--select <virtual path> --theme dark --edit-mode --screenshot out.png` for scripted UI captures.

### Using it with an AI assistant (MCP)

`26viewer-cli mcp <game dir>` is a [Model Context Protocol](https://modelcontextprotocol.io)
server: an AI assistant starts it in the background and calls its tools to work
on the game for you ("find every file that mentions the Viper", "what is text
0xd2266d99?", "rename the Viper to My Viper").

| Tool | What it does |
|---|---|
| `overview` | The game, its archives and how many files of each kind |
| `list_files` | Files under a folder, filtered by name (`*` works: `audi*.model`) |
| `read_file` | A file as text (game data decompiled, numbered lines), or its first bytes in hex |
| `search_text` | Search the text of every text/data file |
| `lookup` | Names ↔ text ids and archive path hashes (same as *Tools ▸ Hashes…*) |
| `model_info` | A model's hierarchy, parts, materials and textures |
| `structure` | Everything in a file as a tree: materials with their settings, bones, collision, lamps… |
| `export_model` | A model as `.glb` with its parts, materials and pictures, for Blender |
| `pictures` | The pictures in a file (menu, badges, model textures): lists them, or writes them out as PNG |
| `extract` | Copy files out to a folder |
| `check_model` | Compares a finished model with the one it replaces and lists what is missing or odd |
| `make_textures` | A texture file (`.ytd`) from the pictures in a folder |
| `make_archive` | An archive (`dlc.rpf`) from a folder, with the archives in it |
| `backup` · `edit_text` · `replace_file` · `replace_picture` · `restore_file` | Only with `--allow-edits` (below) |
| `add_files` · `new_in_archive` · `rename` · `remove` · `copy_to_mods` | The same, for GTA V's archives. Its own ones are refused: the assistant has to work on a copy in `mods` |

Most reading tools also take `other_folder`: another game's install, a mod or the
`backup` folder. So one server can read from one game and write to another.

**Edits are off by default.** Add `--allow-edits` to offer the writing
tools. Even then nothing is written until the archive has a backup — the
assistant has to call `backup` first, exactly like Edit Mode in the app.
`restore_file` puts a single file back from that backup.

The easiest way: in the app, open **Tools ▸ AI Assistant (MCP)…**. It shows the
server program and the open game, the ready-made settings below for each
assistant (with Copy buttons and an *Allow edits* checkbox) and a **Test
Connection** button that starts the server and lists its tools.

By hand: use the full path of the CLI in `dist/release/` (after `cmake --install build/release`).

**Claude Code** (one command, in a terminal):

```bash
claude mcp add 26viewer -- "F:/project 2/26Viewer/dist/release/26viewer-cli.exe" mcp "F:/Games/BLUR"
```

**Codex** — add this to `config.toml` in the folder `.codex` of your user folder:

```toml
[mcp_servers.26viewer]
command = "F:/project 2/26Viewer/dist/release/26viewer-cli.exe"
args = ["mcp", "G:/Grand Theft Auto V"]
tool_timeout_sec = 600
```

**Claude Desktop** — *Settings ▸ Developer ▸ Edit Config* opens
`claude_desktop_config.json`; add:

```json
{
  "mcpServers": {
    "26viewer": {
      "command": "F:/project 2/26Viewer/dist/release/26viewer-cli.exe",
      "args": ["mcp", "F:/Games/BLUR"]
    }
  }
}
```

**VS Code** (Copilot agent mode) — `.vscode/mcp.json` in your workspace:

```json
{
  "servers": {
    "26viewer": {
      "type": "stdio",
      "command": "F:/project 2/26Viewer/dist/release/26viewer-cli.exe",
      "args": ["mcp", "F:/Games/BLUR"]
    }
  }
}
```

Add `"--allow-edits"` to `args` to let it change files. Restart the assistant
after changing its configuration.

## Project layout

```
26Viewer/
├─ CMakeLists.txt, CMakePresets.json   build entry points
├─ CLAUDE.md, AGENTS.md   notes for assistants that work on 26Viewer
├─ cmake/            build helpers (warnings, game module selection, deployment)
├─ src/
│  ├─ core/          game-agnostic library (no Qt): archives, VFS, decoders, registries
│  ├─ games/
│  │  ├─ blur/       Blur module: PAK reader, chunk files, textures
│  │  ├─ gta5/       GTA V module: RPF archives, models, textures, sounds, game data
│  │  └─ shared/     what several games have in common (rage: Rockstar's engine)
│  ├─ mcp/           MCP server for AI assistants (26viewer-cli mcp)
│  ├─ cli/           26viewer-cli
│  └─ app/           Qt 6 desktop application
├─ resources/        icons
├─ tests/            Catch2 unit tests (synthetic archives, no game data needed)
├─ tools/
│  ├─ research/      Python prototypes used to reverse-engineer formats
│  └─ icongen/       build-time SVG → .ico renderer for the .exe icon
├─ docs/             architecture, building, roadmap, format specs
├─ build/            (generated, git-ignored)
└─ dist/             (generated, git-ignored) deployable app folders
```

Read [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) for how the pieces fit, and
[docs/ROADMAP.md](docs/ROADMAP.md) for what comes next.

## Adding a game

1. Create `src/games/<name>/` with a `CMakeLists.txt` building `viewer_game_<name>`.
2. Implement `viewer::Game` and `void viewer::games::<name>::registerModule(GameRegistry&)`.
3. Add `<name>` to `VIEWER_GAMES` (`cmake --preset release -DVIEWER_GAMES="blur;gta5;<name>"`).

The step-by-step version is in [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md#adding-a-game).

## Credits

GTA V support would not exist without the people who worked out its formats over the years:

- [CodeWalker](https://github.com/dexyfex/CodeWalker) by dexyfex and contributors: the layouts of nearly all of
  GTA V's files, the names behind its hashes, and the tables of its cipher.
- Neodymium's gta-toolkit (MIT): the cipher of GTA V's archives.
- [Sollumz](https://github.com/Sollumz/Sollumz): models and materials; its reader was used to check ours.
- [bcdec](https://github.com/iOrange/bcdec) by Sergii Kudlai (MIT / public domain): the tables for reading BC7.
- [vicerpf](https://github.com/0x000NULL/vicerpf) by Ethan Aldrich (MIT): more file formats of the same engine.

The code here is our own; the formats are described in [docs/formats/](docs/formats/).

## Legal

This tool reads files from games you own. It contains no models, pictures, sounds or keys of any game; never commit
extracted assets to the repository. For GTA V it does contain a list of names, and tables for opening the archives
that are of use only with the key in your own copy of the game.

Changed archives of GTA V are for single player with a mod loader. Going online with them can get you banned.

The code of 26Viewer is under the [MIT License](LICENSE). The released app comes with Qt, FFmpeg and other libraries,
each under its own licence (LGPL, GPL and others): the folder `licenses` in it lists them, with links to their source code.
