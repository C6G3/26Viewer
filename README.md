# 26Viewer

26Viewer opens the files of a game: 3D models, pictures, sounds, tables and texts. You see them without the game, you save them as usual files,
and you replace them with your own. It is a program for Windows, and it is made for more than one game.

**[Download 26Viewer](https://github.com/C6G3/26Viewer/releases)** · [Install it](#install-it) · [Find your game](#find-your-game) ·
[Save files of the game](#save-files-of-the-game) · [Change files of the game](#change-files-of-the-game)

| Blur · Dodge Viper ACR | GTA V · Adder |
| --- | --- |
| ![Dodge Viper ACR with its parts listed in the 3D viewer](docs/images/blur-viper.png) | ![Adder with links to its texture packs in the 3D viewer](docs/images/gta-adder.png) |

## Find your game

Each game has its own guide. It tells you where the files are, what you can change, and what is special in this game.

| Game | Guide | Some of its subjects |
| --- | --- | --- |
| **Blur** (2010, PC) | **[26Viewer for Blur](docs/games/blur.md)** | cars, tracks, your own songs, pictures and fonts of the menus, new cars as add-ons, files of Blur Map Builder |
| **Grand Theft Auto V (Legacy)** (PC) | **[26Viewer for GTA V](docs/games/gta5.md)** | vehicles, texture packs, sounds, the values of vehicles, the folder `mods` |

This page shows what is the same for all games. These words have a special meaning in all guides:

| Word | Meaning |
| --- | --- |
| **archive** | One file that contains many files, for example `root.pak` in Blur, or `common.rpf` in GTA V. |
| `[game folder]` | The folder in which you installed the game. |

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

| Look into an archive (Blur) | Look at a texture pack (GTA V) |
| --- | --- |
| ![The flag textures of Blur in root.pak](docs/images/screenshot-dark.png) | ![A texture pack with the textures of a bus, and one of them at its full dimensions](docs/images/gta-vehicle-textures.png) |

| You want to | Do this |
| --- | --- |
| find a file | Press **Ctrl+F**. The search examines the open folder and all folders in it. Select the game at the top of the tree to examine all files. |
| go to a path that you know | Press **Ctrl+L**. |
| go back, forward or up | Click the arrows above the list, or press **Alt+Left**, **Alt+Right** or **Backspace**. The side buttons of a mouse also operate. |
| find the number that the game uses for a name, or the name for a number | Click **Tools → Hashes…**, or press **Ctrl+Shift+H**. The tables of a game frequently contain such numbers. |
| see all open windows | Click the menu **Window**. |

You can also drop one file on the window, without a game: a model, a picture, a song or a font (`.ttf`, `.otf`, `.woff`).

## Look at a file

| Type of file | What you can do |
| --- | --- |
| 3D model | Turn it with the left mouse button. Clear the check box of a part to hide the part. |
| Texture, texture pack | See each texture, and its red, green, blue and alpha channels. |
| Sound | Play it. |
| Video | Play it. |
| Table, text | Read it, and find words in it with **Ctrl+F**. |
| All other files | The pages **Structure** and **Hex** show what is in them. |

In the window of a 3D model:

- Click **Collision** to see the shapes that the game uses for collisions.
- Click **Textures…** to see all textures of the model.
- Click the button near **Reflections** to change what you see on paint, glass and metal. Select **Outdoors**, **Studio**, or **Choose a Picture…**.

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
| Texture packs | a folder with a picture for each texture |
| Sounds | a folder with a WAV file for each sound |
| Tables | text |

Some games have more types, for example fonts. The guide of the game shows them. The window shows which files it cannot change. You get these files as they
are in the game.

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

**Each game has its own rules.** Some games do a check of their files, and some games use changed files only from a special folder. Read the part about changes
in the guide of your game first: [Blur](docs/games/blur.md#which-archives-you-can-change), [GTA V](docs/games/gta5.md#the-folder-mods).

## More information

| Subject | See |
| --- | --- |
| Blur | [26Viewer for Blur](docs/games/blur.md), [its file formats](docs/formats/blur.md) |
| GTA V | [26Viewer for GTA V](docs/games/gta5.md), [its file formats](docs/formats/gta5.md) |
| Use 26Viewer without its window, in the command line | [Commands](docs/CLI.md) |
| Let an AI assistant read the files of a game | **Tools → AI Assistant (MCP)**, and [Commands](docs/CLI.md#use-an-ai-assistant) |
| Build the program | [Build](docs/BUILDING.md), [Architecture](docs/ARCHITECTURE.md), [Roadmap](docs/ROADMAP.md) |
| Add a different game to 26Viewer | [Add a game](docs/ARCHITECTURE.md#add-a-game) |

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
