# Renderer and Shader Plan

How HL2U gets from Source's material system to a drawn frame on GX2: the
design of `materialsystem/shaderapiwiiu` and the port's shaders
(`materialsystem/shaderwiiu`). Sections 1-8 began as a plan and now describe
what is built; §9 keeps the bring-up lessons; §10 lists traps and open
rendering items; §12-§18 are the 60 fps work (CPU/GPU pipelining, threading,
per-draw CPU cost), whose hardware results are in
[HARDWARE_TEST.md](HARDWARE_TEST.md) §10-§11.

Read [README.md](../README.md) for the port's overall state and
[TESTING.md](TESTING.md) for how to run what you build.

> **Status (2026-12-12).** The backend serves **Valve's own renderer** on the
> engine path (the word `engine` in `hl2u_map.txt`) and the port's
> default-path world renderer ([WORLD.md](WORLD.md)). It has render targets,
> viewports, scissor and stencil (§8), fast-clip planes (water reflection and
> refraction, §5.12), the unshadowed flashlight (§5.11), the GamePad screen
> (§3.4), dynamic-mesh page chains (§6.5), vertex formats computed from the
> passes, a 1280x720 back buffer (§3.5) and the shader set in §5.10. It runs
> on the console; `hl2u_gpu_pipeline 1` (§12) is the default.

---

## 1. The one thing to understand first

**The material system is the renderer. `shaderapiwiiu` is a state-and-submit
layer that gets called back into.** Almost every mistake available here comes
from forgetting that and trying to draw from the place that looks like it draws.

A Source draw is a callback sandwich. Following it once, with real symbols, is
worth more than any amount of prose:

```
IMesh::Draw()                                    gx2_mesh.cpp:354      <- looks like the draw
  ShaderUtil()->OnDrawMesh(...)                  ishaderutil.h:102       queue/instrumentation veto
  ShaderAPI()->DrawMesh( this )                  shaderapidx8.cpp:3898   records mesh, commits vertex decl
    IMaterialInternal::DrawMesh()                imaterialinternal.h:84
      CShaderSystem::DrawElements()              shadersystem.cpp:1572
        g_pShaderAPI->SetDefaultState()
        g_pShaderAPI->BeginPass( snapshot )
        IShader::DrawElements()                  the shader: binds textures + constants
          CBaseShader::Draw()                    BaseShader.cpp:220
            CShaderSystem::DrawSnapshot()        shadersystem.cpp:1708
              g_pShaderAPI->RenderPass( i, n )   shaderapidx8.cpp:9874
                pRenderMesh->RenderPass()        <- THE DRAW HAPPENS HERE
```

So `CGX2Mesh::Draw()` must **not** call `GX2DrawIndexedEx`. It hands control to
the material system, which runs one `IShader::DrawElements` per pass, and each
pass calls back into `RenderPass()` — which is where fetch shader, attribute
buffers, uniforms and `GX2DrawIndexedEx` belong. A multipass material draws the
same mesh two or three times with different state; a mesh that drew itself would
draw it once, with the state of whichever pass happened to be last.

The same interface is used in two distinct modes, and every `IShader` method
branches on which:

| Mode | Who is called | What it does |
|---|---|---|
| **Snapshotting** | `IShaderShadow` | Describes static state (blend, depth, shader programs, vertex format) for one pass. Ends in `TakeSnapshot()`, which returns a `StateSnapshot_t`. Happens once per material/modulation combination. |
| **Dynamic** | `IShaderDynamicAPI` | Per draw: bind textures, set constants, `Draw()`. Happens every frame. |

`shaderapiwiiu` implements both. The snapshot half is where GX2's register-object
API earns its keep — see §4.

---

## 2. Current state

| Piece | File | Real? |
|---|---|---|
| TV render pass, clear, present | `gx2_framebuffer.cpp`, `gx2_frame.cpp` | Yes — TV, plus the GamePad (§3.4); pipelined present (§12) |
| `ImageFormat` → `GX2SurfaceFormat` | `gx2_format.cpp` | Yes, incl. DXT→BC |
| Texture alloc / upload / free | `gx2_texture.cpp` | Yes — mip chains, sub-rect blits, and all six cubemap faces. `LINEAR_ALIGNED`, so source data uploads untiled (§7.1) |
| Sampler cache | `gx2_sampler.cpp` | Yes — built on demand, keyed on filter/clamp |
| Vertex/index buffers, `VertexDesc_t` | `gx2_mesh.cpp` | Yes — fixed 160-byte superset vertex, three-slice ring for dynamic geometry |
| Program = VS + PS + fetch shader | `gx2_program.cpp` | Yes — loads a GFD, resolves attributes by name, builds and flushes a fetch shader |
| Program cache | `gx2_programcache.cpp` | Yes — keyed on (name, static index, dynamic index); a miss draws magenta rather than nothing (§5.4) |
| Snapshots / shadow state | `gx2_shadowstate.cpp` | Yes — logical state in, GX2 register objects out, deduped. Includes polygon offset |
| Draw submission via the material system | `shaderapiwiiu.cpp`, `gx2_mesh.cpp` | Yes — `Bind`/`TakeSnapshot`/`BeginPass`/`RenderPass` |
| Shader constants, matrix stacks | `shaderapiwiiu.cpp` | Yes — 256 vec4 shadow files (VS and PS) with dirty ranges |
| Lighting | `shaderapiwiiu.cpp` | Ambient cube, up to four directional lights, world-space model matrix |
| Skinning | `shaderapiwiiu.cpp`, `vertexlit*.vsh` | Rigid one-bone and weighted three-bone, selected by the dynamic index |
| Fog | `shaderapiwiiu.cpp` | Linear, incl. `LINEAR_BELOW_FOG_Z` by the `*_hf` programs, `FogMaxDensity`, and each pass's `FogMode` / `$nofog` (§4.2) |
| The port's own `IShader`s | `materialsystem/shaderwiiu/` | See §5.10 for the full inventory (the original list here was the M4-era subset) |
| Shader coverage | — | **87.6%** of the game's 5,205 materials resolved to a real shader when `tools/vmt_shader_census.py` last ran for this table; the sprite, cable, particle, screen-space, eye and teeth shaders (§5.7-§5.9) have been added since and the figure was not re-measured. Every registered shader is listed in §5.10 |
| Batch limits | `shaderapiwiiu.cpp` | 8192 vertices / 32768 indices, reported through `GetMaxVerticesToRender` / `GetMaxIndicesToRender` |
| Render targets, viewports, stencil | `gx2_framebuffer.cpp`, `gx2_texture.cpp`, `shaderapiwiiu.cpp` | Yes (§8) — colour targets, D24S8 depth-stencil surfaces, `SetRenderTarget[Ex]`, real viewports and scissor, `CopyRenderTargetToTexture[Ex]`, rectangle clears, dynamic stencil and `ClearBuffersObeyStencil[Ex]`. One colour target at a time; no MSAA, no sampleable depth |
| ~280 other `IShaderAPI` methods | `shaderapiwiiu_stubs.h` | Inert defaults. Roughly half are capability queries or fixed-function paths where a stub *is* the right answer (§2.1) |
| Offline assembler | `tools/latte-assembler` | Built, verified byte-identical against wut's reference `.gsh`. Wired into CMake |
| Shader disassembler | `tools/gsh_dump.py` | Yes — the only check available without a device. Walks the CF program rather than scanning for it |
| Material census | `tools/vmt_shader_census.py` | Reads the VPKs host-side and tallies which shader each material names |
| Valve shader C++ (`stdshaders`) | vendored, 745 files | **Not compiled** — but see §5 |

### 2.1 What the remaining stubs are

The count on its own is misleading. Of roughly 280 unimplemented methods:

- **~64 are capability queries.** `SupportsMSAAMode`, `SupportsFetch4`,
  `GetHDRType`, `MaxUserClipPlanes`. A stub returning "no" is the correct
  answer for this hardware, not a gap.
- **~35 are fixed-function legacy.** `Color3f`, `TexGen`, `Ortho`, `Rotate`,
  `CustomTextureStages` — DX7-era paths that never execute once drawing goes
  through shaders.
- **~25 are debug, PIX and threading no-ops**, correct as no-ops in a
  single-threaded renderer.

A few more are stubs *by design* rather than by omission.
`VertexShaderVertexFormat` does nothing because this backend uses one fixed fat
vertex layout, which is why a bone index reaches the GPU even though no format
declares it. `CullMode` and the dynamic `FogMode` are stubbed because culling
arrives through the shadow state's `EnableCulling` and fog through `SceneFogMode` —
both work.

> **`VertexShaderVertexFormat` doing nothing has a cost worth knowing.** Because
> every field exists in the layout whether or not a shader declares it, a field
> the declared format omits is still *fetched* — it just has no defined value,
> since `CGX2Mesh::Lock` hands out memory it does not initialise. A shader that
> declares more than its caller writes therefore reads stale bytes from earlier
> draws rather than getting a zero or a compile error. That is exactly how the
> sky became a multi-coloured test pattern (WORLD.md §9.11.1). The rule that
> follows: a shader must declare `VERTEX_COLOR` only when the material actually
> uses vertex colour, and select a combo whose attribute table substitutes a
> constant (`GX2_SEL_MASK(SEL_1, ...)`) when it does not.

What is genuinely missing, by feature: readback (`ReadPixels`; the debug
kit's screenshots read the colour buffer directly), HDR/sRGB/tonemapping,
shadow-depth textures, morph and flex streams (`SupportsStreamOffset` false,
so studiorender flexes in software; HARDWARE_TEST.md §11), occlusion queries
(glows fall back to a trace), and separate-alpha blending. User clip planes
are done as Valve's fast-clip oblique projection (`EnableFastClip`,
`MaxUserClipPlanes` 0).

---

## 3. Frame architecture

### 3.1 Ownership

`WHBGfx` owns the scan buffers, the TV/DRC colour+depth surfaces and the two
context states. `wiiu::init()` calls `WHBGfxInit()` before the material system
exists, so `CGX2Framebuffer` **borrows** those pointers and must never free them.
That stays true.

### 3.2 The frame, as it should end up

```
wiiu::beginFrame()                  WHBGfxBeginRender()
  materials->BeginFrame()
    IShaderAPI::BeginFrame()        -> WHBGfxBeginRenderTV(), GX2SetContextState(TV),
                                       GX2SetViewport/GX2SetScissor from the real surface
    ... engine/vgui draw calls ...
  materials->EndFrame()
    IShaderAPI::EndFrame()          -> WHBGfxFinishRenderTV()
  [DRC pass]                        -> see 3.4
wiiu::endFrame()                    WHBGfxFinishRender()   (flip)
```

On the engine path `IShaderDevice::Present()` owns the swap (WHB's
finish/begin render, or the pipelined version of §12); the default path's
`main.cpp` still drives `wiiu::beginFrame`/`endFrame` itself. Never both:
two places calling finish-render is a hang, not a glitch.

### 3.3 Clears

`GX2ClearColor` / `GX2ClearDepthStencilEx` clear the **whole surface** and
**reset the context state**. `CGX2Framebuffer::RestoreContextState()` already
handles the second half; the first half is a problem HL2 hits immediately. The
engine clears sub-rectangles constantly (viewports, 3D skybox, split rendering)
and calls `ClearBuffersObeyStencil`.

There are therefore two clear paths, and the backend needs both:

- **Full-surface, no stencil test** → `GX2ClearColor` + restore context state.
- **Anything else** (scissored, stencil-obeying, colour-only, depth-only) → draw
  a full-screen quad with a trivial `clear` shader and the right
  depth/stencil/colour-mask state. The DX9 backend does the same thing;
  `BufferClearObeyStencil` is a real shader in `stdshaders`.

Both exist (§8.4). A clear whose viewport covers the surface uses the GX2
clear; anything smaller, and `ClearStencilBufferRectangle`, draws a quad with
the backend's own clip-space program; `ClearBuffersObeyStencil[Ex]` draws
Valve's `BufferClearObeyStencil` material through the material system.

### 3.4 The DRC (gamepad screen)

`Present` blits the TV image onto the DRC (a mirror) in menus, during loads
and with no local player. In game the DRC shows Valve's weapon-selection HUD
(`CHudWeaponSelection`, PC layout) painted a second time each frame into a
render target 3/4 of the back buffer's size (`src/engine/drc_panel.cpp`), which
`Present` scales to the DRC. Every slot is open there, so all the weapons the
player holds are shown; tapping one selects it (touch, TESTING.md). The TV's
HUD is unchanged.

### 3.5 Resolution

**The port renders into a 1280x720 back buffer** (2026-10-06), whatever
the console's TV output is. One switch: `HL2U_RENDER_HEIGHT` in
`engine_port/include/platform_wiiu.h`, 720 by default, 1080 to follow a 1080
console again.

GX2's TV *render* mode is independent of the *scan* mode - a buffer set with
`GX2_TV_RENDER_MODE_WIDE_720P` is scaled to the output by the console.
`WHBGfxInit()` chooses the render mode from `GX2GetSystemTVScanMode()` and
takes no parameters, so the image is linked with
`-Wl,--wrap=GX2GetSystemTVScanMode` and `platform_wiiu.cpp` answers 720p where
the console says 1080i/p. WHBGfx then builds its scan, colour and depth buffers
at 1280x720 and keeps owning them (and their ProcUI foreground handling); the
backend still borrows them, D24S8 overlay included (3,686,400 bytes).

Everything else already asked one place - `wiiu::getTVSize()`, i.e. that
colour buffer - so it all follows without further changes: `main.cpp`'s mode
set, the engine's videomode (`sys_getmodes.cpp`), `GetBackBufferDimensions`,
the viewport, vgui's layout and every full-frame render target.
`IShaderDeviceMgr::GetModeInfo` was the one literal and now reports the buffer.

Measured under Cemu (console scan mode 1080p, log line `HL2U: back buffer
1280x720`): `d1_trainstation_01` and `background01` render and lay out
correctly; the port's own path has the same memory checkpoints and the same
frame time as at 1080p (18.9 vs 19.2 ms - those are CPU milliseconds, and an
emulated GPU is not fill-bound, so this says nothing about hardware); on the
engine path the well-known render targets drop from 55.7 MB to 25.5 MB (§8.6).
On the console the 720p buffer is scaled to the TV mode (captured at 1080p,
HARDWARE_TEST.md 9.5). Not verified: a 480 console.

---

## 4. State model: snapshots are GX2 register objects

Do **not** port `CTransitionTable` from `shaderapidx9`. It exists because D3D9
state changes were expensive and had to be diffed pairwise; that is ~4k lines
solving a problem GX2 does not have.

GX2's register API is a near-exact match for Source's snapshot concept:

```c
GX2InitBlendControlReg( &reg, target, srcColor, dstColor, colorOp, ... );  // build once
GX2SetBlendControlReg( &reg );                                            // replay cheaply
```

Every state family has this `GX2Init*Reg` / `GX2Set*Reg` pair: `BlendControl`,
`DepthStencilControl`, `StencilMask`, `PolygonControl`, `PolygonOffset`,
`AlphaTest`, `TargetChannelMask`, `ColorControl`, `Scissor`.

So:

```cpp
struct ShadowState_t                 // POD, hashable, comparable with memcmp
{
    GX2DepthStencilControlReg m_DepthStencil;
    GX2BlendControlReg        m_Blend;
    GX2ColorControlReg        m_ColorControl;
    GX2PolygonControlReg      m_PolyControl;
    GX2TargetChannelMaskReg   m_ChannelMask;
    GX2AlphaTestReg           m_AlphaTest;
    // program + layout identity
    ShaderKey_t               m_VertexShader;   // name id + static index
    ShaderKey_t               m_PixelShader;
    VertexFormat_t            m_VertexFormat;
    uint32_t                  m_nSamplerEnableMask;
    bool                      m_bSRGBWrite;
    ...
};
```

- `IShaderShadow::*` setters write into a scratch `ShadowState_t`.
- `TakeSnapshot()` hashes it, dedups against a `CUtlVector<ShadowState_t>`, and
  returns the index as `StateSnapshot_t`.
- `BeginPass( snapshot )` records the index.
- `RenderPass()` replays the registers, binds shaders / fetch shader / textures /
  uniforms, and draws.

Replaying every register every pass is correct, and is the right first
implementation — GX2 setters append PM4 packets to a command buffer, they do not
stall. Add a "same snapshot as last time, skip the block" guard when profiling
says so, and not before.

### 4.1 Source → GX2 state mapping

| `IShaderShadow` | GX2 |
|---|---|
| `EnableDepthTest`, `EnableDepthWrites`, `DepthFunc` | `GX2InitDepthStencilControlReg` |
| `EnableStencil`, `StencilFunc/PassOp/FailOp/DepthFailOp` | same reg (front + back) |
| `StencilMask`, `StencilWriteMask`, `StencilReference` | `GX2InitStencilMaskReg` (+ ref in the DS reg) |
| `EnableBlending`, `BlendFunc`, `BlendOp`, `*SeparateAlpha` | `GX2InitBlendControlReg` per target |
| blend enable bitmask | `GX2InitColorControlReg` |
| `EnableColorWrites`, `EnableAlphaWrites` | `GX2InitTargetChannelMasksReg` |
| `EnableAlphaTest`, `AlphaFunc` | `GX2InitAlphaTestReg` — Latte still has fixed-function alpha test, use it |
| `EnableCulling`, `CullMode`, `PolyMode` | `GX2InitPolygonControlReg` (front face, cull front/back, fill/line) |
| `EnablePolyOffset` | `GX2InitPolygonOffsetReg` |
| scissor (dynamic) | `GX2SetScissor` |
| `EnableSRGBWrite` | colour-buffer format (`*_SRGB` variant), not a per-draw toggle |
| `EnableSRGBRead(sampler)` | texture surface format — see §7.4 |
| `FogMode` | **no fixed-function fog on Latte.** Shader-side, from `cFogParams` (c16). Source's dx9 shaders already do this |
| `EnableLighting`, `EnableSpecular`, `OverbrightValue`, `CustomTextureStages`, `TexGen` | fixed-function leftovers from the dx6/dx8 era. Ignore — nothing at dx9 level calls them |

---

### 4.2 Fog: the scene's and the pass's (2026-12-26)

The scene's fog (mode, colour, start, end, maximum density) is dynamic state.
What a pass fogs towards is part of its snapshot: `IShaderShadow::FogMode`,
`ShadowState_t::m_nFogMode`. `CommitFog` combines the two as
`CShaderAPIDx8::ApplyFogMode` does: no fog for `SHADER_FOGMODE_DISABLED`, black
for additive passes, 128 grey or white for the modulating ones, otherwise the
scene's colour.

- The backend's default is the scene's fog, not Valve's "disabled": most of the
  port's shaders never name a mode. `$nofog` reaches those through
  `CBaseShader::SetInitialShadowState`.
- `c16` is `( end, 1/(end - start), 1 - maxdensity )`. Every fogging vertex
  program clamps its factor to `[c16.z, 1]`.

**The blend** (2026-12-27, `tools/latte_fog.py`) is Valve's `BlendPixelFog`:
range fog squares its factor, height fog does not, and the colours mix in linear
light (gamma 2.0 here). `CommitFog` puts 1 in pixel `C0.w` for range fog and 0
for height fog. The generators call the helper; run as a script it converts a
hand-written program that still ends in the plain lerp. The flashlight passes use
the same factor with a black fog colour. Before this the factor was blended
linearly in gamma, which made the middle distance too hazy in every game. The
cost on the console's GPU has not been measured.

