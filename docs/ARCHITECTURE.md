# Architecture

26Viewer is built in layers. Each layer only depends on the ones below it, which
is what lets new games reuse everything that isn't specific to them.

```
┌──────────────────────────────┐  ┌──────────────────┐
│ src/app  (Qt 6 Widgets GUI)  │  │ src/cli, src/mcp │   front-ends
└──────────────┬───────────────┘  └────────┬─────────┘
               │      registerBuiltinGames()│
┌──────────────▼────────────────────────────▼─────────┐
│ src/games/<name>   one static library per game      │   game modules
│   (Blur: PakArchive, ChunkFile, TextureDecoder;     │
│    GTA V: RpfArchive, ModelDecoder, TextureFile…)   │
│   src/games/shared/<family>  what several share     │
└──────────────┬──────────────────────────────────────┘
               │ implements interfaces from
┌──────────────▼──────────────────────────────────────┐
│ src/core   game-agnostic, no Qt                     │   foundation
│   Archive / ArchiveFormat     Game / GameRegistry   │
│   ContentRegistry (formats, decoders, file types)   │
│   Vfs (tree of folders, archives, files)            │
│   Image decoders (DDS, BC1–5, D3D formats)          │
│   BinaryReader, RandomAccessFile, Compression       │
└─────────────────────────────────────────────────────┘
```

## Core concepts

| Type | Role |
|---|---|
| `Result<T>` | `std::expected<T, Error>`. Every fallible call returns one; exceptions never cross module boundaries. |
| `BinaryReader` | Bounds-checked reads from a byte span. Parsers never index raw memory unchecked. |
| `RandomAccessFile` | Positional reads (`ReadFile`+`OVERLAPPED` / `pread`), safe from many threads with no lock. |
| `Archive` | An opened archive: `entries()`, `read(i)`, `describeEntry(i)`. Must be thread-safe for reads. `openNested(i)` opens an archive that lies in it. |
| `ArchiveFormat` | Factory: `extensions()`, `probe(header)`, `open(path)`; `emptyArchive()` for formats that can be made, `usesGameFiles()` for those that need the game to be shown whole. |
| Bundle | An archive that also is one thing to look at, such as a car in one file (`Archive::isBundle()`). See below. |
| `ImageDecoder` / `StructureParser` | Turn file bytes into an `Image` (RGBA8) or a `StructureNode` tree. |
| `TextureDictionaryFormat` | Files with several textures. `canRebuild()`: they can be written anew, so textures may change size, come and go. |
| `FontDecoder`, `SheetFontFormat` | Fonts: outlines, which a game's format may also be able to write (`writes()`), and letters that are pictures on sheets with a table. See below. |
| `FileTypeRegistry` | Extension → description + `FileCategory` (drives icons and previewers). |
| `ContentRegistry` | Holds all of the above for a session. Built-ins first, then the game's; lookups go newest-first so a game can override a global handler. |
| `Game` | A game module: `info()`, `detectInstall(dir)`, `suggestInstallPaths()`, `registerContent(registry)`; `loadOrder(path)` when a file can be in several places, `modCopyOf(file)` when changed archives belong somewhere else, `addOnTools()` when a plugin brings add-ons into it. |
| `AddOnTools` | What can be done with one game's add-ons: list, pack, unpack, convert, create. See below. |
| `GameRegistry` | Games compiled into this build. |
| `Vfs` / `VfsNode` | The browsable tree. Mirrors the install folder; recognised archives become expandable nodes, also those inside others (`container()` is the archive around a node). `findByName` finds a file anywhere, the one the game would use. |

### Bundles: an archive that is one thing, too

A `.blurcar` holds a model, pictures, sounds and a description, which together make a car. Its archive says
`isBundle()`, and from then on its node is both: a container whose files can be browsed, edited and taken out like those
of any other archive, and something to read as a whole. `VfsNode::isReadable()` is true for files and bundles,
`Vfs::read()` gives a bundle's own bytes, and the ordinary decoders (`MeshDecoder`, `TextureDictionaryFormat`,
`StructureParser`) take it from there by its extension. `Vfs::collectReadable()` lists both kinds, `collectFiles()` only
the files.

