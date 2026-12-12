# HL2U — HL2 Nilusr Port for WiiU

This repository ports Half-Life 2 to the Wii U on the Nilusr source engine.
The product is **Valve's own engine running on the console** (the "engine
path"): Valve's loader, server, client, studiorender, vphysics and game code,
drawing through a GX2 backend written for this port. The port's earlier
hand-written world renderer (the "default path") is still in the image and is
kept for A/B comparisons only.

Structure:
- `engine_port/` — engine adaptation layer, platform bindings (`platform/wiiu`),
  build.
- `engine_port/nilusr/` — vendored Nilusr engine, carrying the port's patches
  (each marked `// HL2U:`); see "Nilusr integration layout" below.
- `third_party/nilusr/` — canonical Nilusr upstream as a Git submodule.
- `shaders/latte/` — the Latte GPU shaders, assembled at build time.
- `assets/` — the port's own files for the card (`gameinfo/gameinfo.txt`,
  `resource/OptionsSubWiiU.res`). No game content is included.
- `tools/` — build helpers, shader generators, the hardware debug kit
  (`hw_*.py`, `hw_run.sh`), capture-card tools, the benchmark tours
  (`tools/bench`) and the feature test map (`tools/testmap`).
- `docs/` — see "Documentation" below.

## Status (2026-12-12)

**On the console (Aroma) and under Cemu, the engine path plays the game:**
start-up to the main menu, New Game and chapter select, level loads with
Valve's loading dialog, level changes, save and load, the HOME menu and a
clean exit, the Pro Controller / GamePad (sticks, buttons, the menus), the
GamePad screen (mirror in menus, the weapon panel in game, tap to select),
sound and MP3 music through AX, the flashlight, water reflection and
refraction, and the bench tour of 15 maps from every chapter
(d1_trainstation_02 to d3_breen_01). The remote debug kit (remote console,
screenshots, watchdog, crash handler) and a capture card drive and watch the
console from a PC.

**Performance.** With CPU/GPU pipelining (the default) 7 of the 15 tour maps
run at ~60 fps on the console; the rest are bound by main-thread CPU, not the
GPU (gpu 5-12 ms). The opt-in threaded host (`htm`) and four main-thread fixes
bring the heaviest maps to roughly 43-57 fps; the goal is 60 everywhere, or
measured proof of where it cannot be reached. Status, measurements and the
ranked remaining candidates: [HARDWARE_TEST.md](docs/HARDWARE_TEST.md)
§10-§11.

**Open problems** (details in the docs named):
- Rare **whole-console freezes** in game on the console, cause unknown
  ([HARDWARE_TEST.md](docs/HARDWARE_TEST.md) §8). `mat_vsync 0` freezes the
  console, so vsync is forced on.
- 60 fps on the heavy maps (d2_coast_01, d3_breen_01, d1_eli_01, ...).
- Rendering: refract warp effects nearly invisible, materials whose shaders
  the port lacks draw as wireframe, glows pop instead of fading, `$halflambert`
  ignored ([RENDERER.md](docs/RENDERER.md) §10).
- Under Cemu the engine path needs the codegen workarounds in
  [BUILD.md](docs/BUILD.md) (Cemu recompiler faults; see
  [CEMU_RECOMPILER_CR_BUG.md](docs/CEMU_RECOMPILER_CR_BUG.md)); the
  hardware build drops them.

## Release goals

The aim is a public beta on GitHub. Two requirements are not met yet:

- **A one-command build from a fresh clone.** Today the host-side shader
  assembler has to be built first (`sh tools/latte-assembler/build.sh`; it is
  gitignored), then `tools/build_wiiu.sh` (or `.ps1`) builds the image
  ([BUILD.md](docs/BUILD.md)).
- **An unmodified Steam Half-Life 2 folder must work as-is.** Today the card
  is a copy of Steam's `hl2/` plus `platform/`, with the port's own
  `gameinfo.txt` in place of Steam's, and the engine writes its configs,
  caches and saves into that folder (`tools/stage_hardware.sh` builds such a
  card without touching the Steam folder).

## How to run the engine path

1. Build ([BUILD.md](docs/BUILD.md)): `build/engine_port/hl2u.{rpx,wuhb}` is
   the Cemu image; `build_hw/` with `-DHL2U_HW_RELEASE=ON` is the one for the
   console.