Height fog (`MATERIAL_FOG_LINEAR_BELOW_FOG_Z`, set while the underwater world is
drawn into the water's refraction target) has its own programs: the `*_hf`
twins of the lightmapped, world-vertex-transition and vertex-lit families, made
by `tools/gen_heightfog_programs.py` and picked by `RenderPass` in that fog mode
only, so ordinary scenes pay nothing. They compute Valve's `CalcWaterFogAlpha`
per pixel (pixel C31 = eye height above the water, 1 / fog range), blend to the
fog colour in linear light and write the fog to the target's alpha in opaque
passes; alpha writes are masked off for every other pass. Rerun the generator
after changing a source program, and after `gen_selfillum_programs.py`.
Programs without a twin (unlit, eyes, sprites, translucent and so on) keep
distance fog there and write no depth.

Until this, `FogMode` was a stub and every surface took the scene's fog. The sky
faces are all `$nofog`; in Episode Two's `ep2_outland_10a` the 3D skybox's fog
painted the whole sky one flat colour.

---

## 5. Shaders

### 5.1 The actual problem

Latte has no runtime compiler. Source ships shaders as DirectX bytecode inside
`.vcs` files. Neither fact is negotiable, so shader binaries have to be produced
offline, by us, in Latte microcode.

What *is* negotiable — and this is the load-bearing discovery — is how much of
Valve's shader layer gets reused. A Source "shader" is two halves:

1. **The C++ half** (`stdshaders/*.cpp`): parameter declarations, defaults,
   fallback chains, per-pass state, which constant register gets which value,
   modulation handling. 745 vendored files, plain C++, **compiles as-is**.
2. **The HLSL half** (`stdshaders/*.fxc` → `.vcs`): the microcode. Unusable here.

Between them sit the **combo index headers** (`stdshaders/fxctmp9/*.inc`, 384 of
them, vendored). They are the ABI: `unlitgeneric_vs20_Static_Index` turns combo
booleans into an integer, and the C++ half calls

```cpp
pShaderShadow->SetVertexShader( "unlitgeneric_vs20", vshIndex.GetIndex() );
pShaderAPI->SetVertexShaderIndex( dynIndex.GetIndex() );
```

**That is the entire contract the backend has to satisfy: given a name, a static
index and a dynamic index, produce a program.** Everything else about a Source
shader — what it means, which registers it reads, how many passes it needs — is
already written, already vendored, and already compiles.

Also vendored: the `.fxc` HLSL sources themselves, plus `common_vs_fxc.h` and
`common_ps_fxc.h` which define the standard constant layout. So even when writing
a shader from scratch, the reference implementation and its exact register
contract are sitting in the tree.

### 5.2 Three ways to produce microcode

| | Approach | Cost | Fidelity | Verdict |
|---|---|---|---|---|
| **A** | Hand-write Latte assembly, assemble with `tools/latte-assembler` | Low per shader, brutal at scale | Whatever you write | **Use for M1–M2** |
| **B** | Small IR + emitter in-tree ("shadergen") producing Latte assembly from a readable description | One-time tool investment, then cheap per shader | Whatever you write | **Use from M3 on** |
| **C** | `.vcs` reader + DX9 (SM2/3) bytecode → Latte translator | Large tool, weeks | Exact — every combo, correct by construction | The parity path, not the bring-up path |

**Recommendation: A → B, with C as a later fidelity option.** *As built:*
A for the bring-up shaders, then a form of B: Python generators
(`tools/gen_*_programs.py`) that emit Latte assembly for a shader family's
combos from a hand transcription of Valve's HLSL. C was never needed.

Reasoning. (A) is unavoidable for M1 anyway — you need one known-good hand-written
pair to prove the loader, fetch shader and draw path before any generator is
trustworthy. (B) pays for itself around the fifth shader: Latte assembly requires
hand-declaring `NUM_GPRS`, `SPI_VS_OUT_ID` and `SQ_VTX_SEMANTIC` tables and
packing ALU groups into x/y/z/w/t slots, and every one of those is a
silent-corruption bug when wrong. A generator that emits one ALU instruction per
group — legal, just not optimal — deletes that entire class of bug. (C) is
genuinely attractive because Source sets constants *by register number*, so a
bytecode-faithful translation inherits correct constant semantics for free; but
it only pays off when you want all ~1500 combos, and by then the port needs to be
running.

### 5.3 What a shader source actually looks like

`latte-assembler` takes assembly with GFD metadata in comments (see
`tools/latte-assembler/resources/example_shader.vsh` in the decaf checkout):

```
; $MODE = "UniformRegister"
; $ATTRIB_VARS[0].name = "aPosition"
; $ATTRIB_VARS[0].type = "Float4"
; $ATTRIB_VARS[0].location = 0
; $SQ_PGM_RESOURCES_VS.NUM_GPRS = 3
; $NUM_SPI_VS_OUT_ID = 1
; $SPI_VS_OUT_ID[0].SEMANTIC_0 = 0
; $NUM_SQ_VTX_SEMANTIC = 2
...
00 CALL_FS NO_BARRIER
01 EXP_DONE: POS0, R2.xyzw
02 EXP_DONE: PARAM0, R1.xyzw NO_BARRIER
END_OF_PROGRAM
```

`$MODE = "UniformRegister"` is the important line — see §5.5.

Build integration: sources live in `shaders/latte/`, a CMake custom command runs
`tools/bin/latte-assembler assemble --align --vsh X.vsh --psh X.psh out.gsh` per
pair. *As built*, every assembled program is embedded in the RPX
(`tools/bin2c.cmake`, BUILD.md "Shaders"), so the pack below was never made.
The plan was to pack them into one archive rather than ship them loose (SD
I/O is slow and HL2 will want hundreds of programs):

```
shaders/latte/*.vsh|*.psh  --[latte-assembler]-->  *.gsh  --[pack]-->  hl2u_shaders.gsp
                                                                        |
                                            sd:/wiiu/hl2u/shaders/hl2u_shaders.gsp
```

`.gsp` = header + sorted table of `(nameHash, staticIndex, dynamicIndex, offset,
size)` + concatenated GFD blobs. One `fopen`, one read of the table, blobs read
on demand. Fields written big-endian, which is native here.

**Read ports: a rule only the console enforces (a9b2b3b8).** Real Latte
reads an ALU group's operands through limited read ports: one GPR per
(cycle, channel) as the slot's `BANK_SWIZZLE` says, and two constant-file
ports, each one address and one channel pair (the R700 rules; Mesa's
`r600_asm.c`). latte-assembler encodes whatever the source says and Cemu
ignores read ports, so a group that breaks the rule runs right on Cemu and
reads wrong operands on the console (props lit white, bump-lit bodies wrong,
reflections off: 89 groups in 36 programs when found). Every program must
pass `tools/latte_readport_check.py`, which picks a legal bank swizzle,
splits a group where none exists, and sets `USES_WATERFALL` on clauses that
index constants by AR (bone palettes). The program generators run it on what
they write; check a hand-written `.vsh`/`.psh` with it before committing.
The start-up GPU self-test (`gx2_gpudebug.cpp`, `HL2U: gpu-selftest:`) reads
back 21 draws on the console (Cemu does not write targets back).

### 5.4 Runtime: name + index → GX2 shader group

`CGX2ShaderManager` grows a resolver:

```cpp
// key: 64-bit  { nameHash:32, staticIndex:16, dynamicIndex:16 }
GX2ShaderGroup* Resolve( const char *pszName, int nStatic, int nDynamic );
```

- Hash map, not the current linear scan — this is called per draw.
- Load with `WHBGfxLoadGFDShaderGroup`: it allocates 256-byte-aligned memory,
  copies the program in and invalidates properly. Do not hand-roll that.
- **Miss policy:** return a magenta debug program and log the key **once** per
  unique key. A missing combo must be loud on screen and quiet in the log; a
  per-frame log line turns a missing shader into a 10-second frame and hides the
  next bug.
- Each shader's manifest declares which combo bits produce distinct programs and
  which fold into a uniform. During bring-up most fold: a `.gsp` with 6 programs
  for `lightmappedgeneric_vs20` beats one with 400 nobody wrote.

The existing `CreateVertexShader(IShaderBuffer*)` path stays — it is the "someone
handed us bytes" entry — but `SetVertexShader(name, index)` is the one that
carries the port.

### 5.5 Constants: uniform-register mode maps 1:1 onto Source

Latte's `UniformRegister` mode exposes an ALU constant file of 256 `vec4` per
stage, indexed exactly like DX9's `c0..c255`. Source's assignment lives in
`public/materialsystem/ishadersystem_declarations.h` and
`stdshaders/common_vs_fxc.h`:

| Register | Contents | Set by |
|---|---|---|
| c1 | `cConstants1` | shaderapi |
| c2 | `cEyePosWaterZ` | shaderapi |
| c4–c7 | `cModelViewProj` | shaderapi (matrix stack) |
| c8–c11 | `cViewProj` | shaderapi |
| c16 | `cFogParams` | shaderapi |
| c17–c20 | `cViewModel` | shaderapi |
| c21–c26 | ambient cube | `SetVertexShaderStateAmbientLightCube` |
| c27–c36 | 4 × `LightInfo` | shaderapi light state |
| c47 | `cModulationColor` | shaderapi |
| c48–c57 | `SHADER_SPECIFIC_CONST_0..9` | the shader |
| c58–c216 | `cModel[53]` — bone matrices, 3 registers each | `SetSkinningMatrices` |
| c217–c224 | `SHADER_SPECIFIC_CONST_12..19` | the shader |

Consequences for the backend:

1. Keep a shadow array of 256 `vec4` per stage plus a dirty range. Flush in
   `RenderPass()` with one `GX2SetVertexUniformReg` per contiguous dirty run.
2. **The standard-constant setters are not optional.**
   `SetStandardVertexShaderConstants`, `SetSkinningMatrices`,
   `SetVertexShaderStateAmbientLightCube`, `SetPixelShaderFogParams`, and the
   matrix stack (`MatrixMode`, `LoadMatrix`, `MultMatrix`, `PushMatrix`,
   `LoadIdentity`, …) were stubs at first and are all implemented now.
   Shaders read those registers; the shader C++ never writes them. Stubbed
   means every model at the origin, or nothing on screen at all.
3. `GX2SetVertexUniformReg( offset, count, data )` — **both arguments are in
   dwords (single floats), not `vec4` registers.** Settled, having got it wrong
   once: the call maps to `SQ_ALU_CONSTANT0_256 + 4 * offset`, and those
   register identifiers are *byte* addresses whose four components sit 4 bytes
   apart (`SQ_ALU_CONSTANT0_0 = 0x30000`, `SQ_ALU_CONSTANT1_0 = 0x30004`), so
   one unit of offset advances exactly one float. Source numbers its constants
   by `vec4` register, so every register number needs `* 4` — which is what
   `UniformRegOffset()` / `UniformRegCount()` in `gx2_program.h` are for.

   decaf's own GLSL front end agrees (it emits `bytes / 4`); a plausible
   reading of the runtime's `4 * offset` does not. Trust the register layout.

   It fails silently, and not as a wrong-looking image: the data lands a
   quarter of the way up the constant file, the transform reads whatever was
   already there, and the geometry goes off screen. The symptom is *nothing at
   all*.
4. **Matrix convention.** DX9 shaders do `dp4 oPos.x, v0, c4` — constants hold
   rows, dotted against the vector. Author the Latte shaders the same way and the
   C++ side needs no transposes. Transposition is the most common cause of "the
   pipeline works but nothing appears".
5. Boolean/integer constants (`SetBooleanVertexShaderConstant`): we author the
   shaders, so fold them into float uniforms rather than wiring Latte's bool and
   loop constant files.

### 5.6 Which shaders, in which order

Not "all of `stdshaders`". The order is driven by what each milestone can show:

| Shader | Needed for | Notes |
|---|---|---|
| `debug_pos_col` (ours) | M1 | Not a Source shader; a direct-draw smoke test |
| `UnlitGeneric` | M2, all of VGUI | `vguimatsurface` builds its materials as `UnlitGeneric` (`MatSystemSurface.cpp:317,346`). `$basetexture`, `$vertexcolor`, `$vertexalpha`, `$translucent` |
| `Wireframe`, `DebugDrawEnvmapMask` | M2 | Trivial, and they are what the error material falls back to |
| `LightmappedGeneric` | M4, the world | Unbumped first; bumped (`$bumpmap`, 3× lightmap) later |
| `WorldVertexTransition` | M4 | Blended world materials — very common in HL2 |
| `VertexLitGeneric` | M5, all models | Ambient cube + up to 4 lights + skinning |
| `UnlitTwoTexture`, `Sprite`, `SpriteCard` | M6 | Effects |
| `Water`, `Refract` | M6 | Both ported (§5.10, §5.12) |

For each, the choice per §5.1 is: compile Valve's `.cpp` (correct parameter and
fallback semantics, for free) and supply microcode for the combos it asks for.
Take that route wherever the `.cpp` compiles cleanly; write a bespoke `IShader`
only where Valve's drags in something the port does not have. Register bespoke
ones through `DEFINE_FALLBACK_SHADER` so unported material types degrade to
something that draws instead of to the error material.

**Linking note:** shaders self-register from static initialisers that nothing
references by symbol — the same trap as `EXPOSE_SINGLE_INTERFACE_GLOBALVAR`. Any
object file containing shaders must be in `HL2U_WHOLE_ARCHIVE_LIBS` or the linker
drops it and the shader dictionary comes up empty.

### 5.7 The engine's own materials' shaders (2026-10-03)

When Valve's engine starts (`engine` in `hl2u_map.txt`, ENGINE_BRINGUP §9.14) its
`InitDebugMaterials`, `CStudioRender::InitDebugMaterials` and `CMaterialSystem`
create materials on eleven shaders the backend did not have, and each degraded
to the wireframe fallback. All eleven are now registered, as bespoke port shaders
in `shaderwiiu/` over programs in `shaders/latte/`, transcribed from Valve's
`stdshaders/*.cpp` and `.fxc` with the render state unchanged:

| Shader | File | Programs | State of the port's half |
|---|---|---|---|
| `WriteZ` | `wiiu_writez.cpp` | the vertex-colour program, colour writes off | complete |
| `DepthWrite` | `wiiu_depthwrite.cpp` | `depthuv*.vsh` + `depthwrite.psh` / `depthwrite_color.psh` | complete: plain, `$alphatest`, `$color_depth`, rigid and weighted skinning |
| `Shadow` | `wiiu_shadow.cpp` | `shadow.vsh/psh` | complete (no sRGB, no pixel fog) |
| `ShadowBuild` | `wiiu_shadowbuild.cpp` | `depthuv*.vsh` + `shadowbuild.psh` | complete; draws into a render target (verified) |
| `ShadowModel` | `wiiu_shadowmodel.cpp` | `shadowmodel*.vsh` + `shadowmodel.psh` | complete (no water fog; T0.w taken as 1). `decals/rendermodelshadow` loads with it when `r_shadowrendertotexture 1` (it was an unknown-shader error). HL2 never draws it: only flashlight shadows are added to studio models, with a NULL material, so the draw is unverified |
| `EyeGlint` | `wiiu_eyeglint.cpp` | `eyeglint.vsh/psh` | complete; draws into a render target (verified) |
| `BufferClearObeyStencil` | `wiiu_bufferclear.cpp` | the clip-space position+colour program | complete; drawn by `ClearBuffersObeyStencil[Ex]` under the stencil state (verified) |
| `DebugLuxels`, `Fillrate`, `DebugDepth`, `DebugNormalMap`, `DebugDrawEnvmapMask` | `wiiu_debugshaders.cpp` | `debugluxel`, `fillrate`, `debugdepth`; the textured program | the `mat_*` overlays; unskinned, see the file header |

What these were waiting on, and got with the render-target work (§8):

- **Render targets.** ShadowBuild and EyeGlint draw *into a render target by
  design*. With `SetRenderTargetEx` real they do: a harness pushed an
  `_rt_Shadows`-like page (ARGB8888, no depth) and an `_rt_eyeglint`-like 32x32
  (BGRA8888, no depth), drew each shader into it and sampled the result back -
  the scene is untouched. The engine's studiorender creates `_rt_eyeglint`
  itself on the engine path.
- **Stencil.** Dynamic state in the shader API, as in shaderapidx9; and
  `ClearBuffersObeyStencil[Ex]` draws BufferClearObeyStencil's material through
  `ShaderUtil()->DrawClearBufferQuad`, verified painting only where the stencil
  test passes.

Backend changes this needed, all small: `VTX_SUPPORTED_TEXCOORDS` 2 -> 3 with the
texcoord block padded so the stride stays 128 and every later field keeps its
alignment (`gx2_mesh.h`; EyeGlint's third texcoord is the glint colour, a
float3); `CGX2ProgramCache::MAX_PROGRAMS` 32 -> 64; and the colour-control
register's colour-write bit now means "colour *or* alpha is written" instead of
"colour is written" (`gx2_shadowstate.cpp`), so an alpha-only pass writes
alpha. Constants these shaders set: vertex C47 `cModulationColor` and C48/C49
the base texcoord transform rows, as in Valve; pixel constants start at C1,
because the backend rewrites pixel C0 with the fog colour every draw.

Tested under Cemu with a scratch harness (not committed) that drew each shader
on the d1_trainstation_01 frame: the three occluders (WriteZ, DepthWrite plain
and alpha-clipped, the clipped one punching a disc-shaped hole in what is drawn
behind it), rigid and weighted skinned DepthWrite occluders (bent shapes), the
colour-depth gradient, the blob shadow over a white patch, the glint spot,
ShadowBuild's white quad (rigid and unskinned), the clear quad and the overlays.
Not verified: ShadowBuild's alpha channel (not read back from its target),
the weighted ShadowBuild combo (its vertex half is the one DepthWrite's weighted
combo exercises), Shadow's fade by vertex alpha, DebugLuxels with real lightmap
coordinates, and anything about the skinning combos driven by real StudioRender
meshes.

### 5.8 Sprites, cables, particles and the screen-space effects (2026-10-06)

A second batch of the shaders the engine's materials name, found the same way
(the engine path's precache logged 417 "uses unknown shader" lines; it now logs
none). Same method: Valve's `stdshaders` original transcribed into
`shaderwiiu/`, programs in `shaders/latte/`, render state unchanged.

| Shader (materials) | File | Programs | Status |
|---|---|---|---|
| `Sprite` (347, every `*_rendermode_N`) | `wiiu_sprite.cpp` | `sprite.psh` on `tex_vertexcolor.vsh` | all of kRenderNormal, TransColor, TransTexture, Glow, TransAlpha, TransAdd, TransAddFrameBlend, TransAlphaAdd, WorldGlow, per Valve's blend factors and depth state; no fog, no sRGB |
| `Cable` (40) | `wiiu_cable.cpp` | `cable.vsh/psh` | complete; sRGB folded into one pow |
| `WindowImposter` (about 20 `dev_windowportal_*` per map, d1_trainstation_03) | `wiiu_windowimposter.cpp` | `windowimposter.vsh/psh` | Valve's DX9 path: cubemap along the eye-to-vertex direction times the modulation colour ($alpha carries the func_areaportalwindow fade), SRC_ALPHA blend, no depth writes; vertex fog only, no sRGB, no DX80/DX60 fallbacks |
| `SpriteCard` (12 precached, 81 in the game) | `wiiu_spritecard.cpp` | `spritecard{0,1,2,dual}.vsh` x `spritecard_*.psh` | the seven pixel variants HL2's 81 materials use, three orientations; see below |
| `ParticleSphere` (1) | `wiiu_particlesphere.cpp` | `particlesphere.vsh/psh` | complete |
| `Occlusion` (1) | `wiiu_occlusion.cpp` | the vertex-colour program | complete (every write off) |
| non-HDR bloom: `Downsample_nohdr`, `BlurFilterX/Y`, `screenspace_general` (bloomadd) | `wiiu_screenspace.cpp` | `ssfx.vsh` + `ss_*.psh` | exact; this is what HL2 runs with HDR off |
| `IntroScreenSpaceEffect` (1) | same | `ss_intro0..8.psh` | the G-Man opening; all nine modes, mode 5 with its HSV step |
| `MotionBlur`, `Engine_Post` | same | `ss_motion1..3`, `ss_engine_post`, `ss_engine_post_cc1..4` | MotionBlur exact; Engine_Post does bloom and colour correction (§5.14), not the 360 software AA |
| `Downsample`, `floattoscreen`, `floatcombine`, `screenspace_general` luminance_compare / constant_color | same | `ss_downsample_avg`, `ss_copy`, `ss_floatcombine`, `ss_lumcompare`, `ss_constant` | HDR-only paths (below): stand-ins so the materials resolve |

**Which screen-space shaders a non-HDR HL2 runs.** `DoEnginePostProcessing`'s
`HDR_TYPE_NONE` branch draws bloom when the map has HDR lighting: the full frame
is downsampled into `_rt_SmallFB0` (`dev/downsample_non_hdr`), blurred along x
into `_rt_SmallFB1`, along y back into `_rt_SmallFB0`, and `dev/bloomadd` adds it
to the frame - four shaders, all exact here. `engine_post` is used instead of
`bloomadd` only when software AA (a 360-only setting) or colour correction is
on. Everything else in the list (`Downsample`, `floatcombine`, `floattoscreen`,
the histogram helpers) belongs to `HDR_TYPE_FLOAT`/`_INTEGER`, which this port
never selects, and may stay stand-ins. The intro shader is reached by the opening
sequence of `d1_trainstation_01` (`script_intro`).

**SpriteCard.** A census of every VMT in the game's packs found 81 materials
and, of the shader's many combinations, only these: frame blend on or off,
`$addself`, `$addbasetexture2`, `$dualsequence` (blend mode 1). Those seven pixel
variants are generated (`gen_spritecard`-style, the header of each file says
which). Not ported: `$splinetype` (one material, `particle/bendibeam_cheap`; its
vertex format is a different one, the material draws nothing), `$depthblend`
(51 materials - Valve gates it on pixel shader 2b, which this backend does not
report, so the original also draws without it here), and the ramp texture,
green-alpha extraction and max-luminance frame blend, which no HL2 material sets.

