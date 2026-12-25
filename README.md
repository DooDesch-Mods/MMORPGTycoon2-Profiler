# MT2 Profiler

> 🛟 **Need help or found a bug?** Get support at [support.doodesch.de/mmorpgtycoon2-profiler](https://support.doodesch.de/mmorpgtycoon2-profiler).

![MT2 Profiler - See where the time goes](assets/brand/banner.png)

See what every mod costs per frame while you play MMORPG Tycoon 2. The Profiler lists all your mods with their time per frame, shows your real frame rate and names the mod behind a stutter when a mod caused it.

If you write mods, you do not have to add anything to your code. The list goes down to the line of your Lua callback and to each API call.

[Download on Nexus Mods](https://www.nexusmods.com/mmorpgtycoon2/mods/27) - [GitHub releases](https://github.com/DooDesch-Mods/MMORPGTycoon2-Profiler/releases)

![The live view with the cost of each mod](assets/screenshots/live.png)

## Install

You need Windows x64, the Steam version of MMORPG Tycoon 2 and [MT2 Mod Framework](https://www.nexusmods.com/mmorpgtycoon2/mods/25) 0.7.0 or later. With an older version the window tells you to update.

1. Install the Profiler ZIP with the [Vortex extension](https://www.nexusmods.com/site/mods/2465), or copy its `doodesch.profiler` folder into the `mods` folder of your Framework profile.
2. Restart the game.
3. Open **Mods...**, select **MT2 Profiler** and choose **Open**.

## Check your mod

1. Load a world and open the Profiler. The sentence at the top says whether a mod slows the game down.
2. Click your mod in the list. You see what it spends its time on, for example `update, main.lua:12` or `API call objects.list`.
3. Choose **Start recording**, close the window and play the scene you want to test. Recording stops by itself after 10 minutes.
4. Open the window again, choose **Stop recording**, then **Save report**.

The report is a Markdown file and a JSON file in `data/doodesch.profiler/reports` of your Framework profile. The same numbers per mod are in `logs/framework.jsonl`.

## What the numbers mean

A game that runs at 60 FPS has 16.7 ms for each frame. All mods share that time with the game.

| Per frame | Rating |
|---|---|
| below 0.5 ms | fine |
| 0.5 to 2 ms | noticeable, worth a look if you run many mods |
| 2 ms or more | heavy |

**Worst frame** is the most time a mod took in a single frame. From about 8 ms you can see it as a stutter, even when the average is low.

Typical causes and fixes:

- Work in `update` runs every frame. Do it once per second, or only when an event reports a change.
- `objects.list` gets more expensive with every object. Call it once and keep the result.
- `mt2.log` writes to a file. Do not log in every frame.

## Compare two versions of your mod

Save a report before and after your change, in the same world and at the same game speed. With Python installed:

```powershell
python tools/compare_reports.py before.json after.json
```

## Limits

The Profiler measures the code that the Framework calls: events, UI, patches, API calls and native frame callbacks. Hooks that a native mod installs itself are missing until that mod marks them with a section. [What is measured](docs/measurements.md) has the details.

## Build

You need Visual Studio 2022 with C++, CMake and the [Framework source](https://github.com/DooDesch-Mods/MMORPGTycoon2-ModFramework).

```powershell
cmake -S . -B build -A x64 -DMT2FW_SOURCE=../MMORPGTycoon2-ModFramework -DMT2FW_NATIVE_SERVICE_DIR=../MMORPGTycoon2-ModFramework/adapters/mt2/sdk
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

## License

See the [MT2 Profiler License](LICENSE.md) for source access, personal changes and publication terms. Dependencies keep their own [licenses and notices](THIRD_PARTY_NOTICES.md).
