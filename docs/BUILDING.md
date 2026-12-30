# Building

## Prerequisites (Windows)

1. Install [MSYS2](https://www.msys2.org/) to `C:\msys64` (the default).
2. In an **MSYS2 UCRT64** shell, install the toolchain and libraries:

   ```bash
   pacman -S --needed mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-cmake mingw-w64-ucrt-x86_64-ninja mingw-w64-ucrt-x86_64-zlib mingw-w64-ucrt-x86_64-libjpeg-turbo mingw-w64-ucrt-x86_64-qt6-base mingw-w64-ucrt-x86_64-qt6-svg mingw-w64-ucrt-x86_64-qt6-imageformats mingw-w64-ucrt-x86_64-qt6-multimedia mingw-w64-ucrt-x86_64-qt6-tools mingw-w64-ucrt-x86_64-catch
   ```

Tested with GCC 15.2, CMake 4.2, Qt 6.10.1. Minimums: C++23 compiler
(`std::expected`, `std::print`), CMake 3.25, Qt 6.8. The GTA V module needs GCC 15
(`#embed`); leave it out of `VIEWER_GAMES` for an older one.

If MSYS2 lives elsewhere, edit the `mingw-base` preset in `CMakePresets.json`
(or create a git-ignored `CMakeUserPresets.json` that overrides it).

## Build, test, run

The presets put `C:\msys64\ucrt64\bin` on `PATH` for you, so these work from
PowerShell, cmd or Git Bash:

```bash
cmake --preset debug            # configure → build/debug
cmake --build --preset debug    # compile
ctest --preset debug            # unit tests
```

Binaries land in `build/<preset>/bin/`. When launching them directly (outside
the presets), `C:\msys64\ucrt64\bin` must be on `PATH` so the Qt DLLs are found.

Integration tests against real files (optional), with a Blur or GTA V install:

```bash
BLUR_DIR="[Blur folder]" ctest --preset debug
GTA5_DIR="[GTA V folder]" ctest --preset debug
```

For a whole GTA V install there are the commands `verify`, `media` and `decompile` of the
CLI; give them one archive or a filter (`x64e.rpf`, `.awc`), or they read 126 GB.

### Options

| CMake option | Default | Meaning |
|---|---|---|
| `VIEWER_GAMES` | `blur;gta5` | Game modules to compile in (`;`-separated). |
| `VIEWER_BUILD_APP` | `ON` | Qt desktop application. |
| `VIEWER_BUILD_CLI` | `ON` | `26viewer-cli`. |
| `VIEWER_BUILD_TESTS` | `ON` | Catch2 tests. |

A build folder remembers its options. If it was made before a game was added, that game
is missing from the app; tell it once (with the quotes). `release` always has the games that are released:

```bash
cmake --preset debug "-DVIEWER_GAMES=blur;gta5"
```

## Packaging (dist/)

```bash
cmake --preset release
cmake --build --preset release
cmake --install build/release
```

`dist/release/` is then self-contained: `cmake/Deploy.cmake` runs
`windeployqt6` and copies every MinGW/MSYS2 DLL the binaries need (resolved
with `file(GET_RUNTIME_DEPENDENCIES)`).

To share it, make the installer and the zip in one go (`pacman -S mingw-w64-ucrt-x86_64-nsis` once, for the
installer):

```bash
cmake --build --preset release --target installer
```

`dist/` then has `26Viewer-<version>-windows-x64-setup.exe` and `26Viewer-<version>-windows-x64.zip` (updates look for releases with these
names, see [Architecture](ARCHITECTURE.md#updates)). The installer is
for the current user and needs no administrator (`packaging/26Viewer.nsi`).

## Making a release

GitHub builds releases (`.github/workflows/build.yml`):

1. Set the new version in `CMakeLists.txt` (`project(26Viewer VERSION 0.3.0 …)`), commit and push.
2. Tag that commit and push the tag:

   ```bash
   git tag v0.3.0
   git push origin v0.3.0
   ```

3. The workflow builds, runs the tests, makes the installer and the zip, checks that the tag
   matches the version, and publishes **26Viewer v0.3.0** on the repository's
   Releases page with `26Viewer-0.3.0-windows-x64-setup.exe` and `26Viewer-0.3.0-windows-x64.zip`. What the
   release says is in `docs/releases/v0.3.0.md`. If anything fails, nothing is published:
   fix it, delete the tag (`git push --delete origin v0.3.0`, `git tag -d v0.3.0`)
   and tag again. With `[skip tests]` in the commit's message GitHub builds and publishes without the tests, for a commit that was
   tested on your PC.

## UI screenshots from the command line

```bash
build/release/bin/26Viewer.exe "[Blur folder]" --select "cache/root.pak/graphics/textures/flags/amboyflag.texture" --theme dark --screenshot docs/images/screenshot-dark.png
```

The window is rendered off-screen, so nothing flashes on the desktop. `--wait 6000` takes the picture that many
milliseconds later, for example to see what the window makes of files that change meanwhile.

## Troubleshooting

| Symptom | Fix |
|---|---|
| `undefined reference to std::__open_terminal` | Link `stdc++exp` (already done in `cmake/ProjectOptions.cmake`). |
| App starts then exits silently | Qt DLLs not found: add `C:\msys64\ucrt64\bin` to `PATH` or use `dist/`. |
| `Could not find a package configuration file provided by "Qt6"` | Install `qt6-base` or point `CMAKE_PREFIX_PATH` at your Qt. |
