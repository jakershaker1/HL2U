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
  stack cross-built for Wii U. **Not currently used by the port**: input goes
  through `platform/wiiu/inputsystem_wiiu.cpp` and rendering through GX2/WHBGfx
  directly.
- `ppc-freetype` — **required**. `vgui_surfacelib` rasterises fonts through it
  (`linuxfont.cpp`); CMake resolves it via `find_package(Freetype)` and links
  its static deps (`bz2`, `png16`, `z`, `brotlidec`, `brotlicommon`)
  explicitly, since there is no shared-library loader to pull them in.

### Host toolchain (for offline tools only)

`tools/latte-assembler/` builds a **host** executable, so it needs a host C++17
compiler. devkitPro's MSYS2 does not ship one by default:

```bash
pacman -S --needed gcc
```

This is only needed to build the shader assembler, not the port itself.

### Linux / Claude Code cloud sessions

`tools/cloud_setup.sh` sets up the same toolchain on a plain Ubuntu container
(no MSYS2): it unpacks `/opt/devkitpro` from devkitPro's official
`devkitpro/devkitppc` image (read from the `mirror.gcr.io` registry cache,
since the cloud network policy blocks devkitPro's own package servers), puts
`DEVKITPRO`/`DEVKITPPC`/`PATH` in `/etc/profile.d/devkitpro.sh`, and builds
`tools/bin/latte-assembler`. Paste the whole file into the cloud environment's
*Setup script* field. It is self-contained, so it does not depend on which branch
the session checks out. Then build with `./tools/build_wiiu.sh` as below. The MSYS2 notes in the
next section only apply on Windows.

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

Or use the one-command wrapper scripts (automatically builds `tools/bin/latte-assembler`
on a fresh clone, configures CMake, builds in parallel, and optionally packages
`dist/HL2U-<version>-wiiu.zip`; from plain PowerShell `tools/build_wiiu.ps1` shells
into `C:\devkitPro\msys2` for you):

```bash
./tools/build_wiiu.sh                  # Cemu build (build/)
./tools/build_wiiu.sh --hw             # Real Wii U hardware release (build_hw/)
./tools/build_wiiu.sh --hw --package   # Hardware release + dist/HL2U-<version>-wiiu.zip
./tools/build_wiiu.sh --both --package # Both builds + release zip
```

`-DHL2U_GAME=portal` builds Portal instead of Half-Life 2, from the same source;
give it a build directory of its own. See [PORTAL.md](PORTAL.md).

From Windows PowerShell:

```powershell
.\tools\build_wiiu.ps1 -Hardware -Package
```

This produces, under `build/engine_port/`:
- `hl2u.elf` — the linked ELF
- `hl2u.rpx` — the Wii U executable format (via `wut_create_rpx`)
- `hl2u.wuhb` — a homebrew bundle runnable via the Homebrew Launcher (via `wut_create_wuhb`)

Sizes: `hl2u.rpx` and `hl2u.wuhb` about 21 MB each, `hl2u.elf` about 650 MB
(with debug info; not deployed, but keep it: `tools/hw_symbolize.py` needs the
`.elf` of the build that ran). A build tree needs about 4 GB of disk. A
from-scratch build time is not measured.

The one image contains both paths: Valve's engine, which is what runs by
default, and the port's earlier standalone renderer, selected at run time by
the word `legacy` in `hl2u_map.txt`. There is no build option that chooses between them.

### Episode One and Episode Two (`HL2U_GAME`)

On PC an episode is its own `client.dll`/`server.dll` plus a `gameinfo.txt`.
Here the two game modules are linked into the image, so each game is its own
image: configure with `-DHL2U_GAME=ep2` and a build directory of its own. The
episodes are still in development, so `tools/build_wiiu.sh`, the GitHub builds
and the releases do not make them. GitHub does build and release Portal.

| `HL2U_GAME` | Game modules | Mounts, newest first |
|---|---|---|
| `hl2` (default) | `server_hl2.vpc`, `client_hl2.vpc` | `hl2/` |
| `ep1` | `server_episodic.vpc`, `client_episodic.vpc` (`HL2_EPISODIC`) | `episodic/`, `hl2/` |
| `ep2` | the same two as `ep1` | `ep2/`, `episodic/`, `hl2/` |
| `portal` | `server_portal.vpc`, `client_portal.vpc` ([PORTAL.md](PORTAL.md)) | `portal/`, `hl2/` |

The card needs Steam's `hl2`, `episodic`, `ep2` and `platform` folders beside
each other in `sd:/wiiu/hl2u/`, unmodified (Episode One does not need `ep2`).
The image writes only to `sd:/wiiu/hl2u/user/ep2/` (`user/episodic/` for
Episode One): saves, configuration and its own generated `gameinfo.txt`. It
passes the engine `-game ep2`, as Steam's shortcut does; the chapter list and
the AI node graph check compare that name.

### Configure options

| Option | Default | Meaning |
|---|---|---|
| `WIIU_BUILD` | OFF | Wii U build settings. Required (`-DWIIU_BUILD=ON`); the compiler flags below are conditional on it |
| `HL2U_USE_VENDORED_NILUSR` | ON | Use `engine_port/nilusr` |
| `HL2U_FULL_ENGINE` | OFF | **Only** adds the `hl2u_linkprobe` measurement target and `nilusr_soundsystem` on top of what `hl2u` already links (`engine_port/CMakeLists.txt`, comment above the option). It does *not* switch the real engine on: `hl2u` links the engine in every configuration since ENGINE_BRINGUP §9.13. You do not need it to run the engine path |
| `HL2U_HW_RELEASE` | OFF | The real-hardware image: forces `HL2U_CEMU_WORKAROUNDS` OFF for this configure (none of the Cemu codegen flags below) and compiles with `HL2U_GPU_DEBUG=0` (the GPU debug kit's per-draw hooks, the startup GPU self-test and its readback probe shaders compiled out, `gx2_gpudebug.h`). Use a separate build directory - "Hardware build profile" below |
| `HL2U_CEMU_WORKAROUNDS` | ON | The Cemu codegen workarounds in the next table. OFF for hardware; `HL2U_HW_RELEASE` implies OFF |
| `HL2U_AUTO_BUILD_TOOLS` | ON | Automatically builds `tools/bin/latte-assembler` at CMake configure time if missing |
| `HL2U_ALLOW_EMPTY_SHADERS` | OFF | Permit configuring with empty shader arrays if `latte-assembler` cannot be built (otherwise configure fails loudly) |

`HL2U_RENDER_HEIGHT` (default 720) is not a CMake option: it is a
preprocessor define read by `include/platform_wiiu.h` (override with
`-DHL2U_RENDER_HEIGHT=1080` on the compiler command line), and the link uses
`-Wl,--wrap=GX2GetSystemTVScanMode` (`platform/wiiu/platform_wiiu.cpp`) so
WHBGfx sizes the TV buffers from it. See docs/RENDERER.md §3.5 for what it
measures. The link also uses `-Wl,--wrap=realloc` (below).

### Compiler and linker flags, and why

Set in the root `CMakeLists.txt` (before `add_subdirectory`, so every target
gets them, the vendored engine included) when `WIIU_BUILD` is on. The first
two rows are the Cemu workarounds (`HL2U_CEMU_WORKAROUNDS`); the rest are in
every build.

| Flag | Why | Where explained |
|---|---|---|
| `-fno-gcse -fno-cse-follow-jumps` | Cemu workaround. Cemu's recompiler loses a CR field set in one block and read by `mfcr` in a later one. These flags cut the sites in code this build compiles from 599 to 36, for +0.35% image size | [CEMU_RECOMPILER_CR_BUG.md](CEMU_RECOMPILER_CR_BUG.md); TESTING.md §4 (audit tool `tools/cemu_cr_audit.py`) |
| `-fno-isolate-erroneous-paths-dereference -fno-isolate-erroneous-paths-attribute` | Cemu workaround. GCC plants PowerPC `tw`/`twi` trap instructions on paths it proves undefined; Cemu 2.6 hangs on any of them (commit 7877ca3) | root `CMakeLists.txt` comment; [AUDIO.md](AUDIO.md) "Faults found" |
| `-fno-strict-aliasing` | As upstream's build. IVP/Havana and tier0/mathlib pun types; without it every ragdoll spun and flew apart (2113b813) | root `CMakeLists.txt` comment |
| `-O2`, never `-O3` | `-O3` was tried (7dd50f7d) and broke model byte-swapping: loading `d1_canals_06` crashed in `StudioByteSwap::ByteswapMDLFile`, and the interpreter showed it was a code bug, not Cemu's. The configure replaces `-O3` with `-O2` (b892725a) | root `CMakeLists.txt` |
| `-Wl,--wrap=realloc` | Cemu's recompiler drops a word in newlib's moving `realloc` copy of a 40-byte block; kept on hardware (correct there, one copy per moving realloc) | ENGINE_BRINGUP.md §9.12 (commit 76c3b08) |
| `-Wl,--wrap=GX2GetSystemTVScanMode` | Chooses the render resolution | RENDERER.md §3.5 |
| `-Wl,--wrap=OSCreateThread` and the GX2 core-guard wraps (`HL2U_GX2_COREGUARD_WRAPS`) | Thread creation on a chosen core, and the trampolines that check (and, with `core2main`, forward) GX2 calls made off GX2's core | RENDERER.md §13, §16 |

Changing either of the first two rows needs a **full rebuild**: they alter code
generation in every object, and the engine path fails at the player's spawn
under Cemu's default recompiler without the first (ENGINE_BRINGUP §9.15).

### Hardware build profile (`build_hw`)

The default `build/` is the **Cemu** image: it carries the codegen workarounds
above (without them the engine path crashes at the player's spawn under Cemu's
recompiler) and the GPU debug kit. Neither is needed on the console, and both
cost CPU time there. For hardware runs - and for any measurement meant to say
something about the console's frame time - build a second tree:

```bash
mkdir -p build_hw && cd build_hw
cmake .. -DCMAKE_TOOLCHAIN_FILE=$DEVKITPRO/cmake/WiiU.cmake -DWIIU_BUILD=ON -DHL2U_HW_RELEASE=ON
cmake --build . -j8
```

From plain Windows:
`"/c/devkitPro/msys2/usr/bin/bash.exe" -lc 'cd <repo>/build_hw && cmake --build . -j8'`
after the configure above. If CMake reports "Could NOT find Python3", pass
the interpreter `build/` uses: `-DPython3_EXECUTABLE=/c/Python314/python.exe`
(see `Python3_EXECUTABLE` in `build/CMakeCache.txt`). The option writes
`HL2U_CEMU_WORKAROUNDS=OFF` into that tree's cache; keep the tree for hardware
builds only rather than switching it back. The configure prints
`HL2U: hardware release profile (no Cemu workarounds, HL2U_GPU_DEBUG=0)`.
Output is `build_hw/engine_port/hl2u.{rpx,wuhb}` as usual; deploy it as in
[HARDWARE_TEST.md](HARDWARE_TEST.md). A from-scratch build of this tree is a
full rebuild (every object's code generation differs) and needs about 4 GB of
disk, like `build/`.

What it does **not** change: `-Wl,--wrap=realloc` stays (correct on hardware,
costs one copy per moving realloc), `-fno-strict-aliasing` and the other
correctness flags stay, and so do the always-on logs (`hl2u_perflog`, the
debug kit's watchdog and remote console - those are run-time switches).

**It cannot be smoke-tested on Cemu's recompiler**: dropping the workarounds
brings back exactly the code shapes Cemu miscompiles (CEMU_RECOMPILER_CR_BUG.md).
Check it under Cemu's interpreter (`--force-interpreter`, TESTING.md section 4;
slow, about 50 s to the first map frame; put `nowatchdog` in `hl2u_map.txt`,
or the debug kit's 10 s watchdog calls the slow load a hang) or on the console.
Checked that way on 2026-12-10: hl2u_testmap's first eleven bays under the
interpreter, no crash, pictures as the Cemu image's.

## Installable package (WUP)

`tools/build_wiiu.sh --hw` (and `--both`) also packs `hl2u.rpx` as a title that
WUP Installer GX2 can install to the console, so HL2U gets its own place on the
Wii U Menu. The result is `dist/HL2U-<version>-wup.zip`, holding
`install/HL2U/` (`title.tmd`, `title.tik`, `*.app`, `*.h3`). A package is that
folder, not one file. It still needs Aroma running and the game data on the SD
card.

The package is unsigned. Aroma does not include signature patches, so the
console needs `01_sigpatches.rpx`
([SigpatchesModuleWiiU](https://github.com/marco-calautti/SigpatchesModuleWiiU))
in `sd:/wiiu/environments/aroma/modules/setup/`, both to install the title and
to start it. The `.wuhb` does not need this and is the better choice for most
players.

It needs two things the rest of the build does not:

- **Java**, on `PATH` or in `JAVA_HOME`. It runs
  [NUSPacker](https://github.com/Maschell/nuspacker), which the script downloads
  at a fixed version and checks by hash.
- **The Wii U common key.** It is Nintendo's and is not in this repository; do
  not commit it. It is in your own console's OTP dump (`otp.bin`, 16 bytes at
  offset `0xE0`). Give it as 32 hex digits in `wiiu_common_key.txt` at the root
  of the repository (gitignored) or in the `WIIU_COMMON_KEY` environment
  variable. The script recognises a wrong key and stops.

Without the key the package is skipped and the rest of the build is unchanged.
On GitHub Actions the key is the repository secret `WIIU_COMMON_KEY`.

To pack an existing build: `python3 tools/package_wup.py --version v1.1`. With
`--game portal` it packs `build_portal` as `portalU-<version>-wup.zip`, using the
same settings with Portal's own title ID, `00050000-10505400`, names and images.

The title's settings are in `assets/wup/`. The title ID is `00050000-10484C00`;
keep it, or an update installs as a second title. (NUSPacker writes a wrong
group ID, digits 3 to 6 of the second half, if it is over `7FFF`; the script
checks this.) `cos.xml` gives the title the
memory limits Aroma gives a `.wuhb` (64 MB of code, 1 GB in all), so both forms
run alike. The images are made from the ones below. `meta/bootMovie.h264` is the
clip the Wii U Menu plays at launch, and is required: without it the title
installs but will not start (error 157-1101). It is the icon as 60 frames of
256x128 H.264 Baseline, and must stay under 80,696 bytes. Portal's is
`assets/meta/portal/bootMovie.h264`.

## App icon and splash screens

`wut_create_wuhb` in `engine_port/CMakeLists.txt` puts three images from
`assets/meta/` into the bundle:

| File | Size | Shown |
|---|---|---|
| `icon.png` | 128x128 | Wii U Menu |
| `tv_splash.png` | 1280x720 | TV, while the app starts |
| `drc_splash.png` | 854x480 | GamePad, while the app starts |

To change one, replace the file at the same size and rebuild. They are in
the `.wuhb` and the installable package; the `.rpx` has no icon or splash.

## Shaders

Latte has no runtime shader compiler, so shaders are assembled on the host and
embedded in the RPX. CMake does this automatically: every
`shaders/latte/<name>.{vsh,psh}` pair is assembled by `tools/bin/latte-assembler`
into a GFD `.gsh` and wrapped in a C array by `tools/bin2c.cmake`, landing in
`build/engine_port/generated/shaders/`.

**The assembler is not part of devkitPro and is gitignored, so CMake and
`tools/build_wiiu.sh` build it automatically on first configure**
(`HL2U_AUTO_BUILD_TOOLS=ON`), or you can build it manually:

```sh
sh tools/latte-assembler/build.sh
```

If `latte-assembler` cannot be built (for example, host `gcc` is missing), CMake
configure now stops with an explicit error rather than silently producing a
shaderless image; pass `-DHL2U_ALLOW_EMPTY_SHADERS=ON` if you intentionally want
empty shader stubs while working on non-graphics layers.

To check what an assembled shader actually contains — worth doing before a
device round trip, since there is no validation layer between here and the
console:

```sh
python tools/gsh_dump.py build/engine_port/generated/shaders/debug_pos_col.gsh
```

**Look at `attribVarCount` and `num_sq_vtx_semantic` in that output.** If they
are 0, the shader consumes no vertex attributes and will draw nothing, however
correct its instructions look. That is what a dropped `$` directive produces,
and nothing else reports it.

### Two traps in the assembler

Both cost a build-and-run cycle to find; both are fixed or worked around here,
but they shape how shader sources have to be written.

- **The grammar drops `$` directives.** decaf's PEG grammar captures a
  comment's text without its leading `;`, while the code that consumes those
  strings matches a regex that requires one. Every metadata directive silently
  failed to parse, so shaders assembled "successfully" with all their
  registers left at derived defaults. `tools/latte-assembler/gen_grammar.cmake`
  rewrites the rule on the way into the build and hard-errors if upstream's
  grammar changes shape.
- **decaf's `example_shader.vsh` is not a valid template.** It spells attribute
  types `"Float4"` (the parser accepts only GLSL names — `vec4`) and writes
  `$SQ_VTX_SEMANTIC_CLEAR.CLEAR = ...` (the parser wants a bare value). Both
  are hard errors once directives are actually parsed. Copy
  `shaders/latte/debug_pos_col.vsh` instead.

State only what the assembler cannot derive. `NUM_GPRS`, `STACK_SIZE`, the
`SQ_VTX_SEMANTIC` table, `SQ_VTX_SEMANTIC_CLEAR` and the VGT reuse registers
are all computed from the program and from `ATTRIB_VARS`; writing them out by
hand just creates a second copy to keep in sync, which the tool then rejects
when the two disagree.

## Offline tools

Built separately from the port, and only when you need them:

| Tool | Build | Purpose |
|---|---|---|
| `latte-assembler` | `sh tools/latte-assembler/build.sh` | Latte GPU assembly (`.vsh`/`.psh`) → GFD `.gsh`. The GPU has no runtime compiler. Not in `wut-tools` any more; built from decaf-emu. See [tools/latte-assembler/README.md](../tools/latte-assembler/README.md). |
| `gen_shaderapi_stubs.py` | `python tools/gen_shaderapi_stubs/gen_shaderapi_stubs.py` | Regenerates `shaderapiwiiu_stubs.h` (~440 defaulted interface methods) from the *preprocessed* vendored headers. `--check` fails if stale — suitable for CI. |
| `gsh_dump.py` | (no build) | Disassembles an assembled `.gsh`: container blocks plus the control-flow clause, so an edit to a `.vsh` can be confirmed without a device. |

`latte-assembler` is a Cygwin binary and must be run from the MSYS2 shell
(it needs `msys-2.0.dll` on PATH).

## Running

Copy Steam's `hl2/` and `platform/` folders to the card as in the
[README](../README.md); nothing else is needed to reach the main menu. HL2U
writes its own `gameinfo.txt` and options page. The optional
`sd:/wiiu/hl2u/hl2u_map.txt` boots straight into a map and holds the developer
switches: [TESTING.md](TESTING.md) §4.1.

- **Cemu** (Wii U emulator): load `hl2u.rpx` directly, or the `.wuhb`.
  **Enable *Debug → Logging → OSReport*** or you will see none of the port's
  output.
- **Real hardware** (Aroma): `tools/stage_hardware.sh` builds the whole card
  image, and `tools/hw_run.sh` sends a new build to a running console; see
  [HARDWARE_TEST.md](HARDWARE_TEST.md). Run `udplogserver` on the same
  network first — OSReport is invisible on hardware.

For what a healthy run looks like, expected log output, and crash triage, see
[docs/TESTING.md](TESTING.md).
