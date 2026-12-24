# What is measured

## A frame

A frame runs from one displayed image to the next. Its length includes the game, all mods, the graphics driver and the wait for the display. The frame rate comes from these lengths. With VSync or a frame limit, a mod can use time without lowering the frame rate, because the game would have waited anyway.

## Mod costs

The Framework marks the start and end of each call into a mod:

| In the list | Meaning |
|---|---|
| `update, main.lua:12` | An event callback. Lua mods show the file and line of the function. |
| `API call objects.list` | The part of a callback spent in the Framework and the game for this call. |
| `patch game.update my_patch` | A patch callback of the mod. |
| `native frame begin`, `native frame end` | The frame callbacks of a native mod. |
| any other name | A section that a native mod registered itself. |

All values are wall time. Each row leaves out the time of the rows it called, so you can add up the rows of a mod. If code of mod A triggers code of mod B, that time counts for mod B.

Work on other threads does not make the frame longer directly. The window leaves it out. The report lists it as "other thread".

## What is missing

- Hooks that a native mod installs with `hook_install`. The mod can mark them with `section_register`, `scope_begin` and `scope_end` from `native_services.h`.
- Work the game does later because of a mod, for example drawing 500 placed objects. It raises the frame time, but not the mod's row. Compare a recording with the mod against one without it.
- Drawing the windows that a mod describes with `mt2.ui.native`.
- CPU time and GPU time.

"Game update without mods" is the simulation step of the game. It includes hooks that are not marked.

## Stutters

A frame counts as a stutter when it takes more than 25 ms and more than twice the usual frame time. The Profiler names a mod only if that mod's own time explains at least half of the extra time. Otherwise it says that the stutter was not caused by measured mod code. The report keeps the 10 longest stutters.

## Cost of the Profiler

The Framework records only while the Profiler window is open or a recording runs. Otherwise each call into a mod costs one extra check. While it records, each measured call adds a small amount of time, so a mod with thousands of API calls per frame looks slightly more expensive than it is. The Profiler lists its own cost as `doodesch.profiler` and leaves it out of the sum of all mods.

If more events arrive than the Framework can store for one frame, that frame counts for the frame rate but not for mod costs. The report states the number of these frames.

## Report files

The JSON file has `schema` 2. It contains the frame times (average, p95, p99, worst), every mod with all its rows, and the stutters. Version 0.1.0 used a different format that `compare_reports.py` rejects.
