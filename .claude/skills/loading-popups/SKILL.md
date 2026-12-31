---
name: loading-popups
description: How a feature of 26Viewer says that it is loading and keeps its windows usable — which popup to show (cover, popup, note, modal), how to run the work in the background so that nothing freezes and closing never waits, and how windows come to the front without staying there. Use for every new feature that reads, converts, plays, searches, exports or opens a window, and whenever something looks as if it hangs.
---

# Nothing may look as if it hangs

Two rules, for every feature:

1. **Whatever can take longer than a tenth of a second runs in the background.** The window's thread only hands results to widgets.
2. **After a quarter of a second somebody says what is going on**, in words: "Loading audi_r8.model…", until what was asked for *can be seen or heard*.

A popup alone is not enough: if the work runs in the window's thread, the popup doesn't even get painted.

## Which popup

| What goes on | Use | It looks like |
|---|---|---|
| A window, or a part of it, has nothing to show yet | `BusyOverlay(part)` (`Kind::Cover`) | A card in the middle; what is under it is dimmed and takes no clicks |
| A part is being filled, the rest can be used on (a list, a sound that is decoded) | `BusyOverlay(part, Kind::Popup)` | The card; clicks go through |
| A job beside everything else (export, save, backup) | `BusyOverlay::of(window).start(text)`, `.stop()` (`Kind::Note`) | A line at the bottom of the window it was started from; progress is in the status bar |
| Nothing can go on without the answer (a file just chosen is read before the next question) | `runBusy<T>(parent, text, job)` | A dialog after 0.3 s. *All* windows are locked from the first moment, also before it is there |

`start(text)` waits 250 ms by itself, so that what is quick doesn't flash; call it at once. `start()` again only changes the text.

## Recipe: a part that fills itself

```cpp
m_busy = new BusyOverlay(m_list, BusyOverlay::Kind::Popup);      // once, in the constructor

void Things::load(const VfsNode* node)
{
    const int round = ++m_round;                                  // what an older job brings doesn't count
    m_busy->start(tr("Loading %1…").arg(toQString(node->name())));
    inBackground(this, [session = m_session, keep = m_session->keep(node), node] { return readThings(*session, *node); },
                 [this, round](Result<Things> things) {
                     if (round != m_round)
                         return;                                  // the newer one stops the popup
                     m_busy->stop();                              // before anything else, on every way out
                     things ? show(*things) : say(toQString(things.error().message));
                 });
}
```

And one that the user has to wait for, with a button to cancel it:

```cpp
const auto progress = std::make_shared<Progress>();
auto plan = runBusy<Result<Plan>>(this, tr("Converting %1…").arg(name), [=] { return makePlan(*session, files, *progress); }, progress);
```

## What the job may and may not

- It holds `shared_ptr<Session>` and `session->keep(node)` (or a copy of `session->reading`): then closing a window, an archive or the whole game
  doesn't pull the file away from under it, and **nobody waits for the job**. No `waitForFinished()` in a destructor or a `closeEvent`.
- Settings, palette, fonts and the like are asked for *before*, in the window's thread, and go along as plain values (`Wishes` in `PreviewPane.cpp`).
- It touches no widget. A `QTextDocument` can be prepared in Qt's thread pool and moved over (`TextView::prepare`); `QTreeWidgetItem`s can be made without
  a tree and added together.
- A job that must not run twice at a time has a `JobWatcher` (`Background.hpp`) and not a plain `QFutureWatcher`: only that one says that it is running
  until its result has been picked up.
- What is large and goes away later is shared with `shareLarge()`: freeing 700 MB takes a tenth of a second, too.
- On a graphics card or in another library with one lock for everybody: small steps, and `Application::letWindowsGoFirst()` between them
  (skill `optimize-loading`).

## The popup

- Its parent is a plain widget. **Never a `QSplitter`**: it takes every child for a pane and squeezes the others. Put a widget around it.
- It ends when the *result* is there, not when the file is read. A model is only to be seen once the graphics card has it
  (`ModelView::isPreparing`, `PreviewPane::followModel`), a video with its first picture.
- Errors, "nothing found" and cancelling end it, too.
- The text has a verb and the name of the thing. Never only "Please wait".
- What doesn't work meanwhile is greyed out, not hidden (nothing may move, see `docs/ARCHITECTURE.md`, "Windows that keep still").

## Windows

- A window that can stay open while one works elsewhere (preview, editor, tools) has **no parent**. Windows keeps a window in front of its parent
  for good, and the user can't get it out of the way.
- `bringUp(window)` (`Windows.hpp`) brings one to the front, also when it is minimized. Only when the user asked for *that* window: a click in a list,
  a menu entry, opening the same file again. Never because a job is done.
- Make it a member of `MainWindow` (tools) or keep it in a list of `QPointer`s (previews, editors), show it with `showTools()` or `placeOver()`, and add it to
  `otherWindows()`: the menu *Window* lists it, *Close All* and closing the main window close it. One that is forgotten there keeps the program
  running with nothing to be seen of it.
- A question or a progress dialog, on the other hand, has the window as its parent that asked for it.

## Before it is done

1. Try it with the largest file there is, the first time after starting the app, and close the window in the middle of it.
2. Run the measurement (skill `optimize-loading`): no line above 100 ms, unless you can say why.
3. Add a test beside those in `tests/app/test_loading.cpp`. `NobodyWorks` there occupies all background threads: the popup must be up, and closing must still
   work at once. Windows go into `AllOpen` in `test_windows.cpp`.