2. Put the content on the card at `sd:/wiiu/hl2u` (under Cemu
   `%APPDATA%\Cemu\sdcard\wiiu\hl2u\`): see "Assets" below, or let
   `tools/stage_hardware.sh` build a whole card image.
3. Write `sd:/wiiu/hl2u/hl2u_map.txt`, one line, no BOM: `engine` boots to the
   main menu, `d1_trainstation_02 engine` boots that map. Further words
   (`htm`, `qms`, `core2main`, `debug`, `cmdscript <file>`, `padscript <file>`,
   `nodim`, ...) are listed in [TESTING.md](docs/TESTING.md) §4.1.
4. Console: [HARDWARE_TEST.md](docs/HARDWARE_TEST.md). Cemu: enable *Debug ->
   Logging -> OSReport*; CPU modes and test hooks in
   [TESTING.md](docs/TESTING.md) §4.

## Documentation

| Doc | What |
|---|---|
| [BUILD.md](docs/BUILD.md) | Toolchain, build, configure options, every compiler/linker flag and why, the hardware build profile, shaders |
| [HARDWARE_TEST.md](docs/HARDWARE_TEST.md) | Running on the console: staging, the remote debug kit, capture card, hardware facts, the 60 fps work and remaining candidates |
| [TESTING.md](docs/TESTING.md) | Cemu, `hl2u_map.txt` words, test scripts, crash triage, regression checks |
| [RENDERER.md](docs/RENDERER.md) | The GX2 backend and shaders; CPU/GPU pipelining, threading and per-draw work (§12-§18) |
| [ENGINE_BRINGUP.md](docs/ENGINE_BRINGUP.md) | How Valve's engine was linked into one image and brought up; the bug families and their root causes |
| [AUDIO.md](docs/AUDIO.md), [PHYSICS.md](docs/PHYSICS.md) | The AX audio device and threaded mixer; vphysics/IVP on a big-endian CPU |
| [WORLD.md](docs/WORLD.md) | The default path's own BSP/MDL renderer (kept for A/B) |
| [CEMU_RECOMPILER_CR_BUG.md](docs/CEMU_RECOMPILER_CR_BUG.md) | The Cemu recompiler fault the build works around |
| [tools/bench/README.md](tools/bench/README.md), [tools/testmap/README.md](tools/testmap/README.md) | The perf log, profiler and tours; the feature test map |

## Two paths in one image

| | Engine path | Default path |
|---|---|---|
| Selected by | the word `engine` in `sd:/wiiu/hl2u/hl2u_map.txt` | no `engine` word |
| What runs | `CEngineAPI` -> `Host_Init` -> Valve's loader, server, client, studiorender, vphysics, game code | the port's own BSP/MDL loaders and renderer (`engine_port/src/world`), vgui + gameui menu, free-fly camera; no game code |
| Entry | `HL2U_RunEngine` (`src/engine/engine_launcher.cpp`), called from `main()` after the cvar system and filesystem are up | the rest of `main()` |
| Docs | [ENGINE_BRINGUP.md](docs/ENGINE_BRINGUP.md) | [WORLD.md](docs/WORLD.md) |

Both use the same GX2 backend (`shaderapiwiiu`, [RENDERER.md](docs/RENDERER.md)).
Most of `IShaderAPI` (~440 methods) is `shaderapiwiiu_stubs.h`, generated by
`tools/gen_shaderapi_stubs/` from the *preprocessed* vendored headers (large
parts of those interfaces sit behind `_X360`/`DX_TO_GL_ABSTRACTION`, so
parsing raw text yields overrides that override nothing). Overriding a method
in `shaderapiwiiu.cpp` is the signal that it does something. **Regenerate
rather than hand-editing.**

Latte has no runtime shader compiler: `tools/latte-assembler/` builds
decaf-emu's assembler as a host tool, CMake assembles every pair in
`shaders/latte/` and embeds the result in the RPX (`tools/bin2c.cmake`), and
`tools/gsh_dump.py` disassembles an assembled `.gsh` to check it without a
device. Programs for whole shader families come from the
`tools/gen_*_programs.py` generators.

## Porting notes

### Endianness (read this before touching asset loading)

Espresso is **big-endian**; every Source on-disk format (VPK, ZIP/pak, VTF,
BSP, MDL, VVD, VTX) is **little-endian**, always, on every target. Three
things follow, and they were all silent failures before being fixed:

- `VALVE_BIG_ENDIAN=1` is set in `nilusr_build_settings`. `platform.h` only
  auto-detects it for `_SGI_SOURCE`/`_X360`, so PowerPC got *neither* endian
  macro. The `Little*`/`Big*` macros still worked via a runtime-detection
  fallback, which hid the real damage: the macro also controls struct field
  **order** in `tier0/tslist.h`, whose lock-free list packs `Depth`+`Sequence`
  into one `uint32` and updates them atomically. Wrong order means pop
  decrements the ABA counter instead of the depth — silent corruption in the
  thread pool, filesystem and texture manager.
- Loaders historically used `IsX360()` to mean "big-endian". That predicate
  also selects 360 asset *variants* (pre-tiled textures, culled mips), which
  we do **not** want — we read stock PC assets. Use
  **`IsByteswappedAssetPlatform()`** (`platform.h`) for endianness gates and
  leave `IsX360()` for genuine 360-format branches. Already applied in
  `vtf.cpp` and `filesystem/packfile.cpp`; the BSP, MDL, VVD, VTX and
  the other little-endian PC formats were swapped, one fault at a time, as the
  engine path reached them (ENGINE_BRINGUP §9.14-§9.26; the list is in the
  'bitfield order' and 'little-endian content read unswapped' families there).
  **Bitfields are a second trap:** GCC on this target puts the first declared
  field in the high bits, the reverse of Valve's x86 layout, so structs with
  bitfields read from or shared with disk need the reversed declaration
  (`Voxel_t`, `CPrecacheUserData`, `dleaf_t` in `bspfile.h`, `float16` were
  fixed this way).
- VPK has no byteswap support at all upstream — its directory is read as one
  blob with structs overlaid in place. `vpklib/packedstore.cpp` now swaps the
  header before the marker test (that test was the actual failure) and walks
  the directory swapping in place. That walk mirrors
  `BuildHashTables`/`SkipAllFilesInDir`/`SkipFile`; **if you change one, change
  both.** It assumes read-only use — writing a VPK back out would need the
  inverse swap.

### Other traps of this toolchain and of one image
- devkitPPC's GCC 16 defaults to C++20; upstream Nilusr is C++11 era, so the
  vendored targets build with `-std=c++11 -fpermissive` to match its wscript.
- `libpthread.a` is an empty stub, but the real pthread implementation ships
  in `libsysbase.a`, so tier0's POSIX threading works as-is. Scheduling-
  parameter calls (`pthread_getschedparam`) are the exception.
- Wii U is a single static RPX, so `dlopen` module loading does not apply;
  `platform/wiiu/compat/dlfcn.h` stands in and interfaces resolve through
  Source's static `InterfaceReg` list.
- Modules publishing themselves via `EXPOSE_SINGLE_INTERFACE_GLOBALVAR`
  register from a static initializer that nothing references by symbol, so
  their objects **must** be linked with `--whole-archive` or the linker
  silently drops them and `CreateInterface` finds nothing at runtime. See
  `HL2U_WHOLE_ARCHIVE_LIBS` — add any new interface-exposing module there.
  Note CMake's `$<LINK_LIBRARY:WHOLE_ARCHIVE,...>` does *not* work here: the
  CafeOS platform does not define that link feature and the generator
  expression silently expands to nothing, dropping the library entirely.
- `Sys_LoadModule` returns `SYS_STATIC_SELF_MODULE` on this platform and
  `Sys_GetFactory` maps it to this image's own factory, so Source code that
  expects to dlopen sibling modules (materialsystem loading a shaderapi,
  the engine loading client/server) works unmodified.
- **The cvar system has to be `Connect()`ed explicitly.** Source's app framework
  does it for every system it owns; this port stands systems up by hand.
  `CCvar::Connect` is what installs the ConVar *query* interface, which
  `RegisterConCommand` consults when a second ConVar claims a name that is
  already taken. Upstream that case is routine - each DLL had its own cvar
  list, and shaderlib's `BaseShader.cpp` and `cmaterialsystem.cpp` both define
  `mat_fullbright` - but in one image they land in one list, so the linking
  path runs for real and dereferences a null `s_pCVarQuery`. Latent until the
  first `IShader` was linked, because until then the image had no duplicate
  ConVar name.
- Globals that were one-per-DLL upstream can collide once everything is one
  image — `g_pShaderUtil` is defined by both materialsystem and the shader
  API, and shaderapiempty now defers to materialsystem's definition.
- Espresso is 32-bit PowerPC with no 64-bit compare-and-swap (`ldarx`/`stdcx.`
  are 64-bit-PPC only), so GCC emits libcalls libgcc lacks.
  `platform/wiiu/atomic64_wiiu.cpp` implements the 8-byte `__sync` builtins
  over an uninterruptible spinlock, as libatomic does on such targets.
- `pthread_kill` is absent, so tier0's `pthread_kill(tid, 0)` liveness probe
  conservatively reports threads as alive. `pthread_join` is real, so this
  only affects reporting.
- devkitPPC's **TLS is a stub**: `pthread_key_create`/`pthread_setspecific`
  return `ENOSYS` and `pthread_getspecific` returns NULL, even though real
  threads work. tier0's `g_nThreadID` is a thread-local built during static
  init, so this killed the process before `main()` with
  `Error("Out of thread local storage!")`. libsysbase resolves
  `__syscall_tls_create/set/get/delete` as weak references and tail-calls them
  when present, so `platform/wiiu/tls_wiiu.cpp` implements that hook set over
  coreinit — an extension point, not an override.
- `char` is **unsigned** on PowerPC, where Source assumes x86's signed char,
  so `-fsigned-char` is set. Upstream's wscript does the same for arm/aarch64.
- CPU count comes from `OSGetCoreCount()`; the `_LINUX` path reads
  `/proc/cpuinfo`, which does not exist here and would report a single core,
  sizing the thread pool to one thread on a three-core machine.
- **`init_priority` is inverted on this toolchain, so `CONSTRUCT_EARLY` is
  defined empty under `__DEVKITPPC__`.** devkitPPC emits global constructors
  into `.ctors`, which `__do_global_ctors_aux` walks *backward*, but wut.ld
  places prioritised constructors *first* — correct for `.init_array`, exactly
  backwards for `.ctors`. Source marks its allocator `CONSTRUCT_EARLY`; measured,
  that made it construct **92nd of 93** instead of first, so any file-scope
  static that allocated crashed on a null vtable before `main()`. With no
  priority it lands in link order, and `nilusr_tier0` is last on the link line,
  so it now constructs 4th. **This depends on tier0 staying last in
  `target_link_libraries(hl2u ...)`.** See docs/TESTING.md for how to audit.
- Source singletons that are file-scope statics and are used *from other
  translation units' constructors* must be construct-on-first-use.
  `KeyValuesSystem()` and `FontManager()` were converted; the symptom is a
  crash with `LR = __do_global_ctors_aux` and no output at all.
- Collapsing many DLLs into one image means one shared `InterfaceReg` list, so
  version strings that were unique per-module now collide. `cmaterialsystem.cpp`
  re-exports `MATERIALSYSTEM_HARDWARECONFIG_INTERFACE_VERSION` and
  `CVAR_INTERFACE_VERSION` as forwarders for a separate shader DLL; both are
  `__DEVKITPPC__`-guarded off, since the forwarder returning a still-null global
  would pin it null forever. Audit with
  `powerpc-eabi-nm -C hl2u.elf | grep '_reg$' | sort` — each string must appear once.
- `vguimatsurface` requires an `IInputSystem` unconditionally
  (`CMatSystemSurface::RunFrame` dereferences `g_pInputSystem` on its first
  line, every frame). Source's real one is SDL-based; `inputsystem_wiiu.cpp` is
  the port's replacement and is where VPAD/KPAD are read and where the
  `padscript`/`cmdscript` hooks run.
- vgui2 keeps its *own* internal `g_pSurface`/`g_pIPanel`, separate from tier3's
  `g_pVGuiSurface`/`g_pVGuiPanel`. Only `CVGui::Connect()` populates them, via
  `VGui_InternalLoadInterfaces`. Connect IVGui as well as ISurface, or the first
  panel constructed dereferences null.
- `vguimatsurface/asanstubs.cpp` is **excluded from the build**. It defines every
  `vgui::VPanel` method as an empty body so upstream's standalone DLL links
  without vgui2's `VPanel.cpp`; here both are in one image. The linker catches it
  as duplicate symbols, but had it picked the stubs, every panel would silently
  lay out at position 0 with zero size.
- devkitPPC ships `<iconv.h>` but newlib is built without the encoding tables,
  and no cross-compiled libiconv exists. Source only uses iconv for
  UCS-2↔UTF-8↔UTF-32, so those four conversions are implemented directly in
  `tier1/strtools.cpp`. Note the originals request `UCS-2LE`/`UTF-32LE`
  explicitly, which would byte-swap every character here; native order is what
  the `_WIN32` path (and hence the big-endian x360 build) does.
- `~CTexture()` deliberately stomps its own vtable pointer to `0xdeadbeef` to
  catch use-after-free. Seeing that value in a crash means a freed texture or
  material was touched — not random corruption.

## Assets

Assets are expected at `sd:/wiiu/hl2u` on the SD card: the contents of Steam's
`hl2/` directory, **plus its `platform/` directory copied to
`sd:/wiiu/hl2u/platform/`**. Use Steam's `steam_legacy` (pre-anniversary)
content.

Both trees are needed, and the second is easy to miss. A Source install is
two search trees, not one - the mod's own directory and the shared `platform`
directory, which `gameinfo.txt` lists as a game search path.
`hl2/resource/SourceScheme.res` is thirty bytes long and consists of a single
`#base "SourceSchemeBase.res"`, and that file lives in `platform/resource/`.
Without it the scheme still loads and still reports success - KeyValues
treats a missing `#base` as a warning - it just comes back with no fonts, no
colours and no borders.

Third, **`assets/gameinfo/gameinfo.txt` from this repository replaces the
`gameinfo.txt` in `sd:/wiiu/hl2u`**. Steam's file describes a `hl2/` +
`platform/` layout this card does not have; the port's file describes the
layout it does have, and Valve's `FileSystem_LoadSearchPaths` builds the
search paths from it at startup. Without it the filesystem group fails to
start. Why each line is what it is: `docs/ENGINE_BRINGUP.md` section 9.12.
The Options dialog's Wii U tab needs `assets/resource/OptionsSubWiiU.res` at
`sd:/wiiu/hl2u/resource/`.

Use the **PC** assets, not the Xbox 360 ones: the port reads stock
little-endian formats and byte-swaps them itself, and the 360 files are a
different asset variant (pre-tiled textures, culled mips) that would load
without complaint and render wrong.

## Nilusr integration layout

`third_party/nilusr` tracks upstream history as a submodule:

```bash
git submodule update --init --recursive
```

`engine_port/nilusr` is a vendored copy (no nested `.git`) and is **not a
pristine mirror**: it carries the port's patches. `tools/sync_nilusr_vendor.ps1`
overwrites it wholesale from the submodule and requires `-Force` for that
reason; diff before accepting a re-vendor. The standing rule is to prefer
vendored engine code over port re-implementations.
`engine_port/CMakeLists.txt` auto-detects `engine_port/nilusr`, adds
`engine_port/nilusr/public` to the include paths and defines
`HL2U_HAS_NILUSR_VENDOR=1`.

## Toolchain

Builds against the open-source devkitPro toolchain — devkitPPC +
[wut](https://github.com/devkitPro/wut) (the Aroma homebrew scene's Wii U
library), not Nintendo's proprietary SDK. See [docs/BUILD.md](docs/BUILD.md)
for the setup and build steps.

Quick start (from the **devkitPro MSYS2 shell**, or via `tools/build_wiiu.ps1`
from plain PowerShell), after building the shader assembler once
(`sh tools/latte-assembler/build.sh`):

```bash
mkdir -p build && cd build
cmake .. -DCMAKE_TOOLCHAIN_FILE=$DEVKITPRO/cmake/WiiU.cmake -DWIIU_BUILD=ON
cmake --build .
```

Produces `hl2u.rpx` (run in [Cemu](https://cemu.info/)) and `hl2u.wuhb` (an
Aroma homebrew bundle). Then see "How to run the engine path" above.
