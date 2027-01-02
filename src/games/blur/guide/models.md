# Blur: 3D models, textures and animations

## What is in a `.model`

One file has all data of an object: its meshes, its textures, its collision, and how its parts hang together. It does not refer to other files. Only the rims of a car are in a file of their own (guide `cars`).

`model_info` shows:

| You see | It means |
| --- | --- |
| Elements | A tree of named points, for example `e_exterior` > `e_door_left` > `e_mirror_left`. An element has a position, and it moves all that is below it |
| Parts | What is drawn: one effect on one element. An element can have many parts: paint, plastic, glass |
| Triangles at each detail level | The game shows fewer triangles at a distance. Cars have 4 levels. Many objects have less |
| `drawn within 20 m` | From this distance on, the game does not draw the part |
| `g_MeshTexture=dodge_viper_lights` | the input of the effect, and the texture that is in it |

- **Directions:** x to the right, y up, z forward, in meters.
- A part can have a maximum of 65,535 vertices. The number of triangles in a file has no limit.
- **No buffer in a file can be empty.** The game closes when it loads such a model. `check_model` tells you about it.

## Kinds of effects

An effect is a compiled shader. The name of its file is in the model, and the shader is in `cache/shaders-speed.pak`. A model uses only effects of its own type:

| Names | For |
| --- | --- |
| `veh_…` | cars: guide `cars` |
| `default_…`, `HighVis_…`, `road_…` | objects and tracks. Parts of the name tell what is missing: `NB` no bump map, `NM` no map for shine, `NL` no baked light, `NV` no colors in the vertices |
| `default_skin_…` | persons: each vertex hangs on a maximum of four bones |
| `LightFlare`, `FlashingLightFlare`, `ScreenFacingSprite` | points of light that always look to the camera |
| `water…`, `refraction…`, names with `UV` and `Scroll` | water, power-ups, effects |

## Textures

- In a `.model`, `.levelstream` or `.bpr` they are in the file. Alone, they are `.texture` files. Their formats are DXT1, and DXT5 if they have alpha.
- Names frequently end with their use: `_diff` colors, `_nrm` bumps, `_ipr0` shine.
- Some names are in almost each car, and are the same picture each time: `paintdent` and `smashedglass_nrm` (bumps of damage), `smashedglass`, `tyrewall`, `tyretred`, `breakdisc`. `DefaultColour` is an empty picture.

## Collision

A model has simple shapes for crashes: hulls with few corners, boxes, balls, cylinders. Each belongs to an element and moves with it. A car also has one hull around all of it (`m_CollisionMesh`, `E_CarCollider`, `E_ObjectCollider`). `model_info` lists them.

## Animations

A `.cycle` moves elements or bones by their names, 30 times in one second. It does not say for which model it is made. All that has elements with these names can play it.

| Folder in `cache/root.pak/animations` | What moves |
| --- | --- |
| `drivers/neutral`, `relaxed`, `aggressive` | the driver: steering, gear, looks, and his anger |
| `crowd/stand`, `sit`, `lean`, `hang` | spectators |
| `objects/<track>`, `objects/shared` | machines: oil pumps, cranes, diggers |
| `perks`, `specialfx` | power-ups and effects |
| `cameras` | the cameras of scenes |

Persons are in `cache/root.pak/models/characters`. Their bones are in a `.skeleton`, for example `igm_driver_ml.skeleton` with 32 bones. Cars and machines have no skeleton. Their elements are the bones.

## Programs for models

- **Blender** opens and saves `.model` and `.cycle` with the add-on Blur Model Tools: https://github.com/C6G3/Blur-Model-Tools. It keeps all that is in the file.
- `export_model` writes `.glb` for other programs. The game cannot load a `.glb`.
