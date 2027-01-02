# GTA V: what a vehicle is made of

## The files

| File | What it is |
| --- | --- |
| `<model>.yft` | the 3D model for a usual distance, with the collision, the parts that come off, the windows and the lamps |
| `<model>_hi.yft` | the same vehicle with more triangles, for a small distance |
| `<model>.ytd`, `<model>+hi.ytd` | its textures: the usual ones, and larger ones |
| `vehshare.ytd`, and others named in `<txdRelationships>` of `vehicles.meta` | textures that many vehicles use: tires, glass, number plates |
| `<model>_<part>.yft` | parts for the shop: bumpers, spoilers, exhausts |

`<model>` is a short name, for example `adder`.

## The data

| File | What it has for each vehicle |
| --- | --- |
| `vehicles.meta` | `modelName`, `txdName` (textures), `handlingId`, `gameName` (the name of its text), `audioNameHash` (its sound), `layout` (how persons sit), `type`, `vehicleClass`, the distances of its detail levels |
| `handling.meta` | `handlingName`, and how it drives: `fMass`, `fInitialDriveForce`, `fInitialDriveMaxFlatVel`, `nInitialDriveGears`, `fBrakeForce`, `fTractionCurveMax`, and more |
| `carvariations.ymt`, `carvariations.meta` | its colors, its kits for the shop, its lights and its siren |
| `carcols.ymt`, `carcols.meta` | the kits (`Kits`), the lights (`Lights`), the sirens (`Sirens`), and the table of colors |
| `vehiclelayouts.meta` | seats, doors through which persons go in, and their animations |
| `.gxt2` | its name in each language |

These files connect by names: `modelName` in `vehicles.meta` is `modelName` in `carvariations.meta`, and `handlingId` is `handlingName`.

In a pack, `setup2.xml` and `content.xml` tell the game which files the pack has.

## The 3D model

Directions in the file: x to the right, y forward, z up, in meters. The tools show y up and z forward.

The parts hang on **bones**. The name of the bone tells the game what the part does:

| Bones | Function |
| --- | --- |
| `chassis` | the start of the tree, and the collision of the body |
| `bodyshell` | the body |
| `door_dside_f`, `door_pside_f`, `door_dside_r`, `door_pside_r` | doors: `dside` is the side of the driver (left), `pside` the other side, `f` front, `r` rear |
| `bonnet`, `boot`, `bumper_f`, `bumper_r`, `wing_lf`, `wing_rf` | lids, bumpers, wings. They come off |
| `windscreen`, `windscreen_r`, `window_lf`, `window_rf`, `window_lr`, `window_rr`, `window_lm`, `window_rm` | glass |
| `wheel_lf`, `wheel_rf`, `wheel_lr`, `wheel_rr`, and `hub_…`, `suspension_…` | wheels. The model of a wheel hangs on `wheel_lf`, and the game uses it for the others |
| `headlight_l`, `taillight_l`, `indicator_lf`, `brakelight_l`, `reversinglight_l`, `extralight_1`, … and with `r` | lamps |
| `siren1` to `siren20` | the lamps of a siren |
| `steeringwheel`, `seat_dside_f`, `seat_pside_f`, `handle_dside_f` | the cabin: where persons sit and put their hands |
| `exhaust`, `exhaust_2`, `engine`, `overheat`, `petrolcap` | the places for smoke and fire |
| `extra_1` to `extra_14`, `misc_a` to `misc_z` | parts that can be there or not, and parts of the kits |

`structure` shows the bones with their positions, the parts that come off with their mass, and the materials with all textures and numbers.

## Materials

| Shader | For |
| --- | --- |
| `vehicle_paint1` to `vehicle_paint9` | painted surfaces |
| `vehicle_generic_…`, `vehicle_interior`, `vehicle_mesh`, `vehicle_shuts` | plastic, cabin, nets, door frames |
| `vehicle_vehglass`, `vehicle_vehglass_inner` | glass |
| `vehicle_lightsemissive` | lamps |
| `vehicle_tire`, `vehicle_licenseplate`, `vehicle_badges`, `vehicle_decal` | tires, number plate, badges |

`matDiffuseColor` tells which color of the vehicle a material has: `2, 1, 1` the first, `2, 2, 2` the second, `2, 4, 4` the wheels.
