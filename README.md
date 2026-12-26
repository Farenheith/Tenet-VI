# Tenet-VI: rewind time in GTA VI

**English** | [Français](./README.fr.md)

Hold a button and the whole world runs backwards, live, for up to **15 seconds**: you, the people, the traffic, explosions, sound, police. It is not a video: you can look around while it happens, and play on from wherever you let go. The mod is one file, `Rewind.asi`.

Current version: **v0.8.7** (still in testing). Every version is in the [changelog](./CHANGELOG.md).

> Offline story mode only.

## What you need

- Grand Theft Auto VI, Xbox Series build `1.0.2.1`, running in VODKA (tested with 0.9.2)
- [ViceHook](https://github.com/0x000NULL/vicehook/releases) `0.31.0` or newer

## Install

1. Back up your saves.
2. Start the game once with VODKA, then close it.
3. Unzip ViceHook and run its `install.bat`.
4. Download `Rewind-v0.8.7.zip` from the [Releases page](https://github.com/Wilnox23/Tenet-VI/releases) and unzip it.
5. Copy only `Rewind.asi` into VODKA's `mods` folder, next to `ViceHook.dll`.
6. Start the game.

To uninstall, delete `Rewind.asi` from `mods`.

## Controls

| Action | Xbox controller | Keyboard |
|---|---|---|
| Rewind (hold) | **LB + RB**, pressed together | **Page Down** |

Let go to play on from there.

## What goes back

| | State |
|---|---|
| You, people and vehicles: places, speeds, animations, clothes, wheels | Works |
| Deaths, falls, wounds, damaged vehicles | Works |
| Traffic the game had already removed: made again, with its drivers | Works, some cars get lost |
| Explosions, fire, smoke, burns, marks on the ground | Works |
| Grenades, sticky bombs, rockets, bullets and ammo | Works |
| Broken or moved objects (signs, posts, fences) | Works |
| Police: stars and what they know about you | Works |
| Sound, played backwards | Works |
| Trains, motorcycles and bicycles, parachutes | Written, not checked enough |
| Criminal profile and relationship | Does not work yet |
| Rewinding after you die | Not done |

## Known problems

- **Other mods that change animations** (Kerosene, for one) use the same place in the game. The rewind then runs without animations: people slide. Remove the other mod to get them back. `ViceHook.log` says `Bones OFF` when this happens.
- The frame rate drops during a rewind, mostly after driving fast.
- The game has crashed a few times during testing, without a proven cause.

If it crashes, open an issue with `mods/ViceHook.log` and `mods/ViceHook-crash.txt`, copied **before** you start the game again. Remove your Windows user name from them first: the paths can contain it.

## Visual effect

`Rewind-effet.txt` is created next to `Rewind.asi` the first time, and read again at every rewind (French key names are also accepted):

| Key | What it sets | Values |
|---|---|---|
| `effect` | the effect | `sandevistan`, `basic`, `none` |
| `style` | the colours | `edgerunners`, `red`, `rgb` (rainbow) |
| `background_strength` | how strongly the background is tinted | `0` to `100` |
| `copies` | trailing copies | `0` to `16` |
| `spacing` | distance between two copies, in metres | e.g. `0.45` |
| `duration` | seconds before a copy fades | e.g. `1.6` |
| `background`, `copy_start`, `copy_middle`, `copy_end` | your own colours: background, first, middle and last copy | `RRGGBB` |

## Build it yourself

Visual Studio 2022 (MSVC x64) and CMake 3.21 or newer:

```bash
cmake -B build -A x64
cmake --build build --config Release -- -m
ctest --test-dir build -C Release --output-on-failure
```

Or `./b.sh` in Git Bash, which does all three. The result is `build/Release/Rewind.asi`. On GitHub, **Actions > Build > Run workflow** builds a zip ready to install.

```text
licenses/               licence of Kerosene, for the zip
SDK/                    ViceHook headers, library and offline simulator
src/plugin.cpp          main loop: record, rewind, let go
src/timeline.h          the last 15 seconds, and what lies between two moments
src/world.*             the game's people, vehicles, objects, projectiles and marks
src/poses.*             skeletons, wheels and cloth
src/particles.*         smoke and fire
src/explosions.*        explosions undone or resumed
src/audio.*             sound backwards
src/tasks.*             what people were doing
src/police.*, stats.*, clothes.*   wanted records, statistics, outfit
src/effect.*            the visual effect
src/*test.cpp           offline tests
lab/lab.cpp             RewindLab.asi, scenes for testing in the game (not needed to play)
```

## Licence and credits

- Tenet-VI is under the **GNU GPL-3.0** ([LICENSE](./LICENSE)).
- **ViceHook SDK** (`SDK/`): MIT, © 2026 Ethan Aldrich ([licence](./SDK/LICENSE-vicehook)).
- **GTA VI NativeDB** (`SDK/inc/natives.h`), from ScriptHook VI: CC BY 4.0 ([licence](./SDK/LICENSE-nativedb)).
- **Kerosene** (MIT): layout of the police records (`src/police.cpp`, research by Gamen0ut) and how clothes are put on (`src/clothes.cpp`, research by nvianin and arcalone) ([licence](./licenses/Kerosene-MIT.txt)).

Not affiliated with Rockstar Games or Take-Two Interactive.