**The vertex.** The particle format has five to eight float4/float2 texcoords,
which the stride-128 superset vertex could not hold. The eight texcoord slots
now overlay fields the formats that use them never carry (`gx2_mesh.h` has the
table and the rule): slot 3 on the normal, 2 and 4/5 on the tangents, 6 and 7 on
the bone and user data. Nothing in the game has a texcoord above 1 and the field
it overlays; the default path's frame is pixel-identical.

**Colour.** None of these has Valve's sRGB write. Where Valve's pixel shader
multiplies in linear light (SpriteCard's tint and overbright, Cable's lighting,
ParticleSphere's output) the scale is applied to the gamma values as its 1/2.2
power, which is exact for products; frame blends are lerps of gamma values rather
than linear ones.

**Tested** under Cemu with a scratch harness (not committed) on the
`d1_trainstation_01` frame: every sprite render mode over a split light/dark
backdrop; a cable quad; cards of each pixel variant (plain, additive, add-self,
dual-sequence, add-texture-2) and orientations 0 and 2; the particle sphere; an
Occlusion quad followed by a quad that must stay fully visible; and the whole
bloom chain through real render targets (the bloom texture is the blurred,
highlight-weighted scene, the additive overlay brightens it). **Not verified:**
sprite fog behaviour (there is none), SpriteCard orientation 1 (it needs a
camera-relative scene), card fade-out by size and distance, the dual sequence's
zoom, the intro modes' arithmetic (the intro material binds standard textures the
default path does not create), motion blur's vector terms, `Engine_Post`'s uv
transform, and any of it driven by the particle system rather than the harness.
Under Cemu's recompiler the engine path now reaches further and crashes inside
`Cemu.exe` during texture uploads; with `--force-interpreter` it does not.

### 5.9 Eyes and Teeth (2026-10-13)

