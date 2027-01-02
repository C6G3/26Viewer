# GTA V: where the files are

Almost all files of Grand Theft Auto V are in archives (`.rpf`). An archive can contain archives, and the tools go into them as into folders: `x64e.rpf/levels/gta5/vehicles.rpf/adder.yft`.

## The archives of the game

| Path | Contents |
| --- | --- |
| `common.rpf` | `data`: tables as text (`.meta`, `.xml`, `.dat`) for vehicles, weapons, weather. `shaders` |
| `x64a.rpf` | `data`: tables in binary form: `carcols.ymt`, `carvariations.ymt`, `peds.ymt` |
| `x64b.rpf` | `data/lang`: texts, one archive for each language. `data/cdimages`: pictures of the menus |
| `x64c.rpf` | `anim`: animations |
| `x64e.rpf` | `levels/gta5/vehicles.rpf`: vehicles. `models/cdimages`: weapons and persons |
| `x64f.rpf` to `x64u.rpf` | `levels/gta5`: the map with its buildings and objects |
| `x64v.rpf` | `models/cdimages`: persons |
| `x64w.rpf` | `dlcpacks`: the first packs |
| `x64/audio` | `sfx`: sounds. `audio_rel.rpf`: their settings |
| `update/update.rpf` | newer versions of `common` and `x64`. `dlc_patch/<pack>`: newer files of a pack |
| `update/x64/dlcpacks/<pack>/dlc.rpf` | one folder for each pack. `mp…` are new vehicles, clothes and places. `patchday…` and `patch20…` are corrections |
| `mods` | only with a mod loader: changed copies of archives, with the same paths |

## Which file counts

**The same file can be in more than one archive.** The game uses the first that it finds in this sequence:

1. `mods`, if there is a mod loader
2. the packs `patch20…`, then `patchday…`. The highest number is the first
3. `update/update.rpf`
4. the other packs
5. the archives in the folder of the game

For example, `handling.meta` is in `common.rpf/data` and in `update/update.rpf/common/data`. The second one counts. If you give a tool only the end of a path, it tells you which file the game uses.

## Where to look

| You look for | Path |
| --- | --- |
| vehicles of the first version | `x64e.rpf/levels/gta5/vehicles.rpf` |
| newer vehicles | `update/x64/dlcpacks/<pack>/dlc.rpf/x64/levels/gta5/vehicles`, and the parts of the shop in `x64/levels/<pack>/vehiclemods` |
| textures that many vehicles use | `vehshare.ytd`, `vehshare_truck.ytd`, `vehshare_worn.ytd`, `vehshare_army.ytd` near the first vehicles |
| how vehicles drive | `update/update.rpf/common/data/handling.meta`. Vehicles of a pack: in the `common/data` of this pack |
| the list of vehicles | `update/update.rpf/common/data/levels/gta5/vehicles.meta`, and the same in each pack |
| weapons | `update/update.rpf/common/data/ai/weapons.meta` |
| weather, light, colors of the picture | `update/update.rpf/common/data/timecycle` |
| texts | `x64b.rpf/data/lang/american_rel.rpf`, and `update/update.rpf/x64/patch/data/lang` |
| which packs the game loads | `update/update.rpf/common/data/dlclist.xml` |
| the names of surfaces | `common.rpf/data/materials/materials.dat` |

**This game is large: more than 100 GB, and hundreds of thousands of files.** Give `list_files` and `search_text` a folder each time. A search in `update/update.rpf/common/data` takes a moment. A search in all archives stops at its limit.

## What reads which type

| Type | What it is | Tool |
| --- | --- | --- |
| `.yft` | object with parts that come off: each vehicle | `model_info`, `structure`, `export_model` |
| `.ydr`, `.ydd` | one model, many models | `model_info`, `structure`, `export_model` |
| `.ytd` | textures | `pictures` |
| `.ybn` | collision | `model_info` |
| `.meta`, `.xml`, `.ymt`, `.ymap`, `.ytyp`, `.pso` | data. The tools show all of them as XML | `read_file` |
| `.gxt2` | texts | `read_file`, `lookup` |
| `.awc` | sounds | `read_file` lists them. `extract` with `convert` writes `.wav` |
| `.ycd`, `.ysc`, `.fxc`, `.ynd`, `.ynv`, `.rel`, `.gfx` | animations, scripts, shaders, paths, settings of sounds, menus | no tool reads them |

## Names

The game does not store most names. It stores a number (`joaat`) that comes from the small letters of the name. `lookup` calculates it, and finds the name for a number if a file or the list of 26Viewer has this name. An unknown name shows as `hash_1A2B3C4D`.

## Locked archives

The archives of the game are locked with keys from `GTA5.exe`. Nobody can lock them again after a change. The game starts with a changed archive only if there is a mod loader. Thus change a copy in the folder `mods`, and not the original. In GTA Online, changed files can get an account banned.

The layout of each file format: https://github.com/C6G3/26Viewer/blob/main/docs/formats/gta5.md
