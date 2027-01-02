# Blur: menus, pictures and fonts

All of it is in `cache/root.pak/ui/data`:

| File | What it is | Tool |
| --- | --- | --- |
| `ui_frontend.bpr` | 226 pictures of the menus: cars, badges of manufacturers, tracks | `pictures` |
| `ui_common.bpr` | 63 pictures that menus and race use | `pictures` |
| `ui_game.bpr` | 6 pictures of the race | `pictures` |
| `ui_font_eur.bpr`, `ui_font_eur.dat` | the letters of almost all texts as pictures, and the table with their places | `pictures`, `read_file` |
| `pf/*.pf` | 5 fonts with outlines, for the numbers in the race and some texts | `extract` with `convert` |
| `ipf/*.ipf`, `ipf/minimap/*.ipf` | drawings: icons, parts of the display, maps of the tracks | `extract` with `convert` |

## Pictures of cars

| Picture | Name | Dimensions |
| --- | --- | --- |
| the car | the field `UiIconName` of its `AmaxVehicle` | 512 x 512, with a clear background |
| the badge of the manufacturer | the field `UiTexture` of its `AmaxManufacturer`: `man_…` | 128 x 128 or 256 x 128 |

The view is the same for all cars: from the front left, with their headlights on.

## Screens

- `ui.bin` in `cache/gamedata.pak/gamedata/xt` has a record `UIScreen` for each screen. It contains the texts, the pictures and their positions. The positions are pixels of a screen of 1280 x 720.
- `UIFontStyle` tells which font a text has: `E_Swis712Heavy` most menus, `E_myerSansBoldSlant` titles, `E_Swis712` plain texts.
- What a button does is in Lua scripts, for example `Shared\\Help.lua`. They are in `Blur.exe` itself, and not in an archive.

Videos are in `UI/movies` (`.bik`, Bink). Programs for Bink play them.
