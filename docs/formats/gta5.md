# Grand Theft Auto V (PC) — file formats

Status legend: ✅ implemented & verified · 🟡 partly · ❌ not done

Next to nothing here is our own research. The layouts were worked out over the years by the people behind
[CodeWalker](https://github.com/dexyfex/CodeWalker) (dexyfex), Neodymium's gta-toolkit (the cipher) and
[Sollumz](https://github.com/Sollumz/Sollumz) (models). This page is the short version of what 26Viewer needs, plus
what the checks on a real install showed. For everything else, read CodeWalker's source: its file names stand below.

Our code is C++ of its own, not a translation. Two things are data taken from CodeWalker:
`src/games/gta5/data/names.txt` (names, every hash checked) and `data/cipher-tables.bin` (see *Keys*).

**Tried on** a Legacy install (`GTA5.exe`, DX11) with mods: 7,714 archives, 400,445 files, 125.7 GB. All archives
open except `Launcher.rpf` (another key), an empty file and six broken ones from mods. GTA V Enhanced has the same
archives, but other versions of its models and textures (🟡 archives and data open, models don't).

| File | Contents | Status | CodeWalker |
|---|---|---|---|
| `.rpf` | [Archive](#archives-rpf-), also inside other archives | ✅ read, change, make | `RpfFile.cs`, `GTACrypto.cs` |
| `.ytd` | [Textures](#textures-ytd-) | ✅ read, change, make | `Texture.cs` |
| `.yft` | [Object with parts](#models-yft-ydr-ydd-): every vehicle | ✅ read | `Frag.cs`, `Drawable.cs` |
| `.ydr`, `.ydd` | One model, several models | ✅ read | `Drawable.cs` |
| `.ybn` | [Collision](#collision-ybn-and-inside-models-) | ✅ read | `Bounds.cs` |
| `.ymt`, `.ymap`, `.ytyp`, `.ymf`, `.pso`, `.meta`… | [Game data](#game-data-), binary or XML | ✅ read, values changed | `Meta.cs`, `Pso.cs`, `Rbf.cs` |
| `.gxt2` | [Texts](#texts-gxt2-) | ✅ read, change | `Gxt2File.cs` |
| `.awc` | [Sounds](#sounds-awc-) | ✅ read, 🟡 replace | `AwcFile.cs` |
| `.ypt` | Particle effects: only their models and textures | 🟡 | `Particle.cs` |
| `.ycd` `.yed` `.yfd` `.yld` | Animations, expressions, filters, cloth | ❌ | `Clip.cs`, `Expression.cs`… |
| `.ynd` `.ynv` `.ywr` `.yvr` | Paths, recorded routes | ❌ | `YndFile.cs`, `YnvFile.cs`… |
| `.rel` `.nametable` | [Sound settings](#sounds-awc-) | ❌ | `RelFile.cs` |
| `.fxc` `.ysc` `.gfx` `.mrf` `.cut` | Shaders, scripts, menus, animation networks, scenes | ❌ | `FxcFile.cs`, `MrfFile.cs`, `CutFile.cs` |

`tools/research/gta5_names.py` and `gta5_tables.py` make the two data files again from a copy of CodeWalker's source.

## Names ✅

Nearly everything is named by a 32-bit hash ("joaat") of the lower-case name: `rage::joaat` in
`src/games/shared/rage`. Field names in game data are hashed as written (`joaatExact`). A hash can't be turned back;
`names::find` knows 22,368 names and those of all files opened so far. An unknown one is written `hash_1A2B3C4D`,
as CodeWalker does. Bones have a 16-bit "tag" instead: an ELF hash of the name in capitals, modulo `0xFE8F`, plus
`0x170` (`boneTag`; the root is 0).

## Keys

Archives are locked. 26Viewer contains no key: it finds the 32-byte AES key in the user's own `GTA5.exe` by its SHA-1
(`KeyFinder`). That key opens our copy of the cipher tables, which hold the 101 "NG" keys, the tables of the cipher,
the table for the hash that picks a key, and the key for sounds. Archives from elsewhere (a downloaded mod) use the
keys of the game opened last, or of an installed one.

- **AES**: AES-256, each block of 16 bytes alone (ECB). Old archives, and part of old updates.
- **NG**: 17 rounds with tables, on blocks of 16 bytes. Key number = (hash of the file's name + its size + 61) mod 101.
- **OPEN**: not locked. Written by mod tools. The game takes such archives only with a mod loader (OpenIV.asi).

Nobody but Rockstar can lock an archive. So a changed one becomes OPEN, with every archive around it.

## Archives (.rpf) ✅

Everything counts in blocks of 512 bytes.

```
+0   "RPF7" (0x52504637)   u32 records   u32 bytes of names   u32 lock (0 none, "OPEN", 0x0FFFFFF9 AES, 0x0FEFFFFF NG)
+16  records, 16 bytes each    } locked together, each of the two on its own
     names, each with a 0      }
```

| Record | |
|---|---|
| Folder | u32 name, u32 `0x7FFFFF00`, u32 first record in it, u32 how many |
| File | u16 name, u24 stored bytes, u24 block, u32 size, u32 locked. Stored 0: not packed. Else raw deflate |
| Resource | u16 name, u24 stored bytes, u24 block with the top bit set, u32 system flags, u32 graphics flags |

- The first record is the top folder. A folder's files stand together, sorted by name: the game searches them that way.
- The place of a name is a u16, so names of files must lie in the first 64 KB.
- An archive inside an archive is an ordinary file that isn't packed. Its key depends on its own name and size.
- A resource of 16 MB or more has `0xFFFFFF` stored bytes; the real number is in bytes 7, 14, 5, 2 of its first 16.
- Packed files can be locked with their own name and size as well (`.ysc` always, although nothing says so).

**Changing** (`RpfFile::change`): new data goes into a gap or to the end, and the table of contents is written last, so
an interruption leaves the old archive. If the table grows into the first file, that file moves. If an inner archive
grows, it moves in the one around it. Gaps stay behind; `compact()` writes the archive anew without them (one mod went
from 22 MB to 4 MB). Checked: edited and compacted archives are read the same by Sollumz's library `szio`.

**Which file counts.** The same file can be in several places. The game (`Gta5Game::loadOrder`) takes, from last to
first: `mods/…` (with the mod loader), the highest `patchday…`, `update.rpf`, the packs in `dlcpacks`, the base game.

## Resources ✅

A resource is a copy of the game's memory: records first (the *system* block), then data for the graphics card. On its
own (not in an archive) it starts with 16 bytes: `"RSC7"`, version, system flags, graphics flags; then deflate.

- **Flags** give the size of a block as numbers of pages. Smallest page `0x200 << (flags & 15)`; then counts for pages
  of 256, 128, 64, 32, 16, 8, 4, 2 and 1 times that, in 1, 2, 4, 6, 7, 1, 1, 1 and 1 bits from bit 4 on. The top 4 bits
  of both flags are the version. No record may cross from one page into the next (`ResourceBuilder` sees to it).
- **Pointers** are u64: `0x50000000` + place in the first block, or `0x60000000` + place in the second.
- **A list** is a pointer, u16 length, u16 room.

| Version | 13 | 43 | 46 | 68 | 162 | 165 | 2 |
|---|---|---|---|---|---|---|---|
| File | `.ytd` | `.ybn` | `.ycd` | `.ypt` | `.yft` | `.ydr`, `.ydd` | `.ymap`, `.ytyp`, `.ymt`… (META) |

## Textures (.ytd) ✅

Dictionary: list of hashes at +0x20, list of textures at +0x30, sorted by hash. A texture (0x90 bytes): name +0x28,
u16 width +0x50, height +0x52, depth +0x54, row +0x56, u32 format +0x58 (a D3D9 code or "DXT1", "DXT5", "ATI1", "ATI2",
"BC7 "), u8 levels +0x5D, pixels +0x70.

- The game keeps only levels of at least 4 pixels. Sizes are counted by quartering, whatever the format.
- An A8 texture is black with that alpha on a model; looked at alone, 26Viewer shows it as a grey mask.
- Models can hold textures themselves (a dictionary in their list of materials).
- A model's textures are looked for in the model, in `<name>+hi.ytd` and `<name>.ytd`, then for vehicles in
  `vehshare.ytd` and the parents named in `<txdRelationships>` of the `vehicles.meta` files.

## Models (.yft, .ydr, .ydd) ✅

Coordinates are metres: x to the right, y forwards, z up. 26Viewer shows (x, z, y): y up, z forwards.

**Drawable** (offsets from its start): materials +0x10, skeleton +0x18, radius +0x2C, box +0x30 and +0x40, four lists of
models (high, medium, low, very low) +0x50, their distances +0x70, joints +0x90. In `.ydr`: name +0xA8, lamps +0xB0,
collision +0xC8. In a fragment: collision +0xF0, name +0x130.

- **Material**: hash of the shader +0x08, number of settings +0x10, bucket +0x11 (0 solid, 1 see-through, 2 decal,
  3 cut out), hash of the preset +0x18. Settings: 16 bytes each (u8 rows, pointer), the numbers, then the names'
  hashes. 0 rows means a texture.
- **`matDiffuseColor`** of vehicle materials is a mark, not a colour: (2, n, n) means "painted with colour n": 1 primary,
  2 secondary, 3 pearlescent, 4 wheels, 5 none (default), 6 interior trim, 7 dashboard.
- **Bone** (0x50): turn +0x00, place +0x10, scale +0x20, i16 parent +0x32, name +0x38, u16 flags +0x40, u16 tag +0x44.
  Limits of turning are in the joints: 0xC0 each, tag +0x08, lowest +0x5C, highest +0x68.
- **Model** (list of meshes): meshes +0x08, their materials +0x20, u32 +0x28: bone in the top byte, skinned in the second.
- **Mesh**: vertex buffer +0x18, index buffer +0x38, u32 triangles +0x5C, u16 vertices +0x60, bones used +0x68.
  ZModeler leaves the two counts 0 in some files, the buffers have the right ones.
  A vertex buffer has its size of a vertex +0x08, data +0x10, count +0x18 and a declaration +0x30: 16 bits say what is
  there, then 4 bits each how (position, weights, bones, normal, two colours, eight UV sets, tangent). Indices are u16,
  so a mesh has at most 65,535 vertices.
- **Lamp** (0xA8): place +0x08, colour +0x18, strength +0x1C, bone's tag +0x24, kind +0x26, reach +0x2C.

**Fragment** (`.yft`): drawable +0x30, more of them +0x38, name +0x58, lamps +0x110, windows that crack +0x120, physics
+0xF0 → +0x10:

- **Groups** (+0xC8, count +0x11A) are the parts that can come off: strength +0x10 (−1: never), latch +0x40, mass +0x44,
  parent +0x4D, first child +0x4E, children +0x4F, force to break +0x54, name +0x80. The name is empty or rubbish in
  many mods (ZModeler again): then the bone of the first child tells.
- **Children** (+0xD0, count +0x11E) are collision shapes with a mass: mass +0x08, group +0x10, bone's tag +0x12, a model of
  their own +0xA0 (wheels). Their shapes are in the composite +0xE8, in the same order.
- **Windows** ("VGWH"): u16 112, u16 count, u32 size, then per window u32 child, u32 place of its pattern.

Verified: 976 vehicle files and 13,105 others open, one very old file (version 164) doesn't.

## Collision (.ybn, and inside models) ✅

Kind +0x10: 0 ball, 1 capsule, 3 box, 4 mesh, 8 mesh with a search tree, 10 composite, 12 disc (wheels), 13 cylinder. Box
+0x20/+0x30, margin +0x2C, middle +0x50, surface +0x4C. A composite has its shapes +0x70, places +0x78, flags +0x90, count
+0xA0. A mesh has i16 points (+0xB0) times a scale (+0x90) plus a middle (+0xA0), and 16-byte polygons (+0x88): triangles,
balls, capsules, boxes, cylinders. The surfaces' numbers are the lines of `common.rpf/data/materials/materials.dat`.

## Game data ✅

The same data comes in four forms. 26Viewer shows all as XML in CodeWalker's style and writes changed **values** back;
lists can't get longer or shorter yet, except in files that are XML already.

| Form | How to tell | Notes |
|---|---|---|
| XML | text | Edited as text: `vehicles.meta`, `handling.meta`, most of a mod's files |
| META | resource, version 2 | Describes its own records. Pointers: 12 bits block (from 1), 20 bits place |
| PSO | `"PSIN"` | Numbers with the big end first, sections `PSIN`, `PMAP`, `PSCH`. A pointer is in the first 4 of its 8 bytes |
| RBF | `"RBF0"` | XML in binary form |

Verified: about 3,700 files give well-formed XML with 99 % of the names known; an edited colour changed exactly its bytes.

## Texts (.gxt2) ✅

`"2TXG"`, count, then hash and place of each, sorted by hash; again `"2TXG"` and the file's size; then the texts in UTF-8,
each with a 0. A vehicle's name in the game is the text whose name is the `gameName` in `vehicles.meta`.

## Sounds (.awc) ✅

The header of `Sounds.cpp` describes the layout. Verified: all 4,292 files in `x64/audio/sfx` open and every sound tried
has the length its header says.

- A file holds separate mono sounds, or one long sound with several channels (music, scenes). Sound ids are the low 29
  bits of the name's hash. Engines are called `engine_accel`, `engine_decel`, `engine_idle`, `exhaust_accel`…
- The samples are PCM or IMA ADPCM in blocks of 2048 bytes. A block starts with the exact value of its first sample.
- Locking is XXTEA with a change by Rockstar: of the whole file, of each sound, or of each block of a long sound.
- Replacing works for separate sounds. Not for long ones, nor for some files with speech (their order isn't understood).
- **An engine** has two more chunks beside each recording, which replacing leaves as they are. So a new recording of
  another length, or with other revs, needs new ones.
  - `0x5A`: one entry per turn of the engine (two of the crankshaft): `u32` first sample, `f32` turns a second (rpm / 120),
    `u16` loudest value of the turn, `u16` of the turn and what follows. At the end an `f32`, 1.0 or 0.6667; what it means
    isn't known. In some mods the two `u16` are turns³ / 10 instead, and the idle isn't cut into turns: it runs all the same.
  - `0xD9`: the stretches it can stay in: `u32` count (0 for an idle), then for each `u32` 2, `u32` entries, `u32` a name's
    hash, and the numbers of the turns. Mods cut the whole recording into six; the game's own are shorter, where the revs
    are steady.
- **`.rel`**: `u32` kind (151 vehicles and engines, 54 sounds), `u32` size, the records; `u32` size and `u32` count of the
  names of wave files, offsets, texts; `u32` count, then per record `u32` hash, offset, size, sorted by the hash's lowest
  byte; two lists of offsets where hashes of other records and of wave files stand. A sound pack given another name (every
  hash of its own replaced) came out byte for byte like one that somebody else's tool had renamed.
