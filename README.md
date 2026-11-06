# HL2U — HL2 Nilusr Port for WiiU

This repository ports Half-Life 2 to the Wii U on the Nilusr source engine. The
product is now **Valve's own engine running on the console** (the "engine
path"); the port's earlier hand-written world renderer (the "default path") is
still in the image and is kept for A/B comparisons.

Structure:
- `engine_port/` — engine adaptation layer, platform bindings, build.
- `third_party/nilusr/` — canonical Nilusr upstream as a Git submodule.
- `engine_port/nilusr/` — vendored mirror used by the engine_port CMake target
  (carries the port's patches; see below).
- `third_party/sysroot/` — unused with the current toolchain (see below); only
  relevant if this project later targets Nintendo's proprietary, NDA-restricted
  Cafe SDK, which is not something set up here.
- `assets/` — game assets (not included here) and the port's `gameinfo.txt`.
- `docs/` — BUILD, TESTING, ENGINE_BRINGUP (the running log), RENDERER, WORLD
  (default path), AUDIO, PHYSICS, CEMU_RECOMPILER_CR_BUG.

## Two paths in one image

| | Engine path | Default path |
|---|---|---|
| Selected by | the word `engine` in `sd:/wiiu/hl2u/hl2u_map.txt` | no `engine` word |
| What runs | `CEngineAPI` -> `Host_Init` -> Valve's loader, server, client, studiorender, vphysics, game code | the port's own BSP/MDL loaders and renderer (`engine_port/src/world`), vgui + gameui menu, free-fly camera |
| Entry | `HL2U_RunEngine` (`src/engine/engine_launcher.cpp`), called from `main()` after the cvar system and filesystem are up | the rest of `main()` |
| Docs | [ENGINE_BRINGUP.md](docs/ENGINE_BRINGUP.md) (start at "Current state") | [WORLD.md](docs/WORLD.md) |

Both use the same GX2 backend (`shaderapiwiiu`, [RENDERER.md](docs/RENDERER.md)).

## Port status: the engine path

Evidence for each line is in the ENGINE_BRINGUP section named; the figures are
from the runs recorded there (Cemu only; **no doc records a run on real
hardware**).

**Works**

- Start-up through Valve's own sequence: base group (cvar, filesystem) ->
  `CEngineAPI` -> `Host_Init` returns (§9.14); search paths from the port's
  `gameinfo.txt` (§9.12); mod name `hl2` (§9.18).
- `d1_trainstation_01` loads through Valve's loader; listen server and client
  run; the player spawns (§9.15, §9.16).
- The intro plays (credits, G-Man scene events, the train ride) with compiled
  scenes and the node graph (§9.17); the intro hands over and the player has
  control (§9.19).
- The pad is bound (`joystick 1`, `360controller.cfg`) and buttons reach the
  bindings (§9.19, §9.20); the player walks through the level to the turnstile,
  and vphysics runs for real: the turnstile turns, luggage props are physical
  (§9.21).
- `save` and `load` (§9.22); level change `d1_trainstation_01` ->
  `d1_trainstation_02`, by trigger or `changelevel`/`map` (§9.26); console
  commands such as `noclip`, `god`, `setpos` (§9.26).
- Audio through a new AX `IAudioDevice` for Valve's mixer, WAV PCM and
  MS-ADPCM, soundscripts, speech ([AUDIO.md](docs/AUDIO.md)). **MP3 fixed in 98c889f, not yet play-tested.**
- Rendering through the GX2 backend at 1280x720 (`HL2U_RENDER_HEIGHT`,
  [RENDERER.md](docs/RENDERER.md) §3.5): render targets, viewports and stencil
  (§8), dynamic-mesh page chains (§6.5), real vertex formats, translucency from
  the snapshot (ENGINE_BRINGUP §9.25), and the shader set in RENDERER.md §5.
- 60 frames a second under Cemu in the runs at ENGINE_BRINGUP §9.18, §9.21 and
  §9.26.

**Emulator caveats.** The engine path needs the build flags in
[docs/BUILD.md](docs/BUILD.md) (three Cemu recompiler/emulator faults are worked
around: [CEMU_RECOMPILER_CR_BUG.md](docs/CEMU_RECOMPILER_CR_BUG.md),
[AUDIO.md](docs/AUDIO.md), ENGINE_BRINGUP §9.12). Under Cemu's default
recompiler with those flags it ran past the spawn in the runs recorded in
[TESTING.md](docs/TESTING.md) §4; `--force-interpreter` is the fallback when a
fault is suspected.

**Open (user play tests, 2026-10-14; items marked fixed have a commit but are
not yet play-tested)**

- Grass detail sprites float indoors and smear into streaks; smoke looks
  similar. Fixed in 1a49640 (an empty dynamic-mesh lock drew stale indices),
  not yet play-tested.
- `d1_trainstation_02` sunbeams drew as black slabs ($additive was ignored by the UnlitGeneric stand-in). Fixed in acbabfb, verified on screen under Cemu, not yet play-tested.
- `d1_canals_01` crashed (IP 0) 0.4 s after spawn: particle sheets (`CSheet`) read the little-endian VTF sheet resource unswapped. Fixed in fc62481, verified under Cemu (3.5 min past spawn, no crash), not yet play-tested.
- The reflection cubemap shows rainbow noise patches. Fixed in f3ee053, not yet play-tested.
- Options pages cannot be entered or selected with the pad. Fixed in 35c733a, not yet play-tested. (§9.26
  opened all five tabs with a scripted pad and left their contents untested.)
- Fonts are misaligned (vgui uses a DejaVu Sans fallback). Fixed in 4ae222d, not yet play-tested.
- The vortigaunt's eyes look wrong. Fixed in 80c624a (EyeRefract shader,
  RENDERER.md §5.9), not yet play-tested.
