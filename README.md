# Abyssal Lapidary performance add-on

I have an old Surface Pro 2 from 2013. It can play Dota 2 (or could, at one point), so surely it should be able to run a game about breaking rocks.

So I (Claude) optimized the hell out of its settings and added a DX11 library that improves and sometimes outright replaces some of the game's algorithms.

On my system the frame rate went from 6-10 fps to 37-50 fps, depending on the scene. Test system: i5-4300U, Intel HD Graphics 4400, Windows 10. Game settings: 1280x720 fullscreen on a 1920x1080 display, 60% 3D resolution (the 3D scene is rendered at 768x432), quality at Low.

Some of these changes help on any hardware, some probably only on old integrated Intel graphics. No other hardware has been tested.

## How it works

- `d3d11.dll` is a proxy: it sits next to the game's executable, forwards to the system `d3d11.dll` and hooks the device and its context. No game file is modified.
- **DirectX 11 only.** In DirectX 12 mode it does nothing.
- Engine settings (console variables) are changed in memory while the game runs.
- Replaced shaders are found by hash. After a game update, options whose shaders or code are no longer recognized do nothing.
- Shaders that need parts of the game's own code are built from `recipes/` and the installed game on first use, and cached in `perf_addon\made`. This takes about 20 s for cut gems, about 1 s for the rest.

## Configuration

Settings are in `perf_addon\perf_addon.ini`. The default file turns every option on, including those that change the picture (no anti-aliasing, smoke or bloom, simpler models). Changes are applied while the game runs.

Use the [settings page](https://redrabbyte.github.io/abyssal_lapidary_performance_addon/) (or open [`settings.html`](settings.html) locally) to choose options, see their estimated savings and generate:

- `perf_addon.ini` for the add-on
- `Engine.ini` for the unmodified game (engine settings only)

`shader_short_materials` has no effect in public builds: its shaders are derived from the game's and are not distributed.

## Install prebuilt

There is no release yet. Prebuilt files are artifacts of the [build workflow](https://github.com/redrabbyte/abyssal_lapidary_performance_addon/actions/workflows/build.yml).

1. Open the latest successful run on `main` and download the artifact `abyssal_lapidary_performance_addon` (requires a GitHub login; artifacts expire).
2. Close the game.
3. Extract `d3d11.dll` and `perf_addon\` into the folder of `GCMC-Win64-Shipping.exe`, by default:
   ```
   C:\Program Files (x86)\Steam\steamapps\common\Abyssal Lapidary\GCMC\Binaries\Win64
   ```
4. Set the game to DirectX 11 in its graphics options and restart it.

**Update:** replace the same files, but keep your `perf_addon.ini`.

**Uninstall:** delete `d3d11.dll` and `perf_addon\`.

The DLL is unsigned. Windows Defender has flagged a local build as `Trojan:Win32/Wacatac.C!ml`, a machine learning detection. If you don't want to trust the binary, build it from source.

## Build from source

Requirements:

- 64-bit Windows (the shader compiler `d3dcompiler_47.dll` is part of it)
- GCC for x86_64 Windows and a POSIX shell; [w64devkit](https://github.com/skeeto/w64devkit) contains both. Tested with GCC 16.2.

In a shell with `gcc` on the `PATH`:

```sh
git clone https://github.com/redrabbyte/abyssal_lapidary_performance_addon.git
cd abyssal_lapidary_performance_addon
sh build.sh
```

This writes `d3d11.dll` and `perf_addon/` (shaders, recipes, settings) to `out/`. Install them as above.

| Command | Result |
|---|---|
| `sh build.sh <folder>` | builds into `<folder>`, for example the game's; an existing `perf_addon.ini` is kept |
| `sh build.sh <folder> dll` | builds only `d3d11.dll` |

`src/exports/` is generated from the system `d3d11.dll` and checked in. To regenerate it: `python gen_exports.py C:/Windows/System32/d3d11.dll src/exports`.

## License

[MIT](LICENSE)
