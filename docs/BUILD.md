# Build notes — HL2U Wii U port

## Toolchain

This project builds with the real open-source Wii U homebrew toolchain from
[devkitPro](https://devkitpro.org/): **devkitPPC** (a `powerpc-eabi` GCC
cross-compiler) + **wut** (Wii U Libraries, the reverse-engineered
open-source SDK used by the Aroma/Tiramisu homebrew scene).

This is *not* Nintendo's proprietary Cafe SDK — that's NDA-restricted and
this project does not use or require it.

Installed packages (via devkitPro's `pacman`):
- `wut`, `wut-tools` — Wii U homebrew library + RPX/WUHB packaging tools
- `wiiu-cmake` — the real `WiiU.cmake` CMake toolchain file
- `cmake` (the **msys** build, not mingw/ucrt) — required because devkitPro's
  CMake support only works when run from inside the MSYS2 environment
- `wiiu-sdl2`, `wiiu-sdl2_mixer`, `wiiu-sdl2_image`, `wiiu-sdl2_ttf` — SDL2
  stack cross-built for Wii U, useful as a video/audio/input backend

## Important: build from the devkitPro MSYS2 shell

Wii U CMake builds **must** be run from the devkitPro MSYS2 shell
(`C:\devkitPro\msys2\msys2.exe`, or the "devkitPro MSYS2" shortcut) — not
plain PowerShell/cmd. devkitPro's CMake integration relies on the MSYS POSIX
path-translation layer; invoking the same `cmake.exe` directly from
PowerShell breaks path resolution and can't find `make`. This was verified:
plain-PowerShell invocation fails, the MSYS2 shell invocation works.

## Building

From the devkitPro MSYS2 shell, at the repo root:

```bash
mkdir -p build && cd build
cmake .. -DCMAKE_TOOLCHAIN_FILE=$DEVKITPRO/cmake/WiiU.cmake -DWIIU_BUILD=ON
cmake --build .
```

Or use the wrapper scripts (same thing, run from the MSYS2 shell):

```bash
./tools/build_wiiu.sh
```

This produces, under `build/engine_port/`:
- `hl2u.elf` — the linked ELF
- `hl2u.rpx` — the Wii U executable format (via `wut_create_rpx`)
- `hl2u.wuhb` — a homebrew bundle runnable via the Homebrew Launcher (via `wut_create_wuhb`)

## Running

- **Cemu** (Wii U emulator): load `hl2u.rpx` directly, or the `.wuhb`.
- **Real hardware** (Aroma/Tiramisu homebrew environment): copy the `.wuhb`
  to `sd:/wiiu/apps/` and launch from the Homebrew Launcher.
