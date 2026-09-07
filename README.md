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
| `inputsystem` | Minimal Wii U stub (`platform/wiiu/inputsystem_wiiu.cpp`) — vgui requires it every frame. |
| `engine bootstrap` | `nilusr_engine_bootstrap` compiles the non-rendering host, filesystem, networking, and system glue for Wii U; it is compile-only until the client/server module boundary is ported. |
| GX2 Backend | **`shaderapiwiiu`** — active backend. Framebuffer owns the TV render pass; texture manager allocates real `GX2Texture` surfaces including cubemaps; `ImageFormat`→`GX2SurfaceFormat` mapping incl. DXT→BC. Shader loading, fetch shaders, snapshots and draw submission through the material system are all real. Render targets are the main gap — `SetRenderTarget` only ever binds the back buffer. |
| Rendering | **Lit, textured, skinned geometry with real HL2 materials.** The material path — bind, snapshot, pass, submit — is real. Lightmapped world surfaces with detail textures, models with an ambient cube, directional lights, rigid and weighted skinning, and cubemap reflections. 87.6% of the game's 5,205 materials resolve to a real shader. |

**Current milestone (M5, models — verified on device; M4 awaits a map):** the
port boots to a stable render loop and draws real HL2 materials. Startup runs
platform → tier0 → tier1 → filesystem (real SD I/O) → material system → GX2
device → VGUI root panel, then every frame renders a test scene: lightmapped
world surfaces with detail textures, a reflective lit cube, skinned geometry,
translucent and fogged quads, and VGUI panels with text.

Everything in that scene is a test rather than a demo, and each one is designed
so that the wrong answer looks different from the right one rather than merely
worse. Skinning is verified by drawing the same strip weighted and rigid side
by side, where the weighted seam has to move exactly half as far. Detail
textures and reflections are verified by nulling their contribution and
measuring the *variance* of the difference, because a sampler stuck on a
constant would shift a surface uniformly and still look plausible. See
[docs/TESTING.md](docs/TESTING.md#5-what-success-looks-like) for how to read the
result, and [docs/RENDERER.md](docs/RENDERER.md) for the milestones and the
integration surface the engine will need (§10.1).

The renderer has never rendered a BSP: there is no BSP loader yet, so M4's
acceptance — "a loaded map renders recognisably, lit" — is unmet even though
the shaders it needs are built and verified against Valve's own content.
[docs/WORLD.md](docs/WORLD.md) is the plan for closing that: how much of the
engine to bring up, and the phases from BSP bytes to a lit frame.

`materialsystem` now runs on **`shaderapiwiiu`**, a backend implementing
`IShaderAPI`/`IShaderDevice` that is the foundation for real GX2 rendering.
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

Not started: HL2 content mounting (VPK search paths), retiling textures on
upload for sampling throughput, real Source shaders, `gameui`,
engine/client/server.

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
  `vtf.cpp` and `filesystem/packfile.cpp`; BSP/MDL/VVD/VTX will need the same
  pass when the engine layer lands.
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
  a minimal stub and the right home for VPAD/WPAD input later.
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

Use the **PC** assets, not the Xbox 360 ones: the port reads stock
little-endian formats and byte-swaps them itself, and the 360 files are a
different asset variant (pre-tiled textures, culled mips) that would load
without complaint and render wrong. The `hl2_sound_*` VPKs are not mounted -
there is no audio path yet - so they can be left off the card.

`engine_port/nilusr` is **no longer a pristine mirror** — it carries the port
patches. `tools/sync_nilusr_vendor.ps1` overwrites it wholesale and now
requires `-Force` for that reason; diff before accepting a re-vendor.

[docs/RENDERER.md](docs/RENDERER.md) is the design for everything below: how a
Source draw reaches GX2, how snapshots map onto GX2 register objects, how shaders
get authored and packaged without a runtime compiler, and the milestones each of
those unblocks.

Next steps, in dependency order:

1. ~~**Write the shaders.**~~ Done for bring-up: `shaders/latte/debug_pos_col.{vsh,psh}`
   assemble at build time and are embedded in the RPX. Real Source shaders
   (`UnlitGeneric` first) are milestone M2 — see
   [docs/RENDERER.md](docs/RENDERER.md) section 5.
2. **Draw submission through the material system.** `gx2_program.cpp` builds
   fetch shaders and `gx2_debugdraw.cpp` submits geometry, but only on a direct
   path. The material system's route — `Bind`/`TakeSnapshot`/`BeginPass`/
   `RenderPass`, with `CGX2Mesh::Draw` handing control to the material system
   rather than drawing — is still stubbed. This is the bulk of M2.
3. **Vertex attribute mapping.** `CGX2Mesh` currently allocates a fixed superset
   layout (`GX2_VERTEX_STRIDE`) and points every `VertexDesc_t` field at real
   memory. Map Source's `VertexFormat_t` to real GX2 attribute streams.
4. **Texture tiling on upload.** Allocation, sizing and format mapping are done;
   `UploadTextureData` still `memcpy`s linear data into a
   `GX2_TILE_MODE_DEFAULT` surface. Needs tiling, or a linear tile mode.
5. **Render state binding.** Convert Source blend/depth/raster state to GX2 and
   apply it per draw (`gx2_renderstate.cpp` is scaffolded).
6. **Mount HL2 content.** `LoadSchemeFromFile` fails until then, so vgui has no
   fonts or colours. This also first exercises VPK mounting and VTF loading at
   scale — expect the material/texture paths that were routed around during
   bring-up (see the `ModInit` note in `main.cpp`) to need real fixes.
7. **`gameui`** and the engine/client/server layers, for an actual menu.
8. Add HL2 game logic and assets following legal constraints.

Known deferred issues:
- `main.cpp` deliberately skips `ModInit()`/`UpdateConfig()`; both funnel into a
  full material reload that is unsafe with zero content mounted. Revisit at
  step 6.
- **The standard textures need forcing into existence.** `white`, `black`,
  `grey`, flat-normal and the fullbright lightmap come from
  `CMaterialSystem::AllocateStandardTextures`, which is private and reachable
  only from the device-restore and config-update paths this port skips. The
  public route is `EndLightmapAllocation()`, which calls it — that is what the
  engine does at level load, so `main.cpp` does the same after `SetMode`.
  Without it `m_WhiteTextureHandle` stays invalid, and a sampler with nothing
  bound does not read white: GX2 keeps whatever texture that unit last held,
  so every VGUI fill comes out modulated by a stray texel of an unrelated
  image.
- `GX2Framebuffer` reports the real TV surface (1080p under Cemu) while
  `main.cpp` hardcodes 720p in the config; reconcile before laying out UI.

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
