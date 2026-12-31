# 26Viewer — notes for Claude

Modular game archive viewer: C++23 core (no Qt) + game modules + Qt 6 Widgets app + CLI.
Games: Blur (install at `F:\Games\BLUR_1_2`); GTA V (install at `G:\Grand Theft Auto V`, 126 GB on a slow disk:
give commands one archive or a filter, and limit what you print).

**This repository is public.** What isn't for everybody lies in the folder `private`, a private repository of its
own inside this one (git-ignored here): start with `private/README.md` when it is there. Nothing of it may be copied
or described in a file, a commit or a release of this repository. Commit changes to it in `private/`.

**26Viewer stands on its own.** This comes before every other rule:

- An action changes the game's own files that it is about, and nothing else. *Import a song* is the bank and the graph that lists it;
  *delete* is exactly the opposite. No extra step that "would be handy".
- A folder with archives of the game is a world of its own: `cache` is the game, and a copy of it in another folder (`rebrn`, a mod's folder) is somebody's
  mod. Work in one never opens, checks or changes the other.
- What another program, plugin or mod keeps for itself is never read or changed along, and nothing here may need one of them. A feature that works
  with one is added only when the user has asked for that one, by name.
- Add-ons in `[game folder]/addons` can play the game's sounds. They are looked at only after the user has said yes: there can be hundreds of them.
- What nobody asked for is a proposal: say it, and wait. The same goes for whatever a feature would change besides.
- Only what is verified is shipped as finished. What hasn't been tried in the running game is said to be untried, to the user and in the release notes.
- When something that the game needs goes away (a sound that is played, say), the user is asked what comes in its place, and never left in the dark. The
  songs of a race are a list: one of them can simply go.

**Texts for users** (READMEs, guides, release notes, the readmes in add-ons, everything with steps) are in ASD-STE100 Simplified Technical English, and are written
for somebody who has never seen the code: every new word is explained where it comes first, and every feature says what it is good for, how to use it, and
where to read more. Release notes say what 26Viewer can do. They speak well of other people's tools, or not at all.

GTA V's formats come from CodeWalker's source: look there before working anything out yourself. Its licence is
unclear, so write our own code, and credit it (README, "Credits").

- Plan and status: `docs/ROADMAP.md` (tick items when done). Architecture: `docs/ARCHITECTURE.md`.
- Format knowledge: `docs/formats/<game>.md`; Python reference readers in `tools/research/`.
- Skills in `.claude/skills/`: `build-and-run`, `reverse-engineer-format`, `add-game-module`, `add-previewer`; for whatever you add,
  `loading-popups` (nothing may look as if it hangs), `avoid-known-bugs` (what went wrong before, and a list to go through
  before you call something done) and `optimize-loading` (measure, find and remove what is slow).
- Turning a 3D model or another game's car into a mod, or changing the guides, tables and tools for that: the skill
  `convert-model`, `private/CLAUDE.md` and `private/agents/README.md`, when they are there.

## Conventions

- Layers: `src/core` (never includes Qt) ← `src/games/shared/<family>` ← `src/games/<name>` ← `src/app`,
  `src/mcp` ← `src/cli`.
- Errors: return `Result<T>` (`std::expected`) via `fail(ErrorCode::…, "fmt", …)`; no exceptions across modules.
- Binary parsing: `BinaryReader` / `loadScalar` with explicit bounds checks.
- Strings are UTF-8 `std::string`; paths are `std::filesystem::path`; convert to Qt with `app/QtConvert.hpp`.
- `Archive::read` must be thread-safe; workers capture `std::shared_ptr<Session>`.
- Whatever can take longer than a tenth of a second runs in the background, with a popup that says what it is. Windows that
  can stay open have no parent and are in `MainWindow::otherWindows()`.
- UI colours come from the palette (dark mode must keep working); verify UI changes with
  `--screenshot` in both `--theme light` and `--theme dark`.
- Sources are listed explicitly in each `CMakeLists.txt`.
- Whatever can be done with an archive goes into all three front-ends: app, CLI, MCP server.
- The user's game folders are only read. Try changes on copies (`Untitled project/`, git-ignored). Real copies: a hard link is
  the user's own file under a second name.
- A release needs both the installer and the zip under their usual names: the updater of every earlier version looks for them.
- No tests on GitHub (`[skip tests]` in the commit message), and nobody looks after a release there: it is tested on this PC before.
- Keep the build warning-free and `ctest` green. Never commit game data, `build/` or `dist/`.
- Explain changes in plain language.
