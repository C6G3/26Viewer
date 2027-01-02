# 26Viewer for GTA V

[Back to 26Viewer](../../README.md) · [Where the files are](#where-the-files-are) · [Try it](#try-it) · [What you can change](#what-you-can-see-and-change) ·
[The folder mods](#the-folder-mods) · [Examples](#examples) · [Names and numbers](#names-and-numbers)

This guide is for **Grand Theft Auto V** on PC. It shows what is special in this game. The [general guide](../../README.md) shows how you open a game, save its files and
change them.

| Version of the game | What 26Viewer can do |
| --- | --- |
| **Legacy**, with `GTA5.exe` | all functions in this guide |
| **Enhanced**, with `GTA5_Enhanced.exe` | It opens the archives and the data. It does not show the 3D models and the textures. |

The game must be on your PC. Its archives have a lock, and 26Viewer takes the key from your own copy of the game. 26Viewer does not contain this key.

| Adder | The values of the vehicles |
| --- | --- |
| ![Adder with links to its texture packs in the 3D viewer](../images/gta-adder.png) | ![The file handling.meta with the values of a vehicle](../images/gta-handling.png) |

`[game folder]` is the folder that contains `GTA5.exe`.

## Where the files are

| You look for | Path in `[game folder]` | Type |
| --- | --- | --- |
| vehicles | `x64e.rpf/levels/gta5/vehicles.rpf` | `.yft`, `.ytd` |
| newer vehicles and objects | `update/x64/dlcpacks`. Each folder is a pack, and its files are in `dlc.rpf`. | `.yft`, `.ydr`, `.ytd` |
| textures that many vehicles use | `x64e.rpf/levels/gta5/vehicles.rpf/vehshare.ytd` | `.ytd` |
| how the vehicles drive | `update/update.rpf/common/data/handling.meta` | `.meta` |
| the list of the vehicles | `update/update.rpf/common/data/levels/gta5/vehicles.meta` | `.meta` |
| the texts of the game | `x64b.rpf/data/lang` | `.gxt2` |
| sounds | `x64/audio/sfx` | `.awc` |

**The same file can be in more than one archive.** For example, `handling.meta` is in `common.rpf` and in `update.rpf`. The game uses the newest one. This is the
sequence, and the game uses the first file that it finds:

1. the folder `mods`, if there is a mod loader
2. the packs `patch…` in `update/x64/dlcpacks`, the newest first
3. `update/update.rpf`
4. the other packs in `update/x64/dlcpacks`
5. the archives in `[game folder]`

## Try it

1. Open `x64e.rpf`, and go to `levels/gta5/vehicles.rpf`.
2. Double-click `adder.yft`. The vehicle has its paint, its glass and its wheels.
3. At the bottom right, **Texture packs** shows the packs from which its textures come. Click one of them to open it.
4. Click **Collision** to see its collision shapes.

The list on the left shows the parts of the vehicle with their names in the game, for example `door_dside_f`.

## What you can see and change

| Files | You can see | You can change |
| --- | --- | --- |
| Archives (`.rpf`) | all files in them, and also archives in archives | Add, replace, rename and delete files and folders. |
| Vehicles and objects (`.yft`, `.ydr`, `.ydd`) | the 3D model with its textures, parts, collision and detail levels | Replace the file. Make the new file in Blender with [Sollumz](https://github.com/Sollumz/Sollumz). |
| Texture packs (`.ytd`) | all textures | Replace, add, rename and remove textures. The dimensions can be different. |
| Collision (`.ybn`) | the shapes in 3D | Replace the file. |
| Data (`.meta`, `.ymt`, `.ymap`, `.ytyp`, `.pso`) | the values as text (XML) | Change the values. If the file is not XML in the game, its lists must keep the same length. |
| Texts (`.gxt2`) | all texts | Change texts, and add new ones. |
| Sounds (`.awc`) | a list of sounds that you can play | Replace a sound. This is not possible for music and for some files with voices. |

**Export…** gives you the same formats as for all games: models as `.glb` or `.obj`, textures as pictures, sounds as `.wav`, and tables as text.

26Viewer does not read these files at this time: animations (`.ycd`), scripts (`.ysc`), shaders (`.fxc`), paths (`.ynd`, `.ynv`) and the settings of sounds (`.rel`).

## The folder mods

> [!CAUTION]
> Do not change the archives of the game itself. The game does not start with a changed archive if there is no mod loader. In GTA Online, your account can get a
> ban.

A mod loader, for example `OpenIV.asi`, looks for each archive in the folder `mods` first. Thus you change a copy, and the archives of the game stay as they are.

1. Install a mod loader.
2. In 26Viewer, right-click the archive, for example `x64e.rpf`.
3. Click **Copy to mods Folder**. 26Viewer makes the copy `[game folder]/mods/x64e.rpf`, and goes to it. If the archive has more
   than 1 GB, the copy is complete after some minutes.
4. Click **Edit Mode**, and change the files in this copy.

To go back to the files of the game, delete the copy.

If you try to change an archive of the game itself, 26Viewer shows a message. You can then select **Copy to mods Folder** or **Change the Original**.

> [!NOTE]
> We examined changed archives with the tools of other persons, and the tools read them correctly. We did not do a test in the game itself.

## Examples

### Replace a texture of a vehicle

1. Make a copy of `x64e.rpf` in the folder `mods`. See [The folder mods](#the-folder-mods).
2. In this copy, go to `levels/gta5/vehicles.rpf`, and double-click `bus.ytd`.
3. Select the texture `bus_posters_1024`.
4. Click **Replace…**, and select your picture.

![A texture pack with the textures of a bus, and one of them at its full dimensions](../images/gta-vehicle-textures.png)

### Change how a vehicle drives

1. Make a copy of `update/update.rpf` in the folder `mods`.
2. In this copy, go to `common/data`, and double-click `handling.meta`.
3. Press **Ctrl+F**, and write `<handlingName>ADDER`. The values of the Adder start at this line.
4. Change a value, for example `<fMass value="1800.000000" />`.
5. Press **Ctrl+S**, and click **Save**.

| Value | Function |
| --- | --- |
| `fMass` | the mass of the vehicle, in kg |
| `fInitialDriveForce` | the force of the engine. A larger number gives more acceleration. |
| `fInitialDriveMaxFlatVel` | the speed at which the engine is at its limit in the last gear |
| `nInitialDriveGears` | the number of gears |
| `fBrakeForce` | the force of the brakes |
| `fTractionCurveMax` | how much the tires hold the vehicle in a turn |

### Make a new archive

1. Open the folder in which you want the archive, and click **Edit Mode**.
2. Right-click the list, and click **New Archive…**.
3. Write a name for it.
4. Drop your files on the new archive.

After many changes, an archive can contain empty areas. **Tidy Up Archive…** removes them, and the file becomes smaller.

## Names and numbers

GTA V uses a number for almost each name. 26Viewer knows more than 22,000 names, and also the names of all files that it opened. If it does not know a name, you see the
number, for example `hash_1A2B3C4D`.

**Tools → Hashes…** shows the number for a name. For example, `adder` is `0xB779A091`.

## More information

| You want to | See |
| --- | --- |
| use 26Viewer for GTA V in the command line | [Commands for GTA V](../CLI.md#commands-for-gta-v-legacy) |
| know how the files are made | [File formats of GTA V](../formats/gta5.md) |
| make or change 3D models | [Sollumz, an add-on for Blender](https://github.com/Sollumz/Sollumz) |

The support for GTA V uses the work of [CodeWalker](https://github.com/dexyfex/CodeWalker), gta-toolkit and Sollumz. See [Credits](../../README.md#credits).
