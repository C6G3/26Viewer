---
name: avoid-known-bugs
description: The bugs that 26Viewer had up to 0.12.0 — more than thirty in exports, buttons, windows, background work and tests — with the cause of each, its remedy, what to avoid and how to check for it. Use before adding or changing an export, an import, a button, a dialog, a window or anything that runs in the background, and before calling a feature finished.
---

# Why there were so many bugs, and how not to make them again

In December 2026 every button and every export was looked at. About thirty bugs came out. Nearly all of them have one of these seven causes:

1. **A failure looked like success.** What couldn't be converted was copied; what couldn't be read was left out. Nobody was told.
2. **One file was tried, not all of them**, and the result was only opened with 26Viewer itself.
3. **Something was shown or hidden, and everything beside it moved.**
4. **What Qt or Windows do by themselves was not known**: a button that takes Enter, a slider that goes by pages, a parent that stays behind its window.
5. **Work in the window's thread**, or a window that waits for work it no longer needs.
6. **Two things at once**: the user goes on while something loads, plays or saves, and the older result wins.
7. **The tests were not like the real thing**: no graphics card, always in the same order, with fixed pauses.

And one that is no bug in the code, and annoyed the user more than all of them:

8. **More was built than asked for.** A song put into the game also changed files that belong to something else, and deleting one asked what to play in its place. Nobody had asked for either. What was wanted: adding puts it into the bank and into the list that plays it, deleting takes it out of both.
   The other way round is as bad: a sound of an engine or a menu that goes away without a word leaves the user in the dark, so there the question stays.
   And looking through all add-ons at every click costs more with every add-on somebody has: ask first, then look.

## Exports and imports

| What the user saw | Cause | Remedy | From now on |
|---|---|---|---|
| `.ipf` exported as `.ipf` although `.png` was chosen | Formats were offered without looking at the file; without a converter the file was copied | `exporting::look()` → `formatsOf()` → `write()`; what can't be converted is an error, and the window lists it beforehand | Never copy instead of converting. Offer only what works for *these* files |
| `.obj` without colours | The exporter gave back the shape only | `mesh::toObj()` gives the shape, the `.mtl` and its pictures as one thing | Files that name each other are made by one function |
| Files replaced without a question | The target was only made when writing | `setTargets()` first, then one question for all | Work out all names before writing anything |
| Two files became one | `car.texture` and `car.dds` both became `car.png` | `setTargets()` keeps the extension then | Look for equal names, in any case (Windows) |
| The same track twice | Two files make one model | `MeshDecoder::sameAs()` | Ask what makes the same |
| Loose files and add-ons replaced without a word about their missing backup | The check was only made for archives | `MainWindow::askToChange()` says it for every file that is going to be written, until the user ticks *Do not show this backup reminder again*. The red banner stays | Every way that writes goes past the same question. **Nothing makes a backup by itself**: only *Back Up Now* does |
| Saving failed now and then | A virus scanner reads every new file and holds it | `moveTo()` waits up to 2 s | Never `std::filesystem::rename` over a file by hand |
| Import and Export slow in large archives | Whole files were unpacked to see what they are | `Vfs::readStart()` | 4 KB are enough to tell |

## Buttons and windows

| What the user saw | Cause | Remedy | From now on |
|---|---|---|---|
| "Not found" moved the buttons away from under the mouse | A label came and went | It has a row of its own; `Steady.hpp` keeps room for the longest text | Grey out instead of hiding; `test::places()` before and after |
| Enter in the search box of *Hashes* copied something | In a `QDialog` one button always takes Enter | `ToolWindow` | Windows that ask nothing aren't plain `QDialog`s |
| A click on the time line moved it only a little | A `QSlider` goes by a page | `SeekSlider` | Time lines are `SeekSlider`s |
| *Show in Explorer* did nothing for folders and packed files | Only files on the disk were thought of | `MainWindow::placeOnDisk()` | A button that can't do it is greyed out |
| Icon black on black | A fixed colour | The palette's | Look at both themes |
| "1 files" | A text without its plural | `tr("%n file(s)", nullptr, count)` | Numbers always go through `%n` |
| Tree and list shrank to a stripe | A popup was put into the `QSplitter`, which made a pane of it | A widget around it | See `loading-popups` |
| Tools stayed in front of everything | They had the main window as their parent | No parent, `bringUp()` | See `loading-popups` |

## Background work

