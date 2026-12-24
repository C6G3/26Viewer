# 26Viewer

Browse game files, preview 3D models and textures, and listen to sounds without unpacking the whole game.
26Viewer runs on **Windows** and supports **Blur** and **Grand Theft Auto V (Legacy)** on PC.

**[Download 26Viewer](https://github.com/C6G3/26Viewer/releases)** · [Getting started](#getting-started) · [Editing game files](#editing-game-files)

| Blur · Dodge Viper ACR | GTA V · Adder |
| --- | --- |
| ![Dodge Viper ACR with its parts listed in the 3D viewer](docs/images/blur-viper.png) | ![Adder with links to its texture packs in the 3D viewer](docs/images/gta-adder.png) |
| **Blur · Crowd animation** | **GTA V · Shared vehicle textures** |
| ![A spectator jumps and cheers as the animation timeline advances](docs/images/blur-crowd.gif) | ![Grid of licence plates, badges and other vehicle textures](docs/images/gta-vehicle-textures.png) |

## Getting started

1. Choose **one** download from [Releases](https://github.com/C6G3/26Viewer/releases). Run the **installer** for a Start menu shortcut, or extract the **portable ZIP** and run `26Viewer.exe`.
2. Open 26Viewer, choose your game and select the folder where you installed it. That’s what `[game folder]` means in the examples below.
3. Open an archive just like a folder. Double-click a file to preview it in a separate window.

| Browse an archive | Preview a texture |
| --- | --- |
| ![Blur’s flag textures inside root.pak](docs/images/screenshot-dark.png) | ![Preview of the Amboy flag texture](docs/images/screenshot-light.png) |

**Try the flag preview in Blur:** open `[game folder]/cache/root.pak`, browse to `graphics/textures/flags` and double-click `amboyflag.texture`.

Looking for a specific file? Press `Ctrl+F` to search the current folder and everything inside it. Select the game at the top of the tree to search the whole installation. If you already know the path, press `Ctrl+L` to jump to it.

## What can I preview?

| Game | What to explore |
| --- | --- |
| **Blur** | Open `.pak` archives to view cars, textures and menu graphics. Explore entire tracks in 3D, see collision surfaces, play sounds and read handling settings or translations. |
| **GTA V (Legacy)** | Browse `.rpf` archives, including archives inside other archives. Inspect vehicles and props, see which texture packs they use, play sounds and read game data. |

In a 3D preview, rotate the model, hide individual parts or turn on **Collision** to see the shapes the game uses for physics. Open several previews side by side to compare files.

**Try the animation above in Blur:**

1. Inside `[game folder]/cache/root.pak`, open `models/characters/male/japan/igm_japan_minor1.model`.
2. To show one spectator, uncheck **DefaultElement**, then check only rows **1, 6, 10, 16 and 19** beneath it. Count from the first **Material 0** row. Each row adds one body part.
3. Click **Animation…**, search for `crwd_stand03_standing_elated01.cycle`, select it and click **Load**. Press **Play** or drag the timeline to inspect a pose.

## Saving a copy

Leave **Edit Mode off** and choose a destination outside the game folder. Which option you need depends on how you plan to use the file:

- **Extract** keeps the original format. Use it to save a file or folder you want to put back into the game later.
- **Export** (`Ctrl+Alt+E`) converts files for other apps. For example, export a car as an OBJ, a texture as a PNG or a sound bank as a folder of WAV files.

To compare your work with the originals, choose **Open Folder** and select your mod folder. It appears alongside the game, and previews refresh when you save changes in another app.

## Editing game files

**Edit Mode is off by default.** Before changing anything, choose where to work:

- **GTA V:** Accept the offer to work on a copy in `[game folder]/mods/` so the original archive stays intact. Use a mod loader for single-player only. **Going online with modified archives can get you banned.**
- **Blur:** Version 1.2 may reject changes to signed `gamedata*.pak` archives, including changes to handling, names and colours.

1. Press `Ctrl+M` and confirm. A red **EDIT MODE** badge appears.
2. If you see **Not backed up**, click **Back Up Now**. Backups go in `[game folder]/backup/`. For example, Blur’s `root.pak` is backed up to `[game folder]/backup/cache/root.pak`.
3. Use **Replace** (`Ctrl+R`) for a file in the original format, or **Import** (`Ctrl+I`) to turn an edited picture or a folder of WAV files back into a game texture or sound bank.

To replace several files at once, use **Replace from Folder** (`Ctrl+Shift+R`). Keep the same folder structure as the original so 26Viewer can match each file by its path.

To undo a change, select the file and choose **Restore Original**. Selecting a file inside an archive restores just that file. Restoring the whole archive discards **all** changes made to it since the backup.

## More help

- **AI assistants:** Open **Tools → AI Assistant (MCP)** to copy the settings for your assistant and test the connection. Edits are disabled by default.
- **Automation:** See the [command-line examples and AI setup guide](docs/CLI.md).
- **Development:** [Build from source](docs/BUILDING.md) · [Architecture](docs/ARCHITECTURE.md) · [File formats](docs/formats/) · [Roadmap](docs/ROADMAP.md)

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

Use 26Viewer with games you own. It contains no game models, pictures, sounds or keys. GTA V support includes a list of names and tables that require the key from your own copy of the game. Please don’t commit extracted game assets to this repository.

26Viewer is available under the [MIT License](LICENSE). Qt, FFmpeg and other bundled libraries have their own licences. You’ll find them and links to their source code in `[26Viewer folder]/licenses/`, where `[26Viewer folder]` is the folder containing `26Viewer.exe`.
