---
name: optimize-loading
description: How to find out what makes 26Viewer slow or lets its windows freeze, and what helped so far — the measurement with the real game and the real graphics card, reading its stacks, and the remedies for work in the window's thread, libraries and drivers that load, large 3D models, long texts, big lists, disk reads, memory and closing. Use when something takes long, stutters or hangs, after adding a preview or a format, and before a release.
---

# Making loading quick

There are two different numbers. **How long it takes** is what a popup is for (skill `loading-popups`). **How long the window doesn't answer** is what
people call hanging, and it should stay below 100 ms whatever happens. Measure first: nearly every guess about this app was wrong.

## Measure

```bash
export BLUR_DIR="F:/Games/BLUR_1_2" PATH=/c/msys64/ucrt64/bin:$PATH
build/release/bin/viewer_app_tests.exe "How long the window doesn't answer"          # sounds, texts, search, tools
QT_QPA_PLATFORM=windows build/release/bin/viewer_app_tests.exe "How long the window doesn't answer in 3D"
```

It uses the app like a person, with the sound off and no window on the screen, and prints a table: longest time without an answer, time until it was
done, what it was. **The second line needs `QT_QPA_PLATFORM=windows`**: without it there is no graphics card, and a freeze of 3 seconds doesn't show.
Not while the user plays: it takes the whole graphics card, and the numbers are worthless then.

Where a line is above 150 ms (`VIEWER_TOO_LONG=80` for another limit), `Witness` prints what the window's thread did all that time: the functions that called each
other, with how often each was seen. Read it from the bottom. `26Viewer.exe+0x1b1ee5` is one of ours:

```bash
gdb -batch -ex "info symbol 0x1401b1ee5" build/release/bin/viewer_app_tests.exe     # 0x140000000 + the place
```

`ZwWaitFor…` at the bottom means it waits for somebody. Who that is stands a few lines above: a lock in a driver, a job, the graphics card.

Then add the new thing to `tests/app/test_waiting.cpp` (`timed.open("a …", path)` is all it takes) and keep it there.

## What it was, and what it is

On a laptop with a Core i5-1135G7 and its built-in graphics. Measure on the same PC before and after a change; the table says what to expect.

| | Froze for | Now | What did it |
|---|---|---|---|
| Opening a track (14 million vertices, 2,900 textures) | 3,250 ms | 110–140 ms | In pieces, in the background, windows first |
| Closing it | 1,600 ms | 90–200 ms | Freed in the background. What is left is the driver removing the view, when the window is gone already |
| Every picture of it while turning | 60–80 ms | 12–20 ms | A setting is only sent when it changed; words are looked at once |
| The first car after the start | 550–740 ms | 90–110 ms | The driver is loaded beforehand |
| Closing a track that is still loading | 1,650 ms | 35 ms | `Session::keep()` instead of waiting |
| Searching the whole game | 1,600 ms | 40 ms | Folded tree, own index of what was found |
| The largest table as text | 850 ms | 110–140 ms | The document is prepared in the background |
| The first sound | 580 ms | 50–75 ms | Libraries beforehand, no questions to the video drivers |
| The first video | 655 ms | 60 ms | The same |
| *Hashes*, first name | 350 ms | 25 ms | Looked up in the background |

## Remedies

**It runs in the window's thread.** Move it into `loadPreview()`, `inBackground()` or `runBusy()`. What is left there is filling widgets:

- `QTreeWidget`: make the items without a tree and add them with `addTopLevelItems()`; every change of an item that is *in* the tree goes to the view.
- A proxy model over a big tree: `collapseAll()` before its rows change, and expand afterwards. Expanded rows are looked at one by one.
- A long text: `TextView::prepare()` makes the `QTextDocument`, with its layout and its colours, in Qt's thread pool and moves it over. In a `std::thread` of one's own
  the same took several times as long.
- Look into the constructor: no `QSettings` written, no sound devices asked for, no view made that the file doesn't need.

**The first time is slow, later it's quick.** A library or a driver is being loaded. Load it when it is likely to be needed, in the background: `media::load()` when a bank opens,
`BackgroundGraphics::warmUp()` when a game opens. OpenGL contexts are never made in two threads at the same time (`endWarmUp()`).

**A thread does the work, and the window freezes all the same.** They share a lock. A graphics driver has one for the whole program:

- One call may take no longer than a hundredth of a second: buffers of 12 MB (`ModelOutline::Piece`), textures one by one.
- Between two calls `Application::letWindowsGoFirst()`. Without it the background takes the lock again before the window wakes up, for seconds.
- Before something is freed, and every few milliseconds while handing over, `CardMark::here().wait()`. The driver itself waits for the card *with the lock in its hand*.
- `glFinish()` only after that.

**Drawing is slow.** The time per picture is in the same table ("five pictures of it"), CPU and graphics card together:

- Nothing is worked out per part and picture from names (`toLower`, `contains`): once, into `PartLook`.
- `PartSettings::set()` sends only what changed. `setUniformValue("name", …)` asks the driver for the name every time.
- What is outside the picture or smaller than a dot isn't drawn (`Seen`). Posed models are the exception: their parts aren't where they were.
- Compare pictures before and after (`--screenshot` with `--camera`, cars, glass, glows, fences, tracks, both themes): they should be the same, dot by dot.

**It reads the disk.** Never in the window's thread. `Vfs::readStart()` to see what a file is; names through `Vfs::findAllByName`. Never open other files to find out whether they
matter: once, looking for a skeleton read all 24,000 animations of GTA V for every model.

**Closing is slow.** Somebody waits for a job (`waitForFinished`), or hundreds of MB are freed: `Session::keep()`, `shareLarge()`.

**Memory.** Don't keep a second copy for "maybe": a track had its vertices three times (file, for posing, graphics card), 700 MB each. What only some need is made when they need it
(`applyPose`).

**Do it later.** Structure, wireframe, bones: when somebody looks at them.

## Afterwards

- Run the measurement again and put the new line into the table if it is worth knowing.
- With threads involved: `"Views in 3D come and go at any moment"` (also `QT_QPA_PLATFORM=windows`; `VIEWER_STEPS=100`, a few `--rng-seed`s) opens and closes cars and tracks at random. A crash is worse
  than any freeze.
- `ctest`, then a few random orders with all cores busy.
