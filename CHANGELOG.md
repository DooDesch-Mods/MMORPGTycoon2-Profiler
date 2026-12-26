# Changelog

## 0.2.1

The Profiler has its own icon in the new Mods window. Needs MT2 Mod Framework 0.7.0 or later.

### Changed

- The Mods window of MT2 Mod Framework 0.10.0 and newer shows a game icon for the Profiler.

## 0.2.0

See what every mod costs per frame, and which mod is behind a stutter. Needs MT2 Mod Framework 0.7.0 or later.

### Added

- A live list of all mods with their cost per frame and their worst frame. Mods do not have to add anything for it.
- Click a mod to see which callback, with file and line, and which API calls take the time.
- The real frame rate, including the slowest 1 percent of frames.
- The longest stutters, with the mod that caused them if a mod did.
- Recordings of up to 10 minutes that keep running while the window is closed.
- A readable Markdown report next to the JSON file, and the result per mod in the Framework log.

### Changed

- Reports have a new format and are stored in `reports` instead of `captures`. `compare_reports.py` replaces `profiler_report.py`.

### Removed

- The fallback measurement for Framework versions without the profiling service.

## 0.1.0

### Added

- Record and export performance captures from the in-game Mods window.
- Inspect instrumented native sections and their self time per update.
- Create Markdown and CSV reports, with optional comparisons between captures.
- Keep recording bounds, dropped records and incomplete frames visible.
