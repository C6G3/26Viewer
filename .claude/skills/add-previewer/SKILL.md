---
name: add-previewer
description: How to add a new way of previewing files in 26Viewer — an ImageDecoder, a StructureParser, or a new preview widget/tab in the Qt app — while keeping light/dark theming and background loading correct. Use when adding texture formats, data viewers, audio/3D previews, or changing PreviewPane.
---

# Adding a previewer

First the rule before all others (`CLAUDE.md`, "26Viewer stands on its own"): build what was asked for and nothing besides, change only the game's own
files that the action is about, and connect with another program or mod only when the user asked for that one.

Pick the lightest option that works:

| Need | Implement | Lives in |
|---|---|---|
| File → picture | `viewer::ImageDecoder` (returns RGBA8 `Image`) | core if generic, game module otherwise |
| File → labelled byte regions | `viewer::StructureParser` (returns `StructureNode` tree) | same |
| Something new (audio, 3D, tables) | a widget + a field in `PreviewResult` | `src/app/preview/` |

## Decoder / parser (no UI code needed)

1. Subclass in the right module; `canDecode(ext, data)` must be cheap (extension or magic).
2. Register it in `registerContent()` (game) or `registerBuiltinContent()` (core, `ContentRegistry.cpp`).
   Later registrations win, so game decoders override built-ins.
3. Pixel formats: reuse `image::decodeSurface()` / `fromD3DFormat()`; add new
   `PixelFormat`s in `core/Image.*` with a unit test in `tests/test_image.cpp`.
4. The app picks it up automatically (`PreviewPane` → `loadPreview()`).

## New preview widget

1. Widget in `src/app/preview/`, added to `src/app/CMakeLists.txt`.
2. Heavy work (decode, parse) goes in `loadPreview()` (worker thread) and its result into
   `PreviewResult`; `applyResult()` (UI thread) only hands results to widgets.
3. Add it to the Preview stack or as a new tab in `PreviewPane`'s constructor; keep the
   tab-selection logic in `applyResult()` consistent (`Tab` enum, `m_preferredTab`). One that takes long to
   make (video, sound, OpenGL) is made when a file needs it, like `m_video` and `modelView()`.
   The popup "Loading …" is there already while `loadPreview()` works. If the view needs time after that
   (the graphics card, a first picture, a sound that is decoded), it says so itself: skill `loading-popups`.
4. Theming: never hard-code colours. Read `palette()` at paint time. Use what is there:
   `makeToggle()`, `Checkerboard`, `monospaceFont()`.
5. Icons: `icons::theme(QIcon::ThemeIcon::…, fallback)` or an SVG in `resources/icons/`.
6. Verify with screenshots in both themes (`build-and-run` skill, `--tab` option).
7. Look at the time: Properties ▸ "Opened in", for the biggest file you can find, the first one after
   starting the app and the ones after it. Then add a line for it to `tests/app/test_waiting.cpp` and
   see how long the window doesn't answer: skill `optimize-loading`.
8. Export: a new kind of file goes into `exporting::look()`, or it is only copied. Go through the list at the
   end of the skill `avoid-known-bugs` before you say it is done.

## Keep it quick

Every file somebody clicks goes through this code. Read `docs/ARCHITECTURE.md`, "Opening a file quickly", before you
add a step. Above all: never open other files of the game to find out whether they matter (once, looking for a
skeleton read all 24,000 animations of GTA V for every model, 14 seconds each time). `applyResult()` only fills
widgets; whatever takes longer than a tenth of a second there is felt.

## Limits

Preview reads are capped (`kLooseReadLimit`, `kPackedPreviewLimit` in `PreviewPane.cpp`);
very large files should get a streaming/lazy viewer instead of raising the caps.