| What the user saw | Cause | Remedy | From now on |
|---|---|---|---|
| *Stop* didn't stop a song that was still being read | There was only "plays" and "doesn't play" | A state for "is on its way", and a number per request | Three states, not two |
| A double-click on a sound did nothing while another one was still being read | `if (isRunning()) return;` | What was asked for last is kept, and comes next | Never ignore a click; what an older job brings doesn't count (`m_generation`, `m_round`) |
| *Delete* did nothing right after a bank had opened | Sounds can only go when it is known who plays them, and that takes a moment longer than the list | The wish is kept until then (`SoundBankView::m_wish`) | "Not known yet" isn't "no": keep what was asked for, and say what is waited for |
| After a change a window went on showing the old contents, once in fifty times on a busy PC | `QFutureWatcher::isRunning()` says no as soon as the work is done, a moment *before* `finished()` comes. Something changed on the disk in that moment, the next look began, and the result of the first was thrown away | `JobWatcher` (`Background.hpp`) runs until somebody has the result | `if (watcher->isRunning()) return;` only with a `JobWatcher` |
| Right after a change, *Restore Original* said "already the original". Worse, a second change in that moment could overwrite what the first had just written (found before anybody reported it) | An archive's object only knows what the archive was like when it was opened: where its files lie, and where it has gaps. After a change the tree takes a moment to follow, and it doesn't while a dialog is open | Two walls. `MainWindow::isChanging()` lasts until the tree has followed, and everything that reads for a change, writes or exports asks it. `PakArchive::checkUnchanged()` compares its table with the one on the disk before it writes a byte | A guard asks `isReadyForChange()` or `isChanging()`, never `m_editWatcher->isRunning()`. A format that writes into a file it has read before checks that it is still that file |
| Text typed during a save was taken for saved, and lost | "Saved" was noted for the text as it was *afterwards* | The revision that was written is remembered | Compare with what was sent, not with what is there now |
| The app hangs before the first sound or model | Qt loads a hundred libraries, or the graphics driver, at the first use | `media::load()`, `BackgroundGraphics::warmUp()` | First use counts: try it right after the start |
| Closing takes seconds | The destructor waited for the job | `Session::keep()` | Nobody waits for what nobody needs |
| A track froze the window for 3 s | It went to the graphics card in the window's thread. In another thread it froze all the same: a driver has one lock, and whoever takes it again and again starves the others | `Application::letWindowsGoFirst()`, `CardMark`, small pieces | See `optimize-loading` |
| Crash when a model opened right after the game (found before the release) | Two threads made an OpenGL context at the same time, which Qt can't | `BackgroundGraphics::endWarmUp()`; contexts are made in the window's thread | One thread makes contexts and windows |
| Crash at the end of a thread, once in twenty runs (found before the release) | `static thread_local std::string`: MinGW frees the memory before the destructor runs | A member or a parameter instead | No `thread_local` with a destructor |

## Tests that said everything was fine

- Off-screen (`QT_QPA_PLATFORM=offscreen`) there is **no graphics card**: a 3 s freeze didn't show. Run the measurement with `QT_QPA_PLATFORM=windows`, too.
- They always ran in the same order. Now: `--order rand`, a few seeds, with all cores busy.
- One at a time on a free PC they never failed. Twelve copies of the same test at once brought out two of the bugs above within a minute: what is a
  matter of a millisecond otherwise takes a hundred then. Do that with every new test, a hundred times.
- `QTest::qWait(200)` and then a check: wait for the *event* (`user.waitFor([&] { … })`), however long it takes.
- A key is for the window that is active *now*. Wait for `QApplication::activeWindow()` and `focusWidget()` before pressing one.
- `QTest::mouseDClick` leaves the button pressed. Follow it with `mouseRelease`.
- An object in a test that the app would never make like that (a view without a session) crashes the test, not the app. Look which it is.
- A crash that comes once in twenty runs: `gdb` on `viewer_app_tests` turns on Windows' heap checks by itself, and stops at the first wrong write.

## Before you say "done"

- [ ] It does what was asked, and nothing besides. **Every file that it writes is named in the question it asks**, belongs to the game, and is one that this action is about (`CLAUDE.md`, "26Viewer stands on its own"). Extra ideas were proposed, not built.
- [ ] What puts something in has an opposite that takes it out again: afterwards the files are as they were before, byte for byte where that is possible.
- [ ] What wasn't tried in the running game is called untried.
- [ ] Tried with **every** file of the kind in the game, and counted: read, failed (with a reason), left out (said so). `26viewer-cli export <game> <folder> <filter>`
- [ ] The result opened with **another** program (Blender, a browser, Windows).
- [ ] Every button pressed: with nothing selected, one thing, several, a folder, something in an archive in an archive, a locked file.
- [ ] Done twice in a row; into a folder that has these files already; cancelled halfway; the window closed meanwhile.
- [ ] `test::places()` is the same before, during and after. Both themes looked at.
- [ ] Every error text read: does it say what the user can do?
- [ ] The measurement has no line above 100 ms (`optimize-loading`), and there is a popup for what takes longer (`loading-popups`).
- [ ] Added to `test_buttons.cpp` (every button does something and has a name) if there is a new window.
