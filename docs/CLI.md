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

Back up the archive before replacing a texture. The second command **changes the archive**:

```bash
26viewer-cli backup "[game folder]/cache/root.pak"
26viewer-cli replace "[game folder]/cache/root.pak" graphics/textures/flags/amboyflag.texture my_flag.texture
```

Blur 1.2 may reject modified `gamedata*.pak` archives. See [Editing game files](../README.md#editing-game-files) for backup and restore options.

### GTA V (Legacy)

Use mods in single-player only. To copy an existing archive to the mods folder:

```bash
26viewer-cli copy-to-mods "[game folder]/x64e.rpf"
```

To create a new mod, create an outer archive and a nested vehicle archive, then add a model:

```bash
26viewer-cli create "[game folder]/mods/update/x64/dlcpacks/mycar/dlc.rpf"
26viewer-cli create "[game folder]/mods/update/x64/dlcpacks/mycar/dlc.rpf/x64/vehicles.rpf"
26viewer-cli add "[game folder]/mods/update/x64/dlcpacks/mycar/dlc.rpf" mycar.yft x64/vehicles.rpf
```

Other examples, run separately in a working folder containing your own files. `pack` turns nested folders named like `vehicles.rpf` into nested archives.

```bash
26viewer-cli rename dlc.rpf x64/vehicles.rpf/mycar.yft mycar_hi.yft
26viewer-cli remove dlc.rpf x64/vehicles.rpf/old.yft
26viewer-cli compact dlc.rpf
26viewer-cli pack "my mod" dlc.rpf
26viewer-cli textures "my pictures" mycar.ytd
```

### Desktop shortcuts

Open a game with `26Viewer.exe "[game folder]"`. For scripted screenshots, the app also accepts `--select <virtual path>`, `--theme dark`, `--edit-mode` and `--screenshot out.png`.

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

Add `"--allow-edits"` to `args` to let it change files. Restart the assistant
after changing its configuration.

### Available tools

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
| `check_model` | Compares a finished model with the one it replaces and lists what is missing or odd |
| `make_textures` | A texture file (`.ytd`) from the pictures in a folder |
| `make_archive` | An archive (`dlc.rpf`) from a folder, with the archives in it |
| `backup` · `edit_text` · `replace_file` · `replace_picture` · `restore_file` | Only with `--allow-edits` (below) |
| `add_files` · `new_in_archive` · `rename` · `remove` · `copy_to_mods` | The same, for GTA V's archives. Its own ones are refused: the assistant has to work on a copy in `mods` |

Most reading tools also take `other_folder`: another game's install, a mod or the
`backup` folder. So one server can read from one game and write to another.

**Edits are off by default.** Add `--allow-edits` to offer the writing
tools. Before editing an archive, the assistant must call `backup` if there isn’t already a backup.
`restore_file` puts a single file back from that backup.
