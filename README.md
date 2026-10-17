# MT2 Profiler

> 🛟 **Need help or found a bug?** Get support at [support.doodesch.de/profiler](https://support.doodesch.de/profiler).

![MT2 Profiler - See where the time goes](assets/brand/banner.png)

See where your game spends time. Record a short capture, inspect the most expensive measured sections, and export the results to compare changes.

MT2 Profiler is a separate mod for [MT2 Mod Framework](https://github.com/DooDesch-Mods/MMORPGTycoon2-ModFramework). It opens from the central Mods window and records locally.

[Download on Nexus Mods](https://www.nexusmods.com/mmorpgtycoon2/mods/27) - [GitHub releases](https://github.com/DooDesch-Mods/MMORPGTycoon2-Profiler/releases)

## What you can do

- Start and stop captures in the game.
- Inspect measured native sections and their self time per update.
- Export JSON, then create readable reports and CSV files with the included report tool.
- Compare captures to help investigate a mod or a performance change.

## Install

Requires Windows x64, the supported Steam build of MMORPG Tycoon 2, and MT2 Mod Framework 0.1.5 or later.

1. Install the [Framework runtime](https://www.nexusmods.com/mmorpgtycoon2/mods/25).
2. Install the Profiler ZIP with the [MMORPG Tycoon 2 Vortex Extension](https://www.nexusmods.com/site/mods/2465), or place its `doodesch.profiler` folder in your Framework profile's `mods` directory.
3. Restart the game.
4. Open **Mods...**, select **MT2 Profiler**, and choose **Open**.

For manual installation, use the profile you actually play. Keep the `mod.json` and `MT2Profiler.dll` files together inside `mods/doodesch.profiler`.

## Make a capture

Choose **Start capture**, play the scene you want to inspect, then choose **Stop capture**. Once the capture is complete, choose **Export capture**. The window confirms the file only after it has been written and read back.

Captures are stored in your Framework profile under `data/doodesch.profiler/captures`. They stop automatically after 60 seconds or 4096 updates. Start and stop take effect at the next game update.

Use the same world, game speed and workload when comparing captures. A paused-world capture is useful for inspecting update overhead; it does not represent a running simulation.

## Read the results

With Python installed, run the optional report tool against an exported capture:

```powershell
python tools/profiler_report.py --input capture.json --output report
```

Add `--compare previous-capture.json` to compare an earlier recording. Use a new output directory for each report. The tool preserves the input capture and creates a Markdown summary, CSV tables and a checksum receipt.

Native recordings measure wall time in instrumented sections. Sections appear when the Framework or a mod provides them. This is not native stack sampling or a rendered FPS counter. Thread CPU is unavailable in the native event feed. The fallback mode measures intervals between update callbacks and reports thread CPU separately when available.

The export retains a limited prefix of raw events. Aggregates continue after that prefix fills; drop counts and incomplete frames remain visible. See [measurement details](docs/measurements.md) before drawing conclusions from a report.

![Completed native capture with a confirmed export](assets/screenshots/host-export.png)

This real English capture shows eight instrumented Multiplayer development sections in a paused test world. The Multiplayer mod is not included in this release. The [acceptance record](docs/acceptance.json) states the tested scope and exact binary hashes.

Before the first capture, the Ready view can show the fallback scope description. Starting a native capture refreshes it with the recorded sections.

## Remove or update

Exit the game before updating or removing this native plugin. Remove it through Vortex, or remove only `mods/doodesch.profiler`. Your existing captures remain in the profile's data directory.

## Build

Use Visual Studio 2022 C++, CMake and the matching [Framework source](https://github.com/DooDesch-Mods/MMORPGTycoon2-ModFramework). Point `MT2FW_SOURCE` at that checkout and `MT2FW_NATIVE_SERVICE_DIR` at its `adapters/mt2/sdk` directory:

```powershell
cmake -S . -B build -DMT2FW_SOURCE=../MMORPGTycoon2-ModFramework -DMT2FW_NATIVE_SERVICE_DIR=../MMORPGTycoon2-ModFramework/adapters/mt2/sdk
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

The native MT2 services are experimental and versioned separately from the stable plugin ABI.

## License

See the [MT2 Profiler License](LICENSE.md) for source access, personal changes and publication terms. Dependencies retain their own [licenses and notices](THIRD_PARTY_NOTICES.md).