`Eyes` (alias `Eyes_dx9`, and `Eyes_DX8`) and `Teeth`
are real shaders (`shaderwiiu/wiiu_eyes.cpp`), transcribed from Valve's
`eyes_vs20/ps2x.fxc` and `teeth_vs20.fxc`; before this they were aliases of
VertexLitGeneric and an eyeball drew its sclera alone. The vertex programs are
the three `vertexlit*.vsh` (unskinned, rigid, weighted) with Valve's two changes
spliced in by `tools/gen_eyes_programs.py` (generated files `eyes*.vsh`,
`teeth*.vsh`; do not edit): Eyes synthesises the lighting normal from
`$eyeorigin`/`$eyeup` and exports the iris and glint coordinates (planar
projections of the world position by `$irisu/v`, `$glintu/v`, which StudioRender
sets per eyeball) as interpolator 2; Teeth scales the lighting by
`$illumfactor * saturate(dot(N, $forward))` before the gamma step. `eyes.psh` is
`lerp(sclera, iris, iris.a) * lighting + glint * damping`. Vertex constants C48..C53
(SHADER_SPECIFIC_CONST_0..5); the shader API now reports
`GetAmbientLightCubeLuminance` (Valve's glint damping).

On the engine path the eyeballs draw unskinned (StudioRender software-skins
them into world space under an identity model matrix) and the teeth rigid.

Simplifications: no flashlight pass, no `$intro`, no `$dilation` (commented out in
Valve's pixel shader), no `$halflambert`, no vertex-flex morph (the engine
path software-flexes), no pixel fog; the glint is added after the port's gamma
step instead of in linear light. The projection is taken relative to the eye's
centre with the offset folded on the CPU in double precision (Valve does it from
the world position): irrelevant on PC, but costs nothing.

**EyeRefract** (Vortigaunt eyes). `models/vortigaunt/{vort_eye,upmideyeball,
uplefteyeball,uprighteyeball}.vmt` are `EyeRefract` with `$iris` = `new_vort_eye`, a
red eye with a glowing orange iris - the whole eye, not an iris over a sclera. Falling
back through the VMT's `Eyes_dx8` block drew `eyeball`/`pupil` as the Eyes shader (on
screen: pale eyes with a dark dot), so EyeRefract is now its own shader
(`wiiu_eyerefract.cpp`, `eyerefract.psh`) on the Eyes vertex programs (Valve's refract
vertex shader bends the lighting normal by `normalize(-$irisu.xyz)`, the slot Eyes
fills with `$eyeup`). The pixel half takes Valve's iris lookup at `projection * 0.5 +
0.25`, the pupil-dilation remap of the uv, `+ 0.1 * cornea noise` (iris alpha) and the
`$ambientocclcolor` tint through `$ambientoccltexture`. Not ported: the sphere ray cast
and parallax, the cornea normal map and its iris highlight, the `$envmap` reflection and
specular highlights, flashlight, `$lightwarptexture`, cloak and emissive passes.

**Trap (found here).** A vertex program with three interpolators declares the
third as `$SPI_VS_OUT_ID[0].SEMANTIC_2 = 2` (with `NUM_SPI_VS_OUT_ID = 1`, as
`lightmapped.vsh` does), not `$SPI_VS_OUT_ID[1].SEMANTIC_0 = 2`: each ID register
holds four semantics for params 0-3, so the second register names param 4, which
is never exported, and the pixel shader reads zeros for that input.
`vertexlitenvmap.vsh` had the second form, so its reflection vector input was
undefined: every enveloped model (the train car's seats and rails, the benches)
took a tint that was constant within a run and different between runs.
Fixed; no other program used the `[1]` form.

**`$envmapcontrast` / `$envmapsaturation` (found later).** The seats were still
glossy: `traincar_seats001` has `$envmaptint .8` and `$envmapcontrast 1`, and Valve's
pixel shaders square the tinted reflection by that much
(`lerp( spec, spec * spec, contrast )`, then a saturation lerp to grey) before adding
it. `vertexlitenvmap.psh` added it unsquared, about twice as bright in the mid-tones.
Both now ride in C1.w and C3 (`wiiu_vertexlit.cpp`).

**`$bumpmap` on models.** A bumped VertexLitGeneric material now takes Valve's bump
path, transcribed from `vertexlit_and_unlit_generic_bump_vs20.fxc` / `_ps2x.fxc`:
static index 2 (3 with `$envmap`) of `wiiu_vertexlit_vs`, in all four skinning
combos. The programs are generated by `tools/gen_vertexlitbump_programs.py`
(`vertexlitbump{,skinned,weighted}.vsh`, `vertexlitbump{,envmap}.psh`).

- *Vertex data.* The material declares `VERTEX_USERDATA_SIZE( 4 )`, as Valve's does;
  studiorender then writes the `.vvd` tangent S (sign in w) through
  `UserData` / `CompressedUserData` - static meshes, flexed meshes and the software
  path alike - into the superset vertex at `VTX_OFFSET_USER_DATA` (112). The
  programs fetch it as `aTangent`, four floats with the 8-in-32 swap
  (`kAttribsPosNrmUvCol*Tan`, after the bone attributes). `ByteswapVVD` already
  swaps the tangent block. Offset 112 overlays texcoord slot 7, which no model
  format uses (`gx2_mesh.h`).
- *Vertex half.* World normal and tangent normalised, binormal sign passed in
  tangent.w, the normalised vertex-to-eye vector, and the four lights'
  `VertexAttenInternal` - the same groups as `vertexlit.vsh`.
- *Pixel half.* `binormal = cross( N, T ) * T.w`, the normal map to world space and
  normalised, `PixelShaderAmbientLight` plus four `saturate( N.L ) * atten * colour`
  terms, `CalcReflectionVectorUnnormalized` for the cubemap. The ambient cube and
  the lights reach it as Valve's do: `SetPixelShaderStateAmbientLightCube( 5 )`
  and `CommitPixelShaderLighting( 13 )` (`PixelShaderLightInfo` packing, a
  directional light placed 10000 units back from `SetLightingOrigin`), both
  implemented in `shaderapiwiiu.cpp`. Light slot *i* is packed into place *i*
  (black when disabled), not in `SortLights` order, so it pairs with the vertex
  shader's attenuation for the same slot; all four are always evaluated.
- *Gamma.* Albedo (base x vertex colour) and the envmap are taken to linear
  (Valve's sRGB reads), `albedo * diffuse + specular` is summed in linear and then
  encoded once (Valve's sRGB write). For the diffuse term alone this is exactly
  the plain shader's `base * lighting^(1/2.2)`.
- *Mask.* Valve's bump path has no `$envmapmask` or `$basealphaenvmapmask`: the
  reflection is masked by the normal map's alpha under
  `$normalmapalphaenvmapmask` (C2.z) and otherwise unmasked. `SHADER_INIT_PARAMS`
  now applies `InitParamsVertexLitGeneric_DX9`'s rules (an `$envmapmask` on a
  bumped material is dropped, and the envmap with it unless
  `$normalmapalphaenvmapmask`).

Seen in `d1_trainstation_01` (`traincar_seats001`: `$bumpmap`,
`$normalmapalphaenvmapmask`, `$envmapcontrast 1`): the seats take the normal map's
seams and wear in their shading; the reflection stays faint because the LDR
`train_01` cubemap is dark (reflectivity 0.06) and is squared by the contrast.
The PC reference runs `mat_hdr_level 2`, which reads `train_01.hdr.vtf`
(reflectivity 0.2), hence its brighter scuffed highlights. Separately, during the
first seconds of the train ride the engine hands the seats the yellow
`light_environment` sun (type 2, colour 1.06 0.88 0.35); PC shows no such light
there. That is a light-selection difference that the per-vertex shader shows
too (smooth orange), and that the bump path draws as streaks along the normal map.

### 5.10 Inventory: every shader registered in `shaderwiiu/`

Derived from the registrations in `engine_port/nilusr/materialsystem/shaderwiiu/`
(`BEGIN_SHADER*` and `DEFINE_FALLBACK_SHADER`), rechecked 2026-12-12. A material's VMT
names the left-hand column; `alias` means the name is registered as a fallback
to the shader in the third column and gets that shader's behaviour. Status:
**ported** (transcribed from Valve's `stdshaders`, render state unchanged; the
section named has the detail and what was and was not verified), **simplified**
(draws, but a stated part of Valve's contract is missing), **stand-in** (looks
plausible, is not the real thing), **alias**, **bring-up** (the port's own
early shaders).

| VMT shader name(s) | File | Class / target | Status |
|---|---|---|---|
| `UnlitGeneric` | `wiiu_textured.cpp` | `TexturedWiiU` | simplified: the file header says it honours little of the contract; `$color` and `$alpha` (3215ff7), `$additive` (acbabfb), alpha test and fog fading for foliage (d06ad35c, 343b036e) |
| `LightmappedGeneric` | `wiiu_lightmapped.cpp` | `LightmappedGenericWiiU` | simplified (§2 lists `$detail`; file header says bump mapping, self-illumination and env maps are outside it); unshadowed flashlight pass (§5.11) |
| `WorldVertexTransition`; aliases `WorldVertexAlpha`, `WorldTwoTextureBlend`, `LightmappedTwoTexture` | `wiiu_worldvertextransition.cpp` | `WorldVertexTransitionWiiU` | simplified; unshadowed flashlight pass (§5.11); the aliases (d06ad35c) are stand-ins |
| `ShatteredGlass` | `wiiu_lightmapped.cpp` | `ShatteredGlassWiiU` | ported (24e4faac) |
| `VertexLitGeneric`, `Eyeball`; aliases `VortWarp`, `ParticleLitGeneric` | `wiiu_vertexlit.cpp`, `wiiu_character.cpp` | `VertexLitGenericWiiU` (`Eyeball` is an alias; it is a dead shader in Valve) | simplified: ambient cube, four lights, `$envmap`, `$bumpmap` (Valve's bump path, 5.9), skinning; unshadowed flashlight pass (§5.11); no phong, rim, selfillum, detail, lightwarp; `$halflambert` open |
| `Modulate`, `DecalModulate` | `wiiu_modulate.cpp` | `ModulateWiiU` | alias of one port shader |
| `UnlitTwoTexture`, `MonitorScreen` (alias, 9289cbfd: the live `_rt_Camera` feed) | `wiiu_modulate.cpp` | `UnlitTwoTextureWiiU` | dual transformed UVs, modulation, fog (d06ad35c); translucency from the snapshot (324a64e, ENGINE_BRINGUP §9.25) |
| `Sky` | `wiiu_modulate.cpp` | `SkyWiiU` | Valve's `Sky_DX9`: `$basetexturetransform`, `$color`, no fog, no depth test; no sRGB, HDR or four-tap filter. Uses the `UnlitTwoTexture` programs with white as the second texture |
| `Water`, `Water_DX9_HDR`, `Water_DX90` (and `_DX60`..`_DX81`, `Water_dudv`, `LightmappedReflective` as fallbacks) | `wiiu_water.cpp` | `Water_DX90` | ported: reflection/refraction and cheap paths (§5.12) |
| `Refract` (and `_DX60`..`_DX81`) | `wiiu_refract.cpp` | `Refract_DX90` | simplified (e09d9836): screen-space refraction of `_rt_PowerOfTwoFB`; **open**: on hl2u_testmap's refract bay the warp effects come out almost fully transparent, in Cemu and on the console |
| `Eyes`, `Eyes_dx9`, `Eyes_DX8`, `Teeth` | `wiiu_eyes.cpp` | `Eyes_dx9`, `Teeth_DX9` (`Eyes_DX8` alias of `Eyes_dx9`) | ported, with listed omissions (§5.9) |
| `EyeRefract` | `wiiu_eyerefract.cpp` | `EyeRefract` (Eyes vertex programs + `eyerefract.psh`) | simplified: iris colour and noise, pupil dilation, ambient-occlusion tint; no ray cast, parallax, cornea normal, reflection or specular (§5.9) |
| `EyeGlint` | `wiiu_eyeglint.cpp` | `EyeGlint_dx9` | ported (§5.7) |
| `Sprite` | `wiiu_sprite.cpp` | `Sprite_DX9` | ported, all render modes (§5.8) |
| `Spritecard` | `wiiu_spritecard.cpp` | `Spritecard` | ported for the seven pixel variants HL2 uses and `$splinetype`; `$depthblend` not ported (§5.8) |
| `Cable` | `wiiu_cable.cpp` | `Cable_DX9` | ported (§5.8) |
| `WindowImposter` | `wiiu_windowimposter.cpp` | `WindowImposter_DX90` | ported (§5.8) |
| `ParticleSphere` | `wiiu_particlesphere.cpp` | `ParticleSphere_DX9` | ported (§5.8) |
| `Occlusion` | `wiiu_occlusion.cpp` | `Occlusion_DX9` | ported (§5.8) |
| `WriteZ`, `DepthWrite`, `Shadow`, `ShadowBuild`, `BufferClearObeyStencil` | `wiiu_writez.cpp`, `wiiu_depthwrite.cpp`, `wiiu_shadow.cpp`, `wiiu_shadowbuild.cpp`, `wiiu_bufferclear.cpp` | same names (`WriteZ_DX9`, `ShadowBuild_DX9`, `BufferClearObeyStencil_DX9`) | ported (§5.7) |
| `ShadowModel` | `wiiu_shadowmodel.cpp` | `ShadowModel_DX9` | ported, loads but never drawn by HL2 (§5.7) |
| `DebugLuxels`, `Fillrate`, `DebugDepth`, `DebugNormalMap`, `DebugDrawEnvmapMask` | `wiiu_debugshaders.cpp` | same names | ported, unskinned (§5.7) |
| `Wireframe` | `wiiu_wireframe.cpp` | `Wireframe_DX9` | the error-material fallback (§5.6) |
| `Downsample_nohdr`, `BlurFilterX`, `BlurFilterY`, `screenspace_general` (bloomadd) | `wiiu_screenspace.cpp` | same names (`screenspace_general_dx9`) | ported, exact for the non-HDR bloom chain (§5.8) |
| `IntroScreenSpaceEffect` | `wiiu_screenspace.cpp` | same | ported, all nine modes (§5.8; mode 5's HSV step in 9ce4fbb) |
| `MotionBlur` | `wiiu_screenspace.cpp` | `MotionBlur_dx9` | ported (§5.8) |
| `Engine_Post` | `wiiu_screenspace.cpp` | `Engine_Post_dx9` | bloom and colour correction (§5.14); no 360 software AA |
| `Downsample`, `floattoscreen`, `floatcombine`, `screenspace_general` luminance_compare / constant_color | `wiiu_screenspace.cpp` | same names | stand-in: HDR-only paths the port never selects (§5.8) |
| *(none; used by code)* `VertexColorWiiU`, `World3DWiiU` | `wiiu_vertexcolor.cpp`, `wiiu_world3d.cpp` | same | bring-up shaders (M2 test quad; first 3D shader) |

The default path's `TexturedWiiU` is also what vguimatsurface's materials run on.
Nothing else is registered in the directory: this list is the complete set of
`BEGIN_SHADER*` and `DEFINE_FALLBACK_SHADER` lines at the date above.

### 5.11 The flashlight, unshadowed (2026-10-16)

The engine draws the player's flashlight as Valve's DX9 path does with
`r_flashlight_version2 0`: every world surface (`CShadowMgr::RenderFlashlights`)
and every model (`CStudioRender::DrawShadows`) inside the projected frustum is
drawn a second time in flashlight mode, and the material's flashlight snapshot
(`SHADER_USING_FLASHLIGHT`) adds the cookie. What the port supplies:

- **Shader API** (`shaderapiwiiu.cpp`): `InFlashlightMode` (from `ShaderUtil()`,
  as `CShaderAPIDx8`), `Set/GetFlashlightState[Ex]` (shadows forced off and no
  depth texture kept, since `SupportsShadowDepthTextures` stays false), and
  `GetWorldSpaceCameraPosition`. Before this `InFlashlightMode` was false, so
  the engine's flashlight passes redrew every surface with its normal snapshot.
- **World**: `CBaseVSShader::DrawFlashlight_dx90` transcribed as
  `wiiu_flashlight.inl`, a member of `LightmappedGenericWiiU` and
  `WorldVertexTransitionWiiU`; programs `lmflashlight.vsh` +
  `lmflashlight{,wvt}.psh` (`lightmappedgeneric_flashlight_vs20` /
  `flashlight_ps2x`, NORMALMAP 0), `wiiu_lmflashlight_vs` static 0 / 1.
- **Models**: VertexLitGeneric's FLASHLIGHT combo (`DoFlashlight`), static
  index 4 of `wiiu_vertexlit_vs` in the four skinning combos;
  `vlflashlight{,skinned,weighted}.vsh` + `vlflashlight.psh`.
- UnlitGeneric, DecalModulate (and Modulate, which shares the port shader) and
  UnlitTwoTexture draw nothing in flashlight mode, as Valve's do.
- All programs are generated by `tools/gen_flashlight_programs.py`, which has
  the maths and the register map (Valve's: vertex C48..C55 / C48..C49, pixel
  C11, C13, C22..C28). Valve's sRGB read of the cookie and base and its sRGB
  write fold into one `pow(k, 1/2.2)` of the scalar-times-colour term, so the
  pass blends additively on gamma values as DX9 hardware does.

Not ported: shadow-depth textures (`FLASHLIGHTSHADOWS`), `$bumpmap` /
`$ssbump` / `$detail` / `$seamless_scale` in the flashlight pass (bumped
surfaces and models are lit by their vertex normal), the Eyes / Teeth /
EyeRefract flashlight passes (those redraw their base pass), the
`mat_fullbright 2` grey base. The normalizing cubemaps of Valve's world pass
are replaced by arithmetic normalisation.

**Brightness against PC.** Valve scales the flashlight by 2.5 when
`UsesSRGBCorrectBlending()` - true on every PC GPU with DX10 blending, which
is what PC HL2 runs on. Without it the port drew 0.64-0.72x PC's gamma value
(`2.5^(-1/2.2) = 0.66`). The port now takes that scale unconditionally in
`wiiu_shader::SetFlashLightColorFromState`, and only that: the flag itself
stays false because it would also apply `$srgbtint` to every material's
modulation colour (`CBaseShader::ComputeModulationColor`, the vertex/pixel
modulation helpers), select VMT `srgb?` conditionals and `_srgb` fallback
blocks (`cmaterial.cpp`), cut the episodic screen overlay alpha by 0.7 and the
flashlight shadow attenuation to 0.1. Measured at the same `setpos`/`setang`
in d1_canals_01 (`mat_hdr_level 0`, `r_flashlightdepthtexture 0`): dark
corridor 0.97-1.08x PC on walls, crate and barrel (whole frame 1.04x); on a
lamp-lit floor 1.02x and a pillar 1.19x, with 4.7% of the frame clipped to
white against PC's 4.0%. The residue is the blend: PC blends in linear light,
this framebuffer in gamma, so the cone adds slightly more over an already-lit
surface.

### 5.12 Water (cheap path 2026-10-19, reflection/refraction 2026-11)

`wiiu_water.cpp` is Valve's `water.cpp` (`Water_DX90`, `Water_DX9_HDR`)
transcribed, both branches:

- **Reflection/refraction** (`DrawReflectionRefraction`, `$forceexpensive`
  materials; programs from `tools/gen_water_programs.py`): samples
  `_rt_WaterReflection` / `_rt_WaterRefraction` (1024x512), which the
  client's `CAboveWaterView` renders with a clip plane at the water height.
  The clip plane is Valve's fast-clip oblique projection
  (`EnableFastClip` / `SetFastClipPlane` in shaderapiwiiu.cpp; the material
  system converts height clipping into it because `MaxUserClipPlanes` is 0).
  Enabled in c4f8d953; the static combo index reaches the vertex program
  since a69ce070 (before, expensive water and the d2_coast sea drew black).
- **Cheap water** (`DrawCheapWater`, `$forcecheap` materials and beyond
  `water_lod_control`'s distance; programs from
  `tools/gen_watercheap_programs.py`): the `$normalmap` texel (animated by
  `$bumpframe`) taken to world space through the brush tangents, the eye
  reflected through it into `$envmap`, `lerp( $fogcolor, envmap *
  $reflecttint, fresnel )`, fogged like any other surface. Checked against
  PC on `d1_canals_01` with `"$forcecheap" "1"`.

Underwater, the surface seen from below is blended to `$fogcolor` by distance.
Until 2026-12-27 the generator overwrote that factor before using it. Seen from
above, it blends by the water depth in the refraction target's alpha, as
Valve's does; the depth also scales the ripples and fades the reflection out at
the shoreline. The height-fog programs write it (§4.2). Compared with PC on
`d2_coast_01`, `d1_canals_06`, `ep2_outland_08` and `ep2_outland_06a`
(2026-12-27, Cemu only; the GPU cost on hardware is not measured). The bright
specks off a far shore are Valve's too; they stand out more on the coast maps
because the reflection there is off.

Differences from Valve: the eye vector is normalised with ALU (no
normalisation cubemap), `$fogcolor` is in pixel C4 because the backend owns C0
(scene fog colour), `ENV_MAP_SCALE` is 1, HDRTYPE 0 only. (The header comment
of `wiiu_water.cpp` still describes the cheap-only stage.)

Cost: two extra world passes into the 1024x512 targets while expensive water
is in view. The d2_coast_* maps skip the reflection view by default
(`hl2u_coast_noreflect`, §14).


### 5.13 Episode Two: VolumeClouds, Aftershock and the rope particles (2026-12-26)

| Shader | Source | Programs | State |
|---|---|---|---|
| `VolumeClouds` (the storm over the Citadel, 9 maps) | `wiiu_volumeclouds.cpp` | `volumeclouds*.vsh/psh`, `tools/gen_volumeclouds_programs.py` | Valve's ten parallax layers; the linear-light sum is done in gamma 2.0; no fog |
| `Aftershock` (`models/props_combine/sphere`: the Citadel blast and the base's destruction) | `wiiu_aftershock.cpp` | `aftershock*.vsh/psh`, `tools/gen_aftershock_programs.py` | matches PC side by side; linear light as gamma 2.0; no fog, as in Valve's |
| `SpriteCard` with `$splinetype` (`particle/bendibeam_cheap`: the vortigaunts' beams) | `wiiu_spritecard.cpp`, static index 7 | `splinecard.vsh`, `tools/gen_splinecard_program.py`, with `spritecard_plain.psh` | exact |

The spline vertex has four float4 texcoords. Slot 3 is 8 bytes laid over
`NORMAL` in the shared vertex, so a format that declares it as a float4 gets
slot 4's bytes instead (`gx2_mesh.h`).

`$selfillum` with `$selfillumtint` works in `LightmappedGeneric` and
`VertexLitGeneric` (`tools/gen_selfillum_programs.py`, from the Portal branch's
3ec0b81d). Rerun that generator after changing a source program, fog included.

Not ported: `Cloud`, and in
`VertexLitGeneric` the emissive scroll blend and the
flesh interior pass - materials using those log `proxy ... unable to
initialize`.

**Mist** (`func_smokevolume`): `particle/particle_smokegrenade.vmt` sets
`"srgb?$alpha" ".27"`, which the port skipped because it does not blend in linear
light, leaving the mist nearly opaque. `cmaterial.cpp` now takes `srgb?$alpha`
and uses its square root. It takes `srgb?$fogcolor` (the coast, wasteland and
murky canal water) as it is; the other `srgb?` variables are still skipped.

### 5.14 Colour correction (2026-12-27)

Nearly every Episode Two map has `color_correction` entities, each naming a
32x32x32 lookup (`scripts/colorcorrection/*.raw`). The engine and client code is
Valve's; the backend supplies:

- **Storage.** A volume texture is stored as a 2D strip, slice under slice
  (32 x 1024): `CreateTexture` multiplies the height by the depth.
  `MaxTextureDepth` is 32; at 0, `CTexture` shrank a lookup to one texel.
- **The pass.** `ss_engine_post_cc1..4.psh` (`tools/gen_enginepost_programs.py`),
  picked by dynamic index = number of active lookups. One volume fetch is two
  bilinear fetches blended by the blue fraction, the same arithmetic as a
  trilinear fetch.
- **The setting.** `mat_colorcorrection` is off in code and turned on by
  `dxsupport.cfg` for dx level 90 on a PC. `GetRecommendedConfigurationInfo`
  supplies it here. A `videoconfig_wiiu.cfg` saved by an older build keeps 0.

Checked in Cemu by applying the `.raw` tables to the uncorrected frame: the
median difference is about 0.4 of 255 with one to four lookups active in equal
shares. The cost on the console has not been measured.

---

## 6. Vertex data

### 6.1 Layout

`CGX2Mesh` currently allocates a fixed 160-byte superset vertex and points every
`VertexDesc_t` field at real memory. That was the right call for bring-up —
`CMeshBuilder` writes through whichever pointers the *material's* format names,
not the mesh's, so any unset pointer is a wild write — and it should stay through
M4, because a fixed layout also means one attribute stream table and one fetch
shader per shader.

It costs roughly 5× the bandwidth of a packed world vertex, so M6 replaces it
with a `VertexFormat_t`-driven packer. Not before: packed formats plus untested
shaders plus untested fetch shaders is three unknowns in one bug.

### 6.2 Fetch shaders

GX2 has no vertex declaration object; it has a *fetch shader*, a generated
program that reads attributes:

```c
uint32_t size = GX2CalcFetchShaderSizeEx( nAttribs, GX2_FETCH_SHADER_TESSELLATION_NONE,
                                          GX2_TESSELLATION_MODE_DISCRETE );
void *buf = memalign( GX2_SHADER_PROGRAM_ALIGNMENT, size );
GX2InitFetchShaderEx( &fetch, buf, nAttribs, attribs, ... );
GX2Invalidate( GX2_INVALIDATE_MODE_CPU_SHADER, buf, size );
```

Cache them keyed by `(VertexFormat_t, vertex shader identity)` — a fetch shader
belongs to the pairing of a layout with a program's attribute semantics, not to
either alone. With the fixed superset layout there is effectively one per shader.

### 6.3 Byte order — read this before writing an attribute table

Two things bite on big-endian, and both are silent.

**Vertex colours are ARGB in memory, not BGRA.** `CVertexBuilder::Color4ub`
(`public/materialsystem/imesh.h:1920`) builds `int col = b | (g<<8) | (r<<16) |
(a<<24)` and stores it as an `int`. On x86 that lands as bytes `[b,g,r,a]`
(D3DCOLOR). On Espresso it lands as `[a,r,g,b]` — which Source itself
acknowledges in the `IsX360()` branch of `CVertexBuilder::Color()`: *"in memory
as argb"*.

Fix it in the attribute table, not by defining `OPENGL_SWAP_COLORS` and not in
the shader. `GX2AttribStream` carries both `mask` (component select) and
`endianSwap`: with `GX2_ENDIAN_SWAP_NONE` the GPU sees `x=a, y=r, z=g, w=b`, so a
component select of `.yzwx` yields RGBA. Get this wrong and every vertex colour
is alpha-shifted — which reads as "translucency is broken", not "colours are
wrong".

**Float attributes need the swap; colours must not get it.**
`GX2_ENDIAN_SWAP_DEFAULT` resolves per format (8-in-32 for 32-bit components),
which is correct for big-endian-written floats. Set it explicitly per attribute
rather than trusting the default to do the right thing for the 8-8-8-8 case.

**Indices:** use `GX2_INDEX_TYPE_U16` (value 4), *not* `GX2_INDEX_TYPE_U16_LE`
(value 0). The CPU writes indices in native big-endian.

### 6.4 Buffers and cache coherency

Espresso's caches are not coherent with the GPU. Two rules (both met now;
§10 has the fixes):

- **Alignment**: `GX2_VERTEX_BUFFER_ALIGNMENT` is `0x40` and
  `GX2_INDEX_BUFFER_ALIGNMENT` is `0x20`. `gx2_mesh.cpp:26` uses 32 for both.
- **Invalidate after write**: every `Unlock` must
  `GX2Invalidate( GX2_INVALIDATE_MODE_CPU_ATTRIBUTE_BUFFER, ptr, size )` over the
  range written. Without it the GPU reads stale memory — which during bring-up looks like "the draw call does
  nothing", the hardest failure mode to attribute.

### 6.5 The dynamic mesh: bump-allocated, slice-rotated

One shared buffer per dynamic mesh is not enough once more than one draw
happens per frame. The GPU reads vertices out of RAM asynchronously, so the next
`CMeshBuilder` overwrites geometry a submitted-but-not-yet-executed draw still
needs. That was harmless while nothing drew and while there was one draw per
frame; it stopped being harmless the moment `UnlitGeneric` gained a fallback and
VGUI started issuing dozens.

So a dynamic `CGX2Mesh` owns `DYNAMIC_FRAME_SLICES` (3) frames' worth of buffer,
bump-allocates within the current slice, and rotates slices from
`IShaderAPI::BeginFrame`. A region is not reused until three frames later, by
which time the GPU is long past it.

Three details that are not obvious:

- **The draw's region is latched at `Draw()`, not read at `RenderPass()`.** The
  next lock moves the bump on, and a multipass material renders after that.
- **A lock that wrote nothing draws nothing** (2026-10-14). `Unlock`
  records the written counts on a dynamic mesh even when they are zero; it
  used to keep the previous lock's, so `CMeshBuilder::End` + `Draw()` with
  nothing written drew the *new* region with the *old* counts — whatever an
  earlier frame or draw had left in that memory, under the current material.
  Valve's `CDynamicMeshDX8::Draw` draws nothing for zero vertices or indices.
  It is common: every visible leaf's detail sprites culled
  (`RenderFastSprites`), a particle batch that culled everything or ended on a
  batch boundary (`DrawMaterialParticles`), a shadow with nothing to project.
  Measured in `d1_trainstation_01` on the engine path: 50 to 100 such draws a
  second under `decals/simpleshadow`, `detail/detailsprites` and the smoke
  particles, none after the change; none at all on the default path.
- **The attribute buffer bound is the draw's own region**, so the indices
  `CMeshBuilder` wrote — which count from zero within its lock — address it
  directly, with no base-vertex arithmetic.
- **A lock past the end of a page moves to another page; it is neither
  wrapped nor refused** (2026-10-07). Wrapping would hand out memory an
  already-submitted draw is still reading. Refusing - what this did until then
  - dropped the geometry, and the engine's world path made that the normal
  case: `gl_rsurf` locks `GetMaxIndicesToRender()` indices for *every* batch
  and commits the few thousand it wrote, so every batch after the first was
  refused. D3D answers a full dynamic buffer with a DISCARD lock; the GX2
  equivalent is a **chain of pages per slice**: a full page is left for the GPU
  and the lock takes the next one, allocated the first frame it is needed and
  kept, so a steady state allocates nothing. A lock larger than a page gets a
  page of its own size. Vertex pages are 16384 vertices (2 MB); index pages
  hold four maximum-size locks (196608 indices, 384 KB) so a run of
  lock-the-maximum batches shares a page. `GetMaxVerticesToRender` /
  `GetMaxIndicesToRender` are still one page / one maximum lock, which can
  always be given, and `GetMaxToRender(..., bMaxUntilFlush)` answers the full
  amount when the page is exhausted, as `CMeshMgr` does. The only remaining
  refusals are out of memory and 64 pages in one frame, both logged.

  Measured: 40 batches in one frame each locking 49152 indices (1,966,080
  locked, 120,000 written, 80,000 vertices) draw complete; the
  `lookat female_06,4,0.5` view of `d1_trainstation_01`, which used to log
  "vertex lock rejected" by the thousand, logs none and takes one overflow
  vertex page per slice (6 MB in all, kept). Pages are never given back.

### 6.5.1 Vertex and index overrides

`GetDynamicMesh( ..., pVertexOverride, pIndexOverride )` hands back the dynamic
mesh with a static mesh's vertices and/or indices standing in for its own
(`CMeshMgr::GetDynamicMesh`, `CDynamicMeshDX8::OverrideVertexBuffer`). The
engine draws the whole world this way - dynamic *indices* over each sort
group's static vertex buffer. `CGX2Mesh::SetOverrides` records them on every
`GetDynamicMesh` call (NULL clears): with a vertex override the vertex half of
a lock hands out nothing, `GetVertexFormat`/`VertexCount` answer for the static
mesh, and the draw binds the static mesh's buffer, which the caller's indices
address from its first vertex. Latched at `Draw()`, like the lock regions.
Verified with a harness: dynamic indices picking alternate cells of a static
17x17 vertex grid, drawn after 40 unrelated dynamic batches.

Static meshes are written once and always sit at offset 0.


### 6.6 Primitives

| Source | GX2 |
|---|---|
| `MATERIAL_POINTS` | `GX2_PRIMITIVE_MODE_POINTS` |
| `MATERIAL_LINES` | `GX2_PRIMITIVE_MODE_LINES` |
| `MATERIAL_TRIANGLES` | `GX2_PRIMITIVE_MODE_TRIANGLES` |
| `MATERIAL_TRIANGLE_STRIP` | `GX2_PRIMITIVE_MODE_TRIANGLE_STRIP` |
| `MATERIAL_QUADS` | `GX2_PRIMITIVE_MODE_QUADS` exists — use it |
| `MATERIAL_LINE_STRIP` / `LINE_LOOP` | `LINE_STRIP` / `LINE_LOOP` |

### 6.7 Vertex compression

`IMaterialSystemHardwareConfig::SupportsCompressedVertices()` should return
`VERTEX_COMPRESSION_NONE` on this backend. Source's compressed format packs
normals into 32 bits with a scheme the shader must undo — a real cost in both
microcode and debugging, for bandwidth we are not yet in a position to measure.
Revisit at M6 alongside the packed-format work, so both land together.

---

## 7. Textures

Allocation, format mapping and the handle table are done. What is left:

### 7.1 Tiling

Uncompressed textures (and cubes, which are stored decoded, §7.2) are
allocated `GX2_TILE_MODE_LINEAR_ALIGNED`, and untiled source data is uploaded
straight into them. **Block-compressed 2D textures are tiled**
(`GX2_TILE_MODE_DEFAULT`, 926440f1): Latte cannot sample a linear BC surface
(the console hung at the first textured draw; Cemu samples it happily). Each
level goes into a linear staging surface and is tiled into place with
`GX2CopySurface` (`UploadTiledLevel`). This was previously `GX2_TILE_MODE_DEFAULT`,
which selects a *tiled* layout: texels get reordered into GPU-friendly blocks,
so an untiled copy into one scrambles the image — quietly, since the texture
still samples, it just looks like noise.

The staging surfaces live in a 6 MB block of their own (`StagingAlloc`), not on
the heap. With heap staging, one mip level of a texture sometimes held another
texture's picture after several map changes in Cemu (2026-12-26: wood or rock on
the road of `ep2_outland_10a`, different from run to run). The likely cause is
Cemu's texture cache, which still tracks a freed texture at an address the heap
hands out again; not seen or looked for on hardware.

Tiling the uncompressed textures the same way would buy sampling throughput.
Lightmap pages should stay linear even then: they take partial sub-rect
updates every frame, which is painful against a tiled layout.

### 7.2 Mips and cubemaps

- `GX2CalcSurfaceSizeAndAlignment` fills `mipmapSize` and the per-level offset
  table; allocate `surface.mipmaps` from it. VTF stores mips **smallest first** —
  map level order explicitly rather than assuming.
- Cubemaps: `GX2_SURFACE_DIM_TEXTURE_CUBE`, `depth = 6`. Source's face order and
  Z-up world convention do not match GX2's `+X,-X,+Y,-Y,+Z,-Z` — expect to swap
  faces, and expect a wrong swap to look like *plausible* reflections pointing
  the wrong way.
- **A block-compressed cube is stored decoded** (2026-10-14). Under Cemu
  2.6 a linear BC cube's slices are fetched at four times the stride
  `GX2CalcSurfaceSizeAndAlignment` gives them (pitch × height in texel rows,
  not block rows), so every face after the first came from past the end of the
  image: rainbow patches and a purple tint, different on every run, on the
  train car's seats and rails (`environment maps/train_01`, 32×32 DXT1). Found
  by filling the memory after the image with magenta (the reflections turned
  magenta) and by placing the faces at the 4× stride (they turned right).
  `AllocateTexture` now allocates a BC1/2/3 cube as R8G8B8A8 and
  `UploadTextureLevel` decodes each face into it (`DecodeBCToRGBA8`, reading
  the little-endian blocks byte by byte). An uncompressed texel is its own
  element, so both readings agree — right on hardware too. The cost is 4–8×
  the memory of a few small cubes.

### 7.3 Samplers

`gx2_sampler.cpp` caches `GX2Sampler` objects keyed on filter and clamp state,
building each on first request. Kept separate from the texture manager on
purpose: in GX2, as in D3D10 and later, **the sampler is not a property of the
texture** — the same texture is sampled clamped by one material and wrapped by
another, and binding is two independent calls.

Bind in `RenderPass` with `GX2SetPixelSampler(sampler, unit)` alongside
`GX2SetPixelTexture(texture, unit)` for every sampler enabled in the snapshot.
Mip filtering is keyed too: sampling a texture with no mip chain through a mip
filter reads a level that was never allocated.

### 7.4 sRGB

Latte does sRGB at the *format* level, in both directions. `EnableSRGBRead(sampler,
bool)` is a per-material toggle Source can flip on a texture that already exists,
which does not map. Resolve it at texture creation instead: HL2 base textures are
sRGB, normal maps and masks are not, and the VTF flags say which. Ignore the
per-sampler toggle. `EnableSRGBWrite` likewise becomes a colour-buffer format
choice.

### 7.5 Standard textures

`BindStandardTexture( sampler, id )` must return real textures for `white`,
`black`, `grey`, flat normal, lightmap and fullscreen. VGUI leans on `white`
for every solid fill.

They come from `CMaterialSystem::AllocateStandardTextures`, which Valve's
`CMaterialSystem::SetMode` calls on the *first* mode set — and it detects
"first" by `IShaderDevice::IsUsingGraphics()` being false on entry. Until
2026-09-30 this backend answered `true` unconditionally, so the call never
happened there and `main.cpp` forced it through `EndLightmapAllocation()`.
`IsUsingGraphics()` now means "SetMode has built the framebuffer", as in
`shaderapidx9`, and the standard textures come from `SetMode`; the backend logs
each one as `standard texture [NAME] -> handle N`. ENGINE_BRINGUP.md §9.9 has
the whole story. `fullscreen` (`_rt_FullScreen`) is allocated only with
`MATERIAL_INIT_ALLOCATE_FULLSCREEN_TEXTURE`, which the engine's videomode
passes and the port's own start-up does not; on the engine path it is a real
render target (§8.6).

---

## 8. Render targets, viewports and stencil (2026-10-03)

HL2 needs more than the backbuffer: `_rt_FullFrameFB` (refract), water
reflection/refraction, shadow pages, monitors and the power-of-two frame
copies. The backend provides them the way `shaderapidx9` does; the method names
below are `IShaderAPI`'s and each was transcribed from `CShaderAPIDx8`'s.

### 8.1 What a render target is here

`CreateTexture[s]` with `TEXTURE_CREATE_RENDERTARGET` goes to
`CGX2TextureManager::AllocateRenderTarget`: **one tiled surface, two views of
it.** The surface is built `GX2_TILE_MODE_DEFAULT` with `USE_TEXTURE |
USE_COLOR_BUFFER`, which `GX2CalcSurfaceSizeAndAlignment` resolves to the tiled
mode the GPU renders to (`TILED_2D_THIN1`, as WHBGfx's own TV buffers are). A
`GX2ColorBuffer` and a `GX2Texture` each hold a copy of that same `GX2Surface`
- same image pointer, format, tile mode, swizzle and pitch - so what is drawn
through one is what the texture unit samples through the other. Nothing
converts or copies between "target" and "texture".

Consequences:

- The texture handle is an ordinary one; `CTexture` binds it like any other.
- Tiled means the CPU upload paths (`TexImageFromVTF`, `TexSubImage2D`,
  `TexLock`) refuse it rather than scramble it. Nothing uploads into a target.
- **Format.** `gx2::MapRenderTargetFormat`, not `MapImageFormat`. For uploaded
  textures the `compMap` undoes the byte order of the CPU's data; a target's
  bytes come from the pixel shader, which writes logical RGBA whatever Source
  calls the format. So every 8888 variant (`_rt_Shadows` is ARGB8888,
  `_rt_eyeglint` BGRA8888) is `R8_G8_B8_A8` sampled with the identity map, and
  an X channel samples as 1.
- Leaving a target (`SetTargets` to something else) issues
  `GX2Invalidate(COLOR_BUFFER | TEXTURE)` over it, so real hardware writes the
  colour-buffer cache back before the surface is sampled. Cemu does not need
  it, which is exactly why it must not be left out.

`CreateDepthTexture` (what `MATERIAL_RT_DEPTH_SEPARATE` becomes) gives a
D24S8 depth-stencil surface in a `GX2DepthBuffer`. It is never sampled: a
sampleable depth texture needs `GX2ConvertDepthBufferToTextureSurface` into a
second surface, and `SupportsShadowDepthTextures()` is false, so nothing asks.

### 8.2 The back buffer's depth-stencil

WHBGfx builds its TV depth buffer `FLOAT_R32`: no stencil bits. Source expects
`D3DFMT_D24S8` on the back buffer. **The back buffer has its own D24S8
depth-stencil** (3.5 MiB at 1280x720; 60306a48). It used to be laid over the
TV depth buffer's memory (same size and tile mode), but the TV context state
keeps that memory bound under the float format and WHBGfx reallocates it
across ProcUI; on the console the engine path then stopped at its first real
draw.

The depth format therefore changed for every path, from 32-bit float to
24-bit unorm. Measured on `d1_trainstation_01 freeze`: the frame is
pixel-identical to the float one apart from the animated citizens.

### 8.3 Binding, viewport, scissor

`SetRenderTargetEx( 0, colour, depth )`: colour is the back buffer or a target;
depth is the back buffer's (`SHADER_RENDERTARGET_DEPTHBUFFER`), a
`CreateDepthTexture` surface, or none (`SHADER_RENDERTARGET_NONE`). Slots 1..3
are ignored - `CMatRenderContext` sets them to "back buffer" (meaning *off*) on
every commit and HL2 never binds a real second target.

- **No depth buffer** cannot be expressed to GX2 (there is no unbind). The back
  buffer's stays physically bound and `RenderPass` rebuilds the pass's
  depth-stencil register with test, write and stencil all off - D3D's
  behaviour with a NULL depth surface.
- **Shared depth with a smaller target** (`MATERIAL_RT_DEPTH_SHARED`, e.g. a
  256x128 target under the 1920x1080 depth-stencil) is legal on Latte and
  works under Cemu. `SupportsGLMixedSizeTargets()` answers true so the
  material system allows it; answering false - which it treats every POSIX
  build as - gives each such target its own depth surface, 13.9 MB more for the
  well-known set.
- **The viewport is real GX2 state now** (`SetViewports` used to be recorded
  and dropped). `GX2SetViewport` programs a guard band, so unlike D3D9 it does
  not clip to the viewport by itself: the scissor is always the viewport,
  intersected with the colour target, the depth surface when one is in use
  (drawing past a smaller depth surface would write past its allocation), and
  `SetScissorRect`'s rectangle when enabled.
- The bound target, viewport and scissor are re-applied after
  `WHBGfxBeginRenderTV` and after every GX2 clear or `GX2CopySurface`, all of
  which reset or replace the context state.

### 8.4 Clears

| Call | Does |
|---|---|
| `ClearBuffers`, viewport covers the surface | `GX2ClearColor` / `GX2ClearDepthStencilEx` on the bound target, as before |
| `ClearBuffers`, viewport smaller (or scissor on) | a quad over the rectangle (`CGX2Framebuffer::ClearRect`), not stencil-tested - a D3D9 `Clear` covers the viewport, not the surface |
| `ClearStencilBufferRectangle` | the same quad, writing stencil only |
| `ClearBuffersObeyStencil[Ex]` | `ShaderUtil()->DrawClearBufferQuad` - Valve's `BufferClearObeyStencil` material, under the caller's stencil state |
| `PerformFullScreenStencilOperation` | the same with nothing but stencil written |

Colour and depth are judged separately: a 256x128 target drawn with the shared
1920x1080 depth-stencil clears all of its colour with the GX2 clear and only
its corner of the depth with the quad - not the depth of the scene.

The rectangle quad and the stretch copy below are the backend's own draws
(`debug_pos_col` and `debug_textured`, a 1024-slot vertex ring), outside the
material system, so they cannot disturb the render context's bound material.
They leave the blend/depth/channel registers changed; every `RenderPass`
replays its whole snapshot, so nothing needs restoring.

### 8.5 Copies and stencil

`CopyRenderTargetToTexture[Ex]` is D3D's `StretchRect` from the bound target:
NULL rectangles mean whole surfaces. Whole-to-whole at equal size and format is
`GX2CopySurface`; anything else is a textured quad into the destination's
colour buffer - point-sampled at 1:1, bilinear when stretching - sampling a
`GX2Texture` view built from the source's own `GX2Surface` (the TV colour
buffer carries `USE_TEXTURE`, so the back buffer is a legal source).
`CopyTextureToRenderTargetEx` is the same quad the other way.

Stencil is **dynamic state**, as in shaderapidx9 (`SetStencilEnable`, `Func`,
`Pass/Fail/ZFailOperation`, `ReferenceValue`, `TestMask`, `WriteMask`; the
`IShaderShadow` stencil methods are no-ops there too). The snapshot keeps its
depth state in logical form next to the built register, and when stencil is on
`RenderPass` rebuilds the register from both and sets the mask register. With
stencil off and a depth buffer bound the snapshot's register is used untouched,
which is every draw on the port's own path. Front and back faces get the same
operations, stated explicitly.

### 8.6 What it costs

Render targets are image memory in MEM2, logged as they are allocated (`[rt]
colour` / `[rt] depth`, with a running total). The well-known set
`InitWellKnownRenderTargets` and the material system create on the engine path
(`d1_trainstation_01 engine`), with the TV surface at 1920x1080:

| Target | Size | Bytes |
|---|---|---|
| `_rt_FullScreen` | 1920x1080 | 8,355,840 |
| `_rt_FullFrameFB`, `_rt_FullFrameFB1` | 1920x1080 | 2 x 8,355,840 |
| `_rt_ResolvedFullFrameDepth` + its depth-stencil | 1920x1080 | 2 x 8,355,840 |
| `_rt_PowerOfTwoFB` | 1024x1024 | 4,194,304 |
| `_rt_WaterReflection`, `_rt_WaterRefraction` | 1024x1024 | 2 x 4,194,304 |
| `_rt_SmallFB0`, `_rt_SmallFB1` | 480x270 | 2 x 522,240 |
| `_rt_Camera` | 256x256 | 262,144 |
| `_rt_TeenyFB0..2`, `_rt_eyeglint` | 32x32 | 4 x 4,096 |
| **Total** | | **55,685,120** (53.1 MiB) |

**At the default 1280x720 back buffer (§3.5) the same set is 25,493,504 bytes
(24.3 MiB)**: the five full-frame surfaces are 3,686,400 each, `_rt_PowerOfTwoFB`
and the two water targets become 1024x512 (2,097,152 each), the small FBs
320x180 (245,760 each), and `after Host_Init` reads 714 MiB largest block
against 663 MiB for the same build at 1080p. The table above is the 1080p
measurement.

Five full-frame surfaces are 41.8 MB of the 1080p figure, so §3.5's 720p lock would bring
the set to roughly 30 MB (estimated, not measured). Against the previous build the `after Host_Init`
checkpoint moved from 688 MiB to 672 MiB largest block: the same textures
existed before as linear surfaces, and what is new is the one depth-stencil
and tiling padding. The port's own path (`d1_trainstation_01 freeze`) creates
no targets and its checkpoints are unchanged (877 MiB after the material
system, 702-703 MiB after map load, both builds).

### 8.7 Tested, and not

Under Cemu, with a scratch harness (not committed) drawing panels over the
`d1_trainstation_01` frame:

- a scene (a brick texture, a corner marker, two coloured quads) drawn into a
  256x128 target and sampled back, next to the same scene drawn straight into a
  back-buffer viewport: same picture, upright, no tiling garbage;
- the back buffer copied whole (`GX2CopySurface`) and stretched into 512x256
  (the quad), both shown as picture-in-picture;
- a target with its own depth-stencil (a near quad survives a later far one)
  beside one with none (the later quad wins);
- stencil: a triangle writes 1, `ClearStencilBufferRectangle` writes 2 into a
  corner, a textured quad tested `EQUAL 1` appears only in the triangle and
  `ClearBuffersObeyStencil` tested `EQUAL 2` paints only the corner;
- a rectangle clear through a small viewport;
- ShadowBuild and EyeGlint into their targets (§5.7).

Not verified (the engine path's own use of targets runs on the console; this
list is about the harness): MSAA targets; float and 16-bit formats (`RGBA16161616F`, `R32F`, 565 - mapped,
never created); sRGB targets; multiple render targets; cube-map targets (a
`TEXTURE_CREATE_RENDERTARGET` cubemap is allocated as a plain texture);
`ReadPixels`; `CopyTextureToRenderTargetEx`, `PerformFullScreenStencilOperation`
and `SetScissorRect` (implemented, not driven by the harness); stencil
operations other than `REPLACE`/`KEEP` and functions other than
`ALWAYS`/`EQUAL`; the shared-depth rectangle clear's effect on the scene's
depth; ShadowBuild's alpha channel; and anything driven by Valve's renderer
rather than the harness.

---

## 9. Milestones

Each is defined by what you can *see*, because on this hardware a silent wrong
answer is the normal failure.

**M1 — First triangle. Done, verified on device.**
`shaders/latte/debug_pos_col.{vsh,psh}` assemble at build time and are embedded
in the RPX by `tools/bin2c.cmake`; `gx2_program.cpp` loads the GFD and builds
the fetch shader; `gx2_debugdraw.cpp` submits the draw from `main.cpp`,
bypassing the material system entirely. Proves: GFD load, fetch shader
construction, attribute buffer alignment and invalidation, `GX2DrawEx`, and the
endianness of both floats and colours.

Shaders are embedded rather than loaded from the `.gsp` pack described in §5.3 —
the pack arrives with M2, when there is more than one program to key. Verified
statically with `tools/gsh_dump.py`, which now reports the attribute table as
well as the microcode:

```
  num_sq_vtx_semantic = 2
  semantic -> gpr     = id 0 -> R1, id 1 -> R2
  attribVarCount      = 2
    [0] aPosition    vec4  count=0 location=0  (-> R1)
    [1] aColour      vec4  count=0 location=1  (-> R2)
  ...
  01 EXPORT_DONE  POS0     <- R1.xyzw
  02 EXPORT_DONE  PARAM0   <- R2.xyzw
```

**The first attempt at M1 rendered nothing, and the reason is worth keeping.**
The assembler silently discarded every `$` metadata directive — a grammar rule
captured comment text without the leading `;` that the consuming regex
required, so `parseComment` rejected each one and the caller skipped it. The
`.gsh` assembled without complaint and looked correct: valid container, correct
microcode. But `num_sq_vtx_semantic` was 0 and `ATTRIB_VARS` was empty, so the
vertex shader consumed no attributes at all. Two lessons, both now built into
the tooling:

- A shader that assembles is not a shader that works. `gsh_dump.py` calls out
  an empty attribute table, and `CGX2Program::Load` refuses a shader with no
  attribute metadata rather than failing later on a name lookup.
- Build steps must depend on the tools that run them, not just their inputs.
  Neither the grammar header nor the `.gsh` depended on the binary that
  generates it, so fixing the assembler appeared to change nothing until those
  `DEPENDS` were added.

*Acceptance:* a triangle with correct per-vertex colours over the animated clear.
Met.

**M1.5 to M3.5 — done, verified on device.** Each step was proven directly
before the material system depended on it, and each acceptance picture names
its failure modes, which is still the quickest way to read a broken frame:

- *M1.5, uniform registers*: a triangle spun by a matrix in `C4..C7`
  (`debug_transform.vsh`). This settled that the uniform-register offset is
  a `vec4` index (Source's `c0..c255` map straight onto it) and that the
  constants hold the rows each output is dotted against, as DX9's
  `dp4 oPos.x, v0, c4`. A still triangle = constants not reaching the GPU; a
  distorted one = wrong matrix convention.
- *M2, first material draw*: `Bind` / `TakeSnapshot` / `BeginPass` /
  `RenderPass` through the material system (§1). The port's first `IShader`
  was deliberately not named `UnlitGeneric`: claiming a Source shader name
  inherits its whole parameter contract.
- *M2.5 / M2.75, textures*: an orange/blue checkerboard generated in code,
  then textures through the material path (`TexturedWiiU`, also the fallback
  for `UnlitGeneric`, which is what lets VGUI draw). Blurred or streaked =
  tiling or pitch; one huge square = UVs not interpolating; wrong hues =
  component map.
- *M2.9, the dynamic mesh ring* (§6.5): many small draws per frame stay
  correct.
- *M3, VGUI*: the missing piece was not the renderer but an empty panel tree
  (VGUI painting nothing looks exactly like a broken backend). Font
  textures are `IMAGE_FORMAT_A8` mapped to `UNORM_R8` with a component map of
  `(1,1,1,R)`.
- *M3.5, first 3D*: a perspective, depth-tested, culled cube.
  `MatrixBuildPerspectiveX`'s bottom row is `[0 0 -1 0]`, so `w = -z_camera`:
  camera space is x right, y up, view down -z, depth [0,1] (D3D's convention;
  Source folds its x-forward basis into the view matrix). Faces showing
  through = depth; a missing face = winding; a smeared cube = matrix order.

**A trap worth knowing before M4.** A VMT naming a shader the port does not
register still produces a material, and that material answers
`IsErrorMaterial()` with *false* — only the shader failed, and it was
substituted with `shader_error`. Use it and none of the render state the
intended shader sets is ever applied, so depth and culling appear broken while
the actual fault is material resolution. Check `GetShaderName()`, not just
`IsErrorMaterial()`. Every brush face in HL2 is `LightmappedGeneric`, so this
is the default outcome until that name is registered.

**M4 — The world. Done.** `LightmappedGeneric` with lightmap pages, fog and
`$detail` (the most common world material option: 47.9% of the 2,007
`LightmappedGeneric` materials, ahead of `$envmap` 25.2% and `$bumpmap`
21.3%), `WorldVertexTransition`, decals, the sky. First met on the default
path (`background01`, WORLD.md); the engine path draws the world through
Valve's own `gl_rsurf.cpp` on the same shaders.

**M5 — Models. Done.** `VertexLitGeneric` with an ambient cube and up to four
directional lights, rigid and weighted three-bone skinning, `$envmap`.
Weighted skinning was measured, not eyeballed: a seam row shared between two
bones moved 18.6 px against the rigid row's 37.6 (ratio 0.494, expected 0.5).

**M6 — Everything else, and performance.** Render targets, stencil, water,
refraction, sprites, particles, the screen-space effects and the flashlight
are in (§5, §8). Still missing: HDR, packed vertex formats, display lists,
occlusion queries, flex streams (§2.1). Performance is §12-§18.

---

## 10. Traps already in the tree

Bugs and near-bugs worth fixing as the relevant milestone lands rather than
being rediscovered from a black screen. Struck-through entries have been fixed
and verified on device; they are kept because the reasoning is the useful part.

| Where | What |
|---|---|
| ~~`gx2_mesh.cpp:26`~~ | ~~Buffer alignment is 32; needs 0x40 (vertex) / 0x20 (index)~~ — fixed, uses the wut constants |
| ~~`gx2_mesh.cpp:264,298`~~ | ~~`Unlock` never calls `GX2Invalidate`~~ — fixed, both paths flush the written span |
| ~~One shared dynamic mesh, no ring~~ | ~~Corrupts in-flight draws~~ — fixed, three-slice ring (`DYNAMIC_FRAME_SLICES`) |
| ~~`main.cpp` hardcodes 720p~~ | ~~while the TV surface may be 1080p~~ — fixed, `wiiu::getTVSize()` |
| ~~`IsUsingGraphics()` returns `true` before `SetMode`~~ | ~~The material system reads it as "the device exists": the first `UpdateConfig` took the live-device path (reload every material, draw a triangle per texture) with no device, and `SetMode` skipped its first-mode-set work~~ — fixed 2026-09-30: true once the framebuffer exists, as `CShaderDeviceDx8::IsActive()`. `CanDownloadTextures()` follows it, and `GetRecommendedConfigurationInfo` now succeeds as `CShaderDeviceMgrBase`'s does without a `dxsupport.cfg`. `ModInit`/`UpdateConfig` run in Valve's order since (ENGINE_BRINGUP.md §9.9) |
| ~~`gx2_texture.cpp` linear `memcpy` into a tiled surface~~ | — surfaces are `LINEAR_ALIGNED`; the copy is block- and slice-aware |
| ~~`imesh.h:1920` vertex colours are ARGB~~ | — handled by the attribute mask `.yzwx` with `GX2_ENDIAN_SWAP_NONE` (§6.3) |
| ~~Model matrix overwrites bone 0~~ | ~~`VERTEX_SHADER_MODEL` is register 58, which is also bone slot 0~~ — fixed, `CommitModelMatrix` skips when skinning |
| ~~`shaderapiwiiu.cpp` `ComputeVertexFormat`~~ | ~~Returns `VERTEX_POSITION` regardless of snapshots~~ — fixed, with the DX9 backend's own logic rather than new logic: each snapshot keeps the format its shader declared through `VertexShaderVertexFormat` (`CShaderShadowDX8::VertexShaderVertexFormat` + `CMeshMgr::ComputeVertexFormat`, transcribed into `gx2_shadowstate.cpp`), and `ComputeVertexUsage`/`ComputeVertexFormat` aggregate a material's passes the way `CShaderAPIDx8` does. `CGX2Mesh` still ignores the format - one fat vertex - so its consumers are the material system's and, later, the engine's (`gl_rsurf`, `matsys_interface`, `studiorender` read `IMaterial::GetVertexFormat`). Measured under Cemu only: world materials now report e.g. `0x240105` (position, colour, vertex shader, two 2D texcoords) where every material reported `0x1`, and `d1_trainstation_01`, `background01` and `d2_coast_01` render pixel-identically to before with identical `world:` census lines |
| ~~`gx2_framebuffer.cpp`: TV only~~ | — the DRC is drawn (§3.4) |
| ~~`gx2_shader.cpp`: `FindShader` a linear scan over 1024 slots per bind~~ | — constant-time slot tables (7dd50f7d) |
| `CGX2Mesh::BeginCastBuffer` | Silently ignores 32-bit index requests |
| Program cache combo space | A combo with no registered program draws the magenta marker (logged `drawing magenta`); in 2026-10 `(static 1, dynamic ≥1)` of VertexLitGeneric (reflective and skinned) was one. Not rechecked since the bump and flashlight combos were added |
| ~~`Water_DX90`: cheap path only~~ | — reflection/refraction with fast-clip planes (§5.12) |
| Render-target memory | The well-known targets cost 55.7 MB at the 1920x1080 the TV surface has under Cemu (§8.6). The 720p lock (§3.5, 2f2e863) is in: 25.5 MB on the engine path |
| ~~`clearScreens()` in `platform_wiiu.cpp` clears memory the backend used as D24S8~~ | — the back buffer has its own depth-stencil since 60306a48 (§8.2) |
| Cemu readback | The emulator never writes render targets back to emulated RAM, so no GPU readback path can be tested on it (the debug kit's screenshots work only on the console) |

**Rendering items on the engine path**, from user play tests (2026-10-14),
the hl2u_testmap bays (`tools/testmap/README.md`) and code reading; status
as of 2026-12-12:

| Item | Status |
|---|---|
| Refract warp effects (glass brick, heatwave sprite and particles, model refraction) | **Done** (7bc927c2). Full `Refract_DX90` suite (`refract_b{0,1}_e{0,1}` + rigid/weighted skinning): magnifying lenses, blur, cubemap `$envmap`, corrected Y refraction and `C47` modulation |
| Materials with shaders the port does not have (`Cloud`, `GooInGlass`, `Camo`, `BaseTimesLightmapWet`, `BaseTimesLightmapTimesDetail`, `BaseTimesMod2xEnvMap`, `predator`, `DecalBaseTimesLightmapAlphaBlendSelfIllum`) | **Open.** They fall back to `Wireframe_DX9`: outlines on the console (solid white quads under Cemu, which ignores line mode). PC draws them differently |
| Glows and lamp halos pop instead of fading | **Open.** No occlusion queries; `CPixelVisibilitySystem` falls back to a trace (HARDWARE_TEST.md §11) |
| Blob shadows instead of render-to-texture shadows | By default (`r_shadowrendertotexture 0`; HARDWARE_TEST.md §11) |
| `$halflambert` not applied | **Done** (7bc927c2). Applied in `VertexLitGeneric` (`vertexlit.vsh`) |
| `SetColorMesh` is a no-op | **Open.** `gx2_mesh.h` |
| Breen-screen scan-line overlay (`$texture2`) | UnlitTwoTexture samples `$texture2` since d06ad35c; not rechecked on the Breen screens |
| Queued/threaded rendering | `mat_queue_mode 0` by default; `qms` (2) works but gives no gain on the console (§13, §16) |
| Grass sprites floating and smearing; smoke similar | Fixed in 1a49640 (an empty dynamic-mesh lock drew stale indices) |
| `d1_trainstation_02` sunbeams as black slabs | Fixed in acbabfb (`$additive`) |
| Reflection cubemap rainbow noise | Fixed in f3ee0539 (block-compressed cubes stored decoded) |
| No flashlight pass | Done (§5.11, unshadowed); Eyes/Teeth/EyeRefract have none |
| Vortigaunt's eyes | EyeRefract shader (80c624a, §5.9) |
| Fonts misaligned | Sizing fixed (4ae222d2, ENGINE_BRINGUP §9.28); vgui still uses a DejaVu Sans fallback |

---

## 10.1 The integration surface

What the engine's world path asks of the material system, checked by
cross-referencing `gl_rsurf.cpp`, `gl_lightmap.cpp`, `modelloader.cpp` and
`gl_matsysiface.cpp` against the backend. 52 distinct methods; these are the
ones still missing:

| Method | Consequence |
|---|---|
| ~~`SetHeightClipMode`~~ | — done as fast-clip planes (§5.12) |
| `Translate` | Untraced — may be handled by `CMatRenderContext`'s matrix stack |

Two notes that cost time to establish, so they are written down:

- **`BindVertexBuffer` / `BindIndexBuffer` / `GetDynamicIndexBuffer` are not
  needed.** They appear in `gl_rsurf.cpp` only under `#ifdef NEWMESH`, which is
  never defined. The world path uses `CreateStaticMesh`, which works.
- **Bumped lightmaps degrade gracefully.** The bumped page layout is
  `[base][bump1][bump2][bump3]` and the base sub-rect comes first, so an
  unbumped shader sampling a bumped page gets correct flat lighting rather than
  corruption. `$bumpmap` is on 21.3% of world materials, so this matters.

---

## 11. Decisions taken

1. **720p back buffer** on every console (§3.5, 2f2e863).
2. **No HDR**: the backend reports `HDR_TYPE_NONE`; HDR-only maps load their
   HDR lighting lumps as LDR (a69ce070, 24e4faac).
3. **Vertex compression off** (§6.7).
4. **Valve's `stdshaders` transcribed into the port's own `IShader`s**,
   registered under Valve's names with `DEFINE_FALLBACK_SHADER` (§5.6, §5.10),
   not compiled as-is.
5. **DRC: mirror plus the weapon panel** (§3.4).

---

## 12. CPU/GPU pipelining (`hl2u_gpu_pipeline`, 2026-12-10)

**What it changes.** `Present()` (shaderapiwiiu.cpp) used to end every frame
with `WHBGfxFinishRender()` + `WHBGfxBeginRender()`. In wut's libwhb those are
`GX2SwapScanBuffers; GX2Flush; GX2DrawDone; GX2SetTVEnable; GX2SetDRCEnable`
and then a loop of `GX2GetSwapStatus`/`GX2WaitForVsync` until the swap has
flipped (at most 10 waits), then `GX2SetContextState(TV)`. The `GX2DrawDone`
means the CPU idles until the GPU has finished the whole frame, and the GPU
idles while the CPU builds the next one: frame time = CPU + GPU (+ vsync).

The ConVar `hl2u_gpu_pipeline` (default **1** since 2026-12-10, defined in
`src/engine/debug_overlay.cpp`, read per Present by `gx2_frame.cpp`) selects
the mode below. The default was 0 until the console had run it: on the real
Wii U (build_hw d9df86f2) all 15 bench-tour maps ran with mode 1 without a
hang, Cemu picture comparisons matched mode 0, and 7 of the 15 maps went from
21-52 fps to ~60. `hl2u_gpu_pipeline 0` stays as the off switch (and runs
until the engine has registered the ConVar, during the first Presents of
startup):

- **0** - exactly the old calls (`WHBGfxFinishRender`/`WHBGfxBeginRender`).
  With `hl2u_perflog 0` as well the GX2 call sequence is byte-for-byte the
  old one; with `hl2u_perflog 1` (default) the only addition is two
  `GX2Sample{Top,Bottom}GPUCycle` packets per frame writing into a private
  buffer (tools/bench/README.md).
- **1** - `gx2::PipeFinishRender` / `gx2::PipeBeginRender` (gx2_frame.cpp):
  `GX2SwapScanBuffers; GX2Flush;` record `GX2GetLastSubmittedTimeStamp()` as
  this frame's timestamp; `GX2WaitTimeStamp(previous frame's timestamp)`
  (instead of `GX2DrawDone`); `GX2SetTVEnable(TRUE); GX2SetDRCEnable(TRUE)`;
  `GX2SetContextState(WHBGfxGetTVContextState())` - WHB exposes its TV
  context, so BeginRender's restore is reproduced exactly. WHB's flip-wait
  loop (same condition `flip >= swap`, same 10-vsync limit) moves to the
  **entry** of the next `Present` (`gx2::FramePresentEnter`), before anything
  is copied to a scan buffer: the previous swap has flipped before GX2 copies
  this frame into the buffer it will show next. Vsync stays forced on
  (`SyncVSyncState`, unchanged).

So when `Present N` returns, every frame up to N-1 has retired and frame N may
still be executing while the CPU builds N+1. At most one frame is in flight.
Switching at run time is safe in both directions: 1 -> 0 goes back to
`GX2DrawDone`, which retires everything; 0 -> 1 starts with nothing in flight.

**The machinery** (gx2_frame.h): frame serials (`PipeSerial()`, the frame the
CPU is building); `PipeGuardWrite(serial)` - called before a CPU write into
memory last used by frame `serial`; waits on that frame's timestamp only if it
is the one frame that can still be in flight (`PipeSerial() - 1`) and has not
retired; counted as `gw` in the perf line; `PipeFree` / `PipeFreeWith` - a
free that, while pipelined, is queued with the current serial and done once
that frame has retired (`gx2::FrameBegin`, at Present); `df` in the perf line.
If a free comes more than 100 ms after the last Present (level load or
shutdown) the queue would hold a whole level's memory, so it does one
`GX2DrawDone`, drains the queue and frees at once until the next pipelined
Present - i.e. mode-0 behaviour. A full queue (8192) does the same. With
`hl2u_gpu_pipeline 0` every guard returns at once and every free is
immediate, as before.

**Not changed, on purpose:** a CPU write into memory the GPU read *earlier in
the same frame* (not yet flushed or executed) is the same race with or without
pipelining; the guards ignore it rather than add a stall mode 0 never had.
Two places would show it: a dynamic-mesh slice reused within one frame (logged
once: `HL2U: dynamic mesh: slice N reused within one frame`) and a font glyph
written into a page drawn earlier in the frame (different texels, harmless).

### Hazard audit

Everything in the engine path that hands the GPU a pointer to CPU-writable
memory, and what mode 1 does about it. "In flight" = frame N on the GPU while
the CPU builds N+1. Line numbers as of this commit.

| # | Item | Where | Hazard with one frame in flight | Handling |
|---|---|---|---|---|
| 1 | Dynamic mesh slices | gx2_mesh.cpp `CGX2Mesh::BeginFrame` (~1020), `Lock` (~555, ~700) | Slice rotates once per `IShaderAPI::BeginFrame`; 3 slices = frame in flight + frame being built + 1 spare, so a slice is refilled 3 frames after use. Only unsafe if BeginFrame ran more than once per Present | Each slice records the serial of its last lock; `BeginFrame` calls `PipeGuardWrite` on the slice it re-enters (a no-op in steady state). Same-frame reuse logged once (pre-existing, unchanged) |
| 2 | Static mesh re-lock / modify | gx2_mesh.cpp `Lock` vertex 563, index 711; `ModifyBegin` 789; `ModifyBeginEx` 872/877 | CPU rewrites a static VB/IB the previous frame drew | `RenderPass` (1068/1072) stamps the vertex/index owner (incl. a static mesh borrowed through `SetOverrides`) with the serial; the write paths call `PipeGuardWrite` |
| 3 | Static mesh grow (realloc in `Lock`) | gx2_mesh.cpp `Lock` (`delete m_pVertexBuffer` / `m_pIndexBuffer`) | Old buffer freed while the previous frame reads it | Buffer destructors use `PipeFree` (88, 114); the new buffer starts with serial 0 |
| 4 | Mesh destruction (`DestroyStaticMesh`, dynamic mesh teardown) | gx2_mesh.cpp 88, 114, 218, 222 | Freed memory reused by a new allocation while the GPU reads it | `PipeFree` |
| 5 | Texture upload into an existing texture (`TexImage2D`, `TexImageFromVTF`, procedural regeneration, `UploadTextureLevel` linear path) | gx2_texture.cpp 805 | CPU overwrites texels the previous frame samples (visual only, no crash) | `TextureHandle::m_nGpuUseSerial`, stamped at every bind (shaderapiwiiu.cpp 2984 - also when the bind is skipped as redundant - and gx2_texture.cpp 1056); `PipeGuardWrite` before the copy |
| 6 | `TexSubImage2D` (font glyphs, partial updates) | gx2_texture.cpp 1019 (`UploadTextureSubRect`) | As 5 | `PipeGuardWrite`. A glyph added to a page drawn last frame waits for that frame (rare) |
| 7 | `TexLock` / `TexUnlock` (lightmap updates via CPixelWriter) | shaderapiwiiu.cpp 2051 | As 5: dynamic-light lightmap pages are rewritten while the previous frame samples them | `PipeGuardWrite` at the lock. Cost: while dynamic lightmaps change every frame (muzzle flashes), each such lock waits for the previous frame - those frames lose the overlap |
| 8 | Block-compressed upload (`UploadTiledLevel`) and batch uploads (`FlushBatchUpload`) | gx2_texture.cpp 856, 952 | Staging memory read by `GX2CopySurface` | Already `GX2DrawDone` before freeing the staging; the destination is written by the GPU in stream order. Unchanged |
| 9 | Texture / render target destruction | gx2_texture.cpp `DestroyTexture` 65, 71 | Image/mip memory freed while sampled or rendered to | `PipeFree` on `surface.image` / `surface.mipmaps`. The `GX2Texture`/`GX2ColorBuffer`/`GX2DepthBuffer` structs are freed at once: `GX2Set*Texture/ColorBuffer/DepthBuffer` copy their registers into the command buffer, the GPU never reads the structs |
| 10 | Internal-draw vertex ring (rect clears, blits, the DRC mirror blit) | gx2_framebuffer.cpp `AllocInternalVertices` 606 | 1024 slots reused round-robin regardless of frames: unsafe only beyond 1024 internal draws per two frames | Per-slot serial + `PipeGuardWrite` on reuse |
| 11 | Framebuffer re-init (`SetMode` -> `CGX2Framebuffer::Shutdown`) | gx2_framebuffer.cpp 242, 251 | Ring and owned back-depth image freed while the previous frame uses them | `PipeFree`; the clear/blit programs go through item 12 |
| 12 | Shader programs (`CGX2Program::Destroy`: WHB vertex/pixel shaders, fetch shader) | gx2_program.cpp 187, 192, 197 | GPU fetches program code from this memory | `PipeFreeWith(WHBGfxFree*Shader)` / `PipeFree`. (The program cache only destroys at shutdown.) |
| 13 | Shader blobs (`CGX2ShaderManager`) | gx2_shader.cpp | None: the copied D3D/GFD blob is never given to the GPU | Unchanged |
| 14 | Shader constants | `GX2Set{Vertex,Pixel}UniformReg` | None: values are copied into the command buffer | Unchanged |
| 15 | `m_BlitTexture`, samplers, render-state structs reused per draw | gx2_framebuffer.cpp `Blit`, gx2_sampler.cpp | None: register copies | Unchanged |
| 16 | Render-target copies (`CopyRenderTargetToTexture[Ex]`, `CopyTextureToRenderTargetEx`) | shaderapiwiiu.cpp ~3110-3200 | None on the CPU side: `GX2CopySurface` / internal blit, GPU-ordered | Unchanged |
| 17 | CPU readbacks: screenshots (`wiiu::onFrameComplete`), GPU self-tests | platform/wiiu/screenshot_wiiu.cpp 133; shaderapiwiiu.cpp self-test (`GX2DrawDone`) | Must see a finished frame | Already `GX2DrawDone` + `DCInvalidateRange` - which also waits for the frame in flight. Unchanged |
| 18 | Scan-buffer copies (TV in `CGX2Framebuffer::EndFrame`, DRC in `Present`) | shaderapiwiiu.cpp `Present` | Copying into the scan buffer that is still being shown | The flip wait runs at `Present` entry, before both copies (see above) |
| 19 | GPU debug hooks | gx2_gpudebug.cpp `GpuDebugAfterSwap` | Its "done" check assumed `GX2DrawDone` | Skipped when pipelined (`GpuDebugAfterSwap(true)`); per-draw checks (first 90 frames, `WaitRetired`) still drain the GPU and stay correct |
| 20 | Perf timestamps | gx2_frame.cpp | GPU writes behind the CPU's back | One 64-byte line per sample; read 2 frames late after `DCInvalidateRange`; never waited for |
| 21 | Port's old loop (`main.cpp` debug draw, `platform_wiiu.cpp` `WHBGfxFinishRender`) and `gx2_debugdraw.cpp` | not the engine path | - | Untouched: that path never calls `Present` |

**Not covered / to watch on hardware:** no occlusion queries, Bink video or
GX2 display lists exist in the engine path today (checked: no `GX2Query*`,
no video service), so none is audited; anything added later that hands the
GPU CPU memory needs a guard or `PipeFree`. Cemu models neither the cache
non-coherence nor the GPU running asynchronously the way Latte does; mode 1
has since run every hardware session as the default without a fault traced
to it.

---

## 13. Queued material system (`mat_queue_mode 2`, `qms`, 2026-12-10)

**What it is.** Source's queued material system (`MATERIAL_QUEUED_THREADED`):
the main thread records each frame's render calls into a
`CMatQueuedRenderContext` (a call queue plus vertex/index stacks), and at
`CMaterialSystem::EndFrame` hands it to the MatQueue pool thread, which plays
it back into the shader API - including `SwapBuffers` -> `Present` - while
the main thread builds the next frame. Two contexts alternate.

**Default and switch.** `mat_queue_mode 0` (one thread) stays the default:
the launcher appends `+mat_queue_mode 0` (`engine_launcher.cpp`). With the
word `qms` in `hl2u_map.txt` it appends `+mat_queue_mode 2` instead
(`main.cpp` passes `-hl2u_qms`). Either way `mat_queue_mode 0` / `2` switch
at run time, from the console or a cmdscript; the material system only
queues while a map is active (`AllowThreading`, cl_main.cpp), so menus and
loads run single-threaded in both modes. `mat_queue_mode` is an archived
ConVar, but the launcher's `+mat_queue_mode` runs after config.cfg, so a
value saved by a `qms` run does not leak into the next default run.

**On its own this brings no speed-up.** With the old layout both threads
run on core 1 (below), so they take turns on one core. The speed-up needs
the main thread on another core: the word `core2main` (§16; `coremove` is
an alias).

### Threads and cores

GX2 is bound to the core that called `GX2Init` - `WHBGfxInit`, on the main
thread, core 1 (`platform/wiiu/platform_wiiu.cpp`). So:

- The MatQueue thread is pinned to core 1 (`CMaterialSystem::
  CreateMatQueueThreadPool`; d2b37192 had pinned it to core 2). Its first
  job (`SetupMatQueueThread`) gives it the main thread's priority - the pool
  sets priorities on Win32 only, and two threads on one core at different
  priorities can livelock in `CThreadFastMutex`'s yield spin - checks its
  core, and registers it with the debug kit. Logged once:
  `HL2U: matqueue: MatQueue thread 0x... on core 1 (main thread's core 1), priority 16 -> 16 (main thread 16)`.
- `Present` (and with it `gx2_frame.cpp`'s timing, the pipelining of §12, the
  DRC blit and the debug kit's screenshots) runs on the MatQueue thread in
  mode 2. `gx2_frame.cpp`'s log window, overlay average and deferred-free
  queue are shared with the main thread's readers and guarded by one mutex.
- The DRC weapon panel's "show the panel this frame" flag
  (`wiiu::markDRCPanelFrame`, from `drc_panel.cpp` on the main thread) goes
  through the render context's call queue, so it is set on the playback
  thread just before that frame's `Present`. Mode 0 has no queue and sets it
  directly, as before.
- The debug kit (`wiiu::debugSetRenderThread`) knows the MatQueue thread: a
  watchdog HANG report shows its registers and back chain after the main
  thread's (with mode 2 the main thread is often only waiting for it), and
  the emergency exit suspends it as well.
- HOME: ProcUI's release callbacks run in the main thread's pump between
  main-thread frames, while the MatQueue thread may still be drawing the
  previous frame into the TV/DRC buffers WHBGfx's own release callback is
  about to free. With a queued mode active, the engine's release hook takes
  `materials->Lock()` (which waits for the queue and moves the device to the
  main thread) and the acquire hook unlocks it (`engine_launcher.cpp`). This
  relies on ProcUI calling release callbacks in descending priority (ours
  200, WHBGfx's 100). **Not testable on Cemu** (no HOME menu).

### Device ownership and the owner checks

The material system already moves the device between threads with
`IShaderAPI::ReleaseThreadOwnership` / `AcquireThreadOwnership`
(`cmaterialsystem.cpp`: the `EndFrame` mode switch, `ThreadRelease` /
`ThreadAcquire`, `Lock` / `Unlock`). The backend now implements them as
`CShaderAPIDx8` does (`SetCurrentThreadAsOwner` / `RemoveThreadOwner`):
`gx2_thread.cpp` records the owner thread. No core migration is needed or
done - both threads are on GX2's core. `SetDisallowAccess`,
`EnableShaderShaderMutex` and `ShaderLock` / `ShaderUnlock` follow the dx8
versions too; the shader mutex is a Cafe OS mutex taken unconditionally
(only `Lock`/`Unlock` take it, and a flag flipped between the two would
unbalance a conditional one).

`GX2_CHECK_OWNER` (gx2_thread.h) sits at the backend's central GX2 entry
points: `RenderPass` (draw submit and state commit), `ClearBuffers`,
`SetRenderTargetEx`, `CreateTexture`, `CreateDepthTexture`, `DeleteTexture`,
`TexImage2D`, `TexImageFromVTF`, `TexSubImage2D`, `TexLock`,
`CopyRenderTargetToTextureEx`, `CopyTextureToRenderTargetEx` and `Present`.
It costs two loads and a compare: the caller must be the owner and running
on GX2's core (`OSGetCoreId()`). A violation is logged, never fatal -
`HL2U: gx2 owner: VIOLATION n at <entry>: thread ... core ..., owner ...;
called from 0x... <symbol>` for the first 16, then a count at most once a
second. The first 12 ownership transitions are logged
(`HL2U: gx2 owner: acquired by thread ...`). The device's first owner is the
thread that ran `SetMode` (the main thread, `EnsureManagers`); in mode 0
nothing ever releases it, so the checks cannot fire there.

### Queue memory

Off Win32 a `CMemoryStack` has no reserve/commit split: `Init` allocates the
whole size (`tier1/memstack.cpp`). Valve's sizes - 16 MB of vertices, 16 MB
of indices and an 8 MB call queue per context - cost 80 MB for the two
contexts, and they were allocated at material-system init whatever the mode
(`CMatCallQueue`'s constructor and `CMatQueuedRenderContext::Init`). On Wii U
they are now allocated on the first switch into a queued mode
(`CMaterialSystem::EndFrame` -> `CMatQueuedRenderContext::
AllocateQueueMemory`; logged `HL2U: matqueue: queued context N: allocated
... KiB`) and kept for the session (a level load switches to single-threaded
and back; re-allocating after the level's own allocations would be the
likeliest place to fail). If the allocation fails the material system stays
in mode 0 for the session, with a warning.

The sizes (`HL2U_MATQUEUE_*_BYTES`, cmatqueuedrendercontext.h) come from the
measured use: every 600 queued frames `HL2U: matqueue: peak per frame (last
600 / session), KiB: calls a / b of c, verts ..., indices ...` gives the
window and session peaks against the size, with `OVER HALF: raise ...` when a
window used more than half of one. An overflow is not survivable
(`CMemoryStack::Alloc` returns NULL to callers that do not check).
Measured under Cemu over `bench_short_p0`/`p1` (d1_trainstation_02,
d1_canals_01, d2_coast_01), session peaks per frame: call queue 302 KiB,
vertices 1906 KiB, indices 57 KiB. Chosen per context: 2 MB calls (the
360's size), 8 MB vertices, 2 MB indices - 12 MB, 24 MB for both, against
Valve's 80 MB. Busier scenes (combat, many particles) were not measured;
watch for `OVER HALF`.

Measured saving in mode 0 (`HL2U: memlog 0`, d1_trainstation_02 spawn, same
bench script): before (HEAD ab7826da) `malloc used 531995 KiB`, after
`malloc used 449985 KiB` - 82010 KiB less.

### Perf log in mode 2

`frame`/`cpu`/`wait` in the `HL2U: perf:` line are measured around
`Present`, i.e. on the MatQueue thread. A `| qms main <ms> wait <ms> rt busy
<ms> (<n>/<n>)` field is appended in mode 2 only: the main thread's frame
(EndFrame to EndFrame), the part of it spent waiting for the previous queue,
and the MatQueue thread's time per queued frame (tools/bench/README.md).

### What was verified (Cemu 2.6 only, 2026-12-10)

`bench_short_p0` in mode 0, `qms`, and `qms` + `hl2u_gpu_pipeline 1`
(`bench_short_p1`): all finished, no VIOLATION, no HANG, the same set of
warnings/errors as mode 0, 60 fps where mode 0 has it. A cmdscript run under
`qms` covered save/load, map -> disconnect -> map, and `mat_queue_mode 0`/`2`
toggles (also rapid ones, with the pipeline on). **Cemu's threading is
loose** - every PPC core is a host thread, with no model of Espresso's
cache or of the cost of two threads sharing core 1 - so none of this shows
the queued path is right, or faster, on the console. **On the console
(2026-12-10/11):** `qms` runs the tour with no owner-check violation, and is
no faster than mode 0 - the two threads take turns on core 1. Moving the
main thread elsewhere was tried twice (below and §16); neither paid off, so
`qms` stays opt-in. Not tested on the console: HOME in and out with `qms`,
and a long session watching the matqueue peak line.

### Moving the main thread off core 1 (`coremove`, `hl2u_qms_main_core`, 2026-12-11) - withdrawn

This moved the running main thread between cores with `OSSetThreadAffinity`
(1 -> 2 after each device hand-over, back to 1 for every `Lock`). Cemu ran it
cleanly, the console did not: the app's **default** thread changing its own
affinity froze the whole console, 3 times out of 3, and a created thread
does not move at all - it stays on the core it was created on. The ConVars
`hl2u_qms_main_core` and `hl2u_qms_procui_poll_ms` and the main-thread modes
of `hl2u_coremove_selftest` are gone; `wiiu::moveCurrentThreadToCore` and
tier0's `ThreadSetAffinity` now refuse the default thread (logged once). The
map word `coremove` is an alias for `core2main`, which gets the same layout
by creating threads on the right core instead (§16). The deferred GPU
invalidates and the GX2 core guard described above stay; the guard is now
also the forwarding mechanism.

---

## 14. Per-draw CPU work in the backend (2026-12-10)

Refactors of `shaderapiwiiu`'s draw path, meant to issue the same GX2 state
with less CPU per draw (the console's 1.24 GHz Espresso is the 60 fps
bottleneck; Cemu's frame times say nothing about it). Rendering is meant to be
identical; how that was checked is at the end.

| # | What | Where |
|---|---|---|
| 1 | `Set{Vertex,Pixel}ShaderConstant`: per register, four word compares and copies instead of libc `memcmp` + `memcpy`; the force branch hoisted out of the loop (`StoreConstants`). Still bit-exact (memcmp semantics) | shaderapiwiiu.cpp `StoreConstants` |
| 2 | Matrices: `(V x P)^T` cached; an identity model matrix (tracked in `LoadIdentity`, `LoadMatrix`, `MultMatrix[Local]`, `Push/PopMatrix`, `LoadBoneMatrix(0)`, init) uploads it as `c[MODELVIEWPROJ]` directly; a model matrix bit-equal to the last commit's re-uses the cached `(M x VP)^T`; otherwise the product is written straight in transposed form, skipping the exact-zero `M[i][3]` terms of an affine M. `c[MODEL]` transposes only the three rows it uploads. Every upload still goes through `SetVertexShaderConstant`, so a clobbered register is restored as before. Results equal the full multiply except that a `+0.0` may come out `-0.0` | `CommitViewProjection`, `CommitModelMatrix`, `IsIdentityBits` |
| 3 | Lighting: `SetLight` marks dirty only when the `LightDesc_t` differs (memcmp, 19 four-byte fields); `CommitPixelShaderLighting`'s six registers are cached until a light or the lighting origin changes; `SetAmbientLightCube` copies only on change and the luminance (Eyes' glint only) is computed on demand | `SetLight`, `DisableAllLocalLights`, `SetLightingOrigin`, `CommitPixelShaderLighting`, `GetAmbientLightCubeLuminance` |
| 4 | `CommitTextures`: per sampler unit, the resolved texture handle and sampler are kept while the bound ID and the texture manager's `StateEpoch()` are unchanged (the epoch moves on register/free/sampler state/component map/Shutdown; `InvalidateHardwareConstants` clears the cache too). The use-serial stamp (§12) and the redundant-bind checks run on every commit. `CGX2SamplerCache::Get` compares one packed word per entry, most recent hit first. `PipeSerial()` is an inline read of `gx2::g_nPipeSerial` | `CommitTextures`, `BindResolved`, gx2_sampler.cpp, gx2_texture.h, gx2_frame.h |
| 5 | `FlushDirtyUniformRuns`: run edges by count-trailing-zeros on the mask and its complement; the same runs (joined across words), so the same `GX2Set*UniformReg` calls. Checked against the old loop on 2 million random masks | `FlushDirtyUniformRuns` |
| 6 | Programs: the program cache gives an entry the already-loaded program of an earlier entry with the same built-in shader and attribute table (wildcard registrations used to load one copy per static/dynamic index seen), so the "same program as last draw" compare hits; `CGX2Program::Apply` sets the fetch, vertex and pixel shader each only when it differs from the one last set. Shared programs are owned by the first entry and freed by `Shutdown` through `Destroy`/`PipeFree`; `Destroy` drops a shader from the shadow before its memory goes | gx2_programcache.cpp `Resolve`, gx2_program.cpp `Apply`/`Destroy` |
| 7 | `CGX2Mesh::RenderPass`: `GX2SetAttribBuffer(0, ...)` skipped when (address, size, stride) is what buffer 0 already holds | gx2_mesh.cpp `RenderPass` |
| 8 | `ShadowState_t::Apply`: each of the seven registers issued only when it differs from the last value issued; `ApplyDynamicDepthStencil` goes through the same shadow | gx2_shadowstate.cpp, gx2_stateshadow.h |
| 9 | *Tried and reverted:* skipping `Lock`'s per-vertex white colour fill when the format has `VERTEX_COLOR`. A sentinel-fill check (fill a marker, report vertices still holding it at `Unlock`) found whole meshes locked with `VERTEX_COLOR` whose colour is never written (8-690 vertices, formats `0x40107`, `0x51087`, `0x240107`, on hl2u_testmap), so the fill stays. Per-format `VertexDesc` caching was not done: the per-format work is inline bit extracts | gx2_mesh.cpp `Lock` (unchanged) |
| 10 | Counters: `| gx sh <n> snap <n> reg <n> ufm <n> tex <n> vb <n>` on the perf line (per frame: shader stage sets, snapshot applies, state registers issued, uniform uploads, texture+sampler binds, vertex-buffer sets); `tools/bench/perf_summary.py` prints them | gx2_stats.h, gx2_frame.cpp, debug_overlay.cpp |

### The state filter and its invalidation sites (`hl2u_state_filter`)

Items 6 (per-stage), 7 and 8 keep a shadow of what was last issued
(`gx2::g_StateShadow`, gx2_stateshadow.h). Cemu is lenient about register
state and the console is not, so they are behind the ConVar
`hl2u_state_filter` (default 1; read once per Present in `gx2::FrameBegin`;
0 = every snapshot change issues all seven registers and every program change
all three shaders, as before - for a hardware A/B). The whole-program pointer
compare (`m_pLastAppliedProgram`) and the snapshot-index compare predate this
and are not switched.

The shadow is right only while nothing else writes those registers. Every
place that does calls `gx2::StateShadowInvalidate()` (the list is also at the
top of gx2_stateshadow.h):

- `CWiiUShaderAPI::InvalidateHardwareConstants` - the existing reset point,
  everywhere `m_nLastAppliedSnapshot` is reset: end of every `Present` (after
  the WHB or pipelined swap, the DRC pass and its blit, screenshots), clears,
  `ClearRect`, unbinding a render target being deleted, render-target copies,
  `SetMode`, `RestoreAfterGX2Op` (texture uploads using `GX2CopySurface`);
- `CGX2Framebuffer::BeginFrame` (after `WHBGfxBeginRenderTV`),
  `RestoreContextState` (`GX2SetContextState` after a clear),
  `SetInternalDrawState`, and after the internal clear/blit draws'
  `GX2SetAttribBuffer`;
- `gx2_draw.cpp`'s clear (`GX2SetContextState`);
- `gx2::PipeBeginRender` (`GX2SetContextState`, pipelined Present);
- `gx2_debugdraw.cpp` (port path; before and after its raw state);
- the GPU self-tests (`HL2U_GPU_DEBUG` builds): after every
  `GX2SetContextState` and before every program/snapshot apply;
- `CGX2Program::Destroy` (and so `Load`) when the shadow holds one of its
  shaders.

The port's own render loop (`platform_wiiu.cpp`, `main.cpp`'s debug draw)
never runs with the engine backend and is not covered. Anything added later
that sets one of the seven registers, a shader or attribute buffer 0 outside
these paths must invalidate.

### Effect (Cemu, counts per frame)

`bench_short_p0`, same image, `hl2u_state_filter 1` vs `0` (the `gx` field,
per-map averages from perf_summary.py):

| map | draws | state regs issued | vertex-buffer sets | shader stages set |
|---|---|---|---|---|
| d1_trainstation_02 | 61 | 78 (184 unfiltered) | 40 (60) | 45 (45) |
| d1_canals_01 | 75 | 111 (188) | 66 (74) | 23 (23) |
| d2_coast_01 | 420 | 297 (851) | 211 (417) | 240 (242) |

The per-stage shader filter rarely fires (consecutive programs seldom share a
stage); the register and vertex-buffer filters remove 40-65% of those calls.
Items 1-5 do not change any GX2 call count; their saving is CPU work per
constant/matrix/texture commit, which Cemu cannot measure (its CPU ms are the
host's). On the console (`build_hw`, 2026-12-10) `hl2u_state_filter 0` vs
`1` showed no measurable CPU difference; the filter stays on.

### How it was checked (Cemu 2.6 only)

hl2u_testmap tour and `bench_short_p0` (mode 0, `qms`, `hl2u_gpu_pipeline 1`)
before and after (and the state filter off), pictures taken with Cemu's own F12 screenshot (posted to its
render window, see TESTING.md) at every stop, compared per stop against a
second baseline run for animation noise; logs compared for new warnings. Not
checked: the console (cache non-coherence and stricter register state are
exactly what Cemu does not model).

### Primitive-list draws (`hl2u_mesh_primlist_batch`, 2026-12-10)

`CGX2Mesh::Draw( CPrimList*, n )` used to call `Draw( first, count )` once
per list, so a displacement group with 20 visible displacements ran the
material's shader C++ and the backend's state commit 20 times. It now does
what meshdx8's `CMeshDX8::Draw( CPrimList* )` does: one `OnDrawMesh` (queued
rendering records the lists, `DeferredDrawPrimList`), one material draw, and
`RenderPass` issues every list in each pass. Same GX2 draws, in pass-major
order as on PC. `hl2u_mesh_primlist_batch 0` restores the per-list draws.
Cemu, d2_coast_01 / d1_eli_01: `CGX2Mesh::Draw` calls per frame 320 -> 226 /
290 -> 210, `Shader_DrawDispChain` inclusive time down 40-60% (host time).

### Overlay static meshes (`hl2u_overlay_static`, 2026-12-10)

`COverlayMgr::RenderOverlays` (engine/Overlay.cpp) rebuilt every overlay
fragment's vertices in a dynamic mesh at every draw (6-17 calls a frame on
the coast: one per sort group and view). With `hl2u_overlay_static 1` (Wii U
default) each render queue (material + lightmap page) gets one static vertex
mesh, built at the first render after load or `ReSortMaterials`, with the
vertices written exactly as the dynamic path writes them; a run of fragments
is then drawn as dynamic indices over it, the way gl_rsurf draws the world
over `g_WorldStaticMeshes`. A run containing a fading fragment (per-overlay
fade distances or `r_overlayfadeenable`), a queue over 65535 vertices, and
`r_overlaywireframe` keep Valve's path. Same fragments, order, material and
lightmap binds. Cost: 128 bytes of MEM2 per overlay vertex for the map's life.

### No water reflection on the coast maps (`hl2u_coast_noreflect`, 2026-12-10)

Approved by the user for the coast maps only. The d2_coast_* water forces the
expensive path (`$forceexpensive`), so every frame with water in view renders
a reflection view (world, displacements, overlays; 3-8 ms of main thread on
the console). With `hl2u_coast_noreflect 1` (Wii U default)
`CViewRender::DetermineWaterRenderInfo` (game/client/viewrender.cpp) treats
reflection as off whenever the level name starts with `d2_coast_` (01-13) -
the same outcome as `r_WaterDrawReflection 0` on those maps, including PC's
cheap-water LOD beyond `water_lod_control`'s distance. Refraction is kept.
Nothing is written to a ConVar or file: `r_WaterDrawReflection` keeps the
user's value, and every other map renders as before. `hl2u_coast_noreflect 0`
restores the coast reflections. Visible: distant coast water is the cheap
(envmap) water instead of the real reflection.

---

## 15. The loading screen during level loads (`hl2u_loading_refresh_ms`, 2026-12-10)

**What was wrong.** On the console a level load (40-70 s) showed one flat dark
frame (RGB about 23,27,30) and nothing else, and the main thread pumped no
ProcUI messages and gave the watchdog no heartbeat for the whole load. The
engine has Valve's PC mechanism for this - `EngineVGui()->UpdateProgressBar`
from about 25 load phases (sv_main, modelloader, sv_precache, client.cpp,
cl_main), which calls `V_RenderVGuiOnly` (vgui paint + `Shader_SwapBuffers`,
and on Wii U `HL2U_ProcessSystemMessages`) - but it only draws when
`CGameUI::UpdateProgressBar` says the dialog changed, and there was no dialog:
`CEngineVGui::OnLevelLoadingStarted` (engine/vgui_baseui_interface.cpp)
opens the loading dialog only after `progress_enable`
(`EnabledProgressBarForNextLoad`: the New Game / Load Game menus, multiplayer
changelevel - which the console `changelevel` command uses too) or on
`IsX360() || IsSteamDeck()` ("TCR requirement"). A `map` command, the
single-player level transition (trigger_changelevel -> `changelevel2` ->
`State_ChangeLevelSP`) and the start-up map have none, so `CGameUI::ContinueProgressBar` returned false at every update and nothing
was drawn after the two `SCR_UpdateScreen`s of `SCR_BeginLoadingPlaque`
(gl_screen.cpp), which show the plaque frame - on this port the flat colour.
Nothing in the present path or the debug overlay gated it.

**The fix** (all `#if defined( __WIIU__ )`):

- `OnLevelLoadingStarted`: the Wii U always opens the dialog, as the 360 and
  the Deck do. Same dialog as PC's New Game (`CLoadingDialog`, PC style) over
  the menu background; the GamePad mirrors it.
- `UpdateProgressBar`: a change of the bar still draws at once (Valve's rule).
  In addition an update draws when the last loading frame is
  `hl2u_loading_refresh_ms` old (default 200; 0 = Valve's rule only) - also
  from the "don't go backwards" early return. Never inside a material system
  frame (`materials->IsInFrame()`), never off the main thread.
- `HL2U_LoadingScreenTick()` (declared in vgui_baseui_interface.h): the same
  time-throttled frame, from load steps that run long with no progress update
  in them. Measured under Cemu with Valve's `COM_TimestampedLog` points, then
  placed at: `CGameServer::PrecacheModel`/`PrecacheSound` (the entities'
  `Precache()` calls during `serverGameDLL->LevelInit`, which only reach
  `UpdateProgressBar` when a model actually loads - 1.75 s with no frame under
  Cemu on a second load of a map); `CollisionBSPData_LoadTextures` (per
  material) and around `CollisionBSPData_LoadPhysics`/`LoadDispInfo`
  (cmodel_bsp.cpp); `Mod_LoadCubemapSamples` (per cubemap; where the 2026-12-10
  hardware watchdog report stopped) and before `RecomputeSurfaceFlags`
  (modelloader.cpp); `UnserializeModelDict` (per static prop model,
  staticpropmgr.cpp); `SpawnServer` after the log setup and after mounting
  the map's pak file (sv_main.cpp); `FinishSignonState_New` after the string
  table callbacks, `CacheUsedMaterials` and `CL_RegisterResources`
  (client.cpp); `R_LevelInit` after `UnloadUnreferencedModels`,
  `CacheUsedMaterials` and `R_LoadWorldGeometry` (gl_rmisc.cpp). All are
  top-level load steps of the same kind as Valve's own progress points (the
  server precache path already draws from inside entity `Precache()`), none
  inside the material system. A tick outside a load (`m_bHL2ULoading`, set in
  `OnLevelLoadingStarted`, cleared in `OnLevelLoadingFinished` /
  `ShowErrorMessage`) costs a flag test.

Every drawn frame goes through `V_RenderVGuiOnly`, so ProcUI, the debug kit's
heartbeat and its remote console are pumped at the same points
(`HL2U_ProcessSystemMessages`, already there since the HOME work).

**Not chosen: the 360's non-interactive mode** (`LoadScreenUpdate.cpp`:
`BeginLoadingUpdates` swaps `g_pMemAlloc` for an allocator that calls
`RefreshFrontBufferNonInteractive` every 15 ms; the shader API then presents a
saved copy of the screen plus a spinner on its own). It needs a
shader-API-side render path that runs while the main thread is anywhere in
the load, including inside the material system. On this port GX2 is bound to
core 1 and owned by the main thread (§13), so that path would mean a second
GX2 user on core 1 interleaving with the loader's texture uploads, or presents
from inside an allocation. The PC path keeps every GX2 call on the main thread
at points where the engine is between load steps.

**Remaining gaps (Cemu).** With the fix the longest time between two loading
frames in the d1_canals_01 <-> d1_town_01 loads is 0.6-0.76 s, against 1.3-1.8
s between progress updates before (and no frames at all, 3.6-4.2 s, on the
TV). The longest single step left is `CollisionBSPData_LoadPhysics`
(vphysics building the world's collision, ~0.5 s under Cemu, one call), then
the `SCR_BeginLoadingPlaque`-to-`Host_NewGame` stretch (server shutdown).
Scaled by the console's ~10-15x slower loads, expect gaps of several seconds
there; HOME is answered after at most that.

**Verified (Cemu 2.6, 2026-12-10).** Same cmdscript, d1_canals_01 -> `map
d1_town_01` -> `map d1_canals_01` -> `map d1_town_01` -> `changelevel
d1_canals_01`, three launches each, alternating: load time (`HL2U: cmdscript:
level loaded after`) 3.94 s mean before, 3.54 s after (Cemu noise; not
slower). Steady in-map fps 60.1 both; the same set of log lines (minus the
`watchdog: longest main-thread gap so far 4286-4910 ms` lines, which the fix
removes - every heartbeat gap is now under the 2 s the watchdog reports).
Cemu's F12 screenshot completes only when the game presents: during a load
before the fix it took 3.0-3.5 s and returned the flat colour; after, 0.4-0.9
s, showing the dialog with the bar advancing. On the console's HOME menu,
pipelining and timing, see docs/HARDWARE_TEST.md 9.5.

**Cost.** A loading frame took 0.4-1 ms under Cemu (occasionally 10-20 ms
with font glyph uploads). With `hl2u_gpu_pipeline 1` (default) the flip wait
is at the next `Present` entry, long satisfied 200 ms later, and the frame in
flight has retired; with `hl2u_gpu_pipeline 0` each frame pays a
`GX2DrawDone` and up to one vsync (at most ~8% of a load at 5 frames/s).
Deferred frees (§12): frees within 100 ms of a loading `Present` are queued
until the next one instead of drained at once - at most one refresh interval
of freed memory is held.

---

## 16. `core2main`: the engine on a thread created on core 2 (2026-12-11)

The `qms` layout (§13) only pays off with the main thread off core 1, and
nothing may move there (§13, "withdrawn"): the default thread must never
change its own affinity, and a created thread stays on its creation core. So
the engine gets a thread *created* on core 2, and the default thread stays
on core 1 as the owner of GX2 and ProcUI.

**Switch.** The word `core2main` (or `coremove`) in `hl2u_map.txt`, with
`engine`. `main()` (src/main.cpp) reads the file itself before anything
else, because the choice is made before the engine has a command line. It
forces `mat_queue_mode 2` (engine_launcher.cpp) and adds `-hl2u_core2main` to
the engine's command line. Without the word nothing differs from before:
`main()` calls the same body on the default thread.

**Threads.**

| Core | L2 | Threads (core2main) |
|---|---|---|
| 0 | 512 KB | job workers 0 and 1, sound mixer, watchdog (priority 1), remote console (priority 20) |
| 1 | 2 MB | the **servant** (default thread, priority 16): GX2/ProcUI requests; the MatQueue thread (priority 17); AX/GX2 system callbacks |
| 2 | 1 MB | the **engine thread** (priority 16): simulation, client, recording the queue |

- `main()`: `wiiu::init` (WHBProcInit, WHBGfxInit, logs, debug kit) on the
  default thread, then `wiiu::runOnEngineThread` (platform/wiiu/
  gx2_servant_wiiu.cpp) creates the engine thread with
  `OS_THREAD_ATTRIB_AFFINITY_CPU2`, the default thread's priority and a 1 MB
  stack (the engine itself runs on its own 8 MB fiber), runs the old body of
  `main()` there, and turns the default thread into the servant until the
  engine thread returns.
- Main-thread identity goes with the body: tier0's
  `DeclareCurrentThreadIsMainThread` (`ThreadInMainThread`), platform_wiiu's
  `g_pMainThread`, the debug kit's main thread (watchdog heartbeat, hang
  snapshot, emergency exit), and the GX2 device owner (`gx2::OwnerInit` takes
  the engine thread; owner checks stay on, the core half of
  `GX2_CHECK_OWNER` is waived while forwarding).
- Threads the engine creates go to a chosen core through a creation hint:
  `HL2U_SetNextThreadCore(core)` makes the next `OSCreateThread` *from this
  thread* with "any core" affinity use that core (the link wraps
  `OSCreateThread`, gx2_servant_wiiu.cpp; the first 48 creations are logged
  `HL2U: threads: created ...`). The job pools (vstdlib/jobthread.cpp) put
  both workers on core 0 when the servant is up (worker 0 on core 2
  otherwise), the material system's MatQueue pool is created on core 1, the
  sound mixer on its `hl2u_snd_mix_core`, and `host.cpp`'s worker table says
  core 0. Nobody changes an affinity after creation; tier0's
  `ThreadSetAffinity` logs and refuses a change of another thread or of the
  default thread, and is a no-op when the affinity is already right.
- The debug kit's remote console thread is created on core 0 with
  `core2main` (core 2 otherwise).

**Forwarding GX2.** Every GX2 import the image uses that writes commands or
drives the display (56 of them, WHBGfx's included; engine_port/CMakeLists.txt
`HL2U_GX2_COREGUARD_WRAPS`) is wrapped by the core guard's asm trampoline
(gx2_coreguard_wiiu.cpp). Off GX2's core with the servant up, the trampoline
hands its saved r3-r10/f1-f8 and the real function to `HL2U_GX2Forward`: one
request slot, the servant runs the function with those registers
(`HL2U_CallWithRegs`) and returns r3, r4 and f1, which the trampoline puts
back. CPU-only `GX2Invalidate` still runs locally.

- **Synchronous, one at a time.** The caller waits for its call, so GX2 sees
  the calls in the engine's order, stack pointers passed as arguments stay
  valid, and return values are exact. No batching: in mode 2 the engine
  thread makes almost no GX2 calls (the MatQueue thread, on core 1, makes
  them directly), and in mode 0 (menus, loads, `Lock` sections) a forward is
  a cache-line round trip between two spinning cores. The rule if batching
  is ever added: only calls with no result and no pointer into the caller's
  stack may be posted without waiting, and any call with a result first
  drains the batch.
- **Spin, then sleep.** The engine thread spins `hl2u_c2m_spin_us` (200 us)
  for the result, the servant `hl2u_c2m_servant_spin_us` (50 us) for the
  next request; then each sleeps on an OSEvent. A "sleeping" flag, set with
  an atomic swap and taken back with a compare-and-swap, decides whether the
  other side owes a signal (a plain store + `sync` lost a wake-up under Cemu:
  its PPC `sync` does not order the host's store buffer).
- **Deferred GPU invalidates** (§13 item 2) still apply to static-mesh writes
  while recording a queued frame: they are cheaper than a forward each.

**ProcUI.** The engine thread's `HL2U_ProcessSystemMessages` forwards one
whole `ProcUIProcessMessages` pump per frame to the servant
(`wiiu::runOnServant`) - one forward a frame, the `fwd 1.0/f` of the perf
line in play. The release callback (HOME, entering the background) runs on
the servant: it waits up to 2 s for queued frames already handed to the
MatQueue thread to finish (`wiiu::waitQueuedFramesIdle`, a counter kept by
the material system around each queued frame) instead of `materials->Lock()`
from the wrong thread, then frees the buffers as before. In the background
the servant is blocked in ProcUI and the engine thread is blocked in its
forward of the pump.

**Exit.** `RunExit` runs the engine-side half on the engine thread (enter
hook, audio) and forwards the GX2/ProcUI half (`GX2DrawDone`, the ProcUI
exit cycle, `WHBGfxShutdown`, `_exit`) to the servant. The emergency exit
(debug kit) suspends the engine and MatQueue threads and forwards the same
tail with the slot's mutex bypassed (the engine thread may hold it).

**Hang reports** add the servant's registers and the slot's state
(`HL2U: watchdog: core2main slot state ...`).

**Perf line.** The `qms` field's `core <n>` is the engine thread's core
(2 with `core2main`); `| c2m eng core <n> fwd <x>/f <y> ms/f sl <n>`:
forwards per frame, the engine thread's time inside them per frame, and how
many forwards had to sleep (tools/bench/README.md).

**Verified (Cemu 2.6, 2026-12-11).** See the commit report; Cemu exercises
the concurrency but neither Espresso's speed nor its cache ordering.

**Hardware (2026-12-11, build_hw at 0888fd42, pipeline on, 8-map script,
fps / cpu ms, frame-weighted, first two lines per map dropped).** Default vs
`core2main` (`main` = engine thread's frame, `rt` = MatQueue busy):

| Map | default fps / cpu | core2main fps / main / rt |
|---|---|---|
| d2_coast_01 | 41.2 / 25.9 | 37.9 / 29.6 / 8.6 |
| d3_breen_01 | 42.5 / 23.1 | 37.9 / 26.6 / 4.2 |
| d1_eli_01 | 42.8 / 20.9 | 44.1 / 22.8 / 7.3 |
| d1_town_01 | 49.2 / 20.1 | 46.0 / 24.2 / 14.4 |
| d3_c17_01 | 50.0 / 19.8 | 49.2 / 20.9 / 5.9 |
| d1_canals_11 | 51.8 / 16.4 | 50.7 / 20.5 / 12.3 |
| d1_trainstation_02 | 59.5 / 12.0 | 59.5 / 16.9 / 16.3 |
| d2_coast_08 | 59.8 / 11.1 | 59.7 / 16.8 / 16.3 |

**Verdict: no gain.** On core 2 the engine thread *alone* takes as long as,
or longer than, the whole single-threaded frame (simulation + render) did on
core 1: moving 4-14 ms of playback to the MatQueue thread is more than eaten
by the engine work running slower on core 2 (1 MB L2 vs core 1's 2 MB; the
queue recording adds some too). Only d1_eli_01 gained (+1.3 fps). No hang,
no core-guard violation, 0 HANG lines; pictures match per element (the only
pixel differences are animated effects). In play 1 forward per frame (the
ProcUI pump, 0.02 ms); the pause menu stays queued (1 forward per frame). A
level load forwards every GX2 call (~3.8 us each on the console, up to ~29000
in the post-load window) and takes 0.1-0.5 s longer (5.3-6.1 s vs 5.2-5.6 s).
`!quit`: ProcUI exit cycle 931 ms (default 954 ms), clean. HOME not tested
(needs a hand on the pad); the foreground-release path ran on the servant
during the quit.

## 17. Threaded host: `host_thread_mode` (`htm`, 2026-12-11)

The engine's own Xbox 360 path, unchanged in shape: with `host_thread_mode`
on, `_Host_RunFrame` (engine/host.cpp) runs the client ticks and input on the
main thread, queues `_Host_RunFrame_Server_Async` (all of this frame's server
ticks: `SV_Frame` - entity think, NPCs, vphysics, player) as a thread-pool
job, and then renders, runs sound and `ClientDLL_Update` while the job runs.
At the end of the frame it joins the job (`WaitForAsyncServer`;
`ExecuteAndRelease` in single player, which runs the job itself if no worker
has started it) and only then runs `SV_SendClientUpdates`, which `SV_Frame`
deferred (`g_pDeferredServerWork`), so the pack/back-door writes into client
entities happen on the main thread with the server idle. The client renders
the previous tick's state: one frame of extra latency, as on the 360. The
path is skipped during loads and save/restore (`scr_drawloading`,
`sv.m_bLoadgame`).

This is ranked fix 1 in HARDWARE_TEST.md 10.2 (the server frame cost the
main thread 4.8-8.3 ms per frame).

**Switch.** The ConVar `host_thread_mode` (0 off, 1 if the pool has
threads, 2 forced); default 0 on Wii U (the engine's default is
`IsX360() ? 1 : 0`). The word `htm` in `hl2u_map.txt` (src/main.cpp) adds
`+host_thread_mode 1`; it can be switched at run time either way (the
engine re-reads it every frame).

**What had to change** (all `// HL2U:`):

- **The job never overlapped** (vstdlib/jobthread.cpp). Valve's POSIX
  `CJobThread::Wait` waits up to 100 ms on the shared queue's event before it
  looks at the thread's direct queue. A job pinned to a thread
  (`SetServiceThread`) was therefore still pending when the main thread
  reached the join, 121 frames out of 121, and ran inline: no overlap at
  all (first Cemu run, `inl 121`). On Wii U the worker now looks at both
  queues and the master's call without blocking, then sleeps on its own
  auto-reset wake event, which `CThreadPool::InsertJobInQueue` sets for
  the thread that can take the job (all threads for the shared queue). A set
  between the looks and the sleep is not lost; the 10 ms timeout only
  bounds the latency of the master's suspend/exit calls. This also wakes
  workers at once for `ParallelProcess` jobs.
- **Which worker** (engine/host.cpp). The server job is pinned to one worker
  as on the 360 (`g_nServerThread`, `SetServiceThread`), now worker 0: on
  core 2 (1 MB L2) in the default layout. Core 0 has the sound mixer, the
  watchdog and the smallest L2; core 1 is the main thread. With `core2main`
  (section 16) both workers are on core 0 and the engine thread is on core 2,
  so `htm` and `core2main` together put the server on core 0 (untested).
  Nothing changes a thread's affinity: the worker was created on core 2
  (`HL2U_SetNextThreadCore`), and the job only picks the thread.
- **Worker stacks 1 MB** (were the 360's 256 KB): the whole server frame
  (AI, IVP, entity think) now runs on a worker.
- **Console text off the main thread** (engine/console.cpp). `Con_ColorPrint`
  from the server job would write into the vgui console and notify panels
  while the main thread paints them. Off the main thread the text goes to the
  port's log at once (a hang keeps it) and into 32 fixed slots; the main
  thread prints them to the console after the join (host.cpp) or at its next
  print (`g_bHL2UConReplaying` keeps the log from getting the line twice;
  overflow is counted and reported).
- **vphysics' box-collide cache** (vphysics/physics_collide.cpp) is shared by
  the client's and the server's physics; `BBoxToCollide` and `IsBBoxCache`
  take a mutex.
- **Off-main-thread watch** (platform_wiiu.cpp `HL2U_NoteOffMainThread`):
  `CMaterialSystem::FindMaterialEx`, `FindTexture`, `CreateMaterial` and a
  real model load in `CModelLoader::LoadModel` are main-thread-only by design
  (the material dictionary asserts it). Reached from another thread they log
  `HL2U: offmain: <what> '<name>' from thread ...` (first 32) and count. A
  runtime precache of a model nothing loaded at map start, from the server
  frame, would show here; none has (below).

Shared state the 360 already guarded is left as Valve wrote it: the MDL
cache and data cache locks, `Cbuf_AddText` from the server thread
(cmd.cpp), server sounds (they go to the client as messages, sent after the
join), the client's `ParallelProcess` (shared queue, the main thread takes
items itself, so it never waits behind the server job).

**Perf line.** `| htm <threaded>/<frames> wait <ms> inl <n> offm <n>`
(tools/bench/README.md): host frames that ran the server as a job, the main
thread's wait at the join per such frame, jobs no worker had started by then
(run inline: no overlap), and off-main-thread watch hits. `host sv` is the
server frame wherever it ran (on the worker with `htm`), so `cpu` no longer
contains it. The VPROF profile sees `WaitForAsyncServer` instead of
`_Host_RunFrame_Server` (scopes on other threads are not recorded).

**Cemu 2.6 (multi-core recompiler, build/ at 3ee0eb28).** Stability only:
Cemu caps at 60 fps and does not model the console's CPU.

- 15-map tour (`htm` word; per map 20 s at `host_thread_mode 1`, then 20 s
  at 0, map changes with 1): no crash, hang, core-guard violation or
  off-main-thread hit; `inl 0` on every line, main-thread wait 0.00-0.04 ms
  per frame. Main-thread `cpu` 0.4-2.0 ms lower with 1 on every map.
- Behaviour run (`htm`): save; a real `trigger_changelevel` crossed inside
  the threaded server frame (setpos into the trigger: d1_canals_01 ->
  01a, d1_town_01 -> 01a, d3_c17_01 -> 02); load; `kill` and load; 11
  physics props (explosive barrels, crates, a container) and a zombie
  spawned on d1_town_01, then every prop broken (`ent_fire prop_physics
  break`: explosions, gibs, physics); load of a save made after that;
  d3_breen_01 90 s of its opening scenes, d1_eli_01 70 s. All passed, threaded
  on every map, `offm 0`. The log's errors are the same content messages as
  without `htm` (unknown decal shader, gibs without collision models, no
  `.HL1` for a level not visited yet).

**Hardware (2026-12-11, build_hw at 3ee0eb28, vsync on, `hl2u_gpu_pipeline
1`, `hl2u_vprof 0`, `tools/bench/htm_ab.txt`: per map 0, 1, 0, 1 stretches of
24, 24, 12, 12 s at the spawn point over yaws 0/90/180/270; frame-weighted,
`tools/bench/htm_ab.py`).**

| Map | fps 0 / 1 | cpu 0 / 1 | host sv 0 / 1 | host rend 0 / 1 | wait 0 / 1 | gpu |
|---|---|---|---|---|---|---|
| d2_coast_01 | 41.7 / **47.3** | 23.4 / 19.8 | 4.6 / 2.5 | 17.8 / 18.1 | 0.4 / 1.2 | 9.2 |
| d3_breen_01 | 40.6 / **43.3** | 24.3 / 22.6 | 8.8 / 5.3 | 14.3 / 18.2 | 0.2 / 0.3 | 8.4 |
| d1_eli_01 | 44.1 / **52.3** | 20.4 / 17.5 | 4.9 / 2.6 | 16.2 / 15.9 | 2.2 / 1.5 | 12.2 |
| d1_town_01 | 53.0 / **54.8** | 17.8 / 15.0 | 6.0 / 3.0 | 11.5 / 14.1 | 0.9 / 3.1 | 5.5 |
| d3_c17_01 | 53.9 / **59.2** | 17.5 / 14.1 | 4.6 / 2.9 | 12.0 / 13.4 | 0.9 / 2.6 | 5.8 |
| d1_canals_11 | 56.0 / **56.7** | 13.3 / 11.1 | 3.8 / 2.2 | 12.7 / 15.0 | 4.5 / 6.4 | 6.7 |
| d2_coast_08 | 59.6 / 59.9 | 11.6 / 9.2 | 4.2 / 2.2 | 11.4 / 13.9 | 5.0 / 7.3 | 5.4 |

(`cpu`: main thread, end of Present to the next Present; `host sv`: per host
frame, on the main thread with 0 and on the core-2 worker with 1; `host
rend`: the main thread's render segment.) With 1: `inl 0` and wait 0.01 ms
on all 155 threaded perf lines (the worker always finishes before the main
thread gets to the join), `offm 0`, no hang, no crash, no watchdog report,
no core-guard violation; `!quit` clean (ProcUI exit cycle 949 ms).

- **Every map gains**: main-thread CPU 1.7-3.6 ms lower, fps +0.3 to +8.2.
  The server frame per host frame is about half on the worker (more
  frames, fewer ticks each), and it costs the main thread nothing at the
  join.
- **The gain is smaller than the server cost**: the main thread's render
  segment grows 1.3-3.9 ms with the server running beside it (not on breen
  and eli, where the scene also changes between stretches). Each core has its
  own L2, so the likely cause is the shared bus and memory (bandwidth and
  latency), not cache eviction; not measured. On
  canals_11 and coast_08 the remaining frame is now mostly `wait` (flip and
  GPU), so the CPU saving no longer shows as fps there.
- **Picture**: no change expected beyond the one-frame lag; not checked by
  capture in this run.

**Not done / risks.**
- A model or material first loaded at run time from the server frame would
  run the material system off the main thread at the same time as rendering:
  the `offm` count would show it. None in the Cemu runs or the hardware A/B;
  HL2 precaches at map start, so it needs an entity that loads a model it
  never precached.
- Physics: client and server IVP environments run concurrently. Valve
  shipped this on the 360; beyond the box cache nothing in vphysics was
  audited. The hardware A/B had little physics; the physics/explosion test
  ran on Cemu only.
- HOME menu and level transitions with `htm` on the console are not tested
  (Cemu only); the A/B changed maps with `host_thread_mode 0`.
- `htm` with `core2main` or `qms` not tested.
- Default stays off until a longer play session on hardware.

## 18. Dynamic-mesh white fill, settled decals, vis-mark restore (2026-12-12)

The main-thread fixes in docs/HARDWARE_TEST.md 10.3. Each has a switch for A/B testing, and all default to on.

- **`hl2u_dynmesh_fill_once`** (gx2_mesh.cpp, gx2_frame.cpp)
  - Problem: `CGX2Mesh::Lock` on a dynamic mesh set the colour of every locked vertex to `0xFFFFFFFF`, because the shaders read a colour stream that callers may leave unwritten. A lock of N vertices therefore cost N × 128 bytes of stores, whatever the caller then wrote. `R_DrawDecalsAll` and `DispInfo_DrawDecalsGroup` lock `min(g_nMaxDecals × 5, 8192)` vertices for each material bucket, so about 1 MB was written per lock, about 50 times a frame.
  - Each `DynamicPage_t` now keeps two marks:
    - `m_nHL2UWhiteEnd`: vertices below it were filled white since the slice's `BeginFrame`.
    - `m_nHL2UDirtyEnd`: vertices below it were handed to a caller, which may have written them. `Unlock` raises it by the vertices the caller claimed.
  - A lock fills `[begin, min(end, max(dirty, begin)))` and `[max(white, ...), end)`. Every vertex the caller gets is still white, as before.
  - `BeginFrame` resets both marks for the pages of the new slice.
- **`hl2u_decal_static`** (r_decal.cpp, decal_private.h)
  - A decal sort bucket whose list has not changed for `hl2u_decal_static_settle` frames (default 30) is copied into a static mesh. Valve's code writes the vertices: same offsets, lightmap coordinates and colour.
  - It is drawn with the bindings of `R_DrawDecalMeshList`, after any pending dynamic batch is flushed.
  - Valve's loop takes over when:
    - the bucket changes (a decal is added, removed or fading);
    - the lightmap page, normal/tangent state or offset differs;
    - `flFade != 1`;
    - wireframe is on;
    - the decal is dynamic or distance-scaled.
  - Static meshes are freed in `R_DecalSortInit` and `R_DecalTerm`.
- **`hl2u_vismark_restore`** (mod_vis.cpp): see HARDWARE_TEST.md 10.3. `2` = check each restore against a full mark (Cemu: 0 mismatches on the 15-map tour).
- **`hl2u_pp_onejob`** (vstdlib/jobthread.h): a two-item `ParallelProcess` call queues one job.

On Cemu, captures with each switch off and on are identical (within capture noise). Hardware results go in HARDWARE_TEST.md 10.3.
