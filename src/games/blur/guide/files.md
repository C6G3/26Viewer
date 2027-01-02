# Blur: where the files are

Blur (Bizarre Creations, 2010) is a racing game with power-ups. Almost all its files are in archives (`.pak`) in the folder `cache`. The tracks and the videos are not.

## The folders of the game

| Path | Files | Contents |
| --- | --- | --- |
| `cache/root.pak` | 3,388 | models, textures, animations, sounds, menus |
| `cache/gamedata.pak` | 589 | the data tables, and the texts in five languages |
| `cache/root_streaming.pak` | 67 | sound banks that the game plays from the disk: music, and the surroundings of the tracks |
| `cache/boot.pak` | 718 | copies of files that are also in `root.pak`: power-ups, effects, persons. **The game takes these copies** |
| `cache/gamedata_boot.pak` | 48 | copies of some tables for the start. The game takes those in `gamedata.pak` |
| `cache/lut_rampak.pak` | 5 | color tables of the showroom. The game takes these, not those in `root.pak` |
| `cache/shaders-speed.pak` | 1,255 | compiled shaders (`.fxb`) |
| `levels/<track>` | 4 for each track | `Level.levelrender` and `Level.levelstream` are what you see, `Level.levelphysics` is the collision, `Level.level` a short definition |
| `UI/movies` | 31 | videos (`.bik`) |

Folders that are **not** from the game, and that `overview` shows in many installations:

| Path | What it is |
| --- | --- |
| `addons`, `scripts`, `winmm.dll` | add-on cars and plugins: guide `addons` |
| `rebrn`, `Blur Map Builder` | work folders of other tools. They contain a second copy of most files of the game |
| `backup` | the backups of 26Viewer |

Because of such copies, `amax.bin` alone can be seven different files. Always give the start of the path: `cache/gamedata.pak/gamedata/xt/amax.bin`.

## Where to look

| You look for | Folder | Type |
| --- | --- | --- |
| cars | `cache/root.pak/models/vehicles` | `.model` |
| rims | `cache/root.pak/models/vehicles/wheels` | `.model` |
| persons | `cache/root.pak/models/characters` | `.model` |
| objects of the tracks | `cache/root.pak/models/objects/<track>`, and `shared` | `.model` |
| power-ups | `cache/boot.pak/models/perks` | `.model` |
| textures of effects, skies, flags | `cache/root.pak/graphics/textures` | `.texture`, `.dds` |
| animations of drivers, spectators, machines | `cache/root.pak/animations` | `.cycle` |
| which sound plays when | `cache/root.pak/audio/dat` | `.dat` |
| sounds of cars, collisions, power-ups, the showroom | `cache/root.pak/audio` | `.baf` |
| pictures, drawings and fonts of the menus | `cache/root.pak/ui/data` | `.bpr`, `.ipf`, `.pf`, `.dat` |
| all numbers: cars, events, power-ups, AI | `cache/gamedata.pak/gamedata/xt` | `.bin` |
| all texts | `cache/gamedata.pak/gamedata/xt/loc` | `.loc` |
| what stands on a track, and the lines of the AI | `cache/gamedata.pak/gamedata/levels/<track>` | `.xt`, `.aid` |
| points of each race size and difficulty | `cache/gamedata.pak/gamedata/events` | `.csv` |

`search_text` is ready after 5 seconds for all of `cache/gamedata.pak`, and after 1 second for `cache/root.pak/audio/dat`. All that is readable text is in these two. A search without a folder also reads the copies of other tools, and can take
longer than its limit.

## What reads which type

| Type | What it is | Tool |
| --- | --- | --- |
| `.model` | 3D model, with its textures and its collision in it | `model_info`, `pictures`, `export_model` |
| `.levelrender` | a track | `model_info` |
| `.levelphysics` | the collision of a track | `model_info` |
| `.texture`, `.dds` | one texture | `pictures` |
| `.bpr` | many pictures | `pictures` |
| `.bin`, `.xt` | data table | `read_file` |
| `.loc` | texts | `read_file`, `lookup` |
| `.dat` | in `audio/dat`: a graph that plays sounds. `ui_font_eur.dat`: the places of letters in a picture | `read_file` |
| `.baf` | sound bank: the recordings | `read_file` lists them. `extract` with `convert` writes them as `.wav` |
| `.wbl`, `.csv`, `.txt` | text | `read_file` |
| `.ipf`, `.pf` | drawing, font | `extract` with `convert`: `.svg`, `.ttf` |
| `.cycle`, `.skeleton` | animation, and the bones for it | `extract`. The add-on for Blender opens a `.cycle`: https://github.com/C6G3/Blur-Model-Tools |
| `.fxb`, `.aid`, `.bik`, `.sig` | shaders, lines of the AI, videos, signatures | no tool reads them |

## Names

- The game does not look at capital letters. It finds a file in an archive by a number that comes from its path (`lookup` calculates it).
- A car has one name everywhere: `Dodge_ViperACR_Stock`. The last word is the version: `Stock`, `Race`, `Drift`, `Drag`, `OffRoad`, `Tuner`, `Rat`, or the name of a boss.
- A track has one name everywhere: `usa_la_downtown`. Tracks with `multiplayer` in their name are the small arenas.

## Which archives can be changed

| Archive in `cache` | A change |
| --- | --- |
| `root.pak`, `boot.pak`, `lut_rampak.pak`, `shaders-speed.pak`, `root_streaming.pak` | counts in the game |
| `gamedata.pak` | The game examines its signature, and closes after some seconds |
| `gamedata_boot.pak` | has no effect |

Thus new numbers and texts come into the game only as an add-on (guide `addons`), or through a program that uses a different copy of `gamedata.pak`.

The layout of each file format, byte by byte: https://github.com/C6G3/26Viewer/blob/main/docs/formats/blur.md
