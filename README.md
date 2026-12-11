# ViceMetric

A [ViceHook](https://github.com/0x000NULL/vicehook) plugin for GTA VI that makes **digital vehicle dashboards show km/h instead of mph**.

It works on every vehicle that uses the game's digital dashboard system (bikes and cars). Only the displayed number changes: physics, the HUD, the GPS and the minimap are left alone. Dials driven by the same system (for example a speed arc next to the digital readout) follow the converted value.

> **Known limitations:** the number switches to km/h, but the small **"MPH" label** above it stays. It is drawn inside the dashboard's own UI file, packed in the game's archives, which can't be modded yet.
> Same for the graduations of analog-style speed dials: the needle now follows km/h, but on a dial graduated up to ~180 it goes past the end (and wraps around) above 180 km/h. Use `MaxSpeed` (see Settings) to pin the needle at the end of the dial instead.

## Requirements

- GTA VI, **Xbox Series build 1.0.2.1** (`getGameVersion()` = `1794606036`), running through a launcher supported by ViceHook (LarpCity, VIctory, foxhound, Ocean Drive, darner).
- **ViceHook 0.3.2** installed (`ViceHook.dll` in the `mods` folder).

On any other game build ViceMetric stays off and says so in its log. Story mode only, no network access.

## Install

1. Download `ViceMetric.asi` and `ViceMetric.ini` from the [latest release](../../releases/latest).
2. Copy both files into ViceHook's `mods` folder:

   | Launcher | `mods` folder |
   | --- | --- |
   | LarpCity | `<larp folder>\mods` |
   | VIctory / foxhound / Ocean Drive | `%LOCALAPPDATA%\victory\mods` |
   | darner | `%LOCALAPPDATA%\darner\mods` |

3. Start the game. If it's already running, press **Insert** to make ViceHook reload its plugins.

## Uninstall

Delete `ViceMetric.asi`, `ViceMetric.ini` and `ViceMetric.log` from the `mods` folder, then press Insert or restart the game. To switch it off without removing it, set `Enabled=0` in `ViceMetric.ini`.

## Settings (`ViceMetric.ini`)

| Key | Default | What it does |
| --- | --- | --- |
| `Enabled` | `1` | `0` = no hook at all, the game is untouched |
| `Factor` | `1.609344` | multiplier applied to the speed (the game sends mph) |
| `Label` | `KM/H` | wanted label, **not applied yet** (see the limitation above) |
| `SpeedIndex` | `0` | position of the speed in the values sent to the screen (leave it) |
| `ExcludeModels` | empty | vehicle models to leave in mph: comma-separated `0x...` keys, copied from the log's `vehicle: model 0x...` lines |
| `MaxSpeed` | empty | per-model display cap for needle dials that end too early: `0xMODEL:180`, comma-separated. Above it, the needle (and this screen's number) stays at that value |
| `Probe` | `0` | `1` = also log every value sent to the screens (diagnostics) |
| `ProbeIntervalMs` | `250` | at most one probe line per screen every N ms |

## Log

`mods\ViceMetric.log` is recreated each time the plugin loads. It shows the version, whether the hook was installed (and why not), the current vehicle model, each new dashboard screen and a summary every minute. Include it (and `ViceHook.log`) when reporting an issue.

## How it works

No game script draws the dashboards: they are driven by the game's C++ code. A UI class (`game+0x233D420` in build 1.0.2.1) keeps an array of floats per screen and, when one of them changes, calls the screen's Flash method `UpdateInstruments` with the whole array.

On a bike the array holds 13 values: `[0]` displayed speed in mph, `[1]` RPM, `[2]` fuel, `[3]` temperature, `[7]` gear, the rest are constants and warning lights.

ViceMetric puts an inline hook on that method. When the array is about to be sent, it multiplies value `[0]` by `Factor`, lets the game send it, then restores the original value so the game's own change detection keeps working. Before patching, it checks the game build and the exact bytes of the target function; if anything differs it stays off. The hook is removed when ViceHook unloads the plugin (Insert).

ViceHook's exports are resolved at runtime with `GetProcAddress`, so there's no import library to ship. Natives are called by the ids from ViceHook's built-in NativeDB.

## Building

CMake project, x64, C++17, no dependencies:

```
cmake -S . -B build -A x64
cmake --build build --config Release
```

`ViceMetric.asi` and `ViceMetric.ini` end up in `build\Release\`. MinGW-w64 works too (`-DCMAKE_TOOLCHAIN_FILE=` pointing to a MinGW toolchain file).

## Credits

- [ViceHook](https://github.com/0x000NULL/vicehook) (MIT) for the script hook this plugin runs on.

This repository contains no game files and no ViceHook files.

## License

[MIT](LICENSE)