- No flashlight pass. Open.
- No MP3, so no music ([AUDIO.md](docs/AUDIO.md)). Fixed in 98c889f (minimp3 built), not yet play-tested.
- Queued/threaded rendering is forced off: the launcher appends
  `+mat_queue_mode 0` (`engine_launcher.cpp`; reason in ENGINE_BRINGUP §9.16).
- Breen-screen scan-line overlay (`$texture2`) is missing. Open.
- `$halflambert` is not applied. Open.
- `SetColorMesh` is a no-op. Open.
- Not looked at: levels other than the first two maps, and anything in the
  Options tabs beyond opening them (§9.26).

## How to run the engine path

1. Build ([docs/BUILD.md](docs/BUILD.md)); output `build/engine_port/hl2u.rpx`.
2. Put the content on the card at `sd:/wiiu/hl2u` (under Cemu
   `%APPDATA%\Cemu\sdcard\wiiu\hl2u\`), including `platform/` and the port's
   `assets/gameinfo/gameinfo.txt` (details under "Assets are expected" below).
3. Write `sd:/wiiu/hl2u/hl2u_map.txt`, without a BOM:
   `d1_trainstation_01 engine`. The first word is the map; `engine` selects the
   engine path. Further words on the engine path: `enginepark` (hold inside
   `Sys_InitGame` after `Host_Init`), `padscript <file>`, `cmdscript <file>`,
   `vguimessages`. The remaining words in [TESTING.md](docs/TESTING.md) §4.1
   (`freeze`, `lookat`, `nopvs`, ...) belong to the default path.
4. Run under Cemu with *Debug -> Logging -> OSReport* on. Details, CPU modes and
   test hooks: [TESTING.md](docs/TESTING.md) §4.

## Port status: the default path (kept for A/B)

Building and linking into `hl2u.rpx` today, shared by both paths unless noted:

| Layer | State |
| --- | --- |
| Layer | State |
| --- | --- |
| `mathlib` | Vector/VMatrix/angles etc. SSE intrinsics routed through `common/sse2c.h`, a scalar stand-in for PowerPC. `polyhedron.cpp` still excluded. |
| `tier0` | Platform layer, spew/assert, `g_pMemAlloc`, command line, threading. |
| `tier1` | UtlVector/UtlBuffer, KeyValues, strings, convars, interface registry. |
| `vstdlib` | KeyValuesSystem, cvar registry, thread pool, RNG. |
| `tier2` | fileutils, riff/sound parsing, mesh + render helpers. |
| `vpklib` | VPK packed-store reading. |
| `filesystem` | `filesystem_stdio` mounted on the SD card, VPK support enabled. |
| `bitmap` / `vtf` | Image format conversion and VTF texture loading. |
| `materialsystem` | Material dictionary, VMT parsing, texture manager, render contexts — running on `shaderapiwiiu`. |
| `tier3` | Appsystem glue VGUI sits on (`ConnectTier3Libraries`, the `g_pVGui*` globals). |
| `vgui_surfacelib` | Font rasterisation via freetype (`ppc-freetype`). |
| `vgui2` | Panel/scheme/localisation core. Initialises with a live root panel. |
| `vgui_controls` | The widget set the menu is built from (~66k lines, compiled unmodified). |
| `vguimatsurface` | `ISurface` implemented on the material system. |
| `inputsystem` | Wii U implementation (`platform/wiiu/inputsystem_wiiu.cpp`): VPAD and KPAD, plus the `padscript`/`cmdscript` test hooks. vgui requires it every frame. |
| `engine` | `nilusr_engine` and `nilusr_engine_bootstrap` (host, filesystem, networking, system glue), plus localised `client`/`server` module objects, datacache, studiorender, vphysics (+ IVP): linked into `hl2u` and run by the engine path (ENGINE_BRINGUP §9.13, §9.14). |
| GX2 Backend | **`shaderapiwiiu`** — active backend for both paths. Framebuffer owns the TV render pass; texture manager allocates real `GX2Texture` surfaces including cubemaps; `ImageFormat`→`GX2SurfaceFormat` mapping incl. DXT→BC. Shader loading, fetch shaders, snapshots and draw submission through the material system are real. Render targets, viewports, stencil and rectangle clears exist since R16-R (docs/RENDERER.md §8); dynamic meshes are page chains (§6.5); the back buffer is 1280x720 (§3.5). Not done: the DRC (GamePad screen) is never rendered, MSAA, sampleable depth, readback (RENDERER.md §10) |
| Default path: BSP world rendering | **Loaded and rendered.** Brush geometry, lightmaps, detail textures, displacements, surface lighting from ambient cube and world lights, both 2D and 3D skyboxes, and brush entities, with frustum and PVS culling. |
| Default path: static props | **Models loaded, rendered, and lit.** Models loaded from MDL/VVD/VTX through Valve's own byteswap and studio code, drawn from static meshes uploaded once per model, lit by the leaf ambient cube plus the map's world lights. |
| Default path: map entities & NPCs | **Entities parsed and placed.** Entities read from the entity lump, NPC models placed at their origin and angles, brush entities drawn, trigger/areaportal volumes skipped. Their skeletons pose from a chosen idle (see the animation row). |
| Default path: skeletal animation | **Idle animations playing.** 72-bone characters animating at their own sequence rate. Pose rebuilt every frame at ~1.05 ms per 17 models (§9.15 first measured 0.50 ms), plus ~0.06 ms per animated instance on screen for its own phase. Idle only; each instance plays at a stable per-instance phase offset of the model's shared cycle. |
| Default path: free-fly camera input | **VPAD and KPAD working.** Free-fly camera controlled via left stick (movement), right stick (look), ZL/ZR (vertical), L or R for 4x speed. Pro Controller, Classic Controller, and Wii Remote via KPAD. |
| Valve's gameui hosted | Menu works on both paths (on the engine path the pad moves one item per press, ENGINE_BRINGUP §9.26; no Achievements entry). Options tabs open and draw with a scripted pad; their contents are untested and the user reported Options could not be entered with the pad (fixed in 35c733a, not yet play-tested). |
| Audio | Default path: the port's own AX mixer. Engine path: Valve's mixer on an AX `IAudioDevice`. Both in docs/AUDIO.md. MP3 fixed in 98c889f (minimp3 built), not yet play-tested. |
| Rendering | The material path — bind, snapshot, pass, submit — is real. The port's `IShader`s are inventoried in docs/RENDERER.md §5.10. The 87.6% of 5,205 materials resolving to a real shader was measured by `tools/vmt_shader_census.py` before the sprite, particle, screen-space and eye shaders were added (RENDERER.md §2); not re-measured. |

**M4 (a real HL2 map loaded and a lit frame rendered) was met on the default
path** before the engine path existed; phase history is in
[docs/WORLD.md](docs/WORLD.md) §13. The default path has no game code: no
physics, player movement or AI, and NPCs play a chosen idle only.

`materialsystem` now runs on **`shaderapiwiiu`**, a backend implementing
`IShaderAPI`/`IShaderDevice` that serves both paths.
The backend includes:
- **CGX2Framebuffer** — manages backbuffer and render target lifecycle; implements GPU clear commands
- **CGX2TextureManager** — allocates and tracks GPU textures  
- **CGX2Mesh** — provides dynamic vertex/index buffers for mesh rendering
- **CGX2ShaderManager** — manages shader compilation from offline GFD binaries
- **CGX2RenderState** — converts Source material state to GX2 render-state objects
- **CGX2DrawCall** — provides basic drawing infrastructure for primitives
- **CWiiURenderState** — tracks render state (viewport, clear, raster state)

The bulk of `IShaderAPI`/`IShaderDevice`/`IShaderShadow`/`IHardwareConfigInternal`
(~440 methods) comes from `shaderapiwiiu_stubs.h`, generated by
`tools/gen_shaderapi_stubs/`. Overriding a method in `shaderapiwiiu.cpp` is the
signal that it actually does something. **Regenerate rather than hand-editing**
— the generator runs off the *preprocessed* headers, because large parts of
those interfaces sit behind `_X360`/`DX_TO_GL_ABSTRACTION` conditionals and
parsing raw text yields overrides that override nothing.

An offline shader toolchain exists and is wired into the build:
`tools/latte-assembler/` builds decaf-emu's `latte-assembler` as a host tool
(it was dropped from `wut-tools` and was never in `wut`), verified
byte-identical against wut's reference `.gsh`. CMake assembles every pair in
`shaders/latte/` and embeds the result in the RPX through `tools/bin2c.cmake`,
so shaders ship in the executable rather than off the SD card — the pack file
described in [docs/RENDERER.md](docs/RENDERER.md) arrives when there are enough
of them to warrant one. `tools/gsh_dump.py` disassembles an assembled `.gsh`,
which is the only way to check a shader without a device.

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

Porting notes:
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

Assets are expected at `sd:/wiiu/hl2u` on the SD card: the contents of Steam's
`hl2/` directory, **plus its `platform/` directory copied to
`sd:/wiiu/hl2u/platform/`**.

Both are needed, and the second is easy to miss. A Source install is two search
trees, not one - the mod's own directory and the shared `platform` directory,
which `gameinfo.txt` lists as a game search path. Everything visible in a game
lives in the mod tree, right up until a resource file includes something from
the other one. `hl2/resource/SourceScheme.res` is thirty bytes long and consists
of a single `#base "SourceSchemeBase.res"`, and that file lives in
`platform/resource/`. Without it the scheme still loads and still reports
success - KeyValues treats a missing `#base` as a warning - it just comes back
with no fonts, no colours and no borders.

Third, **`assets/gameinfo/gameinfo.txt` from this repository replaces the
`gameinfo.txt` in `sd:/wiiu/hl2u`** (keep Steam's as `gameinfo_steam.txt` if you
like). Steam's file describes a `hl2/` + `platform/` layout this card does not
have; the port's own file describes the layout it does have, and Valve's
`FileSystem_LoadSearchPaths` builds the search paths from it at startup. Without
it the filesystem group fails to start. Why each line is what it is:
`docs/ENGINE_BRINGUP.md` section 9.12.

Use the **PC** assets, not the Xbox 360 ones: the port reads stock
little-endian formats and byte-swaps them itself, and the 360 files are a
different asset variant (pre-tiled textures, culled mips) that would load
without complaint and render wrong. The `hl2_sound_*` VPKs are mounted and
required for audio via the AX mixer and soundscript system.

`engine_port/nilusr` is **no longer a pristine mirror** — it carries the port
patches. `tools/sync_nilusr_vendor.ps1` overwrites it wholesale and now
requires `-Force` for that reason; diff before accepting a re-vendor.

[docs/RENDERER.md](docs/RENDERER.md) is the design for everything below: how a
Source draw reaches GX2, how snapshots map onto GX2 register objects, how shaders
get authored and packaged without a runtime compiler, and the milestones each of
those unblocks.

Open items of the **default path**, from [docs/WORLD.md](docs/WORLD.md). The
engine path's own open items are in "Port status: the engine path" above.

**Renderer (§10, independent of the world):**
- ~~Render targets~~ — done in the backend (docs/RENDERER.md §8). `WaterWiiU` is still a stand-in (RENDERER.md §10).
- ~~`ComputeVertexFormat`~~ — done: aggregates the formats each pass's shader declares, using the DX9 backend's logic.
- ~~Sub-rect clears and stencil-aware clears~~ — done (RENDERER.md §8.4).
- ~~Reconcile framebuffer resolution (reports 1080p, config hardcodes 720p).~~ Done: the back buffer is 1280x720 on every console (`HL2U_RENDER_HEIGHT`, docs/RENDERER.md 3.5) and everything sizes itself from it.

**Animation and skinning (§9.15.4, §9.12.2):**
- Per-instance animation state — instances now play at a stable hashed phase offset (§9.15.2), but there is still one cycle per model; a real per-entity cycle needs a game DLL.
- Animation blending between sequences (currently locked to one idle per character).
- Sequences chosen from preference list; characters with no recognisable idle stay in bind pose.
- Props displaced by baked root motion (e.g. breen_monitor, blastwindow) — an open design question.

**Geometry (§9.6, §9.8.4):**
- Displacement neighbour stitching to eliminate seams between adjacent displacements of differing power.
- Displacements use one flat normal per displacement rather than per-vertex normals.
- `sky_camera` `fogblend` (second fog colour mixed in by view direction; `use_angles` only sets that direction and, as in Source, does not rotate the sky view).

**Lighting (§9.14.5):**
- Per-leaf ambient light lists for props (currently linear scan with early-out).
- Spotlights light as omnidirectional spill; the cone is not applied.
- A few props still fall back to grey when their leaf has no ambient sample.
- Leaf-ambient version 1 maps store multi-sample leaves; currently collapsed to one sample per leaf.

**Menu and host (§8.7.11):**
- `getcwd` path handling for UI settings persistence.
- Game title above the menu not displaying.
- Clear cost has not been split between `wiiu::beginFrame` and `IMaterialSystem::BeginFrame`.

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

Produces `hl2u.rpx` (run in [Cemu](https://cemu.info/)) and `hl2u.wuhb` (a
Homebrew Launcher bundle; no doc records a run on real hardware). Then see
"How to run the engine path" above.
