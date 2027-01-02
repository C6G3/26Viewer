# Blur: data tables and texts

## Tables (`.bin`, `.xt`)

All numbers of the game are in tables in `cache/gamedata.pak/gamedata/xt`. A table contains **records**. `read_file` shows them as text:

```
AmaxVehicle "Dodge_ViperACR_Stock" {  // record 0x331bdeaa
    LocString = VEH_MOD_VIPERACR /* "Viper ACR" */
    dynamics = -> RP_CarDynamics "Dodge_ViperACR_Stock"
    wheelModel = -> AmaxWheelModel #1dfc1615
    DriverOffset = Vec3 { vx = -0.04, vy = -0.22, vz = -0.353 }
    exhaustEmitters = [ ... ]
}
```

| You see | It means |
| --- | --- |
| `AmaxVehicle` | the type of the record |
| `"Dodge_ViperACR_Stock"`, `0x331bdeaa` | its name, and its number. The number is unique in the full game. Names are not, and many records have none |
| `-> RP_CarDynamics "…"`, `-> AmaxWheelModel #1dfc1615` | a reference to a different record, frequently in a different table |
| `VEH_MOD_VIPERACR /* "Viper ACR" */` | the name of a text, with its English words |
| `[ ... ]` | a list |
| `null`, `0` | nothing |

- **The first line of each table is its index:** `// Blur data table: 81 record(s): RP_CarDynamics x62, …`. Read it with `max_lines` 1.
- **To follow a reference,** search for `record 0x1dfc1615` in `cache/gamedata.pak`. By name, search for `AmaxManufacturer "Viper"`.
- **To find who uses a record,** search for its number with `#` in front of it.
- The tables of an add-on car have the same form.

## What is in which table

| Table | Main types of records | Subject |
| --- | --- | --- |
| `amax.bin` (4,518 records) | `AmaxVehicle` (81), `AmaxWheelModel`, `AmaxManufacturer`, `AmaxVehicleStyle` | the cars, their rims and manufacturers |
| | `VEH_Constraints`, `VEH_DamageSetup`, `VEH_DeformationSetup`, `VEH_LightFlares`, `Light_Object` | the hinges and the damage of cars, the flares of their lamps |
| | `AmaxChaseParam`, `AnimatedCameraSequence` | the camera behind each car, and the cameras of scenes |
| | `GameModel`, `DynamicObjDef`, `CycleResourceDef` | the objects on the tracks: their models, how they break, their animations |
| | `City`, `LightingSettings`, `PostFxSettings`, `DropShadowList` | the tracks: names, light, effects of the picture |
| `racingphysics.bin` | `RP_CarDynamics` (62), `RP_SurfaceMappingList` | how the cars drive, and the surfaces of roads |
| `vehicles.bin` | `VEH_PaintJob` (302), `VEH_Material…` | the paints, and how glass, paint, lamps and tires look |
| `audio.bin`, `audioentities.bin` | `AudioObject`, `AudioEntityProxy`, `AudioEntityDef` | what connects a car to its sounds: guide `sounds` |
| `singleplayer.bin`, `finalracebook.bin` | `AmaxEvent` (86), `RaceBookVehicle`, `RaceBookCharacter` | the career: its events, its persons and their cars |
| `multiplayer.bin`, `splitscreen.bin` | `MultiplayerRace`, `MultiplayerAbility`, `MultiplayerChallenge`, `AmaxSplitScreenEvent` | playing with others |
| `pickups.bin` | `PickupType`, `PickupLevel`, `PickupProbabilityList`, `SpecialFX` | the power-ups |
| `air.bin` | `AI`, `AISkillz`, `AIPerkPrefs`, `AISteering` | the drivers of the computer |
| `rldatabase.bin`, `scoring.bin`, `achievements.bin` | `DamageParameters`, `DraftingSystem`, `ScoringType`, `Achievement` | damage, slipstream, points, achievements |
| `ui.bin` | `UIScreen` (129), `UIFontStyle`, `UISpriteColours` | the screens of the menus |
| `dynamiceffects.bin` | `Particle_Effect`, `SpecialFX`, `SpotLightSpecialFX` | smoke, sparks, lamps of the tracks |
| `crowd.bin`, `drivers.bin`, `driveranimation.*.bin` | `CrowdCharacter`, `AnimCycle`, `AnimTree` | spectators, and how drivers move |

`cache/gamedata.pak/gamedata/levels/<track>/actorpack.xt` has the objects that stand on a track, in the same form.

## Texts (`.loc`)

A text has a name (`VEH_MOD_VIPERACR`), a number (`0xd2266d99`) and its words in English, French, German, Italian and Spanish. The tables contain the number. `read_file` and `lookup` show the name.

| File in `gamedata/xt/loc` | Texts of |
| --- | --- |
| `vehicles.loc` | names of cars and manufacturers |
| `cityandroutenames.loc` | names of tracks and routes |
| `common.loc`, `racebookcommon.loc`, `racebookui.loc`, `localiser.loc`, `popups.loc` | menus and messages |
| `singleplayer.loc`, `frienddemands.loc`, `fandemands.loc` | career |
| `multiplayer.loc`, `multiplayerhelptips.loc`, `helptips.loc` | multiplayer, help |
| `hud.loc`, `scoring.loc`, `achievements.loc` | the display in a race, points, achievements |

`%.0f`, `%s` and `\n` in a text are places for numbers, for words, and for a new line.
