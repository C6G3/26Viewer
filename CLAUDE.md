# 26Viewer — notes for Claude

Modular game archive viewer: C++23 core (no Qt) + game modules + Qt 6 Widgets app + CLI.
Games: Blur (install at `F:\Games\BLUR_1_2`); GTA V (install at `G:\Grand Theft Auto V`, 126 GB on a slow disk:
give commands one archive or a filter, and limit what you print).

**This repository is public.** What isn't for everybody lies in the folder `private`, a private repository of its
own inside this one (git-ignored here): start with `private/README.md` when it is there. Nothing of it may be copied
or described in a file, a commit or a release of this repository. Commit changes to it in `private/`.

GTA V's formats come from CodeWalker's source: look there before working anything out yourself. Its licence is
unclear, so write our own code, and credit it (README, "Credits").

- Plan and status: `docs/ROADMAP.md` (tick items when done). Architecture: `docs/ARCHITECTURE.md`.
- Format knowledge: `docs/formats/<game>.md`; Python reference readers in `tools/research/`.
- Skills in `.claude/skills/`: `build-and-run`, `reverse-engineer-format`, `add-game-module`, `add-previewer`.
- Turning a 3D model or another game's car into a mod, or changing the guides, tables and tools for that: the skill
  `convert-model`, `private/CLAUDE.md` and `private/agents/README.md`, when they are there.

## Conventions

- Layers: `src/core` (never includes Qt) ← `src/games/shared/<family>` ← `src/games/<name>` ← `src/app`,
  `src/mcp` ← `src/cli`.
- Errors: return `Result<T>` (`std::expected`) via `fail(ErrorCode::…, "fmt", …)`; no exceptions across modules.
- Binary parsing: `BinaryReader` / `loadScalar` with explicit bounds checks.
- Strings are UTF-8 `std::string`; paths are `std::filesystem::path`; convert to Qt with `app/QtConvert.hpp`.
- `Archive::read` must be thread-safe; workers capture `std::shared_ptr<Session>`.
- UI colours come from the palette (dark mode must keep working); verify UI changes with
  `--screenshot` in both `--theme light` and `--theme dark`.
- Sources are listed explicitly in each `CMakeLists.txt`.
- Whatever can be done with an archive goes into all three front-ends: app, CLI, MCP server.
- The user's game folders are only read. Try changes on copies (`Untitled project/`, git-ignored). Real copies: a hard link is
  the user's own file under a second name.
- A release needs both the installer and the zip under their usual names: the updater of every earlier version looks for them.
- Keep the build warning-free and `ctest` green. Never commit game data, `build/` or `dist/`.
- Explain changes in plain language.
