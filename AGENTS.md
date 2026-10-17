# MT2 Profiler

Repository documentation, UI and development-facing text use English. This is a native mod for MT2 Mod Framework 0.1.5. Keep the profiler's publication-reserved license separate from the Framework's MIT terms.

Build against the matching Framework source and `adapters/mt2/sdk/native_services.h`. Run CTest for recorder/raw feed behavior and `python -m unittest discover -s tests -p "test_*.py"` for report conversion. `tools/package_mod.py` packages an allowlisted native mod; it must not include captured user data, game files or test profiles.

Native feed captures measure wall time in instrumented sections. They do not provide native stack sampling, native thread CPU or rendered FPS. Raw retention has a bounded prefix. Preserve drop counts, incomplete frames, original errors and export readback. Do not relabel fallback update intervals as native measurements. Do not claim full Multiplayer compatibility from bounded profiler tests.

Native plugins require a game restart after replacement. Do not use unrelated processes or private saves for testing. Publication requires user authorization.
