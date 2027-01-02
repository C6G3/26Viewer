# Commands of 26Viewer

[Back to 26Viewer](../README.md) · [Use an AI assistant](#use-an-ai-assistant)

`26viewer-cli.exe` does the work of 26Viewer without its window. You use it in a terminal, or in your own scripts.

These texts have a special meaning in this guide:

| Text | Meaning |
| --- | --- |
| `[game folder]` | the folder in which you installed the game |
| `[26Viewer folder]` | the folder that contains `26viewer-cli.exe` |
| `out/` | a folder for the results. If it is not there, the command makes it. |

## Before you start

1. Open a terminal in `[26Viewer folder]`, or add this folder to `PATH`.
2. If a path contains spaces, put it between quotation marks.

To see all commands with a short description, use `26viewer-cli` without other words.

## Commands for all games

### Look at the files

```bash
26viewer-cli games
26viewer-cli info "[game folder]/cache/root.pak"
26viewer-cli list "[game folder]" texture
26viewer-cli verify "[game folder]"
26viewer-cli hash "[game folder]" VEH_MOD_VIPERACR
```

| Command | What it does |
| --- | --- |
| `games` | Shows which games 26Viewer can open. |
| `info` | Shows the data of an archive, for example how many files it contains. |
| `list` | Shows the files. With a word at the end, it shows only files that have this word in their path. In the example, the word is `texture`. |
| `verify` | Reads each file, and tells you about files with errors. |
| `hash` | Shows the numbers that the game uses for a name, or the name for a number. |

### Save the files

```bash
26viewer-cli extract "[game folder]/cache/root.pak" out/ graphics/textures
26viewer-cli export "[game folder]/cache/root.pak" out/ audi_r8v10_stock
26viewer-cli export "[game folder]/cache/root.pak" out/ audi_r8v10_stock --as obj --as dds
```

| Command | What it does |
| --- | --- |
| `extract` | Saves the files as they are in the game. |
| `export` | Changes the files into usual formats, as **Export…** in 26Viewer does. |
| `--as` | Selects a different format. You can write it more than one time, for different types of files. |

The last word is again a part of the path. Without it, the command saves all files.

| Files | Format without `--as` | Formats for `--as` |
| --- | --- | --- |
| 3D models | `.glb` | `glb`, `obj` |
| textures | `.png` | `png`, `dds`, `jpg`, `bmp` |
| drawings of the menus | `.svg` | `svg`, `png` |
| fonts | `.ttf` | |
| sound banks | a folder with `.wav` files | |
| tables | `.txt` | |

### Change the files

> [!CAUTION]
> Close the game, and make a backup before you change an archive. An incorrect file can stop the game.

```bash
26viewer-cli backup "[game folder]/cache/root.pak"
26viewer-cli add "[game folder]/cache/root.pak" "amboyflag.texture" graphics/textures/flags
26viewer-cli rename "[game folder]/cache/root.pak" graphics/textures/flags/amboyflag.texture my_flag.texture
26viewer-cli remove "[game folder]/cache/root.pak" graphics/textures/flags/my_flag.texture
```

| Command | What it does |
| --- | --- |
| `backup` | Copies the archive into `[game folder]/backup`. If there is a backup, the command does not change it. |
| `add` | Puts a file or a folder into an archive. A file with the same name replaces the file of the game. The last word is the folder in the archive. |
| `replace` | Replaces one file. |
| `rename` | Gives a file or a folder a new name. |
| `remove` | Deletes a file or a folder. |
| `mkdir` | Makes a folder in an archive. |
| `pack` | Makes a new archive from a folder. |

## Commands for Blur

### Fonts

```bash
26viewer-cli font "[game folder]/cache/root.pak" ui/data/pf/bizarre_digital.pf "My Font.ttf"
26viewer-cli font "[game folder]/cache/root.pak" ui/data/ui_font_eur.dat "My Font.ttf" E_Swis712Heavy
```

The first line replaces the letters in one `.pf` font. The second line replaces the letters of one font in `ui_font_eur.dat`. Most texts of the menus use
this file. If you do not write the name of a font at the end, the command replaces all three fonts in the file.

### Files of Blur Map Builder

```bash
26viewer-cli info "My Car.blurcar"
26viewer-cli list "My Car.blurcar"
26viewer-cli extract "My Car.blurcar" out/
26viewer-cli extract "My Car.blurcar" out/ car.json
26viewer-cli media "My Track.blurmap" "" out/
```

`info`, `list` and `extract` operate as for an archive. The fourth line saves only the file `car.json`. `media` saves the 3D models as `.obj`, and the sounds as
`.wav`. The two quotation marks tell the command to save all files. You can also use `.blurskin`, `.blurpowerups` and `.blurmusic` files.

### Add-ons

These commands make add-ons for the plugin [BlurAddOns](https://github.com/C6G3/BlurAddOns), and change them:

```bash
26viewer-cli addon list "[game folder]"
26viewer-cli addon pack "[game folder]" "My Car"
26viewer-cli addon unpack "[game folder]" "My Car"
26viewer-cli addon new "[game folder]" Dodge_ViperACR_Stock "My Car"
26viewer-cli addon convert "[game folder]" "My Car.blurcar" "Other Car.blurcar" --paint 1db6ff
26viewer-cli addon picture "[game folder]" "My Car" --paint 1db6ff --reflections studio
26viewer-cli addon picture "[game folder]" "My Car" --silhouette
26viewer-cli addon sound "[game folder]" "My Car" --rev twice
26viewer-cli addon sound "[game folder]" "My Car" Dodge_ViperACR_Stock
```

| Command | What it does |
| --- | --- |
| `list` | Shows the add-ons in `[game folder]/addons`. |
| `pack` | Makes one `.pak` file from the folder of an add-on. |
| `unpack` | Makes a folder from the `.pak` file of an add-on. |
| `new` | Makes a new add-on from a car of the game, or from a different add-on. `addon cars` shows all cars that you can use. |
| `convert` | Makes add-ons from one or more `.blurcar` files. |
| `picture` | Makes a new picture of the car for the menus. |
| `sound` | Makes a new engine sound for the showroom. With the name of a car at the end, the sound comes from that car. |

| Word | What it does |
| --- | --- |
| `--paint 1db6ff` | Sets the color of the car in its picture. The color has six digits, as in HTML. For `new`, `convert` and `picture`. |
| `--reflections studio` | Selects what you see on the paint: `outdoors`, `studio`, `none`, or a picture file. For the same three commands. |
| `--silhouette` | Makes the blue silhouette of the car. For the same three commands. |
| `--rev twice` | Selects how the engine sounds. `once`, `twice` and `full` are made from the sounds of the engine in a race. `recorded` is the recording that the game plays in its showroom. A new add-on has this recording. |

To see all words that you can use, write `26viewer-cli addon` without other words.

## Commands for GTA V (Legacy)

```bash
26viewer-cli info "[game folder]/x64e.rpf"
26viewer-cli list "[game folder]/x64e.rpf" .ytd
```

The first line shows the data of an archive. The second line shows the texture packs in it.

## Start 26Viewer with a game

```bash
26Viewer.exe "[game folder]" --select "cache/root.pak/graphics/textures/flags/amboyflag.texture"
```

| Word | What it does |
| --- | --- |
| `--select <path>` | Opens the folder of this file, and selects the file. |
| `--theme dark` | Selects the dark window. `light` is also possible. |
| `--screenshot out.png` | Saves a picture of the window, and closes 26Viewer. |

## Use an AI assistant

26Viewer can give an AI assistant access to the files of a game. It is then a server for the
[Model Context Protocol](https://modelcontextprotocol.io) (MCP).

1. In 26Viewer, open **Tools → AI Assistant (MCP)**.
2. Copy the settings for your assistant.
3. If the assistant must not change files, clear **Allow edits**.
4. Click **Test Connection**. You see which tools the assistant can use.
5. Start the assistant again.

You can then ask your assistant questions about the game. Examples:

- "Which files contain the word Viper?"
- "Which textures does this model use?"
- "How fast is the car in D:/Downloads/My Car.blurcar, and which car does it replace?"

### Write the settings into a file

Use `/` in these paths, and not `\`.

**Claude Code** — use this command in a terminal:

```bash
claude mcp add 26viewer -- "[26Viewer folder]/26viewer-cli.exe" mcp "[game folder]"
```

**Codex** — add these lines to `.codex/config.toml` in your user folder:

```toml
[mcp_servers.26viewer]
command = "[26Viewer folder]/26viewer-cli.exe"
args = ["mcp", "[game folder]"]
tool_timeout_sec = 600
```

**Claude Desktop** — click **Settings → Developer → Edit Config**, and add these lines to `claude_desktop_config.json`:

```json
{
  "mcpServers": {
    "26viewer": {
      "command": "[26Viewer folder]/26viewer-cli.exe",
      "args": ["mcp", "[game folder]"]
    }
  }
}
```

**VS Code** (Copilot in agent mode) — add these lines to `.vscode/mcp.json` in your workspace:

```json
{
  "servers": {
    "26viewer": {
      "type": "stdio",
      "command": "[26Viewer folder]/26viewer-cli.exe",
      "args": ["mcp", "[game folder]"]
    }
  }
}
```

### Tools that read and save

| Tool | What it does |
| --- | --- |
| `guide` | Tells the assistant what the files of the game are, where they are, and how they refer to each other. |
| `overview` | Shows the game, its archives, and how many files they contain. |
| `list_files` | Shows the files in a folder. You can use `*`, for example `audi*.model`. |
| `read_file` | Shows a file as text, or the list of the sounds in a sound bank. If this is not possible, it shows the first bytes. |
| `search_text` | Finds a text in the tables and texts of a folder. It stops after 40 seconds. |
| `lookup` | Finds the number for a name, or the name for a number. |
| `model_info` | Shows the parts, the materials and the textures of a 3D model. |
| `structure` | Shows how a file is made. For 3D models of GTA V: materials, bones, collision, lamps. |
| `check_model` | Compares a new 3D model with the model of the game that it replaces, and tells you what can go wrong. |
| `export_model` | Saves a 3D model as `.glb` with its textures, for example for Blender. |
| `pictures` | Shows the pictures in a file, or saves them as PNG. |
| `extract` | Saves files into a folder, as they are in the game or in usual formats: sounds as `.wav`, textures as `.png`. |
| `make_textures`, `make_archive` | Make a texture pack or an archive (GTA V) from a folder on your PC. |
| `list_addons` | Shows the add-ons of Blur, and what each of them contains. |

These tools can also read the files of Blur Map Builder. If such a file is not in `[game folder]`, tell the assistant in which folder it is.

### Tools that change files

The assistant has these tools only if **Allow edits** is on. They do not make a backup without your permission. Thus the assistant asks you first.

| Tool | What it does |
| --- | --- |
| `edit_text` | Changes values and texts in a table. |
| `replace_file`, `replace_picture` | Replace a file, or one picture in a file. |
| `add_files`, `new_in_archive`, `rename`, `remove` | Add files and folders to an archive, rename them, and delete them. |
| `copy_to_mods` | GTA V: copies an archive into the folder `mods`. |
| `backup`, `restore_file` | Make a backup of an archive, and get one file back from it. |
| `make_addon`, `pack_addon`, `take_addon_picture`, `make_addon_sound` | Blur: make an add-on, pack it, and make its picture and its sound for the showroom. |
