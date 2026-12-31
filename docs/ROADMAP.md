# Roadmap

A step-by-step plan for growing 26Viewer from a Blur archive browser into a
multi-game asset viewer. Each phase leaves the app shippable. Tick boxes as you go.

---

## Phase 0 — Foundations ✅

- [x] Repository layout: `src/{core,games,cli,app}`, `tests/`, `docs/`, `tools/`, `cmake/`, git-ignored `build/` + `dist/`
- [x] CMake 3.25+ with presets (`debug`, `release`), C++23, strict warnings
- [x] Build-time game selection (`VIEWER_GAMES` → generated `registerBuiltinGames()`)
- [x] Core library without Qt: `Result<T>`, `BinaryReader`, `RandomAccessFile`, compression, `Archive`/`ArchiveFormat`, `ContentRegistry`, `Game`/`GameRegistry`, `Vfs`
- [x] Catch2 tests (synthetic archives, no game data needed)

## Phase 1 — Blur archives ✅

- [x] Reverse-engineer 2KAP v1/v2 (name XOR, 32/40/64-byte entries, stored/zlib/chunked)
- [x] Verified on all 6,070 packed files; byte-compared against a QuickBMS dump
- [x] Format documented in `docs/formats/blur.md`, Python reference in `tools/research/`

## Phase 2 — Desktop app MVP ✅

- [x] Game picker with install detection and remembered paths
- [x] Tree of install folder + archives, sorting, debounced recursive filter
- [x] Preview tabs: image, text, structure, hex, properties (background loading)
- [x] Extraction with progress/cancel, path sanitising
- [x] Light/Dark/System theme (live OS following), Windows 11 style, SVG type icons
- [x] CLI: `games`, `info`, `list`, `verify`, `extract`
- [x] Self-contained `dist/` via `cmake --install`

## Phase 3 — Polish & GitHub release (next)

1. [x] Choose a license, add `LICENSE` (MIT)
2. [x] `git init`, first commit, push to https://github.com/C6G3/26Viewer
   - [x] Confirm the CI workflow (`.github/workflows/build.yml`) passes on GitHub Actions
3. [x] Windows resources: `.ico` app icon (rendered from SVG at build time by `tools/icongen`) + VERSIONINFO
4. [x] Reopen the last game + selection at start-up (settings in `%APPDATA%\26Viewer\26Viewer.ini`)
   - [x] Recent games / archives / folders menu (File ▸ Open Recent, ten entries, missing ones greyed)
4a. [x] Explorer-style browsing: folder/archive tree → contents list → double-click to preview,
   Backspace back, clickable path bar, search within the open folder, Properties (`Alt+Enter`)
   - [x] Previews open in their own windows (toolbar for per-file tools, drop-to-replace)
   - [x] Game's .exe icon on the tree's top node, and in the game picker once the folder is right;
     optional files in the tree
   - [x] Open archives / any folder alongside the game (extra top-level entries, remembered per game)
   - [x] Per-file Export / Import buttons in the preview window
   - [x] Per-file tools in the preview window: image channels, mip selector (item 7)
4b. [x] Replace assets in place (dialog, toolbar, drag & drop), Restore Original
   - [x] Edit Mode toggle (confirmation, status badge) gating all writes
   - [x] Explicit backups: red "not backed up" banner + Back Up Now; no automatic backups
   - [x] Backups kept in `<game>/backup/` (same layout; old `.bak` files still recognised);
     Restore Original on a file inside an archive puts back just that file
   - [x] Test replaced Blur files in-game, normal archives: a car model edited in Blender works
   - [x] Every archive of Blur tried in the game with a change in it (`docs/formats/blur.md`, "Writing"): five
     count, the game closes itself with a changed `gamedata.pak` and ignores `gamedata_boot.pak`. Those two are
     read-only now, with the reason above them
   - [x] Batch replace: Edit ▸ Replace from Folder (`Ctrl+Shift+R`) matches a folder laid out like the
     selected folder / archive by path; unchanged files left alone, suspect files skipped and listed
5. [x] Path bar above the list (clickable breadcrumb) and View ▸ Go to Path… (`Ctrl+L`): type or paste
   a path (backslashes, a full disk path into the game folder), suggestions as you type
6. [x] Hex view: cursor and selection (mouse, Shift+arrows), copy as hex / C array / text, go to offset
   (`Ctrl+G`; decimal or hex), find bytes or "text" (`Ctrl+F`, `F3`), value read-out at the cursor
7. [x] Image view: channel toggles (R/G/B/A; one alone shows as grey, Ctrl+click solos), mip level and
   cube face pickers (stored levels decoded on demand), Save PNG of exactly what is shown
