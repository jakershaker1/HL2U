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

## Status (2026-12-14 — Public Beta)

**On a real Wii U (Aroma) and under Cemu, Valve's engine plays Half-Life 2:**
- Direct boot to the Half-Life 2 main menu (no manual config files required), New Game and chapter select, level loads with Valve's loading dialog, level transitions, autosave/quicksave/manual save & load, and clean Aroma HOME menu pause/exit.
- **Unmodified Steam `steam_legacy` drop-in support:** copy Steam's `hl2/` and `platform/` folders straight into `sd:/wiiu/hl2u/`; HL2U isolates all Wii U configs, saves, and caches under `sd:/wiiu/hl2u/user/` without modifying a single Steam file.
- **Input:** Wii U GamePad (sticks, buttons, touch-screen menus and weapon selector), Wii U Pro Controller, Classic Controller, and plug-and-play **USB Keyboard & Mouse** (`nsyskbd` + `nsyshid`).
- **Menus:** controller and touch menus by default (HL2-GamepadUI by Joshua Ashton and contributors, MIT, in `engine_port/nilusr/game/gamepadui/`), with the classic PC menus under Options -> Wii U.
- **Graphics & Audio:** GX2 720p renderer with CPU/GPU pipelining, dynamic flashlight, planar water reflection/refraction, full `Refract_DX90` (magnifying lenses, blur, cubemap envmap), `$halflambert` & normal-mapped `VertexLitGeneric` with 3-bone weighted skinning, `EyeRefract`, Options -> **Wii U** settings tab, and AX audio + MP3 music.
- Verified across the 15-map benchmark tour spanning every chapter (`d1_trainstation_02` to `d3_breen_01`) plus 40-minute hardware turn-soak stability testing.

**Performance.** With CPU/GPU pipelining (on by default), 7 of the 15 tour maps run at ~60 fps on the console; heavier outdoor maps are main-thread CPU-bound (`gpu` 5–12 ms) and run around 43–57 fps with the opt-in threaded host (`htm`). Detailed measurements and remaining optimization candidates: [HARDWARE_TEST.md](docs/HARDWARE_TEST.md) §10–§11.

**Known Beta Limitations** (see [RELEASE_NOTES.md](RELEASE_NOTES.md) for user summary):
- `snd_mix_async` defaults to `0` (synchronous main-thread mixing, ~0.6–0.9 ms/frame) because the async mixer thread triggers a core-1 interrupt freeze on real hardware ([HARDWARE_TEST.md](docs/HARDWARE_TEST.md) §8). `mat_vsync 0` also freezes real hardware, so VSync is forced on.
- Heavy outdoor/combat maps (`d2_coast_01`, `d3_breen_01`, `d1_eli_01`) dip below 60 fps on Espresso's main thread.
- Minor rendering gaps: niche unported shaders (`Cloud`, `GooInGlass`, `Camo`, `predator`) fall back to wireframe, and lamp glow halos use trace visibility instead of hardware occlusion queries ([RENDERER.md](docs/RENDERER.md) §10).
- Under Cemu's JIT recompiler, use `build/engine_port/hl2u.rpx` (built with `HL2U_CEMU_WORKAROUNDS=ON`; see [CEMU_RECOMPILER_CR_BUG.md](docs/CEMU_RECOMPILER_CR_BUG.md)). The hardware release `.wuhb` (`HL2U_HW_RELEASE=ON`) drops those Cemu workarounds for console performance.

## Quick Start (Installing the Beta on Wii U)

1. Extract `HL2U-beta-wiiu.zip` (or build with `./tools/build_wiiu.sh --hw --package`) onto a FAT32 SD card root so `hl2u.wuhb` is at `sd:/wiiu/apps/hl2u.wuhb`.
2. In Steam on PC, switch Half-Life 2 to the **`steam_legacy`** beta branch (*Properties -> Betas -> `steam_legacy`*), then copy its **`hl2/`** and **`platform/`** folders unmodified into `sd:/wiiu/hl2u/`:
   ```text
   sd:/wiiu/apps/hl2u.wuhb
   sd:/wiiu/hl2u/hl2/
   sd:/wiiu/hl2u/platform/
   ```
   *(Copying the whole `Half-Life 2/` directory to `sd:/wiiu/hl2u/Half-Life 2/` is also detected automatically. If any required files are missing, HL2U displays an on-screen setup checklist on both TV and GamePad.)*
3. Launch **Half-Life 2 (HL2U)** from the Wii U Menu under **Aroma**.

