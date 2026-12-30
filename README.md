# 26Viewer

Browse game files, preview 3D models and textures, and listen to sounds without unpacking the whole game.
26Viewer runs on **Windows** and supports **Blur** and **Grand Theft Auto V (Legacy)** on PC.

**[Download 26Viewer](https://github.com/C6G3/26Viewer/releases)** · [Getting started](#getting-started) · [Saving a copy](#saving-a-copy)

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
| **Blur** | Open `.pak` archives to view cars, textures and menu graphics. Explore entire tracks in 3D, see collision surfaces, play sounds and read handling settings or translations. View [custom cars, tracks and skins](#custom-cars-and-tracks-for-blur) that other players share. |
| **GTA V (Legacy)** | Browse `.rpf` archives, including archives inside other archives. Inspect vehicles and props, see which texture packs they use, play sounds and read game data. |

In a 3D preview, rotate the model, hide individual parts or turn on **Collision** to see the shapes the game uses for physics. Open several previews side by side to compare files.

Paint, glass and chrome mirror what’s around the model. The button beside **Reflections** chooses what that is: outdoors, a photo studio or a picture of your own, such as a panorama or a photo of a mirror ball.

**Try the animation above in Blur:**

1. Inside `[game folder]/cache/root.pak`, open `models/characters/male/japan/igm_japan_minor1.model`.
2. To show one spectator, uncheck **DefaultElement**, then check only rows **1, 6, 10, 16 and 19** beneath it. Count from the first **Material 0** row. Each row adds one body part.
3. Click **Animation…**, search for `crwd_stand03_standing_elated01.cycle`, select it and click **Load**. Press **Play** or drag the timeline to inspect a pose.

## Custom cars and tracks for Blur

Did someone send you a `.blurcar`, `.blurmap`, `.blurskin`, `.blurpowerups` or `.blurmusic` file and you want to know what’s inside? Drop it on the 26Viewer window, or choose **Open Archive…**. It opens like a folder: you see its 3D models, pictures, sounds and text files, and a double-click shows any of them. Songs play right there, with their cover.

![A custom car opened like a folder, with its 3D model, pictures and text files, and the button Show Car in 3D](docs/images/blur-custom-files.png)

To see everything put together, click the button at the top right of the list:

- **Show Car in 3D:** the car on its wheels, with its class, top speed, acceleration, drift, grip and strength, the car it takes the place of, and whose wheels and engine sound it uses.
- **Show Track in 3D:** the whole track, with its laps, length, road width, branches, hills, objects and power-ups.
- **Show All Pictures:** every picture of a skin or a set of power-up icons in a grid.
- **Show Details:** the playlists of a music pack, and what it changes in the menus.

| A custom car | A custom track |
| --- | --- |
| ![A blue custom car with its class, stats, wheels and engine sound](docs/images/blur-custom-car.png) | ![A custom track in the shape of an 8 with its laps, hills and objects](docs/images/blur-custom-track.png) |

If you’ve opened Blur in 26Viewer before, the button opens the game along with the file, so cars stand on their real wheels and tracks have their scenery.

## Your own songs in Blur

Close Blur, open `[game folder]` in 26Viewer and turn on Edit Mode. In `cache/root_streaming.pak`, select `ingamemusic.baf` and choose **Import…**. Pick your songs (`.mp3`, `.wav`, `.flac`, `.ogg` or `.m4a`): they’re converted and join the music of the races. Let 26Viewer back up the game’s files when it offers to.

In a sound bank’s preview, **Played by** shows what plays each sound. Right-click one to replace, rename or delete it, or to have it played instead of another.

## Add-ons for Blur

[BlurAddOns](https://github.com/C6G3/BlurAddOns) brings new cars into Blur without taking one of the game’s away. When Blur is open in 26Viewer, **Tools → Addon Tools** looks after them:

- **Pack and Unpack:** every add-on you have, with a button that makes a single `.pak` file of its folder, or a folder of its file.
- **Convert .blurcar:** cars made with Blur Map Builder become add-ons, with their body, wheels, stats, logo and sounds. Drop one, many or a whole folder: 26Viewer converts them one after the other into `.pak` files, or folders if you like. You can choose whether the game’s menu shows them in 3D, in any paint and with any reflections, or as a blue silhouette.
- **New Add-on:** one of the game’s cars, or another add-on, under a name of its own.
- **Showroom:** what one sees and hears of an add-on in the game’s showroom. Take its picture again, in 3D in any paint and with any reflections or as a blue silhouette like the game’s own cars, and give it another engine sound: one rev, two revs or full throttle of its own engine, of any car in the game or of another add-on, or a recording of yours. Compare *Now* and *New* before you change anything.

| Pack and unpack | Convert many cars at once |
| --- | --- |
| ![Addon Tools with a list of add-ons, each with a button to pack or unpack it](docs/images/blur-addon-tools.png) | ![Five .blurcar files on the list, with how their pictures will look and where they go](docs/images/blur-addon-convert.png) |
| **A new add-on** | **Its picture and sound in the showroom** |
| ![The page for a new add-on with its name, the car it starts as and where it goes](docs/images/blur-addon-new.png) | ![A Viper's 3D picture and engine sound as they are now, with a silhouette and a new sound beside them](docs/images/blur-addon-showroom.png) |

What gets replaced goes into the Recycle Bin.

## Changing files

26Viewer only reads until you turn on **Edit Mode** at the top right. Make a backup first: the red banner above an archive has a button for it, and **Restore Original** brings everything back.

Do changes last, and can they break the game? We tried every archive of Blur in the game:

| In `[game folder]/cache` | What happens |
| --- | --- |
| `root.pak`, `boot.pak`, `lut_rampak.pak`, `shaders-speed.pak`, `root_streaming.pak` | Changes count and are still there every time you start the game. A file that doesn’t fit can still stop it, so keep the backup. |
| `gamedata.pak` | Blur checks this one and closes itself when anything in it is different. |
| `gamedata_boot.pak` | Blur ignores changes. |

That’s why 26Viewer keeps the last two read-only. Copies of them in other folders can be edited, such as the ones Blur Map Builder keeps in `[game folder]/rebrn`.

## Saving a copy

Both options save a copy without changing the original game files. Choose a destination outside the game folder.

- **Extract** saves files and folders in their original formats.
- **Export** (`Ctrl+Alt+E`) converts files for other apps. For example, export a car as an OBJ, a texture as a PNG or a sound bank as a folder of WAV files.

## Updates

**Updates** in the menu bar turns green when there’s a new version. It shows what’s new, downloads it and installs it, and your settings stay. Prefer not to think about it? Tick **Install updates automatically** there. 26Viewer always tells you before it closes.

## More resources

- **Support:** If you enjoy 26Viewer, you can [support it on Patreon](https://patreon.com/C6g3?utm_medium=unknown&utm_source=join_link&utm_campaign=creatorshare_creator&utm_content=copyLink). The **Support** button at the top right of the window goes there, too.
- **AI assistants:** Open **Tools → AI Assistant (MCP)** to copy the settings for your assistant and test the connection.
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

Custom cars and tracks for Blur look the way [Blur Map Builder](https://github.com/MdPro64/blur-map-builder) by MDPRO (MIT) makes them: its source code shows how a road runs through its points, how a body is fitted onto its wheels and how a recording becomes an engine. Music packs come from [Blur Music Modder](https://github.com/Glowchaos98/BlurMusicModder) by Glowchaos98.

What models mirror are two panoramas from [Poly Haven](https://polyhaven.com) (CC0): [Urban Street 01](https://polyhaven.com/a/urban_street_01) by Andreas Mischok and [Studio Small 09](https://polyhaven.com/a/studio_small_09) by Sergej Majboroda.

The code here is our own; the formats are described in [docs/formats/](docs/formats/).

## Legal

Use 26Viewer with games you own. It contains no game models, pictures, sounds or keys. GTA V support includes a list of names and tables that require the key from your own copy of the game. Please don’t commit extracted game assets to this repository.

26Viewer is available under the [MIT License](LICENSE). Qt, FFmpeg and other bundled libraries have their own licences. You’ll find them and links to their source code in `[26Viewer folder]/licenses/`, where `[26Viewer folder]` is the folder containing `26Viewer.exe`.