8. [x] Export converted formats (sound banks → .wav folders, models → .obj, textures →
   .png/.dds/.jpg/.bmp) and Import back (.wav folder → bank, picture → texture with DXT1/3/5
   or uncompressed, the original format by default; DXT encoder in core)
   - [x] One window for all formats, which says beforehand what is only copied; models as `.glb` or as `.obj` with `.mtl` and
     textures; drawings as `.svg`, fonts as `.ttf`. Tried with every file in Blur's own archives (0.12.0)
   - [ ] `.cycle` and `.skeleton` along with a model (`.glb` can hold both)
9. [x] Parallel extraction: four files at once (boot.pak 3.2 s → 1.3 s); Export two at once, files of
   4 MB or more (levels) alone so memory stays bounded (boot.pak export 42 s → 23 s); output identical
10. [x] Settings dialog (Edit ▸ Settings, `Ctrl+,`): theme, reopen at start-up, the folder save dialogs start
    in, files extracted / exported at once, preview size limits
11. [x] Release workflow: tag `vX.Y.Z` → CI checks it matches the version, builds, tests, packages `dist/` → zip
    attached to a GitHub Release with generated notes (docs/BUILDING.md, "Making a release")
12. [x] Updates: *Updates* in the menu bar lists the releases on GitHub with what is new in each, downloads the newest one and
    installs it, also by itself if the user wants that (docs/ARCHITECTURE.md, "Updates")
13. [x] Nothing looks as if it hangs: a popup for whatever takes a moment, and no long work in the thread of the windows. Measured with the
    game and the graphics card (`tests/app/test_waiting.cpp`): a track froze the window for 3.2 s, now for 0.1 s (0.12.0)
14. [x] Several windows: none stays in front for good, the menu *Window* lists them and brings one to the front (0.12.0)
15. [ ] A picture of a whole track takes a laptop's graphics card 0.13 s: coarser shapes for what is far away
16. [ ] Seen once in 151 rounds and never again: `"Views in 3D come and go at any moment"` didn't end (seed 8, under gdb, with the PC's own
    graphics card). Where to look first: `Application::letWindowsGoFirst()` waits up to 0.1 s at each of a track's 3,000 steps, and the window may be
    waiting for the driver just then

## Phase 4 — Deeper Blur support

> Paused (2026-10-14) after Phase 3. When it resumes, the focus is DLC-style content: add new
> files to archives (item 8), add new textures to a model, content deletion, and whether a
> whole new car can be added.

