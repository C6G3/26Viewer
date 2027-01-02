# Blur: sounds

Two types of files make the sounds. **A `.dat` decides what plays, and a `.baf` has the recordings.**

| File | Where | What it is |
| --- | --- | --- |
| `.dat`, 365 of them | `cache/root.pak/audio/dat` | A graph: inputs from the game (speed of the engine, force of a collision, position), curves, volumes, and the names of the sounds. `read_file` shows it as text |
| `.baf`, 126 of them | `cache/root.pak/audio` | A bank in the memory: engines, collisions, power-ups, the showroom |
| `.baf`, 67 of them | `cache/root_streaming.pak` | A bank that the game reads while it plays: music, and the surroundings of a track |
| `DatBankLists.wbl` | `cache/root.pak/audio` | Text. One line for each `.dat` tells which banks it uses |

A bank has many sounds. Each has a name of its own in the bank, for example `Viper_Engine_792`.

## Find a sound

| You know | Do this |
| --- | --- |
| a word, for example `horn` | `search_text` in `cache/root.pak/audio/dat`. In the `.dat`, `bank "Dodge_V10"` is the file `dodge_v10.baf`, and `wave "Viper_Engine_792"` is the sound in it |
| the name of a bank | `read_file` on the `.baf` lists its sounds with their length. Look for the bank also in `cache/root_streaming.pak` |
| a sound, and want to know who plays it | `search_text` for its name in `cache/root.pak/audio/dat` |
| which bank, and want the recording | `extract` with `convert`: a `.wav` for each sound in the bank |

## From a car to its sounds

1. `AmaxVehicle` has `vehicleAudioEntity` for the car of the player, and `aiVehicleAudioEntity` for others. They refer to an `AudioEntityProxy` in `audio.bin`.
2. This refers to an `AudioEntityDef` in `audioentities.bin`. It connects the inputs and the graphs.
3. It refers to three `AudioObject` records in `audio.bin`. Each has the name of a `.dat`: `<engine>_controller.dat`, `<engine>_engine.dat` and `<engine>_exhaust.dat`.

Examples: `Dodge_V10_engine.dat` uses the bank `dodge_v10.baf`. The names with `_AI` are smaller, for the cars of others.

| Sounds of each car | Bank |
| --- | --- |
| engine and exhaust | one for each engine, for example `dodge_v10.baf`. It has approximately ten loops, each at a different speed of the engine. The number in the name of a loop is this speed |
| gear changes, bangs of the exhaust | `car_common.baf` |
| tires | `wheel_dry.baf`, `wheel_common.baf`, `wheel_offroad.baf` |
| collisions | `car_collisions.baf` |
| the showroom | `garageui.baf`: for each engine one finished recording of the engine and one of the exhaust (`Dodge_V10_blip_engine`, `Dodge_V10_blip_exhaust`) |

Thus the sound in the showroom is not the sound in a race.

## Music

The songs of the races are in `cache/root_streaming.pak/ingamemusic.baf`. Their graph has a list of these songs, and a race plays them from this list. `menumusic.baf` in the same archive is for the menus.

## Numbers

- 48,000 Hz in most sounds, with one channel or two. The format is a type of ADPCM.
- The name of a sound has a maximum of 31 characters.
- Many sounds are loops: they start again at their end without a gap.
