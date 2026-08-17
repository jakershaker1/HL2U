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
| GX2 Backend | **`shaderapiwiiu`** — active backend with framebuffer, texture, mesh, shader, and render-state layers. GPU clear commands implemented. Render state tracking ready for GX2 translation. Basic draw infrastructure in place. |
| Rendering | GX2 via `WHBGfx` — per-frame clear on TV + GamePad. Material system initialized. Vertex/mesh buffers allocated. Shader manager for offline compilation. Ready for state binding + draw calls. |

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

The actual GX2 GPU clear commands are now issuing, making the screen show the
animated clear color. Shader compilation, state object binding, and actual draw
calls are scaffolded and ready for the next implementation pass.

Not started: offline shader compiler (GFD format), full render-state object mapping,
actual GPU draw calls, `vgui2`, `gameui`, engine/client/server.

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

Assets are expected at `sd:/wiiu/hl2u` on the SD card.

`engine_port/nilusr` is **no longer a pristine mirror** — it carries the port
patches. `tools/sync_nilusr_vendor.ps1` overwrites it wholesale and now
requires `-Force` for that reason; diff before accepting a re-vendor.

Next steps:
1. **Shader compilation pipeline** — Implement offline shader compiler to convert
   Source HLSL → GFD format for Wii U. This is the critical path blocker for
   any actual GPU rendering.
2. **GPU draw call implementation** — Wire up the mesh renderer to issue actual
   GX2DrawIndexed commands after shader/state binding.
3. **Render state object binding** — Convert Source blend/depth/raster state
   to GX2 render-state objects and apply during draw calls.
4. **Texture surface mapping** — Convert VTF textures to GX2 surfaces with proper
   tiling and format conversion.
5. **Vertex attribute handling** — Map Source vertex formats to GX2 vertex buffer
   attributes and shader input layout.
6. **Game engine initialization** — Bring up the Source engine, client/server DLLs,
   and VGUI for the actual menu and game rendering.
7. Add HL2 game logic and assets following legal constraints.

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
