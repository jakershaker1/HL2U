# HL2U: Half-Life 2 for Wii U

HL2U runs **Half-Life 2** on the **Nintendo Wii U** (Aroma). It is Valve's own
Source engine running natively on the console: loader, server, client,
studiorender, vphysics, VGUI and game code, drawing through a GX2 backend
written for this port. It is based on the
[Nillerusr source-engine](https://github.com/nillerusr/source-engine) tree.

**You need your own copy of Half-Life 2 on Steam.** The game's maps, models,
textures and sounds are not included.

Current version: **1.2**. What works, the controls and the known limitations are
in the [release notes](RELEASE_NOTES.md).

## Install

You need a Wii U with [Aroma](https://aroma.foryour.cafe/) and a FAT32 SD card
with at least 4 GB free.

1. Extract the release archive (`HL2U-<version>-wiiu.zip`) to the root of the SD card.
2. In Steam, right-click Half-Life 2 -> *Properties -> Betas* and choose
   **`steam_legacy`**. The current default branch is not supported.
3. Copy the **`hl2`** and **`platform`** folders from Steam's `Half-Life 2`
   folder, unmodified, into `sd:/wiiu/hl2u/`:

   ```text
   sd:/wiiu/apps/hl2u.wuhb
   sd:/wiiu/hl2u/hl2/
   sd:/wiiu/hl2u/platform/
   ```

   Copying the whole `Half-Life 2` folder to `sd:/wiiu/hl2u/Half-Life 2/` works too.
4. Start **Half-Life 2 (HL2U)** from the Wii U Menu.

HL2U never changes the Steam files. Settings, saves and caches go in
`sd:/wiiu/hl2u/user/`. If files are missing, the TV and GamePad show what to copy.

The release also has a package that installs HL2U as its own title
(`HL2U-<version>-wup.zip`). It needs signature patches, so most players should
use the steps above; see the
[release notes](RELEASE_NOTES.md#installing-as-a-wii-u-title-optional).

To run in Cemu, see the [release notes](RELEASE_NOTES.md#running-in-cemu).

## Portal (experimental)

The release also has **portal:U**, Portal on the same engine, as an app of its own
(`portalU-<version>-wiiu.zip`). It is slower than Half-Life 2 and can freeze the
console. See the [release notes](RELEASE_NOTES.md#portalu-experimental).

## Features

- The main menu, New Game and chapter select, level transitions, and
  autosave, quicksave and manual saves.
- Wii U GamePad (with touch menus, a weapon panel and gyro aim), Pro Controller, Classic
  Controller, and USB keyboard and mouse.
- Controller and touch menus
  ([HL2-GamepadUI](engine_port/nilusr/game/gamepadui/) by Joshua Ashton and
  contributors, MIT), with the classic PC menus as a setting.
- 720p rendering with CPU/GPU pipelining, water reflection and refraction, a
  dynamic flashlight, normal maps and particles.
- AX audio with MP3 music and lip-synced speech.

**Performance.** On the console, 7 of the 15 maps in the benchmark tour run at
about 60 fps. Heavier outdoor maps are limited by the main CPU thread and run at
about 40-57 fps. Measurements are in
[HARDWARE_TEST.md](docs/HARDWARE_TEST.md) sections 10 and 11.

## Build

You need [devkitPro](https://devkitpro.org/) with `wut`, `wut-tools`,
`wiiu-cmake` and `ppc-freetype`, plus a host C++17 compiler
(`pacman -S --needed gcc` in devkitPro's MSYS2). The shader assembler is built
automatically the first time.

From Windows PowerShell:

```powershell
.\tools\build_wiiu.ps1 -Hardware -Package   # Wii U: .wuhb and a release zip in dist/
.\tools\build_wiiu.ps1                      # Cemu: build/engine_port/hl2u.rpx
```

From the devkitPro MSYS2 shell or Linux, with `$DEVKITPRO` set:

```bash
./tools/build_wiiu.sh --hw --package        # Wii U: .wuhb and a release zip in dist/
./tools/build_wiiu.sh                       # Cemu: build/engine_port/hl2u.rpx
./tools/build_wiiu.sh --both --package      # both, in one release zip
```

With Java and your Wii U's common key, Wii U builds also make a package that
installs to the Wii U Menu (`HL2U-<version>-wup.zip`):
[BUILD.md](docs/BUILD.md#installable-package-wup).

The Wii U and Cemu images are different builds; [BUILD.md](docs/BUILD.md)
explains why, with every configure option. GitHub Actions builds both on every
push to `main`, with Portal, and publishes all of them as a release for a `v*` tag.
The release is named by the first line of `RELEASE_NOTES.md`.

## Repository layout

| Path | What |
|---|---|
| `engine_port/` | The port: start-up, platform bindings (`platform/wiiu`), build |
| `engine_port/nilusr/` | The vendored engine with the port's patches, marked `// HL2U:` |
| `third_party/nilusr/` | The upstream engine, as a Git submodule (not needed to build) |
| `shaders/latte/` | Latte GPU shaders, assembled at build time |
| `assets/` | The app icon and splash screens (`meta/`), `gameinfo.txt` and the Wii U options page |
| `tools/` | Build scripts, shader generators, remote debug kit, benchmark tours, test map |
| `docs/` | Developer documentation |

## Documentation

| Doc | What |
|---|---|
| [BUILD.md](docs/BUILD.md) | Toolchain, configure options, compiler flags and why, shaders |
| [PORTAL.md](docs/PORTAL.md) | The Portal build option: state, SD card layout, what it needed |
| [PORTING_NOTES.md](docs/PORTING_NOTES.md) | How the port fits together, endianness and toolchain traps, SD card layouts, the vendored engine |
| [TESTING.md](docs/TESTING.md) | Cemu, the developer `hl2u_map.txt` file, test scripts, crash triage |
| [HARDWARE_TEST.md](docs/HARDWARE_TEST.md) | Console testing, the remote debug kit, performance work |
| [RENDERER.md](docs/RENDERER.md) | The GX2 backend, shaders, pipelining and threading |
| [ENGINE_BRINGUP.md](docs/ENGINE_BRINGUP.md) | How the engine was linked into one image and brought up |
| [AUDIO.md](docs/AUDIO.md), [PHYSICS.md](docs/PHYSICS.md) | The AX audio device; vphysics on a big-endian CPU |
| [WORLD.md](docs/WORLD.md) | The earlier standalone renderer, kept for comparisons |
| [CEMU_RECOMPILER_CR_BUG.md](docs/CEMU_RECOMPILER_CR_BUG.md) | The Cemu recompiler fault the Cemu build works around |
| [tools/bench](tools/bench/README.md), [tools/testmap](tools/testmap/README.md) | Benchmark tours and profiler; the feature test map |

## License and credits

The engine code is distributed free of charge under Valve's Source 1 SDK
License; see [LICENSE](LICENSE) and
[thirdpartylegalnotices.txt](thirdpartylegalnotices.txt). Half-Life 2, its logo
and the artwork used for the app icon and splash screens belong to Valve
Corporation. HL2U is a fan project, not affiliated with or endorsed by Valve or
Nintendo.
