# HL2U — HL2 Nilusr Port for WiiU

This repository is a workspace scaffold to port Half-Life 2 to the WiiU using the Nilusr source engine.

Structure:
- `engine_port/` — engine adaptation layer, platform bindings, build.
- `third_party/nilusr/` — canonical Nilusr upstream as a Git submodule.
- `engine_port/nilusr/` — vendored mirror used by the engine_port CMake target.
- `third_party/sysroot/` — unused with the current toolchain (see below); only
  relevant if this project later targets Nintendo's proprietary, NDA-restricted
  Cafe SDK, which is not something set up here.
- `assets/` — game assets (not included here).

## Port status

Building and linking into `hl2u.rpx` today:

| Layer | State |
| --- | --- |
| `mathlib` | Vector/VMatrix/angles etc. SSE intrinsics routed through `common/sse2c.h`, a scalar stand-in for PowerPC. `polyhedron.cpp` still excluded. |
| `tier0` | Platform layer, spew/assert, `g_pMemAlloc`, command line, threading. |
| `tier1` | UtlVector/UtlBuffer, KeyValues, strings, convars, interface registry. |
| `vstdlib` | KeyValuesSystem, cvar registry, RNG. |
| Rendering | GX2 via `WHBGfx` — per-frame clear on TV + GamePad. No shaders yet. |

Not started: `filesystem`, `materialsystem`/`shaderapi` (needs a full GX2
backend — the single largest remaining piece), `vgui2`, `gameui`, engine.

Porting notes:
- devkitPPC's GCC 16 defaults to C++20; upstream Nilusr is C++11 era, so the
  vendored targets build with `-std=c++11 -fpermissive` to match its wscript.
- `libpthread.a` is an empty stub, but the real pthread implementation ships
  in `libsysbase.a`, so tier0's POSIX threading works as-is. Scheduling-
  parameter calls (`pthread_getschedparam`) are the exception.
- Wii U is a single static RPX, so `dlopen` module loading does not apply;
  `platform/wiiu/compat/dlfcn.h` stands in and interfaces resolve through
  Source's static `InterfaceReg` list.

Next steps:
1. Bring up `filesystem` so the engine can mount VPKs off the SD card.
2. Build a GX2 backend for `materialsystem`/`shaderapi`. Latte has no runtime
   shader compiler, so shaders must be precompiled to GFD/GSH offline.
3. `vgui2` + `gameui` on top of that, which is what actually draws the menu.
4. Add HL2 game logic and assets following legal constraints.

## Nilusr Integration Layout

`third_party/nilusr` tracks upstream history as a submodule:

```bash
git submodule update --init --recursive
```

`engine_port/nilusr` is a vendored mirror (no nested `.git`) for direct integration work.
To resync it from the submodule:

```powershell
./tools/sync_nilusr_vendor.ps1
```

`engine_port/CMakeLists.txt` now auto-detects `engine_port/nilusr`, adds
`engine_port/nilusr/public` to include paths, and defines `HL2U_HAS_NILUSR_VENDOR=1`.

## Toolchain

Builds against the open-source devkitPro toolchain — devkitPPC + [wut](https://github.com/devkitPro/wut)
(the Aroma/Tiramisu homebrew scene's Wii U library), not Nintendo's proprietary SDK.
See [docs/BUILD.md](docs/BUILD.md) for the verified setup and build steps.

Quick start (from the **devkitPro MSYS2 shell**, or via `tools/build_wiiu.ps1` from
plain PowerShell):

```bash
mkdir -p build && cd build
cmake .. -DCMAKE_TOOLCHAIN_FILE=$DEVKITPRO/cmake/WiiU.cmake -DWIIU_BUILD=ON
cmake --build .
```

Produces `hl2u.rpx` (runnable in [Cemu](https://cemu.info/)) and `hl2u.wuhb`
(runnable via the Homebrew Launcher on real hardware).
