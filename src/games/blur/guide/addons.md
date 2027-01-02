# Blur: add-ons and plugins

These are **not from the game**. Blur itself has no mods, no scripts and no folder for new cars. If a game has the folders `addons` and `scripts`, these public projects put them there.

## Plugins

A plugin is a file with the extension `.asi` in the folder `scripts`. `winmm.dll` next to `Blur.exe` loads it. Each has its settings in a `.json` file and writes a `.log` file next to it.

| Plugin | What it does | Guides |
| --- | --- | --- |
| BlurAddOns | reads the folder `addons`: new cars near those of the game, and all their lamps, horns and sirens | https://github.com/C6G3/BlurAddOns |
| BlurTriggers | doors, lids, windows and buttons that a player clicks | https://github.com/C6G3/BlurTriggers |
| BlurScriptHook | a console and Lua scripts. A list of 1,103 functions and 3,297 variables of the game | https://github.com/C6G3/BlurScriptHook, https://c6g3.github.io/BlurScriptHook/ |
| BlurCef | web pages on the dashboard and in windows | https://github.com/C6G3/BlurCEF |
| BlurAdvancedCamera | the seat of the driver, a camera that flies, a driver who walks | https://github.com/C6G3/BlurAdvancedCamera |

## An add-on

An add-on is a folder in `addons`, or the same in one `.pak` file. `_` at the start of its name sets it to off. `list_addons` shows them all. This is the add-on "My Car":

| File | What it is |
| --- | --- |
| `my_car.bin` | its `AmaxVehicle` and the records to which this refers |
| `my_car handling.bin` | its `RP_CarDynamics`: how it drives |
| `my_car look.bin`, `my_car flares.bin` | its paint and its glass, the flares of its lamps |
| `loc/my_car.loc` | its names, in five languages |
| `ui/data/my_car.bpr` | its picture for the menus, and the badge |
| `models/vehicles/my_car.model`, `models/vehicles/wheels/my_car.model` | the car, and its rim |
| `audio/showroom.wav` | its sound in the showroom |
| `audio`, `animations`, `lua`, `BlurCef`, `cookies` | sounds, animations, scripts, web pages, and pictures for the light of its lamps |
| `BlurAddOns.json`, `BlurTriggers.json`, `BlurCef.json`, `BlurAdvancedCamera.json` | its settings for each plugin. The top of each file describes its names |
| `README.txt` | what each file is for, and the limits of the most important values |

- The tables have the same form as those of the game (guide `data`). Their records have numbers of their own, and can refer to records of the game.
- An add-on does not change or replace a file of the game.
- `BlurAddOns.log` tells which add-ons are in the game, and what is incorrect in the others.

## Files of other tools

| Type | What it is |
| --- | --- |
| `.blurcar`, `.blurmap`, `.blurskin`, `.blurpowerups` | a car, a track, the pictures of a car, the icons of power-ups, in the form of Blur Map Builder. Each is a `.zip` with a `.json` in it |
| `.blurmusic` | songs, in the form of Blur Music Modder |

`list_files` shows what is in them, as for an archive.
