# MT2 Profiler

Native mod for MT2 Mod Framework. Documentation, UI and development text use English. Keep the Profiler's publication-reserved license separate from the Framework's MIT terms.

- `include/meter.h`: turns the Framework event feed into frames, costs per mod, stutters and the report. No Windows or UI code, covered by `tests/meter_tests.cpp`.
- `src/plugin.cpp`: capture control, the window and saving.
- `tools/render_bars.py` draws `assets/bars`. The colors follow `rating()` in `meter.h`.
- `tools/package_mod.py` packages an allowlist. It must not include reports, game files or test profiles.

Build against the Framework source and its `adapters/mt2/sdk/native_services.h`. Run CTest and `python -m unittest discover -s tests -p "test_*.py"`.

Rules:

- The feed reports wall time of measured calls. Do not present it as CPU time, GPU time or a stack sample.
- A stutter names a mod only when that mod's time explains at least half of the extra time.
- Frames with lost events stay visible as incomplete and never count toward mod averages.
- The window layout is fixed after the first call of `ui.native`. Change text, visibility and image paths, not positions.
- Native plugins need a game restart after replacement. Never test with a player's own profile or saves.
- Publication requires user authorization.
