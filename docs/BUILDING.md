# Build 26Viewer

This guide is for developers. A user does not build the program: the [Releases](https://github.com/C6G3/26Viewer/releases) contain all files.

## Install the tools

1. Install [MSYS2](https://www.msys2.org/) into `C:\msys64`. This is its usual folder.
2. Open the terminal **MSYS2 UCRT64**.
3. Install the compiler and the libraries:

   ```bash
   pacman -S --needed mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-cmake mingw-w64-ucrt-x86_64-ninja mingw-w64-ucrt-x86_64-zlib mingw-w64-ucrt-x86_64-libjpeg-turbo mingw-w64-ucrt-x86_64-freetype mingw-w64-ucrt-x86_64-harfbuzz mingw-w64-ucrt-x86_64-qt6-base mingw-w64-ucrt-x86_64-qt6-svg mingw-w64-ucrt-x86_64-qt6-imageformats mingw-w64-ucrt-x86_64-qt6-multimedia mingw-w64-ucrt-x86_64-qt6-tools mingw-w64-ucrt-x86_64-catch
   ```

If MSYS2 is in a different folder, change the preset `mingw-base` in `CMakePresets.json`. As an alternative, make a file `CMakeUserPresets.json` with your
own preset. Git ignores this file.

| Tool | Oldest version | Version of our tests |
| --- | --- | --- |
| GCC | 15 | 15.2 |
| CMake | 3.25 | 4.2 |
| Qt | 6.8 | 6.10.1 |

An older GCC is possible without the GTA V module. See [Settings of the build](#settings-of-the-build). C++23 is always necessary.

## Build the program, and do the tests

Use these commands in PowerShell, `cmd` or Git Bash:

```bash
cmake --preset debug
cmake --build --preset debug
ctest --preset debug
```

| Command | What it does |
| --- | --- |
| `cmake --preset debug` | Prepares the folder `build/debug`. |
| `cmake --build --preset debug` | Builds all programs. They are then in `build/debug/bin`. |
| `ctest --preset debug` | Does all tests that do not use a game. |

The presets add `C:\msys64\ucrt64\bin` to `PATH`. If you start a program without the presets, add this folder to `PATH` first. If you do not, Windows
does not find the Qt files.

### Tests with a game

Write the folder of your game into a variable before you start the tests:

```bash
BLUR_DIR="[Blur folder]" ctest --preset debug
GTA5_DIR="[GTA V folder]" ctest --preset debug
```

These tests read the files of the game, and do not change them. GTA V has 126 GB of files. To examine only some of them, use the
[commands](CLI.md) `verify`, `media` and `decompile`. Add one archive or a part of a name, for example `x64e.rpf` or `.awc`.

### Tests of the windows

`viewer_app_tests` uses the windows of 26Viewer, but you do not see them. To get a picture of each window, write a folder into the variable `VIEWER_SHOTS`.

Some tests start only when you write their name:

| Name | Variables | What it does |
| --- | --- | --- |
| `"How long the window doesn't answer"` | `BLUR_DIR` | Shows for how much time the window stops in each step, and what the cause is. |
| `"How long the window doesn't answer in 3D"` | `BLUR_DIR`, `QT_QPA_PLATFORM=windows` | Does the same for cars and tracks, with the graphics card of this PC. |
| `"Views in 3D come and go at any moment"` | `BLUR_DIR`, `QT_QPA_PLATFORM=windows` | Opens, turns and closes 3D models. `VIEWER_STEPS` sets how many times. |
| `"[.windows]"` | `QT_QPA_PLATFORM=windows` | Examines the messages that Windows sends for a mouse. |

### Settings of the build

| Setting | Usual value | Function |
| --- | --- | --- |
| `VIEWER_GAMES` | `blur;gta5` | The games that 26Viewer can open. Write `;` between them. |
| `VIEWER_BUILD_APP` | `ON` | Builds `26Viewer.exe`. |
| `VIEWER_BUILD_CLI` | `ON` | Builds `26viewer-cli.exe`. |
| `VIEWER_BUILD_TESTS` | `ON` | Builds the tests. |

A build folder keeps its settings. If a game is missing in 26Viewer, set the games again, with the quotation marks:

```bash
cmake --preset debug "-DVIEWER_GAMES=blur;gta5"
```

The preset `release` always contains all games of a release.

## Make the files for a user

1. Build the program:

   ```bash
   cmake --preset release
   cmake --build --preset release
   ```

2. Install the tool that makes the setup program. You do this only one time:

   ```bash
   pacman -S mingw-w64-ucrt-x86_64-nsis
   ```

3. Make the files:

   ```bash
   cmake --build --preset release --target installer
   ```

The folder `dist` then contains these files:

| File | Function |
| --- | --- |
| `26Viewer-<version>-windows-x64-setup.exe` | Installs 26Viewer for one user. The rights of an administrator are not necessary. |
| `26Viewer-<version>-windows-x64.zip` | Contains 26Viewer for use without installation. |

Do not change these names. The [updates](ARCHITECTURE.md#updates) of 26Viewer find a release by them.

`cmake --install build/release` makes only the folder `dist/release`. This folder contains all files that 26Viewer uses, also the Qt files.

## Make a release

GitHub makes the release (`.github/workflows/build.yml`).

1. Write the new version into `CMakeLists.txt`, for example `project(26Viewer VERSION 0.12.0 …)`.
2. Write the changes into `docs/releases/v0.12.0.md`. GitHub shows this text on the page of the release.
3. Commit the files, and push them to `main`.
4. Add a tag with the name of the version, and push it:

   ```bash
   git tag v0.12.0
   git push origin v0.12.0
   ```

GitHub then builds 26Viewer, does the tests, and makes sure that the tag agrees with the version. After that, it makes the release with the two files.

If `[skip tests]` is in the message of the commit, GitHub does not do the tests. Use this only for a commit that you examined on your PC.

If there is an error, GitHub does not make a release:

1. Correct the error, and commit the change.
2. Delete the tag:

   ```bash
   git push --delete origin v0.12.0
   git tag -d v0.12.0
   ```

3. Do step 4 of the procedure above again.

## Make pictures of the window

```bash
build/release/bin/26Viewer.exe "[Blur folder]" --select "cache/root.pak/graphics/textures/flags/amboyflag.texture" --theme dark --screenshot docs/images/screenshot-dark.png
```

This command saves a picture of the window, and closes 26Viewer. You do not see a window. With `--wait 6000`, it makes the picture after 6 seconds.

## If the build has a problem

| What you see | What to do |
| --- | --- |
| `undefined reference to std::__open_terminal` | Add the library `stdc++exp`. `cmake/ProjectOptions.cmake` does this. |
| 26Viewer starts, and then closes without a message. | Windows does not find the Qt files. Add `C:\msys64\ucrt64\bin` to `PATH`, or use the program in `dist/release`. |
| `Could not find a package configuration file provided by "Qt6"` | Install `qt6-base`, or write the folder of your Qt into `CMAKE_PREFIX_PATH`. |
