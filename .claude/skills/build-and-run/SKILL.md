---
name: build-and-run
description: Build, test, package, run and screenshot 26Viewer (CMake presets, MSYS2 UCRT64 GCC + Qt 6). Use whenever compiling, running tests, launching the GUI/CLI, verifying a UI change visually, or producing dist/.
---

# Build and run 26Viewer

Toolchain: MSYS2 UCRT64 at `C:\msys64` (GCC 15, CMake 4, Ninja, Qt 6.10, Catch2 3, zlib).
There is no MSVC on this machine. Presets live in `CMakePresets.json`.

## Commands (Bash tool)

Always prefix the MSYS2 bin dir, from the repo root:

```bash
cd "/f/project 2/26Viewer" && export PATH=/c/msys64/ucrt64/bin:$PATH
cmake --preset debug                       # configure (re-run after adding files/CMake changes)
cmake --build --preset debug 2>&1 | grep -E "error|warning:" -A3   # build; empty output = clean
ctest --preset debug                       # unit tests
BLUR_DIR="F:/Games/BLUR" ctest --preset debug   # + real-archive test
GTA5_DIR="G:/Grand Theft Auto V" ctest --preset debug   # the same for GTA V
```

A build folder made before a game was added doesn't have it: configure once with
`"-DVIEWER_GAMES=blur;gta5"`. The user works on this PC while you build: at most 3 jobs
(`--parallel 3`), at low priority.

Release + self-contained package:

```bash
cmake --preset release && cmake --build --preset release && cmake --install build/release
# -> dist/release/26Viewer.exe (+ DLLs, plugins). Verify it runs without MSYS2:
PATH="/c/Windows/System32:/c/Windows" /usr/bin/timeout 60 dist/release/26viewer-cli.exe games
```

Note: with a restricted PATH, call `/usr/bin/timeout` explicitly (Windows has its own `timeout.exe`).

## CLI checks (fast feedback for format work)

```bash
build/debug/bin/26viewer-cli.exe info   "F:/Games/BLUR/cache/root.pak"
build/debug/bin/26viewer-cli.exe verify "F:/Games/BLUR"          # decompress everything
build/debug/bin/26viewer-cli.exe extract "F:/Games/BLUR/cache/root.pak" <scratch>/out graphics/textures
```

Extract into the session scratchpad, never into the repo.

GTA V is 126 GB on a slow disk. Listing the whole install takes 5 to 30 s; `verify`, `media` and `decompile`
need one archive or a filter:

```bash
build/debug/bin/26viewer-cli.exe media     "G:/Grand Theft Auto V/x64e.rpf" .yft     # decode all vehicles
build/debug/bin/26viewer-cli.exe media     "G:/Grand Theft Auto V/x64/audio/sfx/RESIDENT.rpf" .awc
build/debug/bin/26viewer-cli.exe decompile "G:/Grand Theft Auto V/x64a.rpf" .ymt
```

Its archives must never be changed there (`--anyway` is for copies). Print the end of the output, not all of it:
a listing has 400,000 lines, `carcols` alone 100,000.

## Seeing the GUI (no desktop control needed)

The app renders off-screen and saves a PNG, then exits:

```bash
timeout 60 build/debug/bin/26Viewer.exe "F:/Games/BLUR" \
  --select "cache/root.pak/graphics/textures/flags/amboyflag.texture" \
  --tab preview --theme dark --screenshot "$(cygpath -w <scratch>/shot.png)"
```

Then Read the PNG. Check both `--theme light` and `--theme dark` after any UI change.
Add `--edit-mode` to capture Edit Mode UI (badge, "not backed up" banner) without the
confirmation dialog. Without a path, `--screenshot` captures start-up (reopens the last session).
`--settings <folder>` keeps the settings of the run in `<folder>/26Viewer/26Viewer.ini`: write that file first to
picture a certain state (`[preview]`, `textures\list=true`), and the user's own settings stay out of it.
Screenshot runs leave the remembered session alone; for edit/backup experiments use archive *copies* in the scratchpad.
`--tab` accepts preview|structure|hex|properties|edit|textures. `--select` takes a virtual path
(`<folder>/<archive>/<path inside archive>`).

Clicking through dialogs can be tested without a screen too: a small program that includes
`MainWindow.hpp`, is linked with the app's object files (`build/release/src/app/CMakeFiles/viewer_app.dir`,
all but `main.cpp.obj`) and runs with `QT_QPA_PLATFORM=offscreen` can press actions, and answer message boxes
from a `QTimer` (`QApplication::activeModalWidget()`). Give it `QSettings` of its own, or it changes the user's.

## Rules

- Zero warnings is the bar; fix them, don't silence them.
- After adding a source file, add it to the target's `CMakeLists.txt` (sources are listed explicitly).
- Don't write to `dist/` or `build/` by hand; they are generated and git-ignored.