1. [x] Levels: `.levelrender` + `.levelstream` (`ARCH`) decoded; every track opens in the 3D
   viewer (static world + placed props, all 19 levels)
   - [x] Level textures (texture blocks, mip chains rebuilt from levels 0–9, the render
     file's own textures), alpha from the game's render states, vertex alpha for decals
   - [x] Lightmaps (`g_tLightmap`; coordinates in TEXCOORD0.zw) with the game's own formula
     (its MaterialLOD pass); the frame's tone mapping / colour grading isn't reproduced
   - [ ] The ocean, detail layers, normal/specular maps
   - [ ] `Level.level` (adverts, navigation data, build log) as text
2. [x] `.model` geometry: vertex/index buffers, all LODs, shadow hulls (see docs/formats/blur.md); next: part names, materials, UVs
3. [x] 3D preview: orbit camera, parts tree, solid/wireframe/grid/shadow, LOD picker (OpenGL)
   - [x] Real normals and UVs; material look per effect (paint colour, glass, lights, chrome); embedded textures listed and exported
   - [x] Material values (which texture each material uses) → textured rendering, cars
     included (texture table recovered from Blur.exe)
   - [x] Skinned characters: decode `.skeleton` so heads/hands sit on their bones
   - [x] Animation player for every model: `.cycle` decoding (all 805 in `root.pak`), skinned
     and rigid parts (vehicles, props), play/reverse/step/speed/timeline, picker tree showing
     only animations that fit the model's skeleton
   - [x] Studio lighting like the game's: key and fill lights, sky/ground ambient,
     per-material highlights; paint, chrome and glass mirror a panorama (built in, or a
     picture of one's own)
   - [ ] Translate the game's effects (`shaders-speed.pak`) for an exact match
   - [ ] Add new textures to a model (insert into the scene stream, texture table and
     material values; the per-texture ID is the exporter's, so a new one needs an unused value)
   - [x] Collision: a model's `Coll` shapes drawn over it ("Collision"); `.levelphysics`
     opens in the 3D viewer, coloured by surface material, one route layout at a time
4. [x] `.baf` `BANK` audio → WAV export and playback (Qt Multimedia); import WAV folders and
   replace single sounds (ADPCM encoder; every game bank rebuilds byte for byte)
4b. [x] Bink `.bik` video playback (Qt Multimedia FFmpeg backend), audio track picker
4c. [x] Text viewer/editor: colour coding (XML, INI, CSV, JSON, Lua, shaders, QuickBMS), encodings round-trip, saving through Edit Mode
4d. [x] Audio entities (`audio/dat/*.dat`, JBOA) decompiled to text (preview, Export, CLI);
   [x] edited numbers compile back; next: name the fields per component type
5. [x] Data tables (`.bin`, `.xt` "Flask" packs incl. car handling; `.loc` texts) → decompiled text
   - [x] Editable: Edit on any decompiled view; Save compiles the values back (core `TextEdit`)
   - [x] Longer/shorter lists in data tables (new items copy the last one, with its linked objects)
   - [x] Text ids shown and typed as names (`VEH_MOD_VIPERACR`); new texts added to `.loc` tables
   - [x] Hashes window / `26viewer-cli hash`: text names, ids and archive path hashes both ways
   - [ ] New or deleted records; first item of an empty list of links
   - [x] Test edited gamedata in-game: the game doesn't take it (Phase 3, 4b)
   - [ ] `.aid` AI route data
6. [x] UI files (`cache/root.pak/ui/`): `.ipf` vector layouts (75: icon sheets, HUD, minimaps
   — drawn as pictures, items side by side with their names), `ui_font_eur.dat` (font atlas
   table, as text)
   - [x] `.bpr` (`2RZB`) UI texture packs (4, ~300 textures): contact-sheet preview,
     Textures… window to browse / export / replace
   - [x] `.pf` fonts (5): vector outlines; preview with your own sample text ("The quick
     brown fox…") at four sizes and every character in a grid
   - [x] `.ttf`, `.otf`, `.woff`… shown the same way, and imported: as `.pf`, or onto the letter sheets that most texts are drawn with
   - [x] `.bpr` packs written anew: pictures of any size, new ones, other names
   - [x] An imported font seen in the running game (31 Dec 2026)
7. [x] PAK hashes (recovered from Blur.exe, see docs/formats/blur.md): digest = SHA-1(stored),
   content hash = Σ ~CRC-32 per 32 KiB block, name hash = ~CRC-32 of the lower-case `\path`
8. [ ] Add new files to archives (full repack: grow name table + file table, keep entries sorted by name hash)
9. [x] MCP server (`26viewer-cli mcp`, `src/mcp/`): AI assistants list, read (decompiled), search,
   look up hashes, inspect models and extract; `--allow-edits` adds backup / edit_text / replace_file
   (writes still need a backup). Own small JSON reader/writer in core (`viewer/core/Json.hpp`)
   — app: *Tools ▸ AI Assistant (MCP)…* shows the settings for Claude Code / Codex / Claude Desktop / VS Code to copy,
   and tests the connection
   - [x] For conversions: `guide` and `reference` (below), `export_model` (`.glb` with parts, tree and
     pictures), `check_model` (a new model against the one it replaces), `restore_file`, `other_folder`
     (read from a second game or mod), several edits in one go and within given lines, `pictures` and
     `replace_picture` (single pictures in a `.bpr` pack)
10. [x] Mod cars without losing an ordinary one: the plugin [BlurAddOns](https://github.com/C6G3/BlurAddOns), a project
    of its own, has the game read add-ons from its folder `addons`, loose or as one `.pak`
    - [x] Model, class and choice before a race (raced on 24 Dec 2026)
    - [x] Its name, logo, picture, handling and sound in the running game (24 Dec 2026)
    - [ ] A picture for every car, no longer only for 5: built, tried with 100 outside of the game only
    - [ ] The choice of cars in split screen: built, not tried in the game yet
    - [ ] Shared with the other players in a network: built, tried with two programs on one PC only
11. [x] Cars, tracks and skins in one file (`.blurcar`, `.blurmap`, `.blurskin`, as Blur Map Builder writes them) shown as
    what they are, with their stats and what they replace; in the app, the CLI and the MCP server
    - [x] They open like folders: the models, pictures, sounds and texts in them can be looked at, taken out and edited;
      a button shows the finished car or track
    - [x] The pictures in a `.glb` model: browse, export, replace
    - [x] Cars with their own body, fitted as in the game, on the wheels of the game's car they name, rims and all
    - [ ] The rims on the game's own cars, too: they are files of their own (`models/vehicles/wheels`)
    - [x] Tracks: road, bridges, branches, hills, ramps, objects, power-ups; the road checked against the map builder's code
    - [ ] The sky, pictures on the road, and what the map builder adds by itself (lamps, arrow boards, arches)
    - [x] Power-up icons (`.blurpowerups`) and music packs (`.blurmusic`, of Blur Music Modder): shown, played, edited, their
      descriptions kept in step
12. [x] Addon Tools, while a game with add-ons is open (`core/AddOns.hpp`)
    - [x] An add-on's folder becomes a `.pak` and back, from the list, for the one that is open, or from anywhere
    - [x] A `.blurcar` becomes an add-on: body, wheels, stats, logo, picture, engine; its own recordings are heard in a race. Driven in
      the game on 27 Dec 2026. Many at once since 0.8.0
    - [x] The picture for the menus: taken again of what is in an add-on now, in any paint and with any reflections, or as a
      silhouette (`CarPicture`, `CarSilhouette`, `AddOnPicture`)
    - [x] The sound for the showroom: made of any engine as it is played in a race, or of a recording (`EngineSound`, `AddOnSound`)
    - [x] A new add-on from one of the game's cars or from another add-on, with a file or a description for everything one can
      add. Raced on 27 Dec 2026, the copy beside its original in a network of two
    - [ ] Tracks: not planned, Blur Map Builder does that well

## Phase 5 — Multi-game platform

1. [ ] Promote the Bizarre chunk format to `src/games/shared/bizarre/` when a second Bizarre game arrives
2. [x] Add a second game module (proves the abstractions; adjust interfaces where they leak): GTA V, see below.
   Decoders are told the name of the file they decode (`DecompileContext::fileName`), hash tools the paths of files
   outside archives (`HashToolContext::loosePaths`)
3. [ ] Global search across all archives (name + extension + category filters)
4. [ ] "Merged view": overlay all archives by virtual path (how the game sees them)
5. [ ] Optional runtime plugins (DLL game modules loaded from `plugins/`) behind the same `Game` interface
6. [ ] Localisation via Qt Linguist (`tr()` is already used throughout)

## Phase 5a — Grand Theft Auto V (archives, viewing, editing ✅)

> Built from what CodeWalker, Neodymium and Sollumz have published, in our own C++. Formats and what was
> checked on a real install: `docs/formats/gta5.md`.

1. [x] Module `src/games/gta5`, with `src/games/shared/rage` for what games of the same engine share; the game is found
   through the registry and the usual folders, its key in its own program
2. [x] Archives (`.rpf`, RPF7): open, AES, NG; archives in archives as folders
   - [x] Replace, add, rename, delete, new folders and archives, tidy up; also inside others
   - [x] A folder becomes an archive with archives in it (`x64/vehicles.rpf`), as extracting unpacks them
   - [x] In the app (menus, drag and drop, `F2`, `Del`), the CLI and the MCP server
   - [x] The game's own archives: a copy in its `mods` folder instead
   - [ ] A changed archive tried in the game itself
3. [x] Models (`.yft`, `.ydr`, `.ydd`) with textures from wherever they are, bones, detail levels, wheels, lamps,
   windows; collision (`.ybn` and in models); the Structure tab lists all of it
   - [x] The texture packs a model asks for, listed in the 3D view; tuning parts take those of their vehicle
   - [ ] Models of the Enhanced edition
   - [ ] Writing models: Sollumz does that in Blender
4. [x] Textures (`.ytd`): BC7 in core; add, rename, remove, other sizes, new files from a folder of pictures
   - [x] Packs as a grid or a list, a checkerboard only when it is wanted
5. [x] Game data (META, PSO, RBF) as XML, values can be changed; texts (`.gxt2`) with new lines
   - [ ] Lists in binary data that get longer or shorter
6. [x] Sounds (`.awc`): play, export, replace single ones
   - [ ] Replace long sounds with several channels, and speech
   - [ ] Sound settings (`.rel`)
7. [ ] Animations (`.ycd`), paths (`.ynd`, `.ynv`), compiled shaders, scripts

## Phase 6 — Modding (stretch)

1. [ ] Archive writing (repack 2KAP) once hashes are understood
2. [x] Replace-file workflow with backups
   - [x] Changes on the disk show by themselves, and with `F5`; only what is different is read again
3. [ ] Diff two installs / two archive versions

---

### Modern C++ / UI techniques used (and where)

| Technique | Where |
|---|---|
| `std::expected` error handling | `core/Error.hpp`, everywhere |
| `std::span`, `std::byte`, ranges, `std::format`/`std::print` | core, CLI |
| Positional, lock-free concurrent file reads | `core/RandomAccessFile.cpp` |
| Interfaces + registries instead of `if (game == …)` | `ContentRegistry`, `GameRegistry` |
| Code generation for module registration | `cmake/Games.cmake` |
| `QtConcurrent::run` + `QFutureWatcher`/`QPromise` (progress, cancel) | `MainWindow`, `PreviewPane`, `Extractor` |
| Generation counters to drop stale async results | `PreviewPane` |
| `QStyleHints::setColorScheme` / `colorSchemeChanged` (live dark mode) | `app/Theme.cpp` |
| Palette-driven custom painting | `HexView`, `ImageCanvas` |
| Fluent theme icons (`QIcon::ThemeIcon`) + SVG resources | `app/Icons.cpp` |
| Off-screen rendering for scripted screenshots | `app/main.cpp --screenshot` |
