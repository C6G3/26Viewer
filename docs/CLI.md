# 26Viewer command line and AI assistants

[Back to 26Viewer](../README.md) · [AI assistant setup](#ai-assistant-setup)

Replace `[game folder]` with the installation folder of the game in the example and `[26Viewer folder]` with the folder containing `26viewer-cli.exe`. Keep the quotes around paths with spaces. Use forward slashes in the configuration examples.

## Command line

These examples assume `26viewer-cli` is on your PATH. Relative input and output paths refer to the folder you run the command from.

### Blur

List supported games, inspect an archive, find textures, verify files, extract textures and look up a name:

```bash
26viewer-cli games
26viewer-cli info "[game folder]/cache/root.pak"
26viewer-cli list "[game folder]" texture
26viewer-cli verify "[game folder]"
26viewer-cli extract "[game folder]/cache/root.pak" out/ graphics/textures
26viewer-cli hash "[game folder]" VEH_MOD_VIPERACR
```

Custom cars, tracks, skins, power-up icons and music packs (`.blurcar`, `.blurmap`, `.blurskin`, `.blurpowerups`, `.blurmusic`): show what a file says about itself, list the files inside, copy out all of them or only some, or save its models as OBJ and its sounds as WAV:

```bash
26viewer-cli info "My Car.blurcar"
26viewer-cli list "My Car.blurcar"
26viewer-cli extract "My Car.blurcar" out/
26viewer-cli extract "My Car.blurcar" out/ car.json
26viewer-cli media "My Track.blurmap" "" out/
```

Add-ons for the plugin [BlurAddOns](https://github.com/C6G3/BlurAddOns): list them, make a single `.pak` file of one or a folder again, turn `.blurcar` files into add-ons, as many as you name, or take the picture of one again and give it another sound for the showroom. `26viewer-cli addon` alone lists every command:

```bash
26viewer-cli addon list "[game folder]"
26viewer-cli addon pack "[game folder]" "My Car"
26viewer-cli addon unpack "[game folder]" "My Car"
26viewer-cli addon convert "[game folder]" "My Car.blurcar" "Other Car.blurcar" --paint 1db6ff
26viewer-cli addon picture "[game folder]" "My Car" --paint 1db6ff --reflections studio
26viewer-cli addon picture "[game folder]" "My Car" --silhouette
26viewer-cli addon sound "[game folder]" "My Car" --rev twice
26viewer-cli addon sound "[game folder]" "My Car" Dodge_ViperACR_Stock
```

### GTA V (Legacy)

Inspect an archive and find vehicle texture packs inside it:

```bash
26viewer-cli info "[game folder]/x64e.rpf"
26viewer-cli list "[game folder]/x64e.rpf" .ytd
```

### Desktop shortcuts

Open a game with `26Viewer.exe "[game folder]"`. For scripted screenshots, the app also accepts `--select <virtual path>`, `--theme dark` and `--screenshot out.png`.

## AI assistant setup

Open **Tools → AI Assistant (MCP)** in 26Viewer, copy the settings for your assistant and click **Test Connection** to check which tools are available. Leave **Allow edits** unchecked for browsing.

Your assistant starts `26viewer-cli mcp "[game folder]"` as a [Model Context Protocol](https://modelcontextprotocol.io) server. Try asking it to find files that mention the Viper or list the textures used by a model.

### Manual configuration

**Claude Code** (one command, in a terminal):

```bash
claude mcp add 26viewer -- "[26Viewer folder]/26viewer-cli.exe" mcp "[game folder]"
```

**Codex** — add this to `config.toml` in the folder `.codex` of your user folder:

```toml
[mcp_servers.26viewer]
command = "[26Viewer folder]/26viewer-cli.exe"
args = ["mcp", "[game folder]"]
tool_timeout_sec = 600
```

**Claude Desktop** — *Settings ▸ Developer ▸ Edit Config* opens
`claude_desktop_config.json`; add:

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

**VS Code** (Copilot agent mode) — `.vscode/mcp.json` in your workspace:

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

Restart the assistant after changing its configuration.

### Browsing and export tools

| Tool | What it does |
|---|---|
| `overview` | The game, its archives and how many files of each kind |
| `list_files` | Files under a folder, filtered by name (`*` works: `audi*.model`) |
| `read_file` | A file as text (game data decompiled, numbered lines), or its first bytes in hex |
| `search_text` | Search the text of every text/data file |
| `lookup` | Names ↔ text ids and archive path hashes (same as *Tools ▸ Hashes…*) |
| `model_info` | A model's hierarchy, parts, materials and textures |
| `structure` | Everything in a file as a tree: materials with their settings, bones, collision, lamps… |
| `export_model` | A model as `.glb` with its parts, materials and pictures, for Blender |
| `pictures` | The pictures in a file (menu, badges, model textures): lists them, or writes them out as PNG |
| `extract` | Copy files out to a folder |
| `list_addons` | The add-ons in a game's folder for them, and what each brings (Blur) |

These tools read custom cars, tracks, skins, icons and music for Blur, too. When such a file lies outside the opened game, give the folder it is in as `other_folder`; wheels and scenery still come from the game. Ask, for example, *“What does the car in D:/Downloads/My Car.blurcar replace, and how fast is it?”*
