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

Or use the wrapper scripts (same thing, run from the MSYS2 shell):

```bash
./tools/build_wiiu.sh
```

This produces, under `build/engine_port/`:
- `hl2u.elf` — the linked ELF
- `hl2u.rpx` — the Wii U executable format (via `wut_create_rpx`)
- `hl2u.wuhb` — a homebrew bundle runnable via the Homebrew Launcher (via `wut_create_wuhb`)

## Shaders

Latte has no runtime shader compiler, so shaders are assembled on the host and
embedded in the RPX. CMake does this automatically: every
`shaders/latte/<name>.{vsh,psh}` pair is assembled by `tools/bin/latte-assembler`
into a GFD `.gsh` and wrapped in a C array by `tools/bin2c.cmake`, landing in
`build/engine_port/generated/shaders/`.

**The assembler is not part of devkitPro and is gitignored, so a fresh clone
does not have it.** Build it once:

```sh
sh tools/latte-assembler/build.sh
```

Without it the configure step prints a warning, the generated arrays come out
empty, and the port builds and boots but has nothing to draw with. That is
deliberate — a missing host tool should not break the build for someone working
on, say, the filesystem layer.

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

- **Cemu** (Wii U emulator): load `hl2u.rpx` directly, or the `.wuhb`.
  **Enable *Debug → Logging → OSReport*** or you will see none of the port's
  output.
- **Real hardware** (Aroma/Tiramisu homebrew environment): copy the `.wuhb`
  to `sd:/wiiu/apps/` and launch from the Homebrew Launcher. Run
  `udplogserver` on the same network first — OSReport is invisible on hardware.

For what a healthy run looks like, expected log output, and crash triage, see
[docs/TESTING.md](TESTING.md).
