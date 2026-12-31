---
name: add-game-module
description: Step-by-step recipe for adding support for a new game to 26Viewer (module folder, Game class, archive formats, decoders, CMake registration, tests, docs). Use when the user wants another game supported or a new archive/file format wired in.
---

# Adding a game module

First the rule before all others (`CLAUDE.md`, "26Viewer stands on its own"): build what was asked for and nothing besides, change only the game's own
files that the action is about, and connect with another program or mod only when the user asked for that one.

Read `docs/ARCHITECTURE.md` first if you haven't this session. Formats should
already be understood (see the `reverse-engineer-format` skill).

## Decide what is global vs game-specific

- Reusable by any game (codecs, image formats, generic containers like ZIP) → `src/core/`.
- Shared by an engine/studio family → `src/games/shared/<family>/` (create it the
  first time two games need the same code; `shared/rage` has the hash of names and the
  axes of Rockstar's engine). Add it in `src/games/CMakeLists.txt` with `EXCLUDE_FROM_ALL`: it is
  built only when a game links it. Bizarre's chunk format in `src/games/blur/ChunkFile.*` is the next candidate.
- Only this game → `src/games/<game>/`.

First look whether somebody has worked the formats out already. For GTA V that was CodeWalker: its source
saved nearly all of the reverse engineering. Check its licence: without a clear one, read it and write
your own code; credit it in the README either way. Verify on every file of the game, not on a few: count
what opens, and check that lists are *filled*, not only that nothing fails.

## Files to create (`<game>` = lowercase identifier, e.g. `pgr4`)

`src/games/<game>/CMakeLists.txt`
```cmake
add_library(viewer_game_<game> STATIC
    <Game>Game.cpp
    <Format>Archive.cpp
    <Format>Archive.hpp)
target_include_directories(viewer_game_<game> PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(viewer_game_<game> PUBLIC viewer::core)
```

`src/games/<game>/<Game>Game.cpp` — model it on `src/games/blur/BlurGame.cpp`:
- `info()` → id (must equal the folder name), title, developer, year, description.
- `detectInstall(dir)` → check 1–2 files that only this game has (exe + a key archive).
- `suggestInstallPaths()` → common install folders (optional).
- `registerContent(registry)` → `addArchiveFormat`, `addImageDecoder`,
  `addStructureParser`, and `fileTypes().add({ext, description, FileCategory::…})`
  for every extension the game uses. Also there for the taking: `addMeshDecoder`,
  `addTextureDictionary`, `addSoundBankFormat`, `addDecompiler`, `addHashTool`… Each brings its
  window, its export, its import and its MCP tools with it.
- `loadOrder(path)` → when the same file can be in several places (updates, mods), which one counts.
- `modCopyOf(install, file)` → when changed archives belong in another place (a `mods` folder).
- `void registerModule(GameRegistry& r) { r.add(std::make_unique<…Game>()); }`
  inside `namespace viewer::games::<game>`.

Archive classes — model them on `src/games/blur/PakArchive.*`:
- `ArchiveFormat::probe()` checks magic bytes only (cheap, ≤ 4 KiB provided).
- `Archive::open()` reads the directory once; `read(i)` must be thread-safe
  (use `RandomAccessFile::read`, no shared mutable state).
- Normalise names with `normalizeArchivePath`, timestamps with `fromFileTime` (if FILETIME).
- Skip directory records; the VFS builds folders from paths.
- Fill `describe()`/`describeEntry()` with format details for the Properties tab.
- Optional writing: override `canReplace()` + `replace(index, data)` (see
  `PakArchive::replace`): encode like the original entry, append at the end,
  patch only that entry's record *last*. Read-only handling is done by
  `Vfs::replace`; backups are always the user's explicit choice (Edit Mode banner /
  `ensureBackup`) — never back up or write outside Edit Mode automatically. Test round-trips on synthetic archives and
  on **copies** of real archives in the scratchpad — never on the user's install.

- Archives inside archives: `openNested(i)` returns them opened in place. Share one object per file on
  disk (see `src/games/gta5/RpfFile.*`): a change through one archive must not leave the others stale.
- Adding, renaming, removing: `canChange()` + `change(changes)`, all or nothing, the table of contents written
  last. `emptyArchive()` on the format makes *New Archive…* work; `wastedBytes()` + `compact()` tidy up.
- `changeWarning()` → why this archive had better stay as it is (it is the game's own, say).
- Locked archives: never put a key in the source. Find it in the user's own copy of the game by its
  checksum (`src/games/gta5/KeyFinder.*`).
- Big tables go into `src/games/<game>/data/` and into the program with `#embed` (`Embedded.cpp`; GCC 15).
- Header names must differ between games: the tests see the folders of all of them.

## Register and build

```bash
cmake --preset debug -DVIEWER_GAMES="blur;gta5;<game>"
cmake --build --preset debug
```
To make it default, edit `VIEWER_GAMES` in the root `CMakeLists.txt`. No other
shared code changes are needed — `cmake/Games.cmake` generates the registration.

## Test and verify

1. `tests/test_<game>_*.cpp` building the format in memory (pattern: `tests/test_blur_pak.cpp`);
   add the files to `tests/CMakeLists.txt` and link `viewer_game_<game>`.
2. `ctest --preset debug`.
3. `26viewer-cli verify <install dir>` → 0 failures. Then `26viewer-cli export <install dir> <folder> <filter>` for every kind of
   file: count what is converted, what fails and why, and open a few with another program (skill `avoid-known-bugs`).
   Two files that make one model: `MeshDecoder::sameAs()`.
4. GUI screenshot via the `build-and-run` skill, light and dark.
5. Open the largest file of each kind in the app, the first time after its start: a popup says what is loading, and the window
   goes on answering (skills `loading-popups`, `optimize-loading`). Decoders run in the background and in several threads at once,
   so what they keep needs a lock.

## Document

- `docs/formats/<game>.md` (format spec with status markers).
- README "Supported games" table row, and its "Credits".
- Tick/add items in `docs/ROADMAP.md`.
