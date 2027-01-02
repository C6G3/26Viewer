# Blur: what a car is made of

The game has 81 cars. A player can see 41 of them in the menus: they have `DoNotShowInGame = false`. The others are for the computer.

## From the name to the files

All starts at the record `AmaxVehicle "<name>"` in `cache/gamedata.pak/gamedata/xt/amax.bin`:

| Field | Leads to |
| --- | --- |
| `Name` | the 3D model: `cache/root.pak/models/vehicles/<Name>.model` |
| `wheelModel` | `AmaxWheelModel`. Its `fileName` is the rim: `cache/root.pak/models/vehicles/wheels/<fileName>.model` |
| `wheelScaleFront`, `wheelScaleRear`, `wheelDepthFront`, `wheelDepthRear` | the size of the rim, and how far it is from the center of the tire |
| `dynamics` | `RP_CarDynamics` in `racingphysics.bin`: mass, engine, gears, grip, suspension, and **the positions of the wheels** |
| `vehicleAudioEntity`, `aiVehicleAudioEntity`, `AudioGarageID` | its sound in a race for the player and for others, and in the showroom: guide `sounds` |
| `baseVehicle.paintJobs` | `VEH_PaintJob` in `vehicles.bin`: its colors |
| `baseVehicle.constraints`, `.damagedParts`, `.deformationSetup` | hinges, what comes loose, how panels bend |
| `baseVehicle.lightFlares` | the glow around its lamps |
| `class`, `UiMaxSpeed`, `UiGrip`, … | the list and the bars in the menu. They do not change how the car drives |
| `LocString`, `Manufacturer` | its name, its manufacturer with the badge |
| `UiIconName` | its picture in `cache/root.pak/ui/data/ui_frontend.bpr` |
| `DriverOffset`, `SteeringWheelPosition`, `SteeringWheelTilt`, `SteeringWheelRadius` | where the driver sits, and where his hands are |
| `exhaustEmitters` | where flames come out: a maximum of four, `Left1`, `Left2`, `Right1`, `Right2` |
| `CameraParam.Chase` | `AmaxChaseParam`: the camera behind the car |

## The 3D model

| | Lowest | Usual | Highest |
| --- | --- | --- | --- |
| Length in meters | 3.75 | 4.6 | 5.75 |
| Triangles, near | 3,700 | 34,000 | 42,000 |
| Triangles at the three distances after that | | 21,000, 12,500, 6,000 | |
| Parts that are drawn | 12 | 116 | 154 |
| Textures in the file | 2 | 15 | 21 |

- **Directions:** x to the right, y up, z forward, in meters. The zero point is in the middle between the four wheels, at the height of their centers.
- **The name of an element tells the game what it does:** `e_`, one word, and a position, for example `e_HeadLight_TopLeft`. There is no other list that says "this is a headlight".

| Words | Function |
| --- | --- |
| `DefaultElement` | the full car. `e_exterior`, `e_interior` and `e_wheels` are below it |
| `door`, `bonnet`, `boot`, `bumper`, `wing` | They bend, and hang loose after a crash |
| `window`, `licenseplate` | They break, or go away |
| `HeadLight`, `FogLight`, `RearLight`, `BrakeLight`, `RearAndBrakeLight`, `ReverseLight`, `RunningLight` | lamps that the game sets to on and off |
| `SignalLight` | indicators. Most cars have them, but the game does not set them to on |
| `HeadLightCover`, `FogLightCover`, `RearLightCover` | the glass in front of a lamp |
| `mirror`, `exhaust`, `wiper`, `SteeringWheel`, `GearStick`, `HandBrake`, `PaddleShift`, `SignalStalk` | They are only shown |
| `wheel`, `Tyre`, `BrakeDisc`, `BrakeCaliper`, `AlloyRim` | one of each for each wheel |
| `m_CollisionMesh`, `E_CarCollider`, `E_ObjectCollider`, `m_ShadowCaster`, `m_…_Bone01` | collision, shadow, and the points around which a panel bends |

Positions: `Left`, `Right`, `Centre`, `Front`, `Back`, `FrontLeft`, `FrontRight`, `BackLeft`, `BackRight`, and with `Top` and `Bottom`. Each word is there only one time with each position.

Each part also has a distance. From this distance on, the game does not show it: 10 m for small parts of the cabin and brakes, 20 m for the cabin, 50 m for glass and lamps, none for the body.

- **Wheels are in two files.** The model of the car has the tire, the brake and the inner side of the rim. The rim file has the spokes: `m_Alloy`, and `e_AlloyBlur`, a flat picture for high speed. One rim file is for all four wheels.
- **Where a wheel is, is in `RP_CarDynamics`:** half of `geometry.trackWidthFront` or `trackWidthRear` to the side, half of `geometry.wheelBase` to the front or to the rear. The position in the model is almost the same.

## Materials

Each part is drawn with an effect. Its name tells its type: `veh_Paint_a_b_c.fx`.

| Effect | For |
| --- | --- |
| `veh_Paint_…` | the body, in the color that the player selects |
| `veh_Default_…` | all usual surfaces: plastic, metal, cabin, tires, chrome |
| `veh_Matt_…` | surfaces that do not shine: carbon, cloth, rubber |
| `veh_Alloy_…` | rims |
| `veh_Glass_…` | windows, covers of lamps |
| `veh_Light_…` | lamps. The picture has four areas, and the mesh has four UV maps: off, on, broken and off, broken and on |
| `veh_Neon_…` | surfaces that shine at all times, for example displays |
| `veh_Alpha…` | surfaces with holes |
| `veh_Shadow` | the hull that makes the shadow |

Each letter after the name sets a function to **off**. With `a`, there is no picture, but one color from the numbers of the material. With `b`, there is no bump map. With `c` and `h`, the part does not bend in a crash. With `f`, there are no scratches, and with `d`, glass gets no cracks. All effects: https://github.com/C6G3/Blur-Model-Tools/blob/main/docs/MATERIALS.md

## More

- Each name of a part with its function: https://github.com/C6G3/Blur-Model-Tools/blob/main/docs/PARTS.md
- How damage works: https://github.com/C6G3/Blur-Model-Tools/blob/main/docs/DAMAGE.md
- Each value of how a car drives: https://github.com/C6G3/BlurAddOns/blob/main/docs/HANDLING.md