The app opens a bundle like a folder, with everything in it unfolded (`MainWindow::showNewPackage`). While one is open or
selected, a button beside its name shows the whole: *Show Car in 3D*, *Show Track in 3D* or *Show All Pictures*
(`MainWindow::showFinished`), with what `describe()` and `emblem()` say about it beside the 3D view (`DetailsPanel`; a
`Property` can have a `level` for a bar or a `color`). What it needs from the game it asks for through the
`DecompileContext`, so the game has to be open beside it: `showFinished()` opens that along with it when it knows where
it is. *Export* takes a bundle with a model as that model.

Some files in an archive can't hold just anything: a `.blurcar` with a mistake in its `car.json` wouldn't open any more.
`Archive::refusal(index, data)` says so beforehand, and `replace()` and `change()` refuse the same. The text editor
shows the reason and goes to the line it names.

### What shiny things mirror

`Environment` (core) is a panorama as the six sides of a cube, for the 3D view and for the pictures of cars alike; `Environment::named()` gives the
ones that are built in, or reads a picture. It keeps two sets of smaller sides. `side()` is blurred more with every level, for surfaces that are
rough. `clearSide()` is only smaller, for mirrors that are far away. They mustn't be mixed up: the least blur of the first set is already wider than
a pixel, and with it all reflections fade away as soon as one zooms out. In the app the choice is a `Reflections` (`Reflections.hpp`).

### Add-ons: something new beside the game's own

`Game::addOnTools()` is null for most games. For the others, `core/AddOns.hpp` says what a front end can offer: `list()` and `look()` (is this
folder or file an add-on, and what does it bring), `pack()` and `unpack()`, `convert()` for the files of other tools, `starts()` and
`create()` for new ones, `portrait()` for the picture that the game's menus show of one, and `rev()` and `revOf()` for how it sounds there. No game has a page of its own in the app: *Tools ▸ Addon Tools* (`AddOnWindow`), `26viewer-cli addon` and the MCP
tools `list_addons`, `pack_addon`, `make_addon`, `take_addon_picture` and `make_addon_sound` are only there while a game with add-ons is open.

Nothing in there deletes: an add-on that is in the way goes to a function the caller gives (`AddOnTarget::replace`), which puts it into the
Recycle Bin (`Trash`). A new one is written under another name first and takes its place when it is complete. `changeForm()` adds what
the user expects of packing: afterwards there is one of it.

