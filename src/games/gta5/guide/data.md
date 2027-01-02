# GTA V: data, texts and sounds

## Data

The same type of data comes in four forms. The tools show all four as XML:

| Form | Files |
| --- | --- |
| XML text | `vehicles.meta`, `handling.meta`, most files in packs of other persons |
| binary (META, PSO, RBF) | `.ymt`, `.ymap`, `.ytyp`, and some `.meta` |

- If a file is XML in the game, all of it can change. If it is binary, its values can change, but its lists must keep their length.
- Names are numbers in the binary forms. `hash_1A2B3C4D` is a name that nobody knows at this time.

| You look for | File |
| --- | --- |
| vehicles | guide `vehicles` |
| what stands where on the map | `.ymap`: `archetypeName`, `position`, `rotation` of each object |
| what an object is | `.ytyp`: its model, its textures, the distance from which it shows |
| persons | `peds.ymt` |
| weather, time of day, colors of the picture | `w_….xml` and `timecycle_mods_….xml` |

## Texts (`.gxt2`)

A text has a number that comes from its name, and its words. One file is for one language. `lookup` finds a text by its name or its number. The name of a vehicle is the text with the name `gameName` from `vehicles.meta`.

## Textures (`.ytd`)

- A model names its textures. The game looks for them in the model itself, then in `<model>+hi.ytd` and `<model>.ytd`, and then in the packs that are its parents.
- Their sides are 4, 8, 16 … 4096 pixels. The formats are DXT1, DXT5, ATI1, ATI2 and BC7.
- Names frequently end with their use: `_n` or `_nrm` bumps, `_s` or `_spec` shine.

## Sounds (`.awc`)

- One file has the sounds of one subject. They are in the archives in `x64/audio/sfx`: `STREAMED_VEHICLES….rpf` engines, `RESIDENT.rpf` and `WEAPONS_PLAYER.rpf` sounds that the game always needs, `RADIO_….rpf` one for each radio station, `SS_….rpf` and `S_….rpf` speech. A pack has its own in `x64/audio/sfx/<pack>`.
- The sounds of an engine have the names `engine_accel`, `engine_decel`, `engine_idle`, `exhaust_accel`, `exhaust_decel`, `exhaust_idle`.
- Which sound plays when is in the `.rel` files in `x64/audio/audio_rel.rpf`. The tools cannot read them.
- Long sounds with many channels, for example music, can be heard, but not replaced.
