# 26Viewer for Blur

[Back to 26Viewer](../../README.md) · [Where the files are](#where-the-files-are) · [Try it](#try-it) ·
[Which archives you can change](#which-archives-you-can-change) · [Your own songs](#add-your-own-songs) ·
[Pictures and fonts of the menus](#change-pictures-and-fonts-in-the-menus) · [Add-ons](#make-new-cars-add-ons) · [Blur Map Builder](#files-of-blur-map-builder)

This guide is for **Blur** (2010, PC), version 1.2. It shows what is special in this game. The [general guide](../../README.md) shows how you open a game, save its files
and change them.

| Dodge Viper ACR | An animation of the crowd |
| --- | --- |
| ![Dodge Viper ACR with its parts listed in the 3D viewer](../images/blur-viper.png) | ![A spectator moves, and the timeline shows the time of the animation](../images/blur-crowd.gif) |

These words have a special meaning in this guide:

| Word | Meaning |
| --- | --- |
| `[game folder]` | The folder that contains `Blur.exe`. |
| **add-on** | A folder, or one `.pak` file, with new items for Blur, for example a new car. The plugin [BlurAddOns](https://github.com/C6G3/BlurAddOns) uses it. |

## Where the files are

| You look for | Path in `[game folder]` | Type |
| --- | --- | --- |
| cars, and their wheels | `cache/root.pak/models/vehicles` | `.model` |
| persons, buildings and other objects | `cache/root.pak/models` | `.model` |
| tracks in 3D | `levels` | `.levelrender` |
| textures | `cache/root.pak/graphics/textures` | `.texture` |
| animations | `cache/root.pak/animations` | `.cycle` |
| pictures, drawings and fonts of the menus | `cache/root.pak/ui/data` | `.bpr`, `.ipf`, `.pf` |
| songs | `cache/root_streaming.pak` | `.baf` |
| sounds of cars and power-ups | `cache/root.pak/audio` | `.baf` |
| when the game plays each sound | `cache/root.pak/audio/dat` | `.dat` |
| the values of the cars | `cache/gamedata.pak/gamedata/xt` | `.bin` |
| the texts of the game, in five languages | `cache/gamedata.pak/gamedata/xt/loc` | `.loc` |
| videos | `UI/movies` | `.bik` |

## Try it

**A texture:** open `cache/root.pak`, go to `graphics/textures/flags`, and double-click `amboyflag.texture`.

![The texture of the Amboy flag](../images/screenshot-light.png)

**An animation:**

1. In `cache/root.pak`, open `models/characters/male/japan/igm_japan_minor1.model`.
2. To show only one person, clear **DefaultElement**. Then select only the rows **1, 6, 10, 16 and 19** below it. The first row is the first **Material 0**.
3. Click **Animation…**, and write `crwd_stand03_standing_elated01.cycle` into the search.
4. Select the animation, and click **Load**.
5. Click **Play**.

If you open a `.cycle` file directly, you see its time, all parts that it moves, and which files use it. For an add-on car, you also get the line for
`BlurTriggers.json`.

**A name:** click **Tools → Hashes…**, and write `0xd2266d99`. This is the number of the text `VEH_MOD_VIPERACR`, the name of the Viper ACR.

## Save files

**Export…** changes these types of Blur also:

| Files of the game | What you get with **Converted** |
| --- | --- |
| Drawings of the menus (`.ipf`) | SVG, or a picture |
| Fonts (`.pf`) | TrueType (`.ttf`) |

## Which archives you can change

These are the results of our tests with all archives of Blur:

| Archive in `[game folder]/cache` | Result of a change |
| --- | --- |
| `root.pak`, `boot.pak`, `lut_rampak.pak`, `shaders-speed.pak`, `root_streaming.pak` | The game uses your change. It stays. |
| `gamedata.pak` | The game does a check of this archive. If there is a change, the game stops. |
| `gamedata_boot.pak` | The game does not use changes. |

Thus you cannot change `gamedata.pak` and `gamedata_boot.pak` in `cache`. You can change copies of them in other folders, for example in
`[game folder]/rebrn`. 26Viewer changes only the archive in which you work.

To change the values of a car, [make an add-on](#make-new-cars-add-ons). It has its own copy of these tables.

## Add your own songs

1. Do steps 1 to 3 of [Change files of the game](../../README.md#change-files-of-the-game).
2. Go to `cache/root_streaming.pak`, and select `ingamemusic.baf`.
3. Click **Import…**, and select your songs. `.mp3`, `.wav`, `.flac`, `.ogg` and `.m4a` are possible.

The songs are then in the music of the races. To delete one, double-click `ingamemusic.baf`, right-click the song, and click **Delete…**.

In each sound file, **Played by** shows which parts of the game use a sound. If you delete a sound that the game uses, 26Viewer asks you which sound the
game must play as a replacement.

## Change pictures and fonts in the menus

These files are in `cache/root.pak`, in the folder `ui/data`:

| File | Contents |
| --- | --- |
| `ui_common.bpr`, `ui_frontend.bpr` | pictures of the menus |
| `ui_game.bpr` | pictures of the race |
| `ui_font_eur.dat`, `ui_font_eur.bpr` | the letters of almost all texts |
| `pf` | the numbers in the race, and some other texts |

- **Picture:** drop your picture on the file. It replaces the picture with the same name. Its dimensions can be different.
- **Font:** drop a `.ttf`, `.otf` or `.woff` file on `ui_font_eur.dat` or on a `.pf` file. Then select which font of the game it replaces.

## Make new cars: add-ons

[BlurAddOns](https://github.com/C6G3/BlurAddOns) puts new cars into Blur, and all cars of the game stay. **Tools → Addon Tools** makes these cars and changes them:

| Page | Function |
| --- | --- |
| **Pack and Unpack** | Makes one `.pak` file from the folder of an add-on, or a folder from the file. |
| **Convert .blurcar** | Makes add-ons from cars of Blur Map Builder. You can do this for many files at the same time. |
| **New Add-on** | Makes a new car from a car of the game, or from a different add-on. You also select how its picture for the menu looks. The new folder contains a `README.txt`, which tells you what you can change, and where. It also contains the settings for the plugins. |
| **Showroom** | Makes a new picture for the menu, and a new engine sound for the showroom. **Recording of the game** in **Rev** gives the car the sound that the game has for it. |

| Pack and unpack add-ons | Change many `.blurcar` files into add-ons |
| --- | --- |
| ![Addon Tools with a list of add-ons, each with a button to pack or unpack it](../images/blur-addon-tools.png) | ![Five .blurcar files in the list, with their pictures and the folder for the add-ons](../images/blur-addon-convert.png) |
| **A new add-on** | **Its picture and sound in the showroom** |
| ![The page for a new add-on, with its name, its base car, its picture and its folder](../images/blur-addon-new.png) | ![The picture and the engine sound of a Viper, each before and after the change](../images/blur-addon-showroom.png) |

A new add-on contains these settings. They are text files with the extension `.json`, and 26Viewer and all text editors open them. The top of each file describes its names:

| File | What it changes |
| --- | --- |
| `BlurAddOns.json` | the name of the add-on, lamps, indicators, underglow, horn and siren, mirrors, and how the driver changes the gear |
| `BlurTriggers.json` | the points on the car that a player can click: doors, a roof, buttons |
| `BlurCef.json` | the displays that show a web page |
| `BlurAdvancedCamera.json` | the position of the eyes of the driver |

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

![A custom car that is open as a folder, with its files and the button Show Car in 3D](../images/blur-custom-files.png)

| A custom car | A custom track |
| --- | --- |
| ![A blue custom car with its class, values, wheels and engine sound](../images/blur-custom-car.png) | ![A custom track in the shape of an 8 with its laps, hills and objects](../images/blur-custom-track.png) |

If you opened Blur in 26Viewer before, the car has its correct wheels, and the track has its landscape.

## More information

| You want to | See |
| --- | --- |
| use 26Viewer for Blur in the command line | [Commands for Blur](../CLI.md#commands-for-blur) |
| know how the files are made | [File formats of Blur](../formats/blur.md) |
| change a 3D model | [Blur Model Tools, the add-on for Blender](https://github.com/C6G3/Blur-Model-Tools) |
| add doors, displays, scripts and cameras | [BlurScriptHook and its plugins](https://github.com/C6G3/BlurScriptHook) |