Blur's (`src/games/blur`): `AddOns` is packing, `AddOnCar` converting and creating, `AddOnCopy` an add-on made of another one, `AddOnTexts` the
files that explain themselves, `AddOnPicture` the picture taken again. `CarPicture` draws it, without a graphics card: its colour and what it mirrors come
as a `PortraitStyle`, or that the outline is wanted, as the game has one of each of its cars (`CarSilhouette`). `AddOnSound` is the sound for the showroom: a finished one of the game (`CarSound`), or one that `EngineSound` makes. That plays the
graphs of an engine (`AudioEntity`) with its loops for any revs, as the game does in a race. `AddOnRecords` finds what a car is made of, in the
tables of the add-on or behind them in the game's. A car in between is a `NewCar`, values of the game's tables with its models, pictures and sounds;
`filesOf()` makes the files of it. `GameFiles` reads an installed game without the whole of it being open. `FlaskValues` reads and writes
records of the data tables as JSON, or gives a whole table other names without touching the rest (`renamedFlask`: for records in which
several fields point at one thing, which values can't say). `CarModel` changes 3D models, over `SceneStream`, which writes every scene of
the game back byte for byte.

Add-ons come from anywhere, so everything that reads one runs inside `guarded()`: whatever is wrong with it becomes an error with a
reason. A test breaks an add-on at random places a few hundred times over (`BLUR_DAMAGE=5000` for a longer look).

### Export: one way out for all

`core/Export.hpp` turns files into ones that other programs open, for the app, the CLI and the MCP server. `look()` says what a file can become (`Kind`),
from its name and first bytes (`Vfs::readStart` unpacks no more than those). `formatsOf()` lists the formats for a kind, `setTargets()` gives every file its name
without two getting the same, and `write()` does it. **What can't be converted is an error**, never a copy that looks as if it had worked; what nothing can be made
of is `Kind::Plain`, and the window says so before anything is written. A model as `.obj` is three things that name each other: `mesh::toObj`
gives the shape, the `.mtl` and which pictures belong to it.

A new decoder is exported by itself once `look()` knows its kind.

### Fonts

`Font` holds outlines, whatever they come from. FreeType and HarfBuzz, which come with Qt, read `.ttf`, `.otf`, `.woff`… (`fonts::read`) and draw letters as pixels
(`fonts::draw`); `fonts::toTrueType` writes a `.ttf`. Into a game a font goes through `core/FontImport.hpp`: `importTarget()` finds out whether a file
is a font of the game's own format or belongs to letters on sheets, and `importFont()` makes the changed files. A format takes size and
baseline from the font whose place it takes (`capitalOf`), and keeps characters that the new one lacks.

### Global vs game-specific

Anything that more than one game could use goes in `src/core` (or a future
`src/games/shared/<family>` for engine families). Examples:

- **Global**: DDS/BC, PNG and JPEG decoding, zlib/deflate, `.zip`, glTF (`.glb`), text detection, VFS, extraction, every
  UI widget.
- **Blur-specific**: the 2KAP container, the XOR name key, `.texture` wrapper.
- **GTA V-specific**: the locked archives (`Cipher`, `KeyFinder`, `Rpf*`), resources (`Resource`), models,
  textures, sounds, game data (`GameData`).
- **Engine family, in use**: `src/games/shared/rage` has what the games of Rockstar's engine share: the hash of
  names (`Joaat`) and turning the game's axes into the viewer's (`Space`).
- **Engine family** (candidate for promotion): the Bizarre Creations chunk format
  (`ChunkFile.cpp`) is likely shared with other Bizarre games — move it to
  `src/games/shared/bizarre/` when a second game needs it.

## Build-time game selection

`VIEWER_GAMES` (CMake cache list, default `blur;gta5`) chooses which modules compile
in. `cmake/Games.cmake` validates each name, adds `src/games/<name>`, and
generates `GameModules.cpp`, which calls every module's `registerModule()`.
No shared code changes when a game is added or removed.

A module can also lie in another folder, which `VIEWER_GAMES_DIR` names. Nothing else changes; the module brings its
tests along in `tests/tests.cmake`.

## Runtime flow

1. `main` registers built-in games, creates `ThemeManager` and `MainWindow`.
2. `GamePickerDialog` → the user picks a game and folder (remembered in
   `%APPDATA%/26Viewer/26Viewer.ini`).
3. `openGameSession()` runs on a worker thread (`QtConcurrent::run`): builds a
   `ContentRegistry` (built-ins + game), then `Vfs::mountDirectory()`.
4. The finished `Session` (held by `std::shared_ptr`) is attached to `VfsModel`
   → `VfsFilterModel` (sorting, recursive filtering) → `QTreeView`.
5. Opening a file: `PreviewWindow` → `PreviewPane` starts a background load, see below. A
   generation counter drops stale results.
6. Extraction: `startExtraction()` runs on a worker with `QPromise` progress and
   cancellation; the session's `shared_ptr` keeps archives alive meanwhile.

## Opening a file quickly

What happens after a double-click, and what must stay out of it:

1. The window is made. Views that take long to make come only when a file needs them: `VideoView`
   loads the video codecs (up to seconds), and a window with the 3D view (`modelView()`) needs the
   graphics card. Nothing in a constructor may write `QSettings` or ask for sound devices.
2. `loadPreview()` on a worker thread: read the file → decode what it is (picture, texture pack, model, font,
   text). For a GTA V model `gta5::ModelDecoder` unpacks the texture packs beside it, those named in
   `vehicles.meta` and `vehshare.ytd` on threads of their own while it reads the model.
   `Mesh::textureFiles` says which packs it asked for and what it took from each.
3. Back on the UI thread the views are filled, and the model goes to the graphics card (only the
   textures that are drawn), see below.
4. Later, when they are looked at: the structure (`showStructure()`), the wireframe (`EdgesOnCard`),
   which vertex follows which bone (when an animation is chosen).

**Never go through a whole game for one file.** GTA V has 400,000 files. Looking for something in all of them
goes by name (`Vfs::findAllByName`, an index made once) or by extension, without opening any
(`SkeletonDecoder::extension()`; a game that registers no decoder isn't searched at all). What a game's own
lists say is read once and kept (`VehicleTextures`).

The Properties tab says how long each step took ("Opened in").

### A model on its way to the graphics card

A track is a GB in 2,900 textures and 14 million vertices. Handing that over takes two seconds, and getting rid of it another one.

| Part | Does |
|---|---|
| `ModelOutline` | Worked out in the background, with the file: what each part is coloured with, where it is, and in which piece it goes over |
| `ModelOnCard`, `EdgesOnCard` | The buffers and textures. `bring()` and `free()` go in steps of a hundredth of a second, and ask `GoOn` between them |
| `BackgroundGraphics` | A second OpenGL context beside that of the view, for the thread pool. Also loads the driver when a game opens (`warmUp()`) |
| `ModelCanvas` | Hands over a small model with the first picture, a large one in the background; `work()` says what is still missing |

**The driver has one lock for everybody.** Whoever takes it again and again starves the windows, even from another thread. So the steps wait for
the windows (`Application::letWindowsGoFirst()`, from `Application::notify()`) and for the graphics card (`CardMark`): the driver would do that by itself, but
with the lock in its hand. Contexts are only made and removed in the thread of the windows. Without a second context (a very old driver) a large model
goes over at once, as before.

## Editing (replace / restore)

- `Archive::canReplace()` / `Archive::replace(index, data)` — formats opt in; the
  archive object is *not* updated, callers look at the archive again afterwards
  (see "Keeping up with the disk").
- `Vfs::replace(node, data)` temporarily clears the read-only flag
  (`ScopedWritable`; game installs often mark archives read-only), then writes
  via the archive or as a loose file (`replaceFile`: beside the old one, then in its
  place, so that an interrupted save leaves the old one). It **never backs up by itself** —
  backups are explicit: `ensureBackup(file, root)` copies the file once into the
  game's backup folder (`<root>/backup/<path under root>`, `root` being
  `Vfs::backupRoot()`, the mounted install) and never overwrites it. Older
  `<file>.bak` backups are still found (`findBackup`). Mounting skips the
  top-level `backup` folder. `Vfs::readBackup(node)` reads one archive entry
  from the archive's backup, so a single file can be put back.
- App side: everything that writes is gated behind **Edit Mode**
  (`MainWindow::setEditMode`, off at start-up, confirmation required). In Edit
  Mode the preview shows a red banner for items whose archive/loose file has no
  backup, with *Back Up Now* (`startBackup`). The same goes for add-ons. `AssetEditor` validates
  replacements (same extension; must still decode if the type has a decoder);
  without a backup the question says so (`askToChange`), until the user has ticked *Do not show this backup reminder again*. After an
  edit `MainWindow::refreshAfterEdit` reads what was written (`EditResult::files`) and reselects the item. Restore
  Original on a file inside an archive puts back just that file from the
  archive's backup (`startRestoreFile`, a normal replace); on an archive or a
  loose file it closes the session, copies the whole backup back, then reopens.
- **Import** (`Importer`, `MainWindowImport.cpp`) turns what the user has into what the file needs, by what it is (`ImportKind`): songs go into a bank, pictures into a
  texture or a pack, fonts into a font. The same goes for files dropped on it, and for a whole folder (`planFolderImport`).
- **One change after the other.** The tree says where the files lie in an archive, and that is what a change changes. `MainWindow::isChanging()` is true from the
  beginning of a change until the tree has followed it; until then nothing is read for another change, written or exported. And an archive's object that
  only knows what the archive was like when it was opened refuses to write when it isn't like that any more (`PakArchive::checkUnchanged`).
- **Nobody can move a file while a virus scanner looks into it**, and they look into everything that was just written. `moveTo()` waits for up to two
  seconds; use it for every file that takes the place of another.
- **Changing what an archive holds**: formats whose `Archive::canChange()` is true take a list of
  `ArchiveChange`s (write, add folder, remove, rename) and make all of them or none. `Vfs::change(folder, …)`
  is the way there; `core/Pack.hpp` turns files, folders and pictures from the disk into such changes, and a
  whole folder into a new archive (`pack::archive`). A folder in it that is named like an archive
  (`x64/vehicles.rpf`) becomes an archive in the archive, so a mod can be laid out on the disk just as it
  ends up. An archive in an archive is changed in the file on disk that holds both; everything that has this
  file open shares one object (GTA V: `RpfFile`). `wastedBytes()` and `compact()` get rid of the gaps.
- **Archives that stay as they are**: `Archive::lockReason()` says why changing one does no good (Blur closes itself with a changed
  `gamedata.pak`), and `canReplace()` is false then. The app shows the reason in a grey banner, takes away *Edit* and *Replace*, and
  the CLI and the MCP server answer with it. It goes by where the file is: a copy in another folder can be changed.
- **A game's own archives**: `Archive::changeWarning()` says why one had better stay as it is, and
  `Game::modCopyOf()` where a copy goes instead. The app asks (`MainWindow::settleOriginal`), the MCP server
  refuses, the CLI wants `--anyway`. All of the window's part is in `MainWindowArchives.cpp`.
- **Decompiled files** (`TextDecompiler`) are edited as their text when the
  decompiler `canRecompile()`. Decompilers wrap each editable value in markers
  (`EditableText::mark`); `changedValues(original, edited)` (core `TextEdit`)
  lines the edited text up with a fresh decompile — words, brackets and line
  breaks outside values must match, comments and spacing may differ — and
  returns the changed values, which the decompiler's `recompile()` writes into
  the original bytes. Lists marked with `EditableText::markList` may change
  length: `resizedLists` reports them, and the decompiler resizes them first
  (Blur data tables do). `editHint()` is the note the editor shows above the text. `TextEditorWindow` does this on Save, then hands the bytes
  to the normal replace flow. `DecompileContext` (`core/FileContext.hpp`, from
  `Vfs::decompileContext`) lets a decoder read the files around it: `readFolder`
  (Blur: text tables for ids, other tables for record names), `readSibling`, a whole file from the same folder, and `findFile` / `findFiles`, files by
  their name from anywhere (GTA V: shared textures, the data files that say where to look). `fileName` is the
  decoded file's own name, for one that another file lists by its name. `MeshDecoder::decodeWith` receives it too, so a
  format split over two files (a Blur level's `.levelrender` + `.levelstream`)
  opens from either one.

## Updates

`Updater` asks GitHub for the releases of 26Viewer (`api.github.com/repos/C6G3/26Viewer/releases`), at most once a day when the app
starts, and keeps the answer in the cache folder. *Updates* in the menu bar (`UpdateWindow`, `MainWindowUpdates.cpp`) is green with a dot
when there is a newer one. How that takes the place of this one depends on how this one came onto the PC (`Updater::copy()`):

- **Installed** (`Uninstall.exe` lies beside it): it runs the new setup with `/UPDATE`, which waits until the app has ended, uninstalls the old version,
  installs the new one without asking anything, and starts it (`packaging/26Viewer.nsi`).
- **Unpacked** (`files.txt` lies beside it): `core/SelfUpdate.hpp` unpacks the new `.zip` beside the old files, moves those into a folder of
  their own (a running program can't be overwritten, but renamed) and the new ones into their places. If anything goes wrong,
  everything moves back. What `files.txt` doesn't name is the user's and stays. The next start clears the old files away.
- **Anything else**, such as a build of one's own: the button leads to the page on GitHub.

A download counts when its size and its SHA-256 are those that GitHub names. Settings are in `%APPDATA%` and stay. Before it closes, the app
says so (`RestartDialog`); with *Install updates automatically* it goes on by itself after 30 seconds, but never without asking about
unsaved texts.

To try it out, `VIEWER_UPDATE_SOURCE` names another list of releases, on a server of one's own; the setup takes another name with
`makensis -DAPP=…`.

## AI assistants (`src/mcp`)

`26viewer-cli mcp` is an MCP server: JSON-RPC, one message per line over stdin/stdout, on the
same core and game modules as the app.

| File | Role |
|---|---|
| `McpServer` | The messages, the list of tools, checking their arguments |
| `Place` | One opened folder (the game, or an `other_folder` that is only read) and finding files in it |
| `ModelTools` | Describing, exporting and checking models (`structure` lists everything in a file) |
| `PictureTools` | Listing, exporting and replacing the pictures inside a file |
| `TextEdits` | What `edit_text` may change: exact matches, within given lines, all or none |
| `Guides` | Handing out the guides of the game, and searching them (`Words`: which words count) |

**The guides** tell an assistant that has never seen the game what its files are: where everything is, what refers to
what, which tool reads what. Each game module has its own, in `src/games/<game>/guide/*.md`, built into the program
(`Game::guides()`, `Guides.cpp`). They describe the game. They don't say how one makes a mod, and not what a tool's own
description says already. `Game::quickFolders()` names the folders in which `search_text` takes only a moment.

What a tool can't do here isn't spoken of: tools that change something are only listed with `--allow-edits`, those that
need something from the game only for games that have it, and no description names a tool that isn't listed
(`tests/test_mcp.cpp`).

The game is opened when a tool first needs it, not at the start: programs give a server only a moment to
answer. Until then it takes 0.15 s and 8 MB.

## Keeping up with the disk

A tree is changed in place, never mounted again for a change:

1. `Vfs::look(node)` compares a folder on the disk (or an archive) with the tree, by size and date, and builds only
   what is different. It just reads the tree, so it runs on a worker thread. An archive that somebody is still
   writing stays as it was (`VfsChanges::unfinished`).
2. `Vfs::update(changes, listener)` puts that into the tree, on the UI thread. Nodes that are still there stay **the
   same objects**, so selections, open folders and windows keep what they point at. `VfsModel` is the listener and
   tells the views row by row. What is gone lives on in the `VfsUpdate`.

In the app (`MainWindowRefresh.cpp`) the places to look at come from `FolderWatcher` (Windows reports changes in a
whole folder tree with one request), from the refresh button and from the user's own edits. The MCP server does the
same after a write (`Place::reload`).

**Nobody may read the tree while it changes.** A job in the background that uses a node takes a copy of
`Session::reading` along; `applyRefresh` waits until all copies are gone. It also waits while a dialog is open, since
the code that opened it may hold a node. After an update `followTree` brings the windows along. A window whose file
is read bit by bit (sounds) opens it again when its archive was replaced, because the old archive is closed then.

To see it work without a window: `--screenshot out.png --wait 6000`, and change files meanwhile.

## Remembered state

`QSettings` (INI) at `%APPDATA%\26Viewer\26Viewer.ini`: theme, window layout,
per-game install paths, last session (`[session] kind/game/path/selection`,
`reopenOnStartup`), last-used folders.

## Threading rules

- Archives are opened once and read concurrently, so `Archive::read` must not mutate shared state.
- Worker lambdas capture the `shared_ptr<Session>`, never raw pointers to it, and a copy of `Session::reading`
  when they use the tree.
- Only the UI thread touches widgets/models; results come back via `QFutureWatcher` or `inBackground()` (`Background.hpp`).
- A window that may be closed meanwhile gives its job `Session::keep(node)`, and nobody waits for the job. `main` waits for the thread pool at the very end.
- `runBusy()` is for what the user has to wait for: it locks all windows, and after 0.3 s a dialog says why.
- What is large is shared with `shareLarge()`: whoever lets go of it last, it is freed in the background.

## Loading popups and windows

`BusyOverlay` is the popup of a window or a part of one: a card that covers what isn't there yet (`Cover`), a card over something that can be used on (`Popup`), or
a line at the bottom for a job beside everything else (`Note`, `BusyOverlay::of(window)`). It shows up after a quarter of a second. Which one is for what, with
recipes: `.claude/skills/loading-popups`.

Windows that can stay open have no parent, because Windows keeps one in front of its parent for good. `MainWindow::otherWindows()` knows all of them, for the
menu *Window* and for closing them with the main one; `bringUp()` (`Windows.hpp`) brings one to the front when the user asks for it.

## Windows that keep still

Nothing may move under the mouse because a text changes: people click where a button was a moment ago.

- What is only sometimes there keeps its room or is greyed out, instead of coming and going.
- `Steady.hpp` gives labels and buttons the room for the longest text they will ever show.
- `ToolWindow` is the base of windows that ask nothing (*Hashes*, *Addon Tools*…). In a plain `QDialog`, Enter in a field presses some button.
- `SeekSlider` is the time line: a click goes there. Other sliders only move by a page.

`tests/app` uses the windows as a person would, off-screen: it clicks buttons, answers dialogs, compares where everything is before and after
(`test::places`), and looks for buttons that do nothing. For that, everything but `main()` is in the library `viewer_gui`.

## Theming

- Qt 6.10 uses the `windows11` style on Windows 11 (Fluent look).
- *System* mode calls `QStyleHints::unsetColorScheme()`, so Qt follows the OS
  setting live, including the dark title bar.
- *Light*/*Dark* call `QStyleHints::setColorScheme()` (Qt 6.8+).
- Custom-painted widgets (`HexView`, `ImageCanvas`) read colours from the
  palette at paint time.
- `Checkerboard` is the one switch for the pattern behind see-through pictures, `makeToggle()` a button that
  stays pressed and readable, `monospaceFont()` the font for code. A font with a list of families to
  choose from costs half a second when it is first used.
- File-type icons are SVGs with mid-saturation accents that work on both backgrounds.

## Add a game

`<game>` is a short name for the game, for example `blur`.

1. Find out how the formats of the game are made. Write a small program in Python for this, `tools/research/<game>_….py`.
2. Read all archives of the game with this program. Make sure that there are no errors.
3. Write a description of the formats into `docs/formats/<game>.md`.
4. Make the folder `src/games/<game>` with these files:

   | File | Contents |
   | --- | --- |
   | `CMakeLists.txt` | `add_library(viewer_game_<game> STATIC …)` with the library `viewer::core` |
   | `<Game>Game.cpp` | a class that comes from `Game`, and the function `registerModule` |
   | one file for each type of archive | a class that comes from `ArchiveFormat`, and one that comes from `Archive` |

   `registerModule` tells 26Viewer that the game is there:

   ```cpp
   void viewer::games::<game>::registerModule(GameRegistry& r)
   {
       r.add(std::make_unique<…>());
   }
   ```

5. In the function `registerContent()` of your class, register the archives and all types of files.
6. If the game has its own pictures or tables, add an `ImageDecoder` or a `StructureParser`, and register it there too.
7. Add the game to the build: `-DVIEWER_GAMES="blur;gta5;<game>"`. To add it for all builds, change `CMakeLists.txt`.
8. Write tests that make small archives themselves. `tests/test_blur_pak.cpp` is an example. Put them into `tests`, or into `tests/tests.cmake` of the module.
9. Do a test with the game: `26viewer-cli verify "[game folder]"`.
10. Write the guide for the users, `docs/games/<game>.md`: where the files are, what a user can change, and what is special in this game. `docs/games/gta5.md`
    is an example.
11. Write the guides for AI assistants, `src/games/<game>/guide/*.md`, and give them to 26Viewer in the function `guides()` of your class. They tell what the files of
    the game are, and where each item is. `src/games/gta5/Guides.cpp` is an example.
12. Add one line to the table in [Find your game](../README.md#find-your-game). Write all other data about the game into its own guide, and not into the README.
