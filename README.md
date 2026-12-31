# 26Viewer

26Viewer opens the files of a game: 3D models, pictures, sounds, tables and texts. You see them without the game, you save them as usual files,
and you replace them with your own. It is a program for Windows, for **Blur** (2010, PC) and for **Grand Theft Auto V (Legacy)**.

**[Download 26Viewer](https://github.com/C6G3/26Viewer/releases)** · [Install it](#install-it) · [Save files of the game](#save-files-of-the-game) ·
[Change files of the game](#change-files-of-the-game)

| Blur · Dodge Viper ACR | GTA V · Adder |
| --- | --- |
| ![Dodge Viper ACR with its parts listed in the 3D viewer](docs/images/blur-viper.png) | ![Adder with links to its texture packs in the 3D viewer](docs/images/gta-adder.png) |
| **Blur · Crowd animation** | **GTA V · Shared vehicle textures** |
| ![A spectator moves, and the timeline shows the time of the animation](docs/images/blur-crowd.gif) | ![License plates, badges and other textures of vehicles](docs/images/gta-vehicle-textures.png) |

These words have a special meaning in the guides:

| Word | Meaning |
| --- | --- |
| **archive** | One file that contains many files, for example `root.pak`. The game keeps its files in archives. |
| **add-on** | A folder, or one `.pak` file, with new items for Blur, for example a new car. The plugin [BlurAddOns](https://github.com/C6G3/BlurAddOns) uses it. |
| `[game folder]` | The folder in which you installed the game. For Blur, it contains `Blur.exe`. |

## Install it

64-bit Windows 10 or 11 is necessary.

1. Open the page [Releases](https://github.com/C6G3/26Viewer/releases).
2. Download **one** file:
   - The file that ends with `setup.exe` installs the program. Start it, and follow its steps.
   - The file that ends with `x64.zip` is for use without installation. Unzip it into a folder, and start `26Viewer.exe`.
3. If Windows shows "Windows protected your PC", click **More info**, then **Run anyway**.

To get a newer version, click **Updates** in the menu bar. The word is green when there is a new version. Your settings stay.

## Open a game

1. Start 26Viewer, and click **Open Game…**.
2. Select your game, and then `[game folder]`.
3. Open an archive as you open a folder: double-click it.
4. Double-click a file. It opens in its own window.

| Look into an archive | Look at a texture |
| --- | --- |
| ![The flag textures of Blur in root.pak](docs/images/screenshot-dark.png) | ![The texture of the Amboy flag](docs/images/screenshot-light.png) |

**Try this in Blur:** open `[game folder]/cache/root.pak`, go to `graphics/textures/flags`, and double-click `amboyflag.texture`.

| You want to | Do this |
| --- | --- |
| find a file | Press **Ctrl+F**. The search examines the open folder and all folders in it. Select the game at the top of the tree to examine all files. |
| go to a path that you know | Press **Ctrl+L**. |
| go back, forward or up | Click the arrows above the list, or press **Alt+Left**, **Alt+Right** or **Backspace**. The side buttons of a mouse also operate. |
| see all open windows | Click the menu **Window**. |

## What you can see

| Game | Files |
| --- | --- |
| **Blur** | cars, tracks in 3D, textures, fonts, drawings of the menus, sounds, animations, tables with the values of cars, and translations. Also [files of Blur Map Builder](#files-of-blur-map-builder). |
| **GTA V (Legacy)** | `.rpf` archives, also archives in archives. Vehicles, objects, texture packs, sounds and data. |

You can also drop one file on the window: a model, a picture, a song or a font (`.ttf`, `.otf`, `.woff`).

In the window of a 3D model:

- Turn the model with the left mouse button.
- Clear the check box of a part to hide it.
- Click **Collision** to see the shapes that the game uses for collisions.
- Click the button near **Reflections** to change what you see on paint, glass and metal. Select **Outdoors**, **Studio**, or **Choose a Picture…**.

**Try an animation in Blur:**

1. In `[game folder]/cache/root.pak`, open `models/characters/male/japan/igm_japan_minor1.model`.
2. To show only one person, clear **DefaultElement**. Then select only the rows **1, 6, 10, 16 and 19** below it. The first row is the first **Material 0**.
3. Click **Animation…**, and write `crwd_stand03_standing_elated01.cycle` into the search.
4. Select the animation, and click **Load**.
5. Click **Play**.

If you open a `.cycle` file directly, you see its time, all parts that it moves, and which files use it. For an add-on car, you also get the line for
`BlurTriggers.ini`.

## Save files of the game

**Export…** (**Ctrl+E**) saves the selected files. It does not change the game. **Export All…** (**Ctrl+Shift+E**) saves all files of the open folder.

1. Select one or more files or folders.
2. Click **Export…**.
3. Select **Converted** to get usual files, or **As it is in the game** to get the original files.
4. If you selected **Converted**, select the formats.
5. Select a folder that is not in `[game folder]`.

| Files of the game | What you get with **Converted** |
| --- | --- |
| 3D models | glTF (`.glb`): one file with all textures. Or Wavefront (`.obj`) with its `.mtl` file and a folder of textures. |
| Textures | PNG, DDS, JPG or BMP |
| Texture packs (`.bpr`, `.ytd`) | a folder with a picture for each texture |
| Drawings of the menus (`.ipf`) | SVG, or a picture |
| Fonts (`.pf`) | TrueType (`.ttf`) |
| Sound banks | a folder with a WAV file for each sound |
| Tables | text |

The window shows which files it cannot change. You get these files as they are in the game.

## Change files of the game

> [!CAUTION]
> Make a backup before you change a file. An incorrect file can stop the game.

1. Close the game.
2. In 26Viewer, click **Edit Mode**.
3. If a red line shows "is not backed up", click **Back Up Now**. The backup goes into the folder `backup` of the game.
4. Change the file:

| You want to | Do this |
| --- | --- |
| replace a file, or add a new one | Drop your file on the folder, or click **Import…**. A file with the same name replaces the file of the game. |
| change a value or a text | Double-click the file. Change it, press **Ctrl+S**, and click **Save**. |
| replace a picture in a texture pack | Double-click the pack, select the picture, and click **Replace…**. |
| delete or rename a file | Right-click it. |
| go back to the file of the game | Right-click it, and click **Restore Original…**. |

These are the results of our tests with all archives of Blur:

| Archive in `[game folder]/cache` | Result of a change |
| --- | --- |
| `root.pak`, `boot.pak`, `lut_rampak.pak`, `shaders-speed.pak`, `root_streaming.pak` | The game uses your change. It stays. |
| `gamedata.pak` | The game does a check of this archive. If there is a change, the game stops. |
| `gamedata_boot.pak` | The game does not use changes. |

Thus you cannot change `gamedata.pak` and `gamedata_boot.pak` in `cache`. You can change copies of them in other folders, for example in
`[game folder]/rebrn`. 26Viewer changes only the archive in which you work.

### Add your own songs to Blur

1. Do steps 1 to 3 of [Change files of the game](#change-files-of-the-game).
2. Go to `cache/root_streaming.pak`, and select `ingamemusic.baf`.
3. Click **Import…**, and select your songs. `.mp3`, `.wav`, `.flac`, `.ogg` and `.m4a` are possible.

The songs are then in the music of the races. To delete one, double-click `ingamemusic.baf`, right-click the song, and click **Delete…**.

In each sound file, **Played by** shows which parts of the game use a sound. If you delete a sound that the game uses, 26Viewer asks you which sound the
game must play as a replacement.

### Change pictures and fonts in the menus of Blur

These files are in `cache/root.pak`, in the folder `ui/data`:

| File | Contents |
| --- | --- |
| `ui_common.bpr`, `ui_frontend.bpr` | pictures of the menus |
| `ui_game.bpr` | pictures of the race |
| `ui_font_eur.dat`, `ui_font_eur.bpr` | the letters of almost all texts |
| `pf` | the numbers in the race, and some other texts |

- **Picture:** drop your picture on the file. It replaces the picture with the same name. Its dimensions can be different.
- **Font:** drop a `.ttf`, `.otf` or `.woff` file on `ui_font_eur.dat` or on a `.pf` file. Then select which font of the game it replaces.

## Add-ons for Blur

[BlurAddOns](https://github.com/C6G3/BlurAddOns) puts new cars into Blur, and all cars of the game stay. **Tools → Addon Tools** makes these cars and changes them:

| Page | Function |
| --- | --- |
| **Pack and Unpack** | Makes one `.pak` file from the folder of an add-on, or a folder from the file. |
| **Convert .blurcar** | Makes add-ons from cars of Blur Map Builder. You can do this for many files at the same time. |
| **New Add-on** | Makes a new car from a car of the game, or from a different add-on. |
| **Showroom** | Makes a new picture for the menu, and a new engine sound for the showroom. |

| Pack and unpack add-ons | Change many `.blurcar` files into add-ons |
| --- | --- |
| ![Addon Tools with a list of add-ons, each with a button to pack or unpack it](docs/images/blur-addon-tools.png) | ![Five .blurcar files in the list, with their pictures and the folder for the add-ons](docs/images/blur-addon-convert.png) |
| **A new add-on** | **Its picture and sound in the showroom** |
| ![The page for a new add-on, with its name, its base car and its folder](docs/images/blur-addon-new.png) | ![The 3D picture and the engine sound of a Viper, with a silhouette and a new sound](docs/images/blur-addon-showroom.png) |

The guide [Make an add-on car](https://github.com/C6G3/BlurAddOns/blob/main/docs/MAKE-A-CAR.md) shows all steps for your first car. Files that 26Viewer replaces go
into the Recycle Bin.

## Files of Blur Map Builder

1. Drop a `.blurcar`, `.blurmap`, `.blurskin`, `.blurpowerups` or `.blurmusic` file on the window. It opens as a folder.
2. Double-click a file in it to see it.
3. Click the button at the top right of the list to see the full result:

| Button | What you see |
| --- | --- |
| **Show Car in 3D** | the car on its wheels, with its class and its values |
| **Show Track in 3D** | the full track, with its laps, length, hills, objects and power-ups |
| **Show All Pictures** | all pictures of a skin, or of a set of power-ups |
| **Show Details** | the lists of songs, and what they change in the menus |

![A custom car that is open as a folder, with its files and the button Show Car in 3D](docs/images/blur-custom-files.png)

| A custom car | A custom track |
| --- | --- |
| ![A blue custom car with its class, values, wheels and engine sound](docs/images/blur-custom-car.png) | ![A custom track in the shape of an 8 with its laps, hills and objects](docs/images/blur-custom-track.png) |

If you opened Blur in 26Viewer before, the car has its correct wheels, and the track has its landscape.

## More information

| Subject | See |
| --- | --- |
| Use 26Viewer without its window, in the command line | [Commands](docs/CLI.md) |
| Let an AI assistant read the files of a game | **Tools → AI Assistant (MCP)**, and [Commands](docs/CLI.md) |
| Build the program | [Build](docs/BUILDING.md), [Architecture](docs/ARCHITECTURE.md), [Roadmap](docs/ROADMAP.md) |
| The formats of the files | [File formats](docs/formats/) |

If something is incorrect, [write to us](https://github.com/C6G3/26Viewer/issues).

## Credits

26Viewer uses the work of these persons and projects:

| Project | What 26Viewer uses |
| --- | --- |
| [CodeWalker](https://github.com/dexyfex/CodeWalker) by dexyfex and contributors | the structure of almost all files of GTA V, the names for its hashes, and the tables of its cipher |
| gta-toolkit by Neodymium (MIT) | the cipher of the archives of GTA V |
| [Sollumz](https://github.com/Sollumz/Sollumz) | models and materials of GTA V. We compared our results with its results. |
| [vicerpf](https://github.com/0x000NULL/vicerpf) by Ethan Aldrich (MIT) | more file formats of the same engine |
| [bcdec](https://github.com/iOrange/bcdec) by Sergii Kudlai (MIT / public domain) | the tables for BC7 textures |
| [Blur Map Builder](https://github.com/MdPro64/blur-map-builder) by MDPRO (MIT) | the rules for custom cars and tracks: the shape of a road, the position of a body on its wheels, and the engine sound |
| [Blur Music Modder](https://github.com/Glowchaos98/BlurMusicModder) by Glowchaos98 | the format of `.blurmusic` files |
| [Poly Haven](https://polyhaven.com) (CC0): [Urban Street 01](https://polyhaven.com/a/urban_street_01) by Andreas Mischok, and [Studio Small 09](https://polyhaven.com/a/studio_small_09) by Sergej Majboroda | the two pictures that you see on paint, glass and metal |

The code in this repository is our own. The [file formats](docs/formats/) have their own guide.

## Legal

Use 26Viewer only with games that you own. It does not contain models, pictures, sounds or keys of a game. For GTA V, it contains a list of names, and tables. The
tables operate only with the key from your own copy of the game. Do not put files of a game into this repository.

26Viewer has the [MIT License](LICENSE). Qt, FFmpeg and the other libraries have their own licenses. These, and links to their source code, are in
`[26Viewer folder]/licenses/`. `[26Viewer folder]` is the folder that contains `26Viewer.exe`.
