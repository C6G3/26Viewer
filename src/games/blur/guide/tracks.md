# Blur: tracks

## The files of a track

`levels/<track>` has the same four files for each track:

| File | What it is | Size |
| --- | --- | --- |
| `Level.levelrender` | the plan of the scene: which mesh is where, lights, and what can be seen from where | 1 to 14 MB |
| `Level.levelstream` | meshes and textures. The game reads pieces of it while you drive | 25 to 650 MB |
| `Level.levelphysics` | the collision: ground, walls, and one set of barriers for each route | 0.1 to 7 MB |
| `Level.level` | a short definition | 0.6 to 370 KB |

`model_info` with `Level.levelrender` reads also the `.levelstream` near it. Do not read a `.levelstream` by itself.

More data of a track:

| What | Where |
| --- | --- |
| objects that stand on it: barriers, signs, lamps, parked cars | `cache/gamedata.pak/gamedata/levels/<track>/actorpack.xt`. It refers to records in `amax.bin` |
| the models of these objects | `cache/root.pak/models/objects/<track>`, and `shared` |
| the lines on which the computer drives | `cache/gamedata.pak/gamedata/levels/<track>/*.aid`, one for each route |
| its sky, its spectators' flags, its pictures | `cache/root.pak/graphics/textures/<track>`, and `skies` |
| its name | `cityandroutenames.loc`, and `City` in `amax.bin` |
| its map in the menu and in the race | `cache/root.pak/ui/data/ipf/minimap/<track>_ui.ipf` and `<track>_game.ipf` |
| its sounds | `env_<place>_st.baf` and `env_<place>_mem.baf` in `cache/root_streaming.pak` |
| its light and its colors | `LightingSettings` and `PostFxSettings` in `amax.bin` |

One track has more than one route. The routes use the same scene, and have different barriers.

## The names

| Folder | Place |
| --- | --- |
| `jpn_mharuna`, `jpn_tokyo_shutoko` | Japan: a mountain road, and the Shuto expressway in Tokyo |
| `spa_barcelona_gracia`, `spa_barcelona_oval`, `spa_barcelona_bowl_multiplayer` | Spain: Barcelona |
| `uk_brighton`, `uk_london_hackney` | United Kingdom |
| `usa_amboy`, `usa_amboy_multiplayer` | USA: the desert |
| `usa_la_downtown`, `usa_la_river`, `usa_la_longbeachdocks`, `usa_la_observatory`, and two with `multiplayer` | USA: Los Angeles |
| `usa_ny_dumbo` | USA: New York |
| `usa_sanfran_russianhill`, `usa_sanfran_sausalito` | USA: San Francisco |
| `showroom`, `flat_earth` | the room of the menu, and a flat area for tests |

## Light

Roads and buildings have their light baked into pictures (`lightmap_…`). Cars and objects get the light of the place where they are, from samples in `Level.levelrender`.
