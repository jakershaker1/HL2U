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

Next steps:
1. Incrementally replace `engine_port` stubs with real Nilusr-backed systems.
2. Implement WiiU platform bindings in `engine_port/platform/wiiu`.
3. Add HL2 game logic and assets following legal constraints.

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