### Optional developer `hl2u_map.txt`
No `hl2u_map.txt` is needed for normal play (HL2U boots Valve's engine straight to the main menu). For testing or benchmarking, create `sd:/wiiu/hl2u/hl2u_map.txt` (one line, LF, no BOM): e.g. `d1_trainstation_02` to boot directly into a map, or add developer keywords (`debug`, `htm`, `qms`, `core2main`, `rcon`, `sdlog`, `cmdscript <file>`, `padscript <file>`, `nodim`, or `legacy` for the standalone world renderer) — see [TESTING.md](docs/TESTING.md) §4.1.

## Building from a Fresh Clone (One Command)

Requires [devkitPro](https://devkitpro.org/) (`wut`, `wut-tools`, `wiiu-cmake`, `ppc-freetype`) and a host C++17 compiler (`pacman -S --needed gcc` in devkitPro MSYS2) so the build can compile `latte-assembler` automatically on first run:

- **From Windows PowerShell:**
  ```powershell
  .\tools\build_wiiu.ps1 -Hardware -Package   # Real Wii U release (.wuhb + dist/HL2U-beta-wiiu.zip)
  .\tools\build_wiiu.ps1                      # Cemu build (build/engine_port/hl2u.rpx)
  ```
- **From devkitPro MSYS2 or Linux (`$DEVKITPRO` set):**
  ```bash
  ./tools/build_wiiu.sh --hw --package        # Real Wii U release (.wuhb + dist/HL2U-beta-wiiu.zip)
  ./tools/build_wiiu.sh                       # Cemu build (build/engine_port/hl2u.rpx)
  ./tools/build_wiiu.sh --both --package      # Build both profiles and package release zip
  ```
  *(Running raw `cmake` directly also auto-builds `tools/bin/latte-assembler` when `HL2U_AUTO_BUILD_TOOLS=ON`, the default; see [BUILD.md](docs/BUILD.md).)*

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

| | Engine path (default) | Legacy standalone path |
|---|---|---|
| Selected by | default (no `hl2u_map.txt` needed, or `hl2u_map.txt` without `legacy`) | the word `legacy` (or `uitest` / `lookat` / `phys`) in `sd:/wiiu/hl2u/hl2u_map.txt` |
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

Two SD card layouts are supported at `sd:/wiiu/hl2u` (`HL2U_ResolveGameLayout`
in `engine_port/src/engine/appsystem_group.cpp`); use Steam's **`steam_legacy`**
(pre-anniversary) PC content for both:

1. **Steam drop-in layout (recommended for users):** Copy Steam's unmodified
   `hl2/` and `platform/` directories directly to `sd:/wiiu/hl2u/hl2/` and
   `sd:/wiiu/hl2u/platform/` (or copy the whole `Half-Life 2/` directory to
   `sd:/wiiu/hl2u/Half-Life 2/`). At startup HL2U creates `sd:/wiiu/hl2u/user/`
   with an auto-generated `gameinfo.txt`, `resource/OptionsSubWiiU.res`, `cfg/`,
   `save/`, and `sound/` cache folder. All writes (`config.cfg`, saves,
   `modelsounds.cache`, `*.sound.cache`) stay inside `user/`, leaving Steam's
   `hl2/` and `platform/` folders completely untouched and preventing PC x86
   configs, saves, or little-endian caches from leaking into the Wii U runtime.
2. **Flat layout (legacy / development):** Contents of Steam's `hl2/` placed
   directly in `sd:/wiiu/hl2u/` with `platform/` at `sd:/wiiu/hl2u/platform/`.
   If `gameinfo.txt` or `resource/OptionsSubWiiU.res` is absent, HL2U provisions
   them automatically (`assets/gameinfo/gameinfo.txt` and
   `assets/resource/OptionsSubWiiU.res` in the repo). Why each search path line
   is ordered the way it is: `docs/ENGINE_BRINGUP.md` §9.12.

Both `hl2/` and `platform/` are required: a Source install is two search trees,
not one. `hl2/resource/SourceScheme.res` is thirty bytes long and consists of a
single `#base "SourceSchemeBase.res"`, and that file lives in
`platform/resource/`. If either tree is missing, HL2U displays an on-screen
diagnostic checklist on the TV and GamePad before starting the engine.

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

Quick start (one command from a fresh clone — automatically builds
`tools/bin/latte-assembler` on first run):

```bash
./tools/build_wiiu.sh --hw --package   # devkitPro MSYS2 / Linux -> build_hw/ + dist/HL2U-beta-wiiu.zip
./tools/build_wiiu.sh                  # Cemu build -> build/engine_port/hl2u.rpx
```

Or from Windows PowerShell:

```powershell
.\tools\build_wiiu.ps1 -Hardware -Package
```

Produces `hl2u.rpx` (run in [Cemu](https://cemu.info/)) and `hl2u.wuhb` (an
Aroma homebrew bundle with icon and TV/GamePad splash screens).
