# The world: linking the renderer to the engine, and rendering a BSP

> **Status (2026-10-14).** This document is the design and log of the port's own
> world renderer, the **default path** (no `engine` word in `hl2u_map.txt`). For
> gameplay it is **superseded by the engine path**: Valve's engine, loader,
> game code and renderer running on the same GX2 backend
> ([ENGINE_BRINGUP.md](ENGINE_BRINGUP.md) "Current state"). The default path is
> kept in the image for A/B comparisons (docs/TESTING.md §4.4). Read what follows
> as the record of that path: option C in §1 was chosen when the
> full engine was priced at "months", and [ENGINE_BRINGUP.md](ENGINE_BRINGUP.md)
> is where that price was replaced by a measurement. "No game DLL", "no
> physics" and "M4 unmet" below describe the default path as the sections were
> written; the engine path has game code and physics. Statements here were not
> re-audited against the code in this pass.

M4's acceptance is "a loaded map renders recognisably, lit", and it is the one
milestone whose shaders are finished and verified while the milestone itself is
unmet. Nothing has ever handed `LightmappedGeneric` a real surface, because the
port has no BSP loader and no engine to call one.

This is the plan for closing that gap. Read [RENDERER.md](RENDERER.md) first —
especially §1 (the material system is the renderer), §9 (milestones) and §10.1
(the integration surface). This document assumes all of it.

---

## 1. The decision: how much engine to bring up

This is the only architectural choice that matters here, and everything below
follows from it. Three answers, in increasing fidelity and cost:

| | What it is | Time to first lit surface | What it costs |
|---|---|---|---|
| **A. Full engine** | Compile `engine`, `client` and `server`, run `host`, type `map d1_trainstation_01` | Months | Correct, and unreachable from here. Requires datacache, mdlcache, studiorender, vphysics, soundsystem, the entity system, networking, `gameui`, and the client/server module boundary — none of which the world path needs in order to draw |
| **B. Vendored world slice** | Compile Valve's `modelloader.cpp`, `gl_rsurf.cpp`, `matsys_interface.cpp`, `gl_matsysiface.cpp`, `gl_lightmap.cpp`, `disp*.cpp`, `cmodel*.cpp` verbatim, stub everything they reference | Weeks, most of them spent on stubs | Exact Valve semantics. But every one of those files includes `client.h`, `server.h`, `host.h`, `cdll_engine_int.h` and reaches `host_state`, `cl`, `g_ClientDLL`, `EngineVGui()`, `g_pQueuedLoader`, `g_pMDLCache`, `OverlayMgr()`, `StaticPropMgr()`. Each stub is a place a silent wrong answer can hide, which is the failure mode this port already spends most of its debugging on |
| **C. Port-owned world module** | `engine_port/src/world/` reads the BSP into Valve's own `worldbrushdata_t` and draws it through the material system directly | Days to geometry, a week or two to lit and culled | No engine coupling at all. Displacements, decals, overlays, water and static props become re-implementations rather than inherited code |

**Recommendation: C, built so that B becomes cheap later.**

The argument is not "C is less work" — it is about what each option actually
requires you to get right, and the answer is not the obvious one:

- **The hard, fiddly part is already done and already proven.** Lightmap page
  allocation, packing, `UpdateLightmap`, page binding and the second texcoord
  set all live in `cmatlightmaps.cpp`, which is compiled and live, and
  `main.cpp` already drives one page end to end
  (`BeginLightmapAllocation` → `AllocateLightmap` → sort id → page id →
  `UpdateLightmap` → `BindLightmapPage`). Scaling that from one surface to
  twenty thousand is a loop, not a new subsystem.
- **The parts of Valve's code that are genuinely load-bearing are small and
  liftable.** `SurfSetupSurfaceContext`, `SurfComputeTextureCoordinate`,
  `SurfComputeLightmapCoordinate` and `BuildMSurfaceVertexArrays`
  (`matsys_interface.cpp:1778-1948`) touch nothing but `worldbrushdata_t`,
  `MSurf_*` and `CMeshBuilder`. `RegisterLightmappedSurface` and
  `MaterialSystem_RegisterLightmapSurfaces` (`gl_matsysiface.cpp:216-345`)
  touch nothing but `host_state.worldbrush`, `materials` and those same
  accessors. Copy them; do not paraphrase them.
- **The parts that are knotted into the engine are the parts the first lit
  frame does not need:** dynamic lights, lightstyles, decals, overlays, the
  shadow manager, area portals, the client entity list, water volumes and
  static props.
- **`worldbrushdata_t` is the seam.** Build *Valve's* structure, not a
  port-owned one. Then `gl_rsurf.cpp` and friends can be dropped in later
  without a data conversion, and every `MSurf_*` accessor, every `SURFDRAW_*`
  flag and every piece of surface math keeps working unmodified. This is what
  makes B cheap later rather than a rewrite.

So: **port-owned loading and traversal, Valve's data structures and Valve's
surface math.**

---

## 2. Phase 0 — Endianness, and getting at the file

**Done, verified under Cemu.** `engine_port/src/world/bsp_swap.cpp` swaps headers
and lumps, `bsp_probe.cpp` describes a map without loading it,
`tools/bsp_lumps.py` is the host-side reference, and the `AddMapPackFile` bug in
§2.2 is fixed.

The host reference has been run against stock HL2 content — `credits`,
`background01/02/03/05`, `d1_trainstation_01`, `d1_canals_01`, `d2_coast_03`,
spanning BSP versions 19 and 20, LDR and HDR, with and without displacements —
and every lump divides into a whole number of elements on all of them, which
validates every struct size in the table. Then the same table was produced on
Espresso from the same file and diffed against it.

**The first device run disagreed on exactly two lines, and both were worth
having.** Neither was a swap fault — every offset, length, lump version, derived
count, and the world bounding box matched on the first attempt, which is the
part that says the byteswap is right. What differed was how two lumps *reported*
their element counts:

- `LUMP_LIGHTING` reported `-` rather than a luxel count, because "needs no
  swap" had been conflated with "has no element size".
- `LUMP_VERTNORMALS` reported 42 rather than 14, because it swaps as floats —
  correctly, and identically to swapping Vectors — but its count means normals.

Both came from one modelling error: a single field standing for two different
things. The size a lump is *swapped* in and the size it is *reported* in are now
separate, `LUMP_VECTOR` and `LUMP_NOSWAP_SIZED` name the two cases where they
diverge, and the malformed-lump check uses the reporting size because it is the
stricter of the two.

The lesson is about the test rather than the code: a diff against an
independently written reference caught a discrepancy that no amount of looking
at plausible output would have. Both wrong values *were* plausible.

With those fixed, the device's 49-line table is byte-identical to the host's,
and the map pak mounts (§2.2). Phase 0 is met.

Do this before anything else. It is a prerequisite for every later phase, it is
where the silent failures live, and it is the phase with a known bug already in
the tree.

### 2.1 The engine's BSP loader has no byteswap path at all

Worth stating plainly, because it is easy to assume otherwise: Valve's 360
pipeline swapped BSPs **offline**, in `bsppack.dll`, producing a `.360.bsp` that
the runtime then read natively (`modelloader.cpp:5341-5364`). The runtime loader
byteswaps nothing. `bspfile.h` carries no byteswap datadescs;
`modelloader.cpp` defines exactly two, for `lump_t` and `dheader_t`, and only so
that `Map_IsValid` can check a header.

Every `Mod_Load*` function overlays a struct on raw file bytes. On Espresso all
of them are wrong.

### 2.2 A live bug: the map's own pak silently does not mount

`CBaseFileSystem::AddMapPackFile` (`filesystem/basefilesystem.cpp:1197-1210`)
reads a `dheader_t` straight off disk and tests:

```c
if ( header.ident != IDBSPHEADER || header.version < MINBSPVERSION || header.version > BSPVERSION )
{
    Trace_FClose( fp );
    return;          // no warning, no error, nothing
}
```

On big-endian that test always fails and the function returns quietly. This is
the *same shape of bug* as the VPK marker test the README documents — a magic
number compared before anything is swapped — and the consequence is the same
class of thing: the map's embedded pak lump holds its built cubemap VTFs and any
map-specific materials, so those all resolve to the error material and nothing
says why.

Fix it with the header swap, in the same change as everything else in this
phase. Note the port already mounts `hl2_pak_dir.vpk`; that is a *different*
thing (shared map content), and it does not cover the per-map pak.

`sv_main.cpp:2581` is where the engine mounts the BSP itself as a search path
(`AddSearchPath( szMapFile, "GAME", PATH_ADD_TO_HEAD )`). The port's loader has
to do the same, at the head, before any material lookup.

**Verifying the fix has a trap of its own, which cost a round.** The obvious
check — mount the BSP, then `FindFirstEx` for something inside it — reports
nothing found even when the mount worked perfectly.
`CBaseFileSystem::FindFirstHelper` skips pack search paths outright unless the
caller asked for the path ID `"BSP"` by name
(`basefilesystem.cpp:4062`, and again at `:4179`), a deliberate guard against
arbitrary lookups reaching into an untrusted map. So enumeration under `"GAME"`
says nothing either way.

Check the search path list instead — `GetSearchPath( "GAME", true, ... )` has to
contain the `.bsp` — and mount under `"BSP"` as well if you want to enumerate
the contents. On `credits.bsp` that yields `mounted=yes` and one entry at the
pak root, `materials`, which matches what a host-side `zipfile` read of the same
lump finds: a single `materials/maps/credits/cubemapdefault.vtf`.

### 2.3 Swap at load time, not offline

The offline route is tempting because `SwapBSPFile` already exists. Reject it:
it makes every user preprocess their own assets, it forks the content tree, and
it contradicts the position the port has already taken and validated for VTF and
VPK — *read stock little-endian PC assets and swap them ourselves*. The README
says this in as many words, and `IsByteswappedAssetPlatform()` exists precisely
so endianness gates do not accidentally select 360 asset *variants*. Use it
here too; do not reach for `IsX360()`.

### 2.4 The recipe, which already exists

`utils/common/bsplib.cpp:41-450` contains a complete set of
`BEGIN_BYTESWAP_DATADESC` tables for every BSP structure — 56 of them, including
`dface_t`, `dvertex_t`, `dnode_t`, `dleaf_t`, `texinfo_t`, `dtexdata_t`,
`ddispinfo_t`, `CDispVert`, `dmodel_t`, `dedge_t`, `dprimitive_t`,
`dworldlight_t`, `dcubemapsample_t` and the static-prop game lumps. `CByteswap`
itself is in `public/tier1/byteswap.h` and is available at runtime.

`SwapBSPFile` also enumerates which type each lump is. Lift that list — it is
the specification:

| Lump | Swap as |
|---|---|
| `MODELS`, `VERTEXES`, `PLANES`, `NODES`, `TEXINFO`, `TEXDATA`, `EDGES`, `BRUSHES`, `BRUSHSIDES`, `AREAS`, `AREAPORTALS`, `LEAFWATERDATA`, `CUBEMAPS`, `OVERLAYS`, `PRIMITIVES`, `PRIMVERTS`, `DISPINFO`, `DISP_VERTS`, `DISP_TRIS` | their datadesc |
| `FACES`, `ORIGINALFACES`, `FACES_HDR` | `dface_t` datadesc |
| `LEAFS` | `dleaf_t` (32 bytes), **or** `dleaf_version_0_t` (56) when the lump version is 0 — v0 carries the ambient cube inline. Stock HL2 is v0 |
| `WORLDLIGHTS`, `WORLDLIGHTS_HDR` | `dworldlight_t` (100 bytes), **or** `dworldlight_version0_t` (88) when the lump version is 0. **Upstream has no table for v0**, and stock HL2 is v0 — see below |
| `SURFEDGES`, `TEXDATA_STRING_TABLE` | `int` |
| `LEAFFACES`, `LEAFBRUSHES`, `PRIMINDICES`, `VERTNORMALINDICES`, `LEAFMINDISTTOWATER` | `unsigned short` |
| `VERTNORMALS`, `CLIPPORTALVERTS` | `Vector` |
| `ENTITIES`, `TEXDATA_STRING_DATA` | nothing — text |
| **`LIGHTING`, `LIGHTING_HDR`** | **nothing** — `ColorRGBExp32` is three bytes and a signed char |
| `VISIBILITY` | bespoke: an `int numclusters` followed by `numclusters` pairs of `int` offsets, then RLE bytes. Swap the header only (`SwapVisibilityLump`, `bsplib.cpp:1805`) |
| `GAME_LUMP` | bespoke: swap `dgamelumpheader_t` and each `dgamelump_t`, then dispatch per lump id and version (`SwapGameLump`, `bsplib.cpp:1048`) |
| `PHYSCOLLIDE`, `PHYSDISP` | bespoke; not needed until collision matters |
| `PAKFILE` | nothing — it is a ZIP, and the filesystem already handles those |

The `LIGHTING` row is the one to internalise: it is the largest lump in the file
and it needs no swap at all, which means "the lightmaps are black" will never be
an endianness problem.

**Two corrections to upstream's tables, both found by building this and both
affecting stock HL2 content.** They are worth recording because the shape of
each is a general hazard, not a one-off:

- **`LUMP_WORLDLIGHTS` version 0 has no table upstream at all.** The lump is
  versioned and `bsplib.cpp` only ever described version 1, because by the time
  the 360 pipeline existed everything it shipped was version 1. Stock HL2 is
  version 0. Measured on `background01`: the lump is 528 bytes, which is 6
  elements at the version-0 size of 88 and *not* a whole number at version 1's
  100. Swapping it as version 1 would read every field after `normal` from the
  wrong offset. `bsp_swap.cpp` supplies the missing table.
- **`dworldlight_t`'s own table is missing `shadow_cast_offset`.** The struct
  grew that field after the table was written and the table was never updated,
  so upstream's version-1 swap silently leaves it in disk order. The datadesc
  addresses each field by `offsetof`, so a missing entry drops one field rather
  than shifting the rest — which is exactly why nobody noticed.

The lesson generalises past these two: **a versioned lump is a place where the
360 pipeline's coverage and this port's needs diverge**, because Valve only
ever had to swap the versions their own tools emitted, and this port reads
whatever shipped in 2004.

### 2.5 Where the code goes

`engine_port/src/world/bsp_swap.cpp` — the datadesc tables copied from
`bsplib.cpp` plus one
`SwapLump( int lumpId, void *pData, int nSize, int nVersion )` dispatch. It must
not include `bsplib.h`; that header drags in the whole compile-tools world.

**Acceptance.** `world::BspProbe` opens a map, swaps the header, and prints the
lump table — id, name, offset, length, version, element count — plus the BSP
version and the world bounding box. It runs from `main.cpp` before the material
system, so a fault in it is unambiguously a BSP fault rather than something that
surfaced after the device came up.

There is no usable command line on this platform, so with no argument it lists
what is on the card, smallest first, and probes the smallest map. Under Cemu,
`-bspprobe <mapname>` picks one.

Then diff it against the host:

```bash
python tools/bsp_lumps.py <path>/maps/credits.bsp > host.txt
grep '^HL2U: bsp:' device.log | grep -v '\[pak\]' > device.txt
diff host.txt device.txt
```

The `[pak]` lines are excluded because they have no host equivalent —
`bsp_lumps.py` reads a file, it does not mount one. They are the separate check
described below.

The two must agree exactly. Both print in the same format for that reason, and
`bsp_lumps.py` is deliberately a *separate* implementation — a table generated
from the same source as the thing it checks would agree with it whether or not
either was right.

Three things the probe is built to make loud rather than plausible:

| What it prints | What it means |
|---|---|
| `<- OUTSIDE FILE` on any lump | The header did not swap. Offsets come out in the hundreds of millions, which is not easy to mistake for a real one |
| A count like `1995+8?` | The lump length is not a whole number of elements, so the struct layout here disagrees with the file. A *different* fault from a byte-order one, and worth separating |
| `world bounds are not a plausible map` | The first check that reads a swapped *lump* rather than the header. HL2 lives in a ±16384 world, so a real map is a few thousand units across and an unswapped float is about 1.4 billion |

---

## 3. Phase 1 — Loading: BSP → `worldbrushdata_t`

**Done, verified under Cemu.** `engine_port/src/world/bsp_load.cpp` builds a
`worldbrushdata_t` and publishes it as `host_state.worldbrush`;
`world::BspValidateWorld` checks it structurally.

Two things settled the design before a line was written. First,
`gl_model_private.h` **compiles standalone** — outside the engine target,
against six include directories (`engine`, `public`, `public/engine`,
`public/tier0`, `public/tier1`, `common`) and nothing else. It is all
declarations; no engine object is linked. So the loader uses Valve's real
structures rather than a port-owned imitation, which is the §1 decision made
concrete. Second, `host_state` is three fields and one method, defined in
`host.cpp`, which is compile-only and not linked — so the world module defines
it. That is not a workaround: every `MSurf_*` accessor takes
`worldbrushdata_t *pData = host_state.worldbrush` as a default argument, so
populating it *is* the interface Valve's surface code is written against.

Measured on stock content:

| | `credits` | `background01` |
|---|---|---|
| verts / surfaces / leafs / nodes | 35 / 16 / 29 / 27 | 4519 / 1811 / 1140 / 1107 |
| texinfo / texdata | 16 / 2 | 1880 / 348 |
| resident | 256 KiB | 2170 KiB |
| max vertex-to-plane deviation | 0.0000 | 0.2262 |
| lighting lump accounted for | 18304 / 18304 | 1436312 / 1436312 |

`engine_port/src/world/bsp_load.cpp`. Follow `CModelLoader::Map_LoadModel`
(`modelloader.cpp`) as the running order, because **the order is load-bearing**
and the comments in it say why:

```
Mod_LoadVertices        LUMP_VERTEXES
Mod_LoadEdges           LUMP_EDGES          (temporary; consumed by surfedges)
Mod_LoadSurfedges       LUMP_SURFEDGES      -> vertindices
Mod_LoadPlanes          LUMP_PLANES
Mod_LoadTexdata         LUMP_TEXDATA + TEXDATA_STRING_TABLE + TEXDATA_STRING_DATA
Mod_LoadTexinfo         LUMP_TEXINFO        -- must follow texdata
Mod_LoadLighting        LUMP_LIGHTING       -- must follow texinfo
Mod_LoadPrimitives / PrimVerts / PrimIndices
Mod_LoadFaces           LUMP_FACES          -- must precede vertnormals
Mod_LoadVertNormals / Mod_LoadVertNormalIndices
Mod_LoadLeafs           LUMP_LEAFS          -- must precede marksurfaces
Mod_LoadMarksurfaces    LUMP_LEAFFACES
Mod_LoadNodes           LUMP_NODES
Mod_LoadSubmodels       LUMP_MODELS
```

Skip, for now: occlusion, leafwaterdata, cubemap samples, leafmindisttowater,
overlays, worldlights, displacements (Phase 7), game lumps (static props are a
separate milestone — they need MDL/VVD/VTX and `studiorender`).

Three notes on the transcription:

- **`dface_t` → `msurface1_t` + `msurface2_t` + `msurfacelighting_t` +
  `msurfacenormal_t` is a split, not a copy.** Source stores one logical surface
  across four parallel arrays for cache reasons. `Mod_LoadFaces`
  (`modelloader.cpp:1902`) is the authority; the `MSurf_*` accessors in
  `gl_model_private.h` are what everything downstream uses, and they assume that
  split.
- **`CalcSurfaceExtents`** (`modelloader.cpp:1624`) computes each surface's
  lightmap extents and mins from its texinfo and vertices. It is the input to
  lightmap allocation, so an error here shows up as garbled lighting, not as a
  load failure.
- **Allocation.** `zone.cpp` (the hunk) is already in
  `nilusr_engine_bootstrap`, so `Hunk_Alloc` is available if that target is
  linked. If pulling it in is awkward, a port-owned bump arena freed wholesale at
  map unload is equivalent and has no dependencies — the world data is allocated
  once and never individually freed, which is the whole reason Valve uses a hunk.

**Acceptance.** A census line per lump — counts, and the world bounding box from
`LUMP_MODELS[0]`. The bounding box is the strong check: HL2 maps live in a
±16384 world and a real one comes back a few thousand units across. Numbers in
the millions, or an all-zero box, means the swap or the struct layout is wrong.
Follow it with a text dump of the first surface's vertices and confirm they form
a planar convex polygon — vertices that are not coplanar mean `surfedges` sign
handling is wrong (a negative index means read that edge backwards), and that is
the single most common transcription error in this phase.

---

## 4. Phase 2 — Materials

**Done, verified under Cemu.** `world::ResolveMaterials` in `bsp_load.cpp`.

Split out from the load rather than done inside it, which is where the engine
does it (`Mod_LoadTexinfo`). Loading needs only the filesystem, so it runs
before the material system and a fault there is unambiguously a BSP fault; this
needs a live material system and is where content problems surface instead.

Measured on `background01`, 348 texdata across 1880 texinfo:

```
materials 348/348 texdata resolved, 1880/1880 texinfo bound
  shader LightmappedGenericWiiU        339 (97%)
  shader TexturedWiiU                    8 (2%)
  shader WorldVertexTransitionWiiU       1 (0%)
```

No `shader_error`, no unresolved materials, and the distribution is the shape
RENDERER.md's whole-game census predicts — `LightmappedGeneric` dominant among
world materials, with the sky falling back to `UnlitGeneric` → `TexturedWiiU`.
So Phase 4 has real materials to bind and the M4 shader will actually be
exercised.

Two implementation notes that are easy to get wrong:

- **`FindMaterial` *and* `IncrementReferenceCount`**, which is what
  `GL_LoadMaterial` (`gl_draw.cpp:65`) does. `FindMaterial` hands back a
  material at refcount zero and `CMatRenderContext::Bind` silently substitutes
  the error material for anything at zero, so skipping the increment looks
  exactly like a broken shader. `main.cpp` already carries this scar from the
  test cube.
- **Resolve per texdata, not per texinfo.** 1880 texinfos share 348 texdata on
  this map, so resolving per texinfo would call `FindMaterial` five times over
  for the same name.

Each `dtexdata_t` names a material through `LUMP_TEXDATA_STRING_TABLE` →
`LUMP_TEXDATA_STRING_DATA`; `Mod_LoadTexinfo` resolves it with
`materials->FindMaterial( name, TEXTURE_GROUP_WORLD )`.

Mount the BSP as a search path at the head first (§2.2), or map-specific
materials miss.

**The trap RENDERER.md flags before M4 lands here in full.** A VMT naming an
unregistered shader still produces a material, and that material answers
`IsErrorMaterial()` with **false** — only the shader was substituted, with
`shader_error`, which sets no render state at all. Every brush face in HL2 is
`LightmappedGeneric`, so one missing registration turns the entire world into
geometry with no depth test and no culling, which looks exactly like a renderer
bug. **Check `GetShaderName()`, not `IsErrorMaterial()`**, and log the
distribution.

**Acceptance.** A histogram at load: material count, how many resolved, and the
tally by resolved shader name. `tools/vmt_shader_census.py` already computes the
whole-game expectation (87.6% coverage, `LightmappedGeneric` dominant among world
materials) — a single map should land in the same neighbourhood. A map reporting
100% `Wireframe` or 100% `shader_error` is the trap above, not a content problem.

---

## 5. Phase 3 — Lightmaps

**Done, verified under Cemu.** `world::AllocateLightmaps` and
`world::UploadLightmaps` in `bsp_load.cpp`.

| | `credits` | `background01` |
|---|---|---|
| lightmapped / white surfaces | 16 / 0 | 1408 / 403 |
| sort ids (paged + white) | 1 (1 + 0) | 238 (229 + 9) |
| pages | 1 × 512×32 | 1 × 512×256 |
| surfaces uploaded | 16 | 1408 |

The numbers reconcile, which is the check that matters: `background01` has 229
lightmapped materials and 9 that need a white lightmap, and `GetSortInfo` fills
exactly 238 entries. One 512×256 page holds the 89418 unbumped luxels at 68%
occupancy.

The phase where getting the *order* right matters more than getting the code
right — and the first attempt got a *different* ordering wrong than the one
this section was written to warn about. See §5.1.

### 5.1 Registration order is part of the algorithm

**`BeginLightmapAllocation()` comes before the sort, not after.** This is the
one that cost a round, and it is invisible unless you know to look:
`CMatLightmaps::BeginLightmapAllocation` calls `EnumerateMaterials`
(`cmatlightmaps.cpp:291`), which is what *assigns* every material its
enumeration id — and the sort's second key is that id. Sort first and you are
sorting on ids that have not been handed out yet.

Nothing complains. `AllocateLightmap` increments `m_numSortIDs` every time the
material *changes* between consecutive calls, on the assumption that the caller
grouped them; feed it an ungrouped run and it hands out a sort id per surface
instead of per material. Measured on `background01`: **1134 sort ids instead of
238**. `GetSortInfo` then walks the material dictionary once and fills only the
first 238 entries, leaving 896 holding whatever `new[]` left there — read later
as lightmap page ids. Only 275 of 1408 surfaces uploaded, and the rest would
have rendered unlit.

The `Assert( m_numSortIDs == sortId )` at the bottom of `GetSortInfo` is exactly
the tripwire for this, and it is compiled out in release.

Two defences worth keeping, because this class of bug will recur:

- **Poison the sort-info array before `GetSortInfo` fills it.** Zeroing is not
  enough — page 0 is a valid page, so an unfilled entry would be
  indistinguishable from a real one and would silently write one surface's
  lightmap over another's. A sentinel distinct from `_WHITE` (-1),
  `_WHITE_BUMP` (-2) and `_USER_DEFINED` (-3) makes unfilled entries countable.
- **Report paged / white / unfilled separately.** A raw max over page ids is
  meaningless when white pages are negative sentinels, and "N pages" hides the
  failure entirely.

Then the sort itself. `MaterialSystem_RegisterLightmapSurfaces`
(`gl_matsysiface.cpp:304`) orders every surface, by:

1. lightmapped before unlightmapped,
2. then material enumeration id,
3. then lightstyled before not,
4. then **descending lightmap area**.

That is not tidiness. `AllocateLightmap` returns a *sort id*, and surfaces
sharing a material must land in a contiguous run of sort ids or the world cannot
be batched by material at all; the area sort is what keeps the packer from
fragmenting pages. Copy the comparator (`LightmapLess`,
`gl_matsysiface.cpp:263`) verbatim, including the `#if 1` branch — the `#else` is
a superseded heuristic Valve left in place and measured against.

One addition worth making when transcribing it: `qsort` is not stable, so break
ties on surface index. Without that the sort id a surface receives can differ
between runs of the same map, and two logs stop being comparable — which is the
property most of the checks in this document depend on.

### 5.2 Allocation and addressing

Per surface: `lightmapSize = extents + 1`; bumped surfaces allocate
`width * (NUM_BUMP_VECTS+1)` so the four maps sit side by side. Unlightmapped
surfaces take `AllocateWhiteLightmap`. Store the returned sort id in
`MSurf_MaterialSortID` and the page offset in `MSurf_OffsetIntoLightmapPage`.

Sort id is **not** page id. The mapping goes through
`GetSortInfo()` / `materialSortInfoArray[sortID].lightmapPageID` — `main.cpp`
already does exactly this for its one test lightmap, and that code is the working
reference.

Pages are 512×256 `RGBA8888` with `TEXTURE_CREATE_SRGB`
(`cmatlightmaps.cpp:109-125, 450`), so 512 KB each; expect single-digit to low
tens of pages for an HL2 map. A real but unremarkable memory cost.

### 5.3 Luxels

`LUMP_LIGHTING` is an array of `ColorRGBExp32` — no swap needed (§2.4). Each
surface's samples start at its `lightofs` and run
`(extents[0]+1) * (extents[1]+1)` per lightstyle. For a first pass take style 0
only and ignore `styles[1..3]`; lightstyles are animation, and a static map does
not need them.

**Two things are stored per surface that a naive sample count misses, and
Phase 1 measured both by accounting for every byte of the lump.**

- **One average light colour per lightstyle, stored *before* the samples**, in
  reverse order (`msurfacelighting_t::AvgLightColor` reads
  `m_pSamples - (index + 1)`). On `credits` that is 16 surfaces × 1 colour = 16
  luxels, which is exactly the gap between a naive count and the lump.
- **A bumped surface stores four sets of samples, not one** — the flat lightmap
  plus one per bump basis vector. On `background01` every one of the 1406 lit
  surfaces is bumped, which is why a naive count came out almost exactly 4×
  short.

With both included the accounting is exact: 18304 of 18304 bytes on `credits`,
1436312 of 1436312 on `background01`.

**The `Has` / `Needs` asymmetry is the part to carry into allocation.** They are
different questions answered by different data:

| | Reads | Means |
|---|---|---|
| `SurfHasBumpedLightmaps` | `SURF_BUMPLIGHT` on the **texinfo** | vrad wrote four sets of samples to disk |
| `SurfNeedsBumpedLightmaps` | `MATERIAL_PROPERTY_NEEDS_BUMPED_LIGHTMAPS` on the **material** | the shader wants them |

`RegisterLightmappedSurface` allocates by **Needs**, and the disk layout is
**Has**. They disagree often — `background01` has `SURF_BUMPLIGHT` on every lit
surface while RENDERER.md's census puts `$bumpmap` on 21.3% of world materials —
and that disagreement is fine in one direction only. The page layout is
`[base][bump1][bump2][bump3]` with the base first, so a surface that has bumped
samples but needs flat ones reads the base sub-rect and gets correct flat
lighting. The reverse (`Needs && !Has`) is what `TestBumpSanity` warns about.

So: **read four sets, allocate for what the material asks.** Reading one set
from a bumped surface is correct; allocating one page rect for a surface whose
material wants four is not.

Conversion to page texels goes through the material system's own writer, driven
by `UpdateLightmap`. **`ColorSpace::LinearToLightmap`'s table must be
initialised** — `main.cpp` already documents this trap: the table is built on a
config-update path this port skips, and an uninitialised table converts every
luxel to black. That is a "lightmaps load fine and the world is pitch dark"
failure, and it is not a shader bug.

### 5.4 Do it in two steps

Ship **fullbright first**: give every surface a white lightmap
(`AllocateWhiteLightmap`) and skip the luxel upload entirely. RENDERER.md already
makes the argument in the `World3DWiiU` note — *"the level is there but unlit" is
a far better place to debug from than "the level is not there"*.

**Acceptance.** Fullbright: the map is visible, correctly textured, uniformly
lit. Then lit: recognisable baked lighting — light pooling under lamps, shadowed
corners, the sky-lit half of a room brighter than the other. The specific thing
to look for is **shadow boundaries that follow geometry**, because a lightmap
sampled at the wrong page rectangle still produces plausible smooth variation;
what it cannot produce is a shadow edge that lines up with a doorway. If every
surface looks lit but no shadow lands where an object is, the second texcoord set
is addressing the wrong rectangle.

---

## 6. Phase 4 — Geometry and the first draw

**Done, verified under Cemu. M4 is met.** `engine_port/src/world/bsp_render.cpp`.

`background01` renders as City 17: correct geometry and depth, real textures at
the right scale, and baked lighting whose shadow boundaries follow the geometry
— which is the specific thing §5.4 says to look for, because a lightmap sampled
at the wrong page rectangle still produces plausible smooth variation but cannot
produce a shadow edge that lines up with a doorway. 1811 surfaces, 4858
triangles, nothing skipped.

Three things cost time, and none of them were the draw:

- **The test scene's fog swallowed the world.** `main.cpp` sets
  `FogStart(300) / FogEnd(520)` with a green fog colour, tuned to a cube 400
  units away. A map is thousands of units across, so the first world frame had
  correct pavement under the camera and a flat green wall everywhere beyond
  520 units. It reads exactly like a broken shader. Fog is now set only when
  no world is loaded.
- **`credits.bsp` renders black, and that is correct.** Its two materials are
  `TOOLS/TOOLSBLACK` and `TILE/TILEFLOOR001A` — it is the end-credits void
  room. It remains the right map for verifying the *loader* (35 vertices, all
  checkable by hand) and is useless for verifying the *render*. Use
  `background01` for anything visual.
- **The test scene has to be turned off.** Its geometry is built in camera
  space at the origin and would be buried inside the level, and the world's
  lightmap allocation supersedes the test one anyway (`BeginLightmapAllocation`
  resets the packer). Drawing both makes "is the world right" unanswerable by
  looking.

Known artifact, not yet chased: a small **magenta patch** on some surfaces. That
is the program-cache miss marker (RENDERER.md §5.4 — a miss draws magenta
rather than nothing), so some material selects a static/dynamic combo with no
program built. RENDERER.md §10 already names `(static 1, dynamic ≥1)` as a known
hole.

The camera turns on its own at 18°/s. That is deliberate and not a placeholder
for its own sake: a static viewpoint hides wrong winding, wrong depth and
missing faces, all of which read as "that is just what is there" until something
moves.

Draw everything, cull nothing, sort by nothing. The goal is a recognisable frame,
not a fast one.

Per surface, one `CMeshBuilder` batch, following `BuildMSurfaceVertexArrays`
(`matsys_interface.cpp:1865`) exactly:

| Field | Source |
|---|---|
| `Position3fv` | `pBrushData->vertexes[ vertindices[ firstVertIndex + i ] ].position` — already world space |
| `TexCoord2fv(0, …)` | `SurfComputeTextureCoordinate` |
| `TexCoord2fv(1, …)` | `SurfComputeLightmapCoordinate` — the page rectangle, and the whole reason a second set exists |
| `Normal3fv` | `vertnormals[ vertnormalindices[ firstVertNormal + i ] ]` |
| `Color3ubv` | white, except `TEXINFO_USING_BASETEXTURE2` surfaces which need `Color4ub(255,255,255,0)` |

Primitive type is `MATERIAL_POLYGON` for the ordinary case; surfaces with prims
(`SurfaceHasPrims`) are tri lists or strips and follow `Shader_DrawSurfaceDynamic`
(`gl_rsurf.cpp:562`).

`BindLightmapPage( materialSortInfoArray[ MSurf_MaterialSortID(surfID) ].lightmapPageID )`
before the batch, and `Bind( MSurf_TexInfo(surfID)->material )`.

**Two capacity facts that will bite in this phase:**

- The dynamic mesh holds **8192 vertices / 32768 indices** per slice
  (`shaderapiwiiu.cpp:281`). A world drawn one surface at a time never
  approaches that; a world drawn in material batches blows it immediately. When
  batching arrives (Phase 5), either respect `GetMaxVerticesToRender` and split,
  or use `CreateStaticMesh` — which works, and which is what the engine's world
  path uses.
- The backend's vertex is a fixed **160-byte superset** (`gx2_mesh.h:29-43`)
  against roughly 32 bytes of actual world vertex. At 100k world vertices that is
  16 MB instead of 3.2 MB. Tolerable, but this is the point at which "map
  `VertexFormat_t` to real GX2 attribute streams" (RENDERER.md next-step 3) stops
  being tidiness and becomes a budget item. Do not do it during this phase; note
  it and come back.

**Acceptance.** The map is recognisable — you can name the room. Then the
diagnostic ladder, in the style the port already uses:

| What you see | What it means |
|---|---|
| Recognisable geometry, right textures | The whole chain works |
| Geometry inside out, faces missing | Winding. `surfedges` sign handling reverses edge direction; a negative index means read that edge backwards |
| Recognisable shapes, textures sliding or tiling wrong | `SurfComputeTextureCoordinate` — `textureVecsTexelsPerWorldUnits` against the wrong `texdata` width/height |
| Correct textures, lighting uniform | The lightmap texcoord is constant; the page rectangle is not being addressed |
| Scattered triangles, nothing coherent | `vertindices` — the surfedge indirection, not the vertices themselves |
| Nothing at all, no complaints | Check `GetShaderName()` before anything else (§4) |

---

## 7. Phase 5 — Culling, sorting and batching

**Done, verified under Cemu.** Frustum culling, PVS, sorting and batching are in
`bsp_render.cpp`. Static meshes are deliberately *not* — see the end of this
section.

Measured on `background01`, camera frozen at its `info_player_start`:

| | surfaces | batches | triangles |
|---|---|---|---|
| everything, unsorted (Phase 4) | 1811 | 1811 draws | 4858 |
| PVS only | 1431 | 223 | 3986 |
| PVS + frustum | **967** | **161** | 2773 |

Batching alone cut 1811 draw calls to 238; the frustum then removed a further
464 surfaces. The batch count matches the sort-id count exactly, which is what
says the Phase 3 registration sort did its job.

### 7.1 The acceptance criterion in this document was wrong

It said: culling on must be pixel-identical to culling off. That is not a valid
test, and running it produced a 44% pixel difference that looked like a
catastrophic culling bug and was not one.

**A map with a 3D skybox keeps a miniature copy of its skyline in a separate
region of the BSP.** `background01` has a `sky_camera` at `(-3266 5192 -2048)`
with `scale 16`. Source renders that region in its own pass, at 1/16 scale,
behind everything else. The PVS correctly excludes it from the player's cluster
— but "draw everything" has no idea it is elsewhere, so it renders a miniature
building at full size in the middle of the view. The reference was wrong, not
the code.

The two toggles are not the same kind of thing and cannot share a test:

- **The frustum** only rejects geometry that is off-screen. Turning it off must
  change no pixel. That is a real invariant.
- **The PVS** rejects geometry that is *elsewhere in the map*. There is no
  "draw everything" reference for it, because everything includes places the
  camera is not.

So the test is: **PVS on in both runs, frustum the only variable.**
`SetFrustumCullEnabled` and `SetPvsEnabled` are separate for this reason, and
with the frustum disabled the tree is still walked the same way — only the
rejection changes — so a traversal bug cannot hide by being absent from both
sides.

**Result: 24 differing pixels out of 921600 (0.0026%)**, in two clusters, both
explained and neither a culled-away surface:

- 16 pixels form a single one-pixel scanline at y=387 where the blue channel is
  *identical* and only red and green differ — two coplanar surfaces tying for
  the same depth, with the winner decided by draw order. Removing 464 surfaces
  changes that order. Any reordering would do the same.
- 8 pixels sit in the last four columns and rows of the window, a capture-edge
  artifact rather than anything the port rendered.

The absolute form of the criterion is unachievable while coplanar surfaces
exist. The useful form is: **no surface may disappear**, and a diff bounded to a
few dozen pixels with each cluster accounted for is what demonstrates it.

### 7.2 The dynamic mesh budget had to go up

`geometry dropped` appeared 7180 times in one frame the moment a world was
drawn. The backend's dynamic mesh is sized **per frame**, not per draw
(`shaderapiwiiu.cpp`), and 8192 vertices was chosen for VGUI, where each glyph
is its own small quad. `background01` submits roughly 9000 vertices a frame
unculled.

Two things follow, and the second is the uncomfortable one:

- Raised to 65536 / 196608. That is ~31 MB of staging, because the backend's
  vertex is a fixed 160-byte superset against ~32 bytes of actual world vertex.
  This is the point RENDERER.md §6 anticipated: mapping `VertexFormat_t` to real
  GX2 attribute streams would cut it fivefold, and it has stopped being
  tidiness.
- **Phase 4's frame was over the same budget** — 1811 surfaces at ~5 vertices
  each exceeds 8192 — so some geometry at the end of the surface list was being
  dropped, silently, while the picture still looked right. Its log was not
  checked for the message at the time. Anything measured before this change
  should be re-measured.

### 7.3 Static meshes are deferred

The plan lists `CreateStaticMesh` as part of this phase, on the grounds that it
is where frame time comes from. It is not done, deliberately: RENDERER.md §10
names `ComputeVertexFormat` (returns `VERTEX_POSITION` regardless of snapshot)
and `BeginCastBuffer`'s silently-ignored 32-bit index requests as known traps,
and both are load-bearing the moment anything sizes a vertex buffer from a
format rather than from the fat superset. Batching already removed 91% of the
draw calls; static meshes should follow the vertex-format work, not precede it.

Only now, and only because the previous phase gives you a reference image to diff
against.

1. **Frustum cull** against `mnode_t`/`mleaf_t` bounds, walking the BSP tree.
2. **PVS** — find the camera's leaf, decompress its cluster's visibility from
   `LUMP_VISIBILITY` (RLE zero-run encoded), mark visible leaves, gather
   marksurfaces. `Mod_LoadLeafs` already stores each leaf's cluster.
3. **Sort by material and lightmap page**, then batch. `CMSurfaceSortList`
   (`gl_matsysiface.h:104`) is the structure Valve uses and it is nearly
   dependency-free; take it.
4. **Static meshes.** `WorldStaticMeshCreate` (`matsys_interface.cpp`) builds one
   static mesh per material, up to `mat_max_worldmesh_vertices` (65536).
   `CreateStaticMesh` works on this backend. This is where the frame time
   actually comes from.

**Acceptance.** See §7.1 - the form of this test stated here originally was
wrong, and the corrected one is: PVS on in both runs, frustum the only variable.
From a fixed viewpoint that must change no pixel beyond coplanar draw-order
ties. Use `wiiu::requestFrameDump()` and `tools/framedump_to_png.py`,
which exist. Compare, do not eyeball: a PVS bug removes surfaces you cannot see
from that viewpoint *most* of the time, so "it still looks right" is precisely
what a broken visibility test looks like. Report frame time alongside; culling
that changes no pixels and saves no time is not working either.

---

## 8. Phase 6 — A camera

**Built; stick response awaiting a bound controller.** VPAD reading is in
`platform_wiiu.cpp`, the free-fly camera in `bsp_render.cpp::UpdateCamera`.

| | |
|---|---|
| left stick | forward / back, strafe |
| right stick | look |
| ZL / ZR | down / up |
| L or R | hold for 4x speed |

Movement composes from `AngleVectors` in Source's own world space (x forward,
y left, z up) and no basis change belongs here — the one that exists lives in
`ComputeViewMatrix`, because it is a property of the renderer's camera space
rather than of the world. Pitch clamps at ±89°: at exactly ±90 the yaw axis and
the view direction line up and the camera gimbal-locks, which reads as the
stick having died rather than as a maths problem.

**Reading VPAD lives in the platform layer, not `inputsystem_wiiu.cpp`.** That
file's comment says real input belongs there, and for *Source* input it does —
but VPAD has the same lifecycle as ProcUI and belongs beside it, and the
consumer here is the port's own camera rather than anything Source-side. When
Source input events are eventually needed, `IInputSystem` should be fed from the
same `wiiu::PadState` rather than reading VPAD a second time.

**"A pad is connected" is not "someone is driving", and conflating them undoes
the whole point of the automatic camera.** Cemu reports a *successful* VPAD read
with every stick at zero when its emulated controller is Disabled, and hardware
does the same whenever the pad is simply sitting there. Handing the camera over
on connection alone produced a perfectly still frame — the exact failure the
automatic turn exists to prevent, and indistinguishable from a frozen camera.
So the pad has to actually move something once; after that it owns the camera
for good, including when the player deliberately holds still. The first-frame
log says which is driving:

```
HL2U: world: pad connected, sticks L(0.00 0.00) R(0.00 0.00) - camera is auto-turning
```

What is **not** verified: the stick response itself. That needs a controller
bound in Cemu's input settings or real hardware; the fallback path and the
handover latch are verified on-emulator, the motion is not.

Trivial, and it should not be skipped: a static viewpoint hides most world bugs.
Wire VPAD sticks through `inputsystem_wiiu.cpp` — which the README already names
as the right home for real input — to a free-fly camera feeding the view matrix.

Source's world convention is x forward, y left, z up, while
`MatrixBuildPerspectiveX` gives D3D-style camera space (x right, y up, view down
−z, depth [0,1]); the basis change between them is folded into the view matrix,
exactly as RENDERER.md's M3.5 note describes. Getting that wrong produces a world
that renders but is mirrored or 90° off, which is easy to mistake for a loader
bug.

---

## 8.5 Phase 8 — Static props

**Prop list done, verified under Cemu. Models not yet loaded.**

Static props are the geometry that makes a map look finished — lamps, awnings,
benches, the utility poles along a street. They are not brush geometry and are
not in `worldbrushdata_t`: they live in the `sprp` **game lump**, which Phase 0
deliberately left unswapped at the "From gamebspfile.h" boundary because they
needed MDL/VVD/VTX before they meant anything.

`world::LoadStaticProps` now reads them. Measured:

| map | sprp version | models | instances |
|---|---|---|---|
| `background01` | 4 | 32 | 118 |
| `d1_trainstation_01` | 5 | 86 | 298 |

Only **versions 4 and 5** are implemented, and that is not a shortcut — those
are what stock HL2 ships. The instance struct only ever grows between versions,
so a v6+ lump would read correctly as far as the v5 fields and then be
silently wrong; `SwapStaticPropLump` refuses an unknown version rather than
guessing. v5 appends one float to v4, which is why one cast over the v4 prefix
serves both.

Two structural notes:

- **`dgamelump_t::fileofs` is absolute within the BSP file**, not relative to
  `LUMP_GAME_LUMP`. Every sub-lump happens to lie inside the game lump on stock
  content, so reading it as relative appears to work — until a map where it
  does not. The loader indexes by `fileofs - gameLumpOffset`.
- The lump is three counted arrays back to back (dictionary, leaf list,
  instances) and each count must be swapped before it can be used to step over
  its own array. `CLumpReader::ReadRaw` exists for exactly this shape: a lump
  whose layout has to be interpreted before anything can know what to swap.

Detail props (`dprp`, the grass and litter sprites) are a separate system with
their own lump and renderer, and stay out until something needs them.

### 8.5.1 The models — done, verified under Cemu

`engine_port/src/world/mdl_load.cpp`. On `background01`: **32 models loaded, 0
failed; 58 materials resolved, 0 unresolved; 49 of 118 props drawn, 29627
triangles, zero dropped geometry.**

A Source model is three files and none is sufficient alone: the **MDL** has the
material list and the bodypart→model→mesh tree, the **VVD** has vertices but no
indices, the **VTX** has indices that address vertices through a per-mesh
indirection meaningless without the other two. The checksum is the only thing
tying them together, and a mismatch means the three came from different
compiles — the loader refuses rather than drawing plausible nonsense.

Four bugs, each with a distinct signature:

- **The VVD fixup table is not optional at LOD 0.** The header comment in this
  file said fixups matter, and then the code assumed LOD 0 could read the first
  `numLODVertexes[0]` straight through. It cannot: a fixup table means the
  vertices on disk are a *permutation*, and LOD 0 takes every run. The symptom
  was exact — simple props (a bollard, a bench) perfect, while others were dark
  spiky masses, because only models carrying fixups were affected. Reading
  straight through gets the right count and the wrong vertices.
- **`origMeshVertID` is mesh-relative, not global.** It indexes the mesh's own
  vertex run, which begins at `model->vertexindex/sizeof + mesh->vertexoffset`.
- **`$envmap` is often the literal `env_cubemap`**, a placeholder meaning "the
  cubemap the map baked at my position". The engine substitutes it per instance
  (`MATERIAL_VAR2_USES_ENV_CUBEMAP`); this port has no such machinery, and
  `LoadCubeMap` on the literal string yields a texture that samples flat
  magenta. Every reflective prop — benches, lamp posts, barricades, awnings —
  rendered solid magenta while the plain ones were correct. Now treated as
  absent: a prop that renders unreflective is wrong in a way you need the
  material to notice, one that renders magenta hides everything else about it.
- **Upload per mesh, not per model.** Uploading the whole model's vertices for
  each of its meshes multiplied the cost by the mesh count and produced 1219
  `geometry dropped` refusals in one frame. `ModelMesh_t` now carries its own
  vertex range and indices are stored relative to it.

**Still to do:** props are lit by a flat ambient cube. The real value is in the
leaf ambient samples the loader already reads (`m_pAmbientSamples`) — that is
why they are loaded, and it is the obvious next step. Static meshes would also
help more here than for the world, since a model's buffer is identical across
every instance.

---

## 8.6 Phase 9 — Controller input, end to end

**Superseded by §8.7.** The port-owned menu this section describes has been
replaced by Valve's real `gameui`, and `engine_port/src/ui/` is deleted. The
findings below are kept because every one of them is still load-bearing under
gameui — it drives the same `vgui_controls` code — and because §8.6.1 was
wrong in a way worth recording.

### 8.6.1 "Not Valve's gameui" — this was wrong

The original claim here was that `nilusr/gameui/` could not realistically be
compiled: 64 `.cpp` files reaching `IEngineSound`, `imatchmaking`,
`IGameClientExports`, `iachievementmgr`, `ixboxsystem`, `ireplaysystem`,
`isourcevirtualreality`, `steam_api` and Windows `<direct.h>`, all of which
would have to be stubbed.

**Measured, that was false.** 67 of the 70 buildable files compile *unmodified*
against this port's existing flags. Of the three that did not:

- two (`LogoFile.cpp`, `ChangeGameDialog.cpp`) are marked `[!$POSIX]` in
  upstream's own `GameUI.vpc` and are excluded there too;
- the third (`common/imageutils.cpp`) needed one include path, because
  devkitPro already ships `libjpeg` as a portlib.

The `<direct.h>` reading was the specific error. `GameUI_Interface.cpp` opens
with `#ifdef WIN32 … #elif defined( POSIX ) … #else #error`, and `POSIX=1` has
been defined in this build since the first tier0 slice. The Windows-only branch
was never going to be taken. The lesson is narrow and worth keeping: *an
include list is not a dependency list.* Reading the top of the file and
counting headers produced a confident wrong answer that a single
`-fsyntax-only` run would have overturned in seconds, and it cost a whole
phase of work.

What the section got right is that the input handling is Valve's either way.
`Panel::OnKeyCodePressed`'s `KEY_XSTICK1_UP` / `KEY_XBUTTON_DOWN` cases,
`NavigateUp`/`NavigateDown`, `Button`'s `KEY_XBUTTON_A` activation and
`EditablePanel`'s nav group are the same code gameui runs on — which is why
everything in §8.6.2 and §8.6.3 carried over unchanged.

### 8.6.2 Three things were missing, and none was the obvious one

The obvious answer — "nothing calls `ISurface::RunFrame()`, which is what drains
`IInputSystem`'s event queue into vgui" — is **wrong**. `CVGui::RunFrame()`
calls it already (`vgui.cpp:435`). Adding a second call cost a build to find
out. What was actually missing:

1. **`ISurface::SetPanelForInput()` was never called.** `SetEmbeddedPanel` says
   what vgui *paints*; this says what vgui *navigates*, and they are separate
   settings. `CInputSystem::CalculateNewKeyFocus()` walks down from the input
   context's root panel, and with no root there it returns NULL every time — so
   every press this port has ever produced reached `PostKeyMessage()`, found no
   focus, and was deleted. Nothing logs that; an unfocused press is not an error.

2. **The sticks were reported as axes only.** vgui navigates on
   `KEY_XSTICK1_UP` and friends, which are *button* codes
   (`JOYSTICK_FIRST_AXIS_BUTTON`), not analog values. Source's own input system
   reports both; this one now does too, with a two-threshold latch — press past
   60% of full scale, release back inside 40%. A single threshold chatters, and
   a thumb resting near it would step a menu several times a second.

3. **`vgui_nav_lock` and `vgui_nav_lock_default_button` did not exist**, which
   hung the console dead on the first press. See below.

### 8.6.3 The missing ConVars were load-bearing

`vgui_controls` looks both up with `ConVarRef` and treats "not found" as
"unlocked". For `vgui_nav_lock_default_button` that is exactly wrong: it is the
only thing terminating this cycle.

```
Button::OnKeyCodePressed          navigates, then posts KeyCodePressed up
  (Panel.cpp:3085)                to its parent
EditablePanel::OnKeyCodePressed   sees a current default button and posts
  (EditablePanel.cpp:116)         KeyCodePressed straight back down to it
                                  -> repeat, forever
```

Both messages land in vgui's **secondary** queue, and
`CVGui::DispatchMessages()` drains that queue to empty before returning — so the
loop never yields, the frame never ends, and the only outward symptom is that
the log stops. No warning, no crash, no Cemu crash report.

The engine defines both in `engine/vgui_basepanel.cpp` and decays each by one
per tick in `CBasePanel::OnTick`. That file is engine, not vgui, so it is not
compiled here; the definitions and the per-frame decay now live in
`ui/menu.cpp`. If `nilusr/engine` is ever linked in, those two definitions are
the ones to delete.

Worth remembering as a category: **a `ConVarRef` that does not resolve is not
inert.** Several places in vgui and vgui_controls use one as a latch and read
"missing" as "permissive".

### 8.6.4 Finding it

Guessing at the call graph did not work. Four plausible recursion candidates —
`GetNavToRelay`, `FocusNavGroup::SetCurrentDefaultButton` → `RequestFocus`, the
nav ring, and `CallParentFunction` — were all traced by hand and all terminate.
What found it in one run was vgui's own message trace, which is upstream of any
guess about which panel is at fault:

```
CommandLine()->AppendParm( "-vguimessages", "" );   // before CVGui::Init()
```

`CVGui::Init()` reads that parm, and `DPrintf2` goes to `Msg` on non-Windows, so
it lands in the Cemu log. The output named the cycle in six lines. It is wired
to the word `vguimessages` in `hl2u_map.txt`.

Bracketing it first mattered too. A per-stage `HL2U: trace <frame> <stage>` line
around the frame loop, armed with the self-test, is what established that the
hang was inside `CVGui::RunFrame()` and not in the world draw. From outside
those look identical — the log simply stops.

### 8.6.5 Verifying it without a controller in hand

`IInputSystem::PostUserEvent` is now implemented rather than stubbed, and
`hl2u_map.txt` takes the word `uitest`. A scripted press goes through the same
queue `PollInputState` fills, the same `ISurface::RunFrame` drain, the same
focus lookup and the same `Button::DoClick` as a real one. Only the VPAD read
itself is left out, and a one-shot log line covers that:

```
HL2U: input: GamePad on VPAD_CHAN_0 reading ok
```

That line exists because a pad that reads successfully and is not being touched
is reported identically to no pad at all: zero on every axis, nothing held.
`VPAD_CHAN_0` is the GamePad specifically, so under Cemu the emulated controller
has to be one — except that it reads fine under Cemu 2.6 even with controller 1
typed as a Wii U Pro Controller. Do not infer this from the setting; read the
line.

Verified end to end, from the log:

```
uitest: frame 120/160  DOWN x2   -> navigated two items
uitest: frame 200      A         -> ui: map requested: 'vrtest'
                                    world: changing map to 'vrtest'
                                    world: camera at info_player_start (-2 1 129)
                                    ui: menu hidden
uitest: frame 400      START     -> ui: menu shown     (toggle, handled outside vgui)
uitest: frame 440      UP        -> wrapped to the last item
uitest: frame 480      A         -> ui: menu hidden    (the Close command)
```

`vrtest` renders at 60 FPS after the change. A map change is
`UnloadModels` → `UnloadBsp` → `LoadBsp` → `FinishMapLoad`, and it runs
**between frames**, never from the vgui command handler: it frees and
reallocates every surface, vertex and lightmap page the renderer holds, and
doing that inside a frame the material system has already opened would leave the
next draw reading freed memory. The menu posts a request; `main.cpp` acts on it
at the top of the next frame.

### 8.6.6 Three smaller things the first runs got wrong

- **The camera stopped being placed.** `UpdateCamera` was the only thing that
  ever called `ResetCameraToPlayerStart`, and the menu suppresses `UpdateCamera`
  while it is up — so the first frame rendered from the origin and drew 0 of
  1811 surfaces. Placement now belongs to `FinishMapLoad`, where it happens
  whether or not anything is driving the camera. Worth noting because the
  symptom, "the map loaded and nothing appeared", points straight at the loader.
- **One press activated twice.** `Button`'s default is
  `ACTIVATE_ONPRESSEDANDRELEASED`, which for a controller fires `DoClick` from
  both `OnKeyCodePressed` and `OnKeyCodeReleased` — so a single tap of A loaded
  the map, then tore it down and loaded it again. Menu items now set
  `ACTIVATE_ONPRESSED`, which Valve's own comment on the enum says is what menu
  buttons want.
- **`Button::ApplySchemeSettings` overwrites every colour** set at construction,
  from `Button.BgColor` / `Button.ArmedBgColor` and the rest. Under SourceScheme
  the armed colour is nearly the unarmed one, so the menu navigated correctly
  and looked completely inert — indistinguishable from input not arriving.
  `CMenuItem` re-applies its colours after the scheme.

### 8.6.7 The on-screen input readout

The menu draws live `IInputSystem` state: the four axes unscaled and without a
deadzone, and every held button by name including the synthesised
`KEY_XSTICK1_*`. It reads `IsButtonDown` and `GetAnalogValue` directly, upstream
of vgui, which is the point — it tells "the pad is not being read" apart from
"the pad is read and vgui is not receiving it", and those need different fixes.

It also closes §8's outstanding item: Phase 6 built the camera against the stick
and shipped it unverified, because nothing on screen showed what the stick was
reporting.

### 8.6.8 Known issue: the 3D skybox (reported, not yet chased)

`background01` has a 3D skybox that does not render; sky surfaces come out as
the editor/tools texture instead. Two distinct problems, and they need
separating before either is worked on:

- **2D sky surfaces sample the wrong material.** *(Fixed - see section 9.8.)*
  The log lead recorded here, `couldn't find materials/skybox/sky_day01_01.vtf`,
  was a **red herring**: that request comes from the port's own forced-cubemap
  bring-up list in main.cpp, not from any sky path. The real fault was simpler
  and had no log line at all - `SURFDRAW_SKY` was set at load and then never
  checked, so sky brushes drew as ordinary geometry wearing their tools
  material.
- **The `sky_camera` region is never rendered.** *(Fixed - see section 9.8.2.)*
  `background01` places one at `-3266 5192 -2048` with scale 16. A 3D skybox is
  a second pass over the geometry in that region, drawn first, with the camera's
  translation divided by the scale and depth cleared afterwards. `DrawSky3D`
  does this now, and the PVS is what separates the miniature from the playable
  level. Adding it also exposed that props, entities and displacements had
  never been PVS-culled at all - section 9.8.3.

Both were adjacent to §10's "sub-rect and stencil-obeying clears": the 3D
skybox pass is one of the two things in the engine that clears depth mid-frame.
It turned out not to need the sub-rect form - the clear it wants is the whole
target - so the §10 item stands unchanged, for water and render targets.

---

## 8.7 Phase 10 — Valve's `gameui`, hosted

**Done, verified under Cemu.** `engine_port/src/engine/`.

The real Half-Life 2 main menu now runs: `GameMenu.res` drives the items,
`ClientScheme.res` positions them, the chapter picker opens with its
thumbnails and localised titles, and the GamePad navigates it. 60 FPS over a
background map.

### 8.7.1 What gameui actually needs

Very little, once measured. `CGameUI::Initialize` calls `Error()` — which is
fatal — unless three interfaces resolve, and dereferences three more:

| Interface | Size | What the port answers |
|---|---|---|
| `IEngineVGui` | 2 methods | the panel layer tree; **required** |
| `IGameUIFuncs` | 7 | key state, video modes; **required** |
| `IXboxSystem` | 30 | nothing; **required** to be non-NULL |
| `IVEngineClient` | 144 | time, screen size, level name, commands |
| `IEngineSound` | 21 | nothing (no sound system yet) |
| `IMatchmaking` | 22 | nothing (only required on X360) |

Only `IVEngineClient` is large, and gameui calls about 38 of its methods. It
is generated as inert bases by `tools/gen_engine_stubs/`, which reuses the
parser from `gen_shaderapi_stubs` — including the part that matters, that it
parses the *preprocessed* headers with the real build flags rather than raw
header text. `engine_client.cpp` then overrides the dozen with real answers,
so the file reads as a list of what the port genuinely knows.

One generator trap worth naming: `IVEngineClient` is declared as
`IVEngineClient : public IVEngineClient013`, and 137 of its methods live in
that base. Listing only the derived class produced 7 stubs and a class that was
still abstract — and the compiler then complains about methods that appear
nowhere in the file it points at.

### 8.7.2 The layer tree is not optional

gameui parents its `CBasePanel` into whatever
`IEngineVGui::GetPanel( PANEL_GAMEUIDLL )` returns, during `Initialize`. So the
layers have to exist first. `engine_vgui.cpp` builds the same tree
`CEngineVGui` does, with the engine's own Z values (client 25, tools 75, gameui
100, game DLL 135), because those decide things like a loading screen drawing
over the menu.

`GetPanel` is answered for every `VGuiPanel_t`, not just the one in use.
Returning 0 for a layer yields a panel parented to nothing, which lays out at
0×0 and never draws — with nothing anywhere to say why.

### 8.7.3 Three things nothing else loads

In a real game the **client DLL** does these. There is no client DLL here, and
each failure is quiet and looks like something else:

- **`ClientScheme.res`.** `CBasePanel::ApplySchemeSettings` takes every menu
  position from it — `Main.Menu.X/Y`, `Main.Title1.X/Y`, `Main.BottomBorder` —
  and has a fallback branch that sets none of them. The menu then lays out at
  the origin: present, readable, and jammed into the top-left corner. It looks
  like a broken port; it is a file nobody loaded.
- **`hl2_%language%.txt`.** gameui adds `gameui_` and `valve_` itself, but the
  mod's own strings belong to the game. Without it the chapter picker renders
  `#HL2_Chapter1_Title` instead of the chapter name.
- **`vgui_nav_lock` / `vgui_nav_lock_default_button`.** Moved here from the
  deleted port menu (§8.6.3). Still the difference between a working menu and
  a hung console, because gameui drives the same `vgui_controls` navigation.

### 8.7.4 Pressed is not Typed — the half-connected input path

The most interesting failure of this phase. With everything above in place the
menu drew correctly, took focus, and **could not be navigated at all** — while
a plain `vgui_controls` `Button` in the same tree responded normally.

`vgui::Menu` — which HL2's main menu is — handles `KEY_XBUTTON_UP`,
`KEY_XBUTTON_DOWN` and `KEY_XBUTTON_A` only in `OnKeyCodeTyped`
(`Menu.cpp:1248`). `Button` and `Panel` use `OnKeyCodePressed`. The two arrive
by different routes: `IE_ButtonPressed` becomes `InternalKeyCodePressed`, and
`IE_KeyCodeTyped` becomes `InternalKeyCodeTyped`.

Nothing in this port generated the second. On Windows they are synthesised by
the window message pump (`WM_KEYDOWN` in `vguimatsurface/Input.cpp`, with a
repeat count); on the 360, by `WM_XCONTROLLER_KEY`. The Wii U has no window
messages at all.

The fix is in `vguimatsurface/Input.cpp` beside those branches, not in the Wii
U input system: `IE_KeyCodeTyped` belongs to a private enum in that file, and
mirroring its numeric value anywhere else would drift silently the moment
upstream inserts an entry above it.

Worth remembering as a shape: **a half-connected input path is harder to read
than a disconnected one.** "No input at all" points somewhere obvious. "This
widget responds and that one does not, in the same panel tree" points nowhere.

### 8.7.5 Commands go through a queue

gameui issues console commands — `map`, `disconnect`, `quit`, `setpause`.
`IVEngineClient::ClientCmd*` queues them and `main.cpp` drains the queue
between frames, for the reason §8.6.5 gives: a map change frees and
reallocates every surface, vertex buffer and lightmap page the renderer holds,
and doing that inside a frame the material system has already opened leaves the
next draw reading freed memory.

Two details that were quiet failures until fixed:

- Commands arrive with a trailing newline (`"disconnect\n"`), so an exact
  compare never matches and the button silently does nothing. Trimmed at the
  queue.
- `CBasePanel::OnGameUIHidden` does **not** hide the menu — it only forwards a
  message to the options dialog. The engine hides the *layer*. Without that,
  a "hidden" menu stays on screen and keeps taking input.

### 8.7.6 Three duplicate symbols

gameui and materialsystem each define `COM_GetModDirectory`,
`GetScreenAspectMode` and `g_RatioToAspectModes`. Upstream they are separate
DLLs and never meet; this port links both into one image.

`GetScreenAspectMode` and `g_RatioToAspectModes` are used only inside their own
`.cpp` in both modules — they are not even the same struct, the fields are
named differently — so the gameui copies are now `static`.
`COM_GetModDirectory` cannot be: three other gameui files declare it `extern`
and call it. The two definitions are byte-for-byte identical, so gameui's is
compiled out under `__WIIU__` and materialsystem's serves the image. All three
are marked in the vendored source, and kept rather than deleted so a re-sync
surfaces as a conflict instead of quietly reintroducing the duplicate.

### 8.7.7 New Game works, end to end

Verified from the log, with a scripted GamePad press:

```
A on NEW GAME       -> chapter picker opens
A in the picker     -> disconnect / deathmatch 0 / progress_enable / exec chapter1.cfg
                    -> exec cfg/chapter1.cfg (24 bytes)
                    -> map d1_trainstation_01
                    -> world: loading maps/d1_trainstation_01.bsp (version 19)
                    -> world: camera at info_player_start (-4690 -1186 37)
```

Two things about that chain were not obvious and both were silent failures
until fixed:

- **On PC, `CNewGameDialog::StartGame` never issues `map`.** It issues
  `exec chapter1.cfg`, and the config is what carries the map change. Without
  an `exec` implementation, New Game runs three no-ops and stops.
- **gameui hands over whole scripts, not single commands.** The string above
  arrives as one blob with embedded newlines. Treating it as one command
  matches nothing. Console input is now split on newlines and semicolons, the
  way Source does it.

### 8.7.8 A real level is slow, and it is not the renderer

`d1_trainstation_01` runs at ~10 FPS against `background01`'s 60. Worth
recording carefully, because three plausible explanations were measured and
all three were wrong.

**Ruled out — per-frame model lookup by name.** `DrawStaticProps` resolved each
prop's model with a linear, case-insensitive string scan every frame:
118×32 lookups on background01 against 298×86 on trainstation, a 6.7× ratio
that matched the 6× slowdown almost exactly. It was fixed anyway (the cache is
correct and does strictly less work for identical output) and the frame rate
did not move — 10.2 to 10.8 FPS. **A ratio that matches is not a cause.**

**Ruled out — draw calls and material binds.** The slow map submits *less*:

| Map | World batches | Prop draw calls | Material binds | FPS |
|---|---|---|---|---|
| `background01` | 161 | 72 | 72 | 60 |
| `d1_trainstation_01` | 29 | 55 | 55 | 10 |

**Ruled out — world and prop submission cost.** Timed directly, on a settled
frame: world 1.67 ms, props 2.21 ms. **3.88 ms of a ~100 ms frame**, while
drawing 92 props and 65,295 triangles — *more* than the first frame drew.

**Found — the whole difference is `present`.** Bracketing the rest of the frame
loop, averaged over 119 frames rather than sampled once:

| ms/frame | `background01` | `d1_trainstation_01` |
|---|---|---|
| clear (incl. `BeginFrame`) | 12.48 | 9.06 |
| world + props | 3.32 | 3.81 |
| vgui | 0.41 | 0.05 |
| `IMaterialSystem::EndFrame` | 0.01 | 0.01 |
| **present (`WHBGfxFinishRender`)** | **1.15** | **45.38** |
| **TOTAL** | **17.23** | **58.15** |

Every CPU stage is flat or *cheaper* on the slow map. `present` goes up 39×,
and that is the CPU blocking on the GPU — so this is GPU-bound, and none of
the three things measured before it could ever have been the cause.

The totals are also self-consistent for the first time: 17.23 ms is ~58 FPS
against an observed 60, which is what makes the rest of the table worth
believing.

Two leads, in order:

1. **Every mesh in the frame is a dynamic mesh.** Static meshes are deferred
   (§7.3), so all ~132 submissions per frame - 29 world batches plus 103 prop
   draw calls - allocate, fill and flush a dynamic buffer every frame. This is
   exactly the cost §7.3 predicted, and §10's `ComputeVertexFormat` and 32-bit
   index rows are the work that unblocks fixing it.
2. **This is Cemu, not hardware.** TESTING.md is explicit that a clean Cemu run
   is evidence and not proof, and a 45 ms emulated GPU frame for 65k triangles
   is not obviously a real Espresso cost. Worth measuring on hardware before
   optimising against it.

The `clear` number is a separate surprise worth chasing on its own: 12.48 ms on
a map that renders in 3.3 ms. That bracket covers `wiiu::beginFrame` and
`IMaterialSystem::BeginFrame`, and one of them is almost certainly where the
vsync wait actually lands.

**A measurement bug found on the way.** The stats were reported on the frame
straight after a map load, which carries the first upload of every texture and
the first build of every dynamic mesh. On that frame background01 reported
36 ms of world+prop work while actually running at 60 FPS — a number that
cannot be true. The report now fires 120 frames after a load. First-frame
timings are not just noisy, they are wrong in a direction that sends you after
the wrong subsystem.

### 8.7.9 Static prop draw order and model assembly

Three fixes in the prop path, from a report of combine computers not obeying
draw order and of some models being corrupted.

**Draw order — fixed, and it was unambiguous.** `DrawStaticProps` had no
translucency handling at all: no sorting, no opaque/translucent split, props
drawn in BSP index order regardless of material. The shader was already getting
the per-material state right (`wiiu_vertexlit.cpp` enables blending and turns
off depth writes for `MATERIAL_VAR_TRANSLUCENT`); what was missing was the
ORDER. A blended surface reads the colour already in the buffer, so whatever is
behind it has to be drawn first.

Props are now gathered once, drawn opaque in any order, then sorted back to
front and drawn again for their translucent meshes. Sorted per prop, not per
mesh: per-mesh is what the engine does and is strictly more correct, but
per-prop fixes the case that actually shows - two translucent props overlapping
- and leaves only the ordering within a single model wrong.

**Two latent corruption bugs — fixed, but measured as not firing.** Both would
shred geometry silently, and neither is the reported corruption:

- Indices were bounds-checked one at a time and a bad one skipped on its own.
  Indices come in threes, so dropping exactly one shifts every triangle after
  it by a vertex. Now a triangle is emitted whole or not at all.
- Strip headers were ignored entirely and each group's index array treated as
  one triangle list. A `STRIP_IS_TRISTRIP` strip read that way is garbage. Now
  strips are walked, tristrips converted with alternating winding, degenerates
  dropped, and `STRIPGROUP_IS_MDL49` selects the wider `StripHeader_v49_t`
  stride the way `optimize.h`'s own `pStrip()` does.

Instrumented rather than assumed, and the counters say **0 tristrips, 0
triangles rejected** across every model in `background01` and
`d1_trainstation_01`. So these were real bugs waiting to happen, not the cause
of what was reported. Worth stating plainly: finding a plausible bug is not the
same as finding the bug, and the counter is what tells them apart.

**Bone count pinned.** Props are rigid, but nothing set the bone count - the
draw inherited whatever the last one left. `wiiu_vertexlit.cpp` picks its combo
from `GetCurrentNumBones()`, so a stale non-zero value would select a skinned
variant that reads bone matrices nobody uploaded, giving a model that is
present, textured and geometrically wrong. It happens to be 0 today because
nothing else sets it while a map is up; that is luck, not a guarantee.

**Still not reproduced: the model corruption.** The combine monitors and
interface consoles in `d1_trainstation_01` render correctly at 60 FPS. Needs a
map and a model name to go further.

### 8.7.10 `lookat` — finding one prop in a level

`hl2u_map.txt` takes `lookat <substring>`, which parks the camera in front of
the first static prop whose model path matches and freezes it there. On a map
with 298 props, flying around hoping to find the one that is wrong is most of
the work; this answers "what does that model look like" directly. A substring
that matches nothing lists every model in the map, which is usually what you
wanted first anyway.

It also incidentally corrected the performance picture in §8.7.8: parked in
front of the combine consoles the frame runs at 60 FPS, so that map is not
uniformly slow - the ~10 FPS is view-dependent, and whatever is expensive is in
a particular direction rather than in the map as a whole.

### 8.8 Phase 11 — Map entities, and NPCs

**Done, verified under Cemu.** `engine_port/src/world/ent_load.{h,cpp}`.

Static props are only half of what a map places. The other half - doors,
physics props, signs, and every NPC - lives in `LUMP_ENTITIES` as text, is not
in `worldbrushdata_t`, is not in the `sprp` game lump, and was not being drawn
at all. Measured on `d1_trainstation_01`:

| Class | Count |
|---|---|
| `prop_physics` | 178 |
| `prop_dynamic` | 74 |
| `npc_citizen` | 14 |
| `npc_breen`, `npc_vortigaunt`, `cycler_actor` | 3 |
| **drawable total** | **269** of 1302 entities |

All 269 models resolve, 0 fail. A station that rendered as an empty room now
has its benches, bins, litter, signage and citizens in it.

**The lump is text**, so parsing it needs no byteswap and no struct layout -
the one lump in the file that endianness cannot get wrong.

**Drawable is a list, not "has a model key".** Plenty of entities carry a model
they do not render: triggers reference the brush model they occupy (`*17`), and
`env_sprite` names a material rather than a studio model. Drawing those puts
brush-shaped holes and flat squares in the level, which reads as a renderer
fault. Models beginning with `*` are rejected outright.

**NPCs render in bind pose.** They are skinned models, and there is no
animation system, no AI and no game DLL - so what appears is the reference
pose, standing still. That is the honest ceiling here and it is still worth
having: a citizen renders with correct proportions, hands and shoes, which
exercises the whole studiomodel path on a model far more complex than a crate.

### 8.8.1 One draw list, because translucency demands it

Props and entities share a single visible list rather than each keeping their
own. That is not tidiness. Sorting props among themselves and entities among
themselves produces two individually-ordered sequences that are still wrong
with respect to each other, and the artefact that produces looks exactly like
no sorting at all - which is the bug §8.7.9 had just fixed.

The frame report now carries the translucency split, so blended geometry is
visible in the log and not only on screen:

```
HL2U: world: prop meshes 71 opaque, 1 translucent across 1 prop(s), sorted back to front
```

Ordering faults in blended surfaces read as texture or lighting faults, so
knowing whether a frame contained any translucent meshes at all is the first
thing worth knowing.

### 8.8.2 `lookat` reaches entities too

The `hl2u_map.txt` keyword now searches map entities as well as static props,
and matches on classname as well as model path - `lookat npc_citizen` works,
which is usually what is actually known. The camera is placed from the model's
own bounds rather than a fixed offset: a fixed one frames a crate nicely and
cuts the head off a citizen, whose origin is at the feet.

### 8.8.3 Still open

- **No skinning.** NPCs stand in bind pose. Bone matrices, vertex weights and
  the skinned shader combo all exist; nothing computes a pose.
- **Per-instance translucency sort, not per-mesh.** Correct between two
  overlapping objects, still wrong between two translucent meshes inside one
  model.
- **A smeared object** was seen near the platform fence on `d1_trainstation_01`
  that does not look like correct geometry. Not yet identified; the props and
  NPCs inspected directly all render correctly.

### 8.9 Phase 12 — Static meshes, and what memory this actually has

**Done, verified under Cemu.** The measurement first, because it changes the
shape of every other decision.

### 8.9.1 How much memory there is

Probed, not queried. The obvious route - `MEMGetBaseHeapHandle` plus the
ExpHeap/FrmHeap size accessors - reports **0 free for all three pools**, and
that number is correct and useless: wut's runtime claims the base heaps at
startup and hands memory out through its own allocator, so `malloc`/`memalign`
never touch them. (The first version of that probe also called the ExpHeap
accessors on MEM1, which is a *frame* heap, and took the process down.)

So `wiiu::reportMemory` asks the allocator directly, which is the question
worth answering anyway - not "how much is free" but "how large a block can a
vertex buffer still get":

| point | largest block | total (8 MiB chunks) |
|---|---|---|
| before filesystem | 995 MiB | 992 MiB |
| before material system | 980 MiB | 976 MiB |
| after material system | 900 MiB | 896 MiB |
| after map load | **736 MiB** | 736 MiB |

Largest-block tracks the total all the way down, so the heap is not
fragmented - a large contiguous vertex buffer will actually succeed.

### 8.9.2 Static meshes

Prop and entity geometry is identical every frame and identical across every
instance, and it was being re-uploaded to a triple-buffered dynamic pool every
frame. Each unique model is now uploaded once at load and drawn from the GPU
with a per-instance matrix.

| | before | after |
|---|---|---|
| dynamic verts / frame | 59,992 of 60,000 (saturated) | **2,879** |
| meshes skipped for budget | 6 | **0** |
| backend refusals | 0 | 0 |
| static mesh draws | - | 72 |

153 models uploaded, none too large for 16-bit indices. Only world batches now
touch the dynamic pool.

Three things this needed:

- **Static meshes grow on lock.** `CreateStaticMesh` has no idea how big the
  mesh will be - the count only arrives at the lock - so it allocated a 4096
  default and refused anything larger. Growing there is safe precisely because
  the mesh is static: filled once, no draw in flight. That is the assumption
  the dynamic path cannot make, and why it refuses instead.
- **Indices had to be rebased.** They are stored per mesh and relative to that
  mesh's first vertex, because the dynamic path uploads one mesh's range at a
  time. One buffer holds the whole model, so they are rewritten model-relative,
  mesh by mesh in order - which keeps each mesh's existing `m_nFirstIndex`
  valid as an offset and avoids a second index table.
- **The software budget and the real pool must move together.** Shrinking the
  dynamic pool to 16384 while leaving the guard at 60000 puts the guard *above*
  the real capacity, where it never fires and the backend refuses instead. That
  is the flashing back again, from the fix for it. The guard is now 15000 and
  the comment on each says so.

### 8.9.3 The trade, stated plainly

Static meshes **cost about 80 MiB net** (817 MiB free before, 736 after,
against ~24 MiB handed back by shrinking the dynamic pool from 65536 to 16384
vertices). That is a real cost and it buys:

- 95% of the per-frame vertex upload removed
- the frame no longer saturated, so no flashing and no skipped geometry
- headroom that does not have to be bought with more RAM later

The alternative considered was a 4x dynamic pool, which would have cost ~95 MiB
*more* and fixed none of the upload cost. This is the cheaper direction.

**736 MiB remains** with a level loaded, which is what audio and gameplay have
to fit in. Two further reclaims are available and not yet taken:

- The system-side `m_Vertices` copy is redundant once a model has a static
  mesh (~20 MiB across 153 models). It is still used by the bounds check on the
  dynamic fallback path, so freeing it means reordering that check first.
- The **160-byte vertex stride** is the dominant multiplier on every buffer
  here. It carries position, normal, two texcoords, colour and bone data
  whether a shader uses them or not. Narrowing it would cut both static and
  dynamic memory proportionally, and would cut upload bandwidth too - which is
  a candidate for the 45 ms `present` in section 8.7.8.

### 8.9.4 The vertex stride: 160 -> 128

The superset vertex layout carried all eight `VERTEX_MAX_TEXTURE_COORDINATES`
at 8 bytes each - **64 bytes, 40% of a 160-byte vertex** - to serve the two
that are ever written: slot 0 (base texture) and slot 1 (lightmap). Narrowing
to two takes the stride to 128 after 32-byte alignment.

That is 20% off every vertex buffer in the port at once - the static model
meshes and the dynamic pool alike - and 20% off the upload bandwidth, which is
a candidate for the `present` cost in 8.7.8.

Checked before changing, not after: every file in the vendored tree that writes
a texcoord past slot 1 lives in `engine/`, `game/client/`, `hammer/`,
`particles/`, `studiorender/` or the matsys asset browsers, and this port
compiles none of them. `engine/disp.cpp` is on that list and writes slot 2,
which makes this a trap set for Phase 7 - so the unsupported slots point at a
discard scratch with zero stride rather than at the end of the texcoord block.
A future writer degrades instead of running into `TANGENT_S`.

Nothing here is free: everything derives from the offset enum, so the change
was one line plus the guard. No hardcoded 160 existed anywhere.

**A diagnostic that was worse than none.** The first version of the guard
logged "writes to slot N are DISCARDED" from `BuildVertexDesc`. That function
builds the descriptor on every lock, whether or not the caller ever writes a
high slot, so the message fired once on every run and meant nothing. A warning
that always appears and never indicates a problem trains you to skip the line
it is on. It now states the layout as fact - stride, slot count, which slots
are discard-only - and claims nothing about what was written, because at that
point it cannot know.

### 8.9.5 Where the memory went, end to end

| state | free after map load |
|---|---|
| before static meshes | 817 MiB |
| static meshes, 160-byte stride | 736 MiB |
| static meshes, 128-byte stride | **758 MiB** |

Static meshes cost ~80 MiB and bought the removal of 95% of the per-frame
vertex upload; the narrower stride gave 22 MiB of that back. Net position: 758
MiB free, no backend refusals, 2,879 of 15,000 dynamic vertices used per frame.

Still available and not taken:

- The system-side `m_Vertices` copy is redundant once a model has a static mesh
  (~16 MiB at the new stride). It is still read by the dynamic fallback's
  bounds check, so freeing it means reordering that check first.
- `SPECULAR` (4), `WRINKLE` (4) and `USER_DATA` (16) are also unwritten by
  anything compiled here. Removing them would reach a 96-byte stride, another
  25%, at the cost of three more traps of the same shape as the texcoord one.

### 8.7.11 Not yet done

- **`getcwd` is wrong.** `CGameUI::Start` derives the platform directory from
  it, and the result is a path like `fs:/vol/external01/platform/` that
  `CreateDirHierarchy` then fails on. Harmless today — the CONFIG search path
  is simply useless — but it is the reason no UI setting persists.
- **No game title above the menu.** `Main.Title1.*` positions the title
  buttons; they are not appearing. Not yet chased.
- **Options and Load Game dialogs unexercised.** New Game is verified end to
  end (§8.7.7); the other dialogs have not been opened.
- **A real level runs at ~10 FPS, GPU-bound.** Localised to `present` by
  measurement (§8.7.8); the leading suspect is the all-dynamic-mesh path that
  §7.3 already flagged. Needs a hardware check before optimising against Cemu.
- **The clear costs 12.5 ms** even on a map that renders in 3.3 (§8.7.8). Not
  yet split between `wiiu::beginFrame` and `IMaterialSystem::BeginFrame`.
- **`_rt_fullscreen` / `_rt_camera` are missing**, which is §10's render-target
  row. gameui asks for them when it wants to composite the frame buffer.

---

## 9. Phase 7 — Displacements

**Done, verified under Cemu.** Terrain renders.

A displacement is a base face quad plus a `(2^power + 1)` square grid of
offsets: each grid point starts as a bilinear blend of the four corners and is
then pushed along its own stored direction by its own stored distance. Until
this landed they were flagged `SURFDRAW_HAS_DISP` and skipped outright, which
left holes exactly where the ground should be.

### 9.1 Measured first, on the host

`tools/bsp_lumps.py` answers "which maps even need this" without a device run:

| map | dispinfos | disp verts | disp tris |
|---|---|---|---|
| `background01` | 0 | - | - |
| `d1_trainstation_01` | 3 | 243 | 384 |
| `d1_town_01` | 8 | 1,008 | 1,696 |
| `d1_canals_01` | 38 | 1,550 | 2,272 |
| `d1_canals_05` | 104 | 7,288 | 11,584 |
| `d2_coast_01` | 179 | 6,715 | 9,568 |

That also explains why the frame report always said "skipped 0 disp" - the maps
being tested had almost none.

### 9.2 The check that validates the whole lump

A displacement's `power` is 2, 3 or 4, giving a `(2^power + 1)` square grid, so
the powers alone predict the total vertex count exactly. Loading reports both:

```
HL2U: bsp: 104 displacement(s), 7288 vert(s) (7288 expected from powers)
HL2U: bsp: 179 displacement(s), 6715 vert(s) (6715 expected from powers)
```

Two independent derivations - the sum over powers, and the lump size divided by
the element size the host tool used - agreeing exactly. A mis-swapped lump
gives implausible powers (caught separately) or a sum that does not match.
Byteswapping needed no new work: Phase 0 did the whole lump table rather than
only the lumps then in use, so `ddispinfo_t`, `CDispVert` and `CDispTri` were
already covered.

### 9.3 The corner that is easy to get wrong

The grid does not start at the face's first vertex. It starts at whichever face
corner is nearest `ddispinfo_t::startPosition`, with the rest following in the
face's winding from there.

Get it wrong and nothing fails: the terrain comes out rotated or mirrored in
place and still looks like plausible terrain. That is the hardest class of
wrong to notice, which is why the corner search is by nearest squared distance
rather than an exact match - `startPosition` is written by the compiler and does
not always land exactly on the vertex it names.

### 9.4 Built once, not per frame

Displacements never move, so they are tessellated into static meshes at load
(section 8.9) rather than rebuilt every frame - which would put terrain straight
back into the dynamic pool that static meshes had just emptied. They are
frustum-culled by their own *tessellated* bounds: the base face's bounds do not
include the offsets, and a displaced hillside reaches a long way off its own
quad.

Ordering matters and caught me once. The tessellation bakes each grid vertex's
lightmap coordinate from its base surface, and those do not exist until
`AllocateLightmaps` has assigned the surface a page and an offset. Built before
that, every displacement gets coordinates into a page not yet decided - terrain
that is lit, but lit wrongly, which reads as a lightmap bug rather than an
ordering one.

`CDispVert::m_flAlpha` is now written as vertex alpha. It is the terrain blend
weight for two-texture materials (`WorldVertexTransition` - rock under grass,
sand under mud); hardcoding it paints every blended displacement entirely as
one of its two textures.

### 9.5 Not a displacement bug

`d2_coast_01` shows magenta patches on distant terrain. They are not
displacement geometry - they are `dev_windowportal_*` materials falling back to
the error material, because the port has no `WindowImposter` shader. Same
category as the `Refract` warning on `com_shield001a`. Writing the blend alpha
did not change them, and it was not expected to; noted because a magenta patch
on terrain is exactly what a broken displacement would also look like.

### 9.6 Still open

- **Neighbour stitching** (`CDispNeighbor`) is not implemented, so adjacent
  displacements of differing power can crack along their shared edge. Ship
  without it and fix the seams after, as originally planned.
- **Per-vertex normals.** One flat normal per displacement, taken from the base
  quad. Terrain is lightmapped so this is not what shades it, but it will
  matter once anything samples the normal.
- `VTX_SUPPORTED_TEXCOORDS` is still 2 and displacements do not need more, but
  `engine/disp.cpp` - if it is ever compiled - writes slot 2. See section 8.9.4.

---

## 9.8 The 2D skybox

**Done, verified under Cemu.** `engine_port/src/world/sky_draw.{h,cpp}`.

A map's sky is six textures, not one. worldspawn carries a `skyname`, and the
faces are that name plus `rt` / `lf` / `bk` / `ft` / `up` / `dn`. Checked
directly in the VPK before writing anything: `hl2_textures_dir.vpk` holds
`sky_day01_01up`, `sky_day01_01rt` and so on, and nothing by the bare name -
so every attempt to load `sky_day01_01.vtf` was asking a question with no
answer.

**Two separate bugs, and the logged one was not the real one.** The error in
the log came from the port's own forced-cubemap list in `main.cpp`, which asks
for `skybox/sky_day01_01` as a bring-up test. It was never part of a sky path.
The actual fault produced no log line at all: `SURFDRAW_SKY` was set during
loading and then never tested in the draw, so the shell of sky brushes the
mapper drew to close the level off was rendered as ordinary geometry wearing
the tools material that marks it. That is the "editor texture across the
horizon" that was reported. `d2_coast_01` has **184** such surfaces.

Now: sky brushes are skipped, and six face materials are drawn as a box around
the camera with no depth read and no depth write. The box is 1000 units across
and that number does not matter - what makes it read as infinitely distant is
that everything drawn afterwards covers it unconditionally, not that it is far
away. It draws first, before the world.

`FindMaterial` never returns NULL - it hands back the error material and says
so only through `IsErrorMaterial`. Taking it at face value would put six
magenta panels around the camera, which is a worse sky than no sky and reads as
a shader fault rather than a missing file. Each face is checked and named if it
is missing; the ones that resolved still draw.

Measured on `d2_coast_01`: `sky: 'sky_day02_02_hdr' - 6 of 6 face(s)`.

### 9.8.1 The seam - fixed, and how it was narrowed

The first version had a hard vertical brightness step where two faces met.

Narrowed by checking rather than guessing: walking the four side faces as a
ring showed every face's right edge is the same three-dimensional edge as the
next face's left edge, and the UVs run 0..1 continuously across each of those
joins. The box was geometrically closed and UV-continuous. That eliminates the
geometry entirely and leaves exactly one variable - **which image is on which
face**.

`lf` and `rt` were swapped. The suffixes name where a piece of sky sits
relative to a viewer facing +x, so "rt" (the viewer's right) is the **-y** face
and "lf" is **+y**; mapping the names onto axes by intuition gets it backwards.

The failure mode is worth keeping. Swapping that pair leaves the ring closed and
the UVs continuous, so the result is still unmistakably a sky - it just stitches
two images together that were never adjacent. Everything about it looks right
except one brightness step, which is a much weaker signal than a broken skybox
would give.

### 9.8.2 The 3D skybox

**Done, verified under Cemu.** `world::DrawSky3D` in `bsp_render.cpp`.

A genuinely separate feature from the 2D box above, and the other half of what
section 8.6.8 reported. A map's distant scenery - a skyline, a cliff, a
suspension bridge - is not built where it appears to be. It is a **miniature**,
constructed at 1/16 scale in a sealed region off in the void, with a
`sky_camera` marking the point in it that stands in for the world origin.

The pass is the entire world draw over again with one number changed:

```
skyOrigin = skyCamera.origin + mainOrigin / scale
```

Angles are not scaled and not changed - the miniature is built in the world's
own orientation, so the same view direction looks at the matching part of it.
Afterwards, depth is cleared and only depth (`ClearBuffers(false, true, false)`);
the colour is the sky and has to stay, while the depth belongs to geometry a
sixteenth of the size and means nothing to the world about to be drawn over it.

The division is what sells it. Moving a metre in the world moves the sky view a
sixteenth of a metre, so near miniature geometry parallaxes slightly and far
miniature geometry does not move at all - which is how something genuinely
distant behaves.

**Nothing in the pass knows it is drawing a skybox.** It calls `DrawWorld`,
`DrawDisplacements` and `DrawStaticProps` exactly as the main pass does. What
separates the miniature from the playable level is the **PVS**: the sky region
is sealed, with its own clusters, and the sky camera stands inside it. That is
also what section 7 warned about from the other direction - "draw everything"
was never a valid reference for the PVS, precisely because this region exists.

`sky_camera` is captured in `ent_load.cpp` alongside `skyname`, and kept out of
the entity list on purpose: it is a viewpoint, not a thing at a place. `scale`
has to be read into a local and committed at the end of the block, because the
`classname` key can arrive after it.

Measured:

| Map | sky_camera | Region drawn |
|---|---|---|
| `background01` | `-3266 5192 -2048`, scale 16 | 67 surfaces, 4 models |
| `d2_coast_01` | `6784 -9664 -3072`, scale 16 | 26 surfaces, 1 model |

`use_angles` does **not** orient the miniature, and the port is right not to
rotate the sky view for it. *(Corrected 2026-09-28: this paragraph used to say
that ignoring it drew the sky "at the wrong orientation".)* Source's sky pass
keeps the main view's angles and changes only the origin
(`CSkyboxView::DrawInternal`, `game/client/viewrender.cpp`); the only thing
`CSkyCamera::Activate` (`game/server/SkyCamera.cpp`) does with `use_angles` is
set the fog blend direction from the entity's angles, which the client reads
only when `fogblend` is set. What the port lacks is therefore `fogblend`
(mixing `fogcolor2` in by view direction); a `sky_camera` with `fogblend 1`
says so in the log. Nine of the 48 `sky_camera`s on the card set `use_angles`
(`d1_canals_09`-`13`, `d1_eli_01`, `d2_coast_04`, `d3_c17_04`,
`d3_citadel_01` - the last with pitch 90) and 18 set `fogblend`. Turning the
sky view to the entity's angles was tried and measured on `d2_coast_04`
(yaw 45): with the camera unchanged, the skybox pass drew 66 surfaces instead
of 92, because the pass then looks in a fixed direction whatever the camera
does. The fog keys (`fogstart`/`fogend`/`fogcolor`) are ignored
because the port has no fog at all yet - see section 9.8.4.

### 9.8.3 What the second pass exposed: props and terrain were never PVS-culled

Adding the pass turned a latent bug into a visible one, which is the useful
kind.

World surfaces are culled by the PVS inside the tree walk. **Static props, map
entities and displacements were not culled by it at all** - only by the frustum.
That was survivable in a single pass, because a prop in a sealed room is
usually behind a wall anyway and the depth buffer hides the mistake. With two
passes it stops being survivable: the sky pass views the map from a point out
in the void, where nothing occludes anything, so every prop and every hillside
in the playable level was gathered into it and drawn at **full size** around the
miniature.

The symptom was a rock shelf floating in the sky above the horizon on
`d2_coast_01` - main-world terrain, drawn at 1:1, from the sky camera.

Fixed with `BoxVisibleInPvs`, a tree descent that tests a **box** against the
visible cluster set and stops at the first leaf that passes. Box, not origin:
a prop's origin can sit in a leaf the PVS rejects while the model itself reaches
into one it accepts, and culling on the origin alone makes tall props blink out
at cluster boundaries. Conservative in the direction that matters - something
wrongly kept is invisible, something wrongly culled is a hole.

On `d2_coast_01` this culls **57 displacements and 18 models** per frame that
were previously drawn in the wrong region, at 60 FPS unchanged, and the coast
terrain stays continuous - no holes where the culling took hold.

**Why over-culling is not a risk for displacements**, specifically: a
displacement is world geometry tied to a face in a leaf, and the PVS's whole
guarantee is that a leaf you can see from your leaf is marked visible. The box
test returns true on the *first* visible leaf it touches, so a displacement
that can be seen cannot be culled unless the map's own vis data is wrong.
Props and entities are weaker - they are not in the tree at all, and Source
uses a per-prop leaf list for exactly this reason - but a box test is strictly
more conservative than the origin test it would otherwise be, and the failure
it prevents (a prop blinking out at a cluster boundary) is the one that would
show.

`nosky3d` in `hl2u_map.txt` turns the pass off, for the same reason `nofrustum`
and `nopvs` exist: what it adds is scenery at the horizon, which is exactly
where miniature and world are hardest to tell apart by eye. The only way to say
which pixels the pass produced is to turn it off and diff the frame.

**The diff is the evidence.** `background01`, frozen camera, on against off:
**33,077 pixels differ - 3.59% of the frame** - and every one of them is inside
the sky aperture between the buildings. Not one pixel of world geometry
changed. That is a stronger result than the screenshot, because it tests three
things at once that a screenshot cannot separate:

- the pass draws where the sky is and nowhere else,
- the depth clear works, so no miniature geometry occludes the level,
- nothing leaked into the foreground.

Had the depth clear been missing, the diff would have punched holes through the
buildings. Had the scale been wrong, the diff region would have spilled past
the aperture silhouette. It does neither.

### 9.8.4 Still open

- **Fog.** *(Done - see section 9.13.1. The claim below that "the port has no
  fog implementation of any kind" was wrong when it was written: the backend
  and every world shader had linear fog the whole time, and nothing was setting
  it from the map.)* `sky_camera` carries `fogstart`, `fogend` and `fogcolor`,
  and the miniature is fogged into the sky at its far edge.
- **`fogblend`.** Not implemented: the 3D skybox is fogged with `fogcolor`
  alone. `use_angles` only supplies this blend's direction - it does not
  rotate the sky view in Source either (section 9.8.2) - so it needs nothing
  of its own.

---

## 9.9 Phase 13 — Character materials, and two bugs hiding behind each other

**Done, verified under Cemu.**
`engine_port/nilusr/materialsystem/shaderwiiu/wiiu_character.cpp`,
`engine_port/src/world/mdl_load.cpp`, `tools/map_shader_census.py`.

### 9.9.1 Measure the map, not the game

The existing census (`tools/vmt_shader_census.py`) answers *what does Half-Life
2 contain* - 5,205 materials, `sprite` at 3.9%, `refract` at 0.7%. That is the
wrong question. A map uses a few hundred of those, and which few hundred decides
what is worth implementing.

`tools/map_shader_census.py` answers the right one. It resolves a single map's
real material set - world brush faces from the BSP's texdata, plus the materials
of every MDL the map places, followed through `patch` includes - and prints only
the shaders the port does not register.

The answer was not what the whole-game census would have suggested:

| shader | materials | maps | example |
|---|---|---|---|
| `eyes` | 24 | 4 of 4 | `models/humans/male/eyeball_l.vmt` |
| `eyeball` | 20 | 4 of 4 | `models/humans/male/pupil_r.vmt` |
| `teeth` | 11 | 4 of 4 | `models/humans/male/mouth.vmt` |
| `eyerefract` | 8 | 2 of 4 | `models/vortigaunt/uprighteyeball.vmt` |
| `refract` | 1 | 1 of 4 | `models/props_combine/com_shield001a.vmt` |

**63 of 64 are pieces of a face.** `sprite` and `spritecard`, which dominate the
whole-game census, appear in none of these maps' geometry at all - they belong
to effects the port does not draw. Implementing them would have been effort
spent on nothing visible.

### 9.9.2 The detector was on the wrong half of the code

`bsp_load.cpp` carries a long comment about the trap this catches: a VMT naming
an unregistered shader still produces a material, and that material answers
`IsErrorMaterial()` with **false**. Only the shader is substituted, with
`shader_error`, which sets no render state at all - no depth test, no depth
write, no culling, no blend. The mesh draws with whatever the previous draw left
in those registers.

`mdl_load.cpp` checked `IsErrorMaterial` and **never checked the shader**.

That is why this went unseen: every material that hits the trap is on a model,
and the model path had no detector. A citizen's eyes and teeth were drawn with
undefined depth and culling - visible through the back of the head, z-fighting
the face, or vanishing - and *which* depended on draw order, so the symptom
moved from frame to frame. That is a much better match for "some models are
being corrupted" than a missing texture would be.

The check `bsp_load.cpp` has is now in `ResolveModelMaterials` too, and reports
`every model material resolved to a real shader` when it finds nothing, so the
clean state is stated rather than inferred from silence.

### 9.9.3 The fallbacks, and the two that are not one-liners

`Eyes`, `Eyeball` and `Teeth` fall back to `VertexLitGenericWiiU`. That buys
correct render state, which is the actual bug. It does not buy the shaders:
the real `Eyes` composites a separate `$iris` texture onto the sclera at
coordinates derived from where the eye is looking, and `VertexLitGeneric` draws
`$basetexture` and stops. An eye comes out as its sclera alone - present, lit,
correctly occluded, without a visible iris. Doing it properly needs per-eye look
direction, which needs a posed skeleton, which is section 9.10.

Verified on `d1_trainstation_01`, framed on a citizen's face: the eyes and
mouth are present, lit, and correctly occluded by the head - and the eyes are
blank white sclera with no iris, which is precisely what the fallback was
predicted to produce. The prediction and the picture agree, which is the point
of writing the loss down before looking.

Two chains needed the content's own fallback machinery rather than a
declaration:

- **`EyeRefract` carries no `$basetexture` at the top level.** Its textures are
  `$Iris`, `$CorneaTexture` and friends, none of which `VertexLitGeneric` reads,
  so falling it straight back would produce an untextured white sphere. The VMT
  already ships the answer: an `Eyes_dx8` sub-block holding `$basetexture` and
  `$iris`, written for exactly this case. `CMaterial::PrecacheVars` chains the
  VMT section named after whatever `GetFallbackShader` returns, so naming
  `Eyes_DX8` pulls that block in.
- **`Refract` goes one step further out.** Its `Refract_DX60` block sets
  `$fallbackmaterial`, which makes the material system discard the VMT and load
  a different one entirely - for the Combine shield, an additive
  `UnlitTwoTexture` the port already registers. `Refract_DX60` is still
  registered as a terminator, for Refract materials that ship no such block.

Both were verified against `cmaterial.cpp:1550-1615` before being relied on, not
assumed from how Source is remembered to work.

### 9.9.4 The bug the fix uncovered: only one texture directory was searched

With the shaders registered, `d1_trainstation_01` reported **0 shader fallbacks
and 48 materials that did not resolve at all** - every female citizen's mouth,
pupils, eyeballs and eye glint.

A model's materials are not paths. The MDL carries bare texture names
(`fmouth`) and a **separate list of directories** to look in, and the real name
is the cross product. `mdl_load.cpp` had a comment saying "the engine tries each
in turn" directly above code that read index 0 and moved on - a comment
describing behaviour the code did not have.

The female citizen heads are exactly the shape that exposes it:
`models/humans/female/group01/` is first and holds the face maps; the eyes,
mouth and glint live one level up in `models/humans/female/`. Confirmed against
the VPKs host-side before touching the loader - the files exist, at the second
directory.

Now every directory is tried until one answers. Result on the same map:

```
mdl: 153 model(s), 280 material(s) resolved, 0 unresolved
mdl: 48 material(s) found outside the model's FIRST texture directory
mdl: every model material resolved to a real shader
```

48 failures, 48 found in a secondary directory. The counts match exactly, which
is the check worth having - a fix that resolved *most* of them would mean the
cause was something else as well.

### 9.9.5 `lookat` pointed at the shins, then at the back of the head

Framing a face found two more bugs, both in the debug tool rather than the
renderer, and both of the same kind - a constant standing in for something the
data already knew.

`lookat` placed the camera at the middle of the model's height and then pitched
a flat **15 degrees down**. That frames a crate and photographs the jeans of
anything tall. The pitch is now derived from the eye and aim points.

It then parked the camera at a fixed **-x** offset. A citizen faces wherever the
mapper turned them, so a fixed compass direction photographs whichever side of
the head happens to point that way - the second attempt at a face came out in
profile. The camera now stands along the model's own forward vector, which the
entity has carried in `angles` all along.

The keyword takes three optional numbers: `lookat female_07,0.22,0.94,-90` -
22% of the default standoff, aimed at 94% of the model's height, with the
approach direction turned 90 degrees. That last one is not a fudge factor; see
below.

### 9.9.6 The bind pose is not the game pose

Standing in front of a citizen using their own yaw still produced a profile, on
both sides. Two readings fit that: the port applies model rotation 90 degrees
wrong - which would be a serious bug affecting every prop in every map - or the
mesh simply is not authored facing +x.

Settled by measuring the mesh rather than by looking at more screenshots. In
`female_07.vvd`, restricted to the head band (z 64..69.4):

| axis | extent | symmetric? |
|---|---|---|
| x | -4.2 .. 4.2 | yes - ear to ear |
| y | -5.4 .. 4.6 | **no** - nose at -y, skull at +y |

A head is symmetric left-to-right and asymmetric front-to-back, so the facing
axis is the asymmetric one. **The citizen's reference pose faces -y.** The
control case agrees: `bench01a.vvd` is symmetric on both axes with its long side
along y, which is a prop authored facing +x exactly as expected.

**A near-miss worth recording.** Aiming the camera with `-90` then produced the
back of the head, which looked like the measurement being wrong, and the
measurement was very nearly rewritten to suit the picture. It was not wrong -
the comma parser in `lookat` wrote its string terminator once per field instead
of once in total, so it consumed the first character of every field after the
first. Harmless for `0.94`, which parses the same as `.94`. Fatal for `-90`,
which lost its sign and became `+90`.

The screenshot really did show the back of a head. It was answering a different
question from the one being asked, and the tool said nothing about it. A
measurement that disagrees with a picture is not automatically the thing that is
wrong.

So there is no transform bug. What there is, is a missing feature:

> A studio model's reference pose is whatever the artist left it in. Nothing
> ever displays it, because the engine always has an animation playing, and it
> is the **animation's root bone** that turns a character to face their entity
> yaw. With no skeleton posed, every NPC in the port stands in an arbitrary
> direction that has nothing to do with where the mapper pointed them.

That is worth stating plainly because it is the kind of thing that gets reported
as "the NPCs face the wrong way" and chased in the transform code, where it is
not. It is section 9.10's problem, and it makes animation a correctness item
rather than a polish one.

---

## 9.10 Phase 14 — The skeleton

**Foundation done and verified. Nothing is skinned yet, by design.**
`engine_port/src/world/mdl_load.{h,cpp}`.

### 9.10.1 Four numbers that decided the design

Measured before writing any of it, because each one rules out an approach:

| measurement | value | what it rules out |
|---|---|---|
| `VERTEX_SHADER_MODEL` .. `SHADER_SPECIFIC_CONST_13` | 58 .. 217 | exactly **53** bone matrices fit the constant file |
| bones in `female_07.mdl` | **72** | uploading a character's whole skeleton in one draw |
| `maxBonesPerStrip` in every `.dx90.vtx` | **53** | needing anything cleverer than the format already provides |
| `maxBonesPerVert` | **3** | rigid skinning being the whole answer |

The first and third are the same number, and that is not a coincidence:
studiomdl compiled these VTX files against Source's own constant budget. The
format guarantees a batch that fits, provided the batching follows the strips.

Two more, from the same pass:

- Character MDLs carry **one** local animation, and it is `@ragdoll` - two
  frames of ragdoll reference. The real animation set lives in `$includemodel`
  files, so posing a citizen means loading a second model and remapping its
  skeleton onto this one. That is section 9.10.4, and it is why "make the NPCs
  stand properly" is not a small change.
- Every static prop has **one** bone. Skinning them would cost matrices to
  reproduce what the model matrix already does, so they stay rigid.

### 9.10.2 The check that makes the rest safe

A bone is two things, and conflating them is the classic way to get skinning
subtly and unfixably wrong:

- `pos` / `quat` is the bone's transform **relative to its parent**. Walking the
  hierarchy with these builds the bind pose in model space.
- `poseToBone` is the **inverse** of that model-space bind transform. A vertex
  is authored in model space and has to be carried back into the bone's own
  space before the bone's animated transform can carry it out again.

Which gives an identity that must hold exactly:

```
boneToWorld(bind) * poseToBone == identity
```

It holds only if the quaternion component order and handedness, the
multiplication order in `ConcatTransforms`, and the parent-before-child walk are
**all** right - and only if all 19 floats per bone survived the byteswap. So one
number covers every one of them, at load, before a single pixel depends on it:

```
mdl: 15 model(s) with a skeleton, most bones 72 (limit 53)
mdl: bind pose x poseToBone worst deviation from identity 0.000023 - OK
```

0.000023 across 15 models and up to 72 bones each is float rounding. Any of
those conventions being wrong would have produced a number orders of magnitude
larger, and the alternative way to find out is staring at a mangled character
trying to infer which of four things did it.

The loader also refuses to trust that bones are stored parent-first. They always
are in Valve's files, but a forward parent reference would silently concatenate
an uninitialised matrix, so it is checked and named instead.

### 9.10.3 Why the vertex buffer has to change next, and what that means

The obvious next step - collect the distinct bones each draw batch uses, and
remap them into 53 slots - does not work, and the reason is worth recording
because it looks like it should.

A vertex stores **one** bone slot. Two batches that share a vertex and hold
different bone tables need that vertex to carry two different slots. It cannot.

The file format already solved this. `OptimizedModel::Vertex_t` carries
`boneID[]` per **strip-group** vertex, separate from the VVD vertex it points at
through `origMeshVertID`, and studiomdl duplicates strip-group vertices exactly
where a mesh vertex needs to appear under two different hardware mappings. The
per-strip `boneStateChanges` table then says which real bone each hardware slot
holds.

So the skinned vertex buffer must be built from **strip-group vertices** - taking
position, normal and texcoord from the VVD through `origMeshVertID`, and the
bone slot from the VTX - with one draw batch per strip. That is a change to the
vertex assembly rather than an addition to it, which is why it is a stage of its
own rather than something bolted onto this one.

What the port stores today is the **dominant** bone per VVD vertex, from
`mstudioboneweight_t`. That is what a rigid one-bone shader can use, and it is
enough to carry the loader through the restructure above. Where a vertex
genuinely belongs to two bones - at every joint - it will snap to one of them.
That is a real quality loss with a real fix (the weighted shader combo, which
exists), and it is recorded here rather than discovered at an elbow later.

### 9.10.4 The skinned draw, and a prediction that was wrong

**Done.** The skinned vertex buffer is built from strip-group vertices, one
draw batch per strip, each with its own bone table; `MAX_BONE_MATRICES` is 53.
The rigid path is untouched rather than generalised - static props are almost
everything drawn, and there is nothing to gain by putting them through a path
built for characters.

`noskin` in `hl2u_map.txt` draws skeletal models rigid, for the A/B.

**The prediction:** the bind pose makes every skinning matrix the identity, so
the skinned draw must be *pixel-identical* to the rigid one.

**The result:** 2083 pixels differ, 0.226% of the frame. Not identical.

The prediction was too strong, and the reason is in the load-time check two
sections up. `poseToBone` is stored in the file at float precision, so
`bind * poseToBone` is the identity only to about **2.3e-5** - which is exactly
what the loader measures and prints. The skinning matrix therefore differs from
the instance matrix by that much, moving a vertex roughly 0.0015 units on a
72-unit model: far under a pixel, but enough to flip which pixel wins at a
triangle edge.

So "pixel-identical" was never available. The invariant that *is* available,
and does discriminate:

> The diff must be confined to skinned models, and must consist of isolated
> pixels with no contiguous displacement. A wrong bone index moves a whole
> triangle, which is a blob of hundreds of pixels, not a scatter of ones.

Measured on the diff image by connected-component analysis:

| | |
|---|---|
| differing pixels | 2083 |
| separate components | **1792** |
| components of 1-2 px | 1757 (**98%**) |
| largest component | 57 px - a 7x10 box at screen top-centre, the FPS digit |

Nothing outside the citizen changed. That is rounding, and it is worth
recording that the naive version of this test would have read as a failure and
sent someone hunting a bug that was not there.

### 9.10.5 The test the bind pose cannot do

There is a hole in everything above. **With every skinning matrix the identity,
a vertex that reads the wrong bone slot lands in exactly the right place.**
Neither the load-time check nor the frame diff can see a broken bone index, and
neither can see the per-vertex bone attribute failing to reach the GPU at all -
which it was not, because nothing wrote it. `CMeshBuilder::BoneMatrix` was
never called in either upload path.

That is the worst class of gap: invisible now, and only visible later as
mangled geometry once a pose exists, at which point it is one of several
suspects rather than a known-good foundation.

`boneprobe <units>` closes it by displacing the matrix in table slot 0. The two
outcomes are unambiguous:

- **part of the model moves** - per-vertex slots are reaching the shader
- **the whole model moves** - every vertex is reading slot 0, so the attribute
  never arrived

Run at 25 units on `d1_trainstation_01`: the citizen's **head** lifts clear of
the body while the torso, arms and jacket stay exactly where they were, with the
neck stretching between them. The second citizen in frame does the same. The
stretch is rigid one-bone skinning behaving correctly - vertices either side of
a bone boundary belong to different bones, so the triangles spanning it are
pulled - and it is further confirmation that assignment is per-vertex rather
than per-model.

The bone index is now written in both upload paths, for rigid models too: their
vertices all carry slot 0, the skinned combo is never selected for them, and it
costs one byte already present in the stride.

### 9.10.6 The mistake: this was all already in the tree

**Measured, not assumed - and the measurement says the hand-written model and
animation code should not exist.**

Asked why so much was being rewritten, the honest answer is that the vendored
tree already ships every piece of it, and it compiles for the Wii U untouched:

| probe (port's own include paths, `-D__WIIU__ -DVALVE_BIG_ENDIAN=1`) | errors |
|---|---|
| `public/bone_setup.cpp` - 6069 lines: `CalcBoneQuaternion`, `CalcBonePosition`, `InitPose`, `CalcPose` | **0** |
| `common/studiobyteswap.cpp` - `ByteswapMDL/VVD/VTX/ANI` | **0** |
| `public/studio.cpp` - `CStudioHdr`, `virtualmodel_t` | **0** |
| `engine/l_studio.cpp` | **0** |

`studio.h` puts `DECLARE_BYTESWAP_DATADESC()` on `mstudiobone_t`,
`mstudioanim_t`, `Vertex_t` and `StripHeader_t`. That is not decoration: Valve
shipped big-endian consoles, so the whole-file byteswapper exists and the studio
code downstream of it is endian-agnostic by construction. **The endianness
argument justifies hand-written loaders. It does not justify a hand-written
decoder** - `bone_setup.cpp` reads structs already in memory, so once the file
is swapped it needs no changes at all.

What that retires:

- `mdl_anim.cpp` entirely - 695 lines reimplementing a 6069-line file, badly:
  no procedural bones, frame 0 only, no blending.
- The `Quaternion48` / `Quaternion64` / `Vector48` / half-float unpackers, which
  are `mathlib/compressed_vector.h`.
- The frame-0 RLE extractor, which is `ExtractAnimValue`.
- The bone remap by name, which is what `virtualmodel_t` is for.
- Most of `mdl_load.cpp`'s `MdlInt`/`MdlFloat` swab-on-read parsing.

And what it gains: the 16 procedural bones the hand-rolled version leaves at
bind, every frame rather than frame 0, and weighted skinning.

This is section 8.6.1 again, word for word - *an include list is not a
dependency list*. That lesson was written down after wrongly calling `gameui`
infeasible, and then not applied here. The check that would have caught it is
the one that caught gameui: try compiling it before deciding it cannot be used.

**What compiling does NOT prove**, and is the honest remaining risk:
`l_studio.cpp` links against engine globals and `IStudioRender`, which is a real
integration cost and is why the reuse should start at the bottom -
`studiobyteswap` + `studio.cpp` + `bone_setup.cpp` - rather than at the top.

Not everything was avoidable, and the split is worth stating plainly. The GX2
backend and the Latte shaders had no alternative in the tree, which ships DX8,
DX9 and GL. `src/engine/` had none either - the engine DLL is Source's closed
half - and that one *was* measured before it was written. The port also already
reuses `worldbrushdata_t`, the `MSurf_*` accessors, tier0-3, the material
system, vgui, gameui and the VPK filesystem. The rewriting is confined to the
model and animation reading layer, and that layer is exactly the part that did
not need it.

### 9.10.7 Still to do

1. Load `$includemodel` animation models and remap their skeletons onto the
   base model's.
2. Decode `mstudioanimdesc_t` RLE animation data and pose the skeleton. This is
   what makes NPCs stand naturally and face their entity yaw - section 9.9.6.
3. Weighted skinning. The port keeps only the dominant bone per vertex, so
   joints snap to one bone instead of blending between up to three
   (`maxBonesPerVert` is 3 in every shipped model). The weighted shader combo
   exists; the vertex data to feed it does not.

All three are things `bone_setup.cpp` already does. The plan is not to finish
the hand-written version - it is to replace it, bottom up:

1. `StudioByteSwap::ByteswapMDL/VVD/VTX/ANI` once at load, in place of
   swab-on-read.
2. Valve's own `studiohdr_t` accessors instead of the offset arithmetic in
   `mdl_load.cpp`.
3. `CStudioHdr` + `virtualmodel_t` for the include-model skeletons.
4. `InitPose` / `CalcPose` in place of `mdl_anim.cpp`, which is then deleted.

The GX2 mesh building and the draw path stay - those are the genuinely
port-specific half.

### 9.10.8 Steps 1 and 2 - done, verified under Cemu

`nilusr_studio` (a new CMake target: `studiobyteswap.cpp`, `studio.cpp`,
`studio_virtualmodel.cpp`, `bone_setup.cpp`) is compiled and linked, and
`mdl_load.cpp` no longer byteswaps anything. All three files are swapped whole
at load - `ByteswapMDL` / `ByteswapVVD` / `ByteswapVTX`, through
`studio_glue.cpp` - and every struct read afterwards is native, through Valve's
own `studiohdr_t` accessors rather than offset arithmetic. The `MdlInt` /
`MdlUShort` / `MdlFloat` / `MdlVector` swab-on-read helpers and all 45 of their
call sites are gone.

**The acceptance was that nothing may move**, and across two runs - one after
the MDL conversion, one after the VVD and VTX - nothing did. Same map, same
`lookat`, every number byte-identical to the run before: 153 models, 280
materials resolved with 48 in a secondary directory, 0 tristrips, 0 triangles
rejected, 15 skeletons at up to 72 bones, 153 static meshes, 96,193 triangles
across 89 props, 51 entity models, 16 skinned batches, 8,124 dynamic vertices,
and

```
mdl: bind pose x poseToBone worst deviation from identity 0.000023 - OK
```

That last number is the one worth the run. It is sensitive to quaternion
component order, handedness, `ConcatTransforms` multiplication order, the
parent-before-child walk, and whether all 19 floats per bone survived - so
reproducing it exactly, through a completely different swap mechanism, is a much
stronger claim than "the props still look right". Bone and material *names*
coming back correct (`MapRoot_Solid_98`, `PushBroom.base`) is the other half:
`ByteswapMDLFile` is a structural rewrite with alignment fixups, not an in-place
swap, so intact string offsets say the fixups landed.

The second run is the stronger of the two. The MDL carries names, counts and
offsets; the VVD and VTX carry the actual positions, normals, texcoords, bone
weights and strip indices. An unchanged triangle count and an unchanged dynamic
vertex total after swapping those through a different path means every one of
them came out the same.

**Cost: 3 MiB, and it does not grow.** Free memory after a map load went
748 -> 745 MiB at step 1 and stayed there. The MDLs are now resident for good,
where the old path freed each one on the way out - which it had to stop doing,
because `bone_setup.cpp` reads the studiohdr at pose time, long after loading.
That is cheap because an MDL is mostly bone, sequence and material tables; the
bulk of a model is the VVD and VTX, and those are still transient (they are
double-buffered during the swap and dropped at the end of the load).
Largest-block tracked the total throughout, so nothing fragmented.

**One structural note that made this safe.** `ByteswapVVD` and `ByteswapVTX`
position source and destination at the *same* offsets - `SET_INDEX_POINTERS`
adds the same index to both - so the swapped buffer keeps the file's own
layout and `vertexDataStart`, `stripOffset` and the rest stay valid. Nothing
downstream had to be rebased. Neither does alignment fixups, which is why
`ByteswapVTX` memcpys the whole file first: the offset jumps skip the gaps, and
the string table lives in one.

### 9.10.9 HL2 ships MDL version 44, and that had to be checked first

The thing that could have wasted the whole exercise, found by measuring the
content before writing any code. Across the 2201 MDLs in the mounted VPKs:

| MDL version | files | `studiohdr2` |
|---|---|---|
| **44** | **2110 (96%)** | absent on 2055, present on 55 |
| 45 / 46 / 47 | 17 | present |
| 48 | 68 | present |

VVD is uniformly version 4 and VTX uniformly version 7, so those need no
branching at all. But this tree's `STUDIO_VERSION` is **49**, and
`ByteswapMDLFile` is not a field-by-field swap - it *walks* the file, striding
through bones, animdescs, seqdescs, ikrules and the rest using v49 struct sizes.
If any of those had grown between 44 and 49, it would stride into garbage.

They have not, and the port had already proved it without noticing. The
constants `mdl_anim.cpp` derived by hand from real v44 files are exactly the
v49 `sizeof`s and `offsetof`s, measured off the headers with
`powerpc-eabi-nm --print-size`:

| | from v44 files (`mdl_anim.cpp`) | from v49 headers |
|---|---|---|
| `mstudiobone_t` | `kBoneSize = 216` | 216 |
| `mstudioanimdesc_t` | `kAnimDescSize = 100` | 100 |
| `mstudioseqdesc_t` | `kSeqDescSize = 212` | 212 |
| `studiohdr_t::numbones` | `kHdrNumBones = 156` | 156 |
| `studiohdr_t::numlocalanim` | `kHdrNumLocalAnim = 180` | 180 |
| `studiohdr_t::numanimblocks` | `kHdrNumAnimBlocks = 352` | 352 |

Six for six. Source's studio structs carry `unused[]` padding precisely so they
can gain fields without changing size, which is why the Source 2013 engine reads
v44 HL2 content with v49 headers every day. The `studiohdr2` block that 2055 of
these models lack is guarded by `if ( pHdr->studiohdr2index )` at both swap
sites, so its absence is handled rather than walked into.

**One consequence is not optional.** `studiohdr_t::SetVirtualModel()` stores
into `studiohdr2_t` and asserts on `studiohdr2index`, so on 94% of HL2's models
it would assert and drop the pointer. `studio_glue.cpp` therefore keys its
`virtualmodel_t`s off a side table on `studiohdr_t*`, the way
`studio_generic_io.cpp` keys its autoplay lists - not a stylistic preference, a
requirement this content forces.

(Since §9.19 the side table is gone: models load through datacache, whose
`ReadFileNative` gives such a header a `studiohdr2_t` to keep its handle in.)

This is section 2.4's lesson again, one file format over: **a versioned format
is where the 360 pipeline's coverage and this port's needs diverge**, because
Valve only ever had to swap what their own tools emitted, and this port reads
what shipped in 2004. The difference from last time is that the answer came out
*favourable* - and it was still worth the twenty minutes, because the failure
mode was 153 silently mis-strided models.

### 9.10.10 A fourth duplicate symbol, and this one had a wrong winner

Linking Valve's `studio.cpp` turned up the same hazard section 8.7.6 records for
gameui: **`tier3/studiohdrstub.cpp` already defines all four of the
`studiohdr_t` / `virtualgroup_t` methods** that `studio_glue.cpp` supplies.
Upstream they never meet - the stub serves tools, which link their own copy -
but this port is one image, so the linker refused.

What makes this worth writing down rather than just fixing is that **the
collision had a wrong answer available, and it would not have failed loudly.**
The stub routes every one of the four through `g_pMDLCache`:

```c
const studiohdr_t *studiohdr_t::FindModel( void **cache, char const *pModelName ) const
{
    MDLHandle_t handle = g_pMDLCache->FindMDL( pModelName );
    ...
}
```

This port has no datacache, so `g_pMDLCache` is NULL. Had the stub won the
link - which is what would have happened had `studio_glue.cpp` been compiled
into a static library instead of into `hl2u` directly, since a library only
contributes the objects a link actually asks for - the first `CStudioHdr` to
resolve an `$includemodel` would have dereferenced null, deep inside
`AppendModels`, with a stack that says nothing about the real cause.

`studiohdrstub.cpp` is now out of `nilusr_tier3` with a comment saying why.
Removing it also removed `GetAutoplayList`, which `studio.cpp` declares, so
`studio_glue.cpp` supplies that too - answered from the virtual model, and 0
otherwise, because nothing here calls `CalcAutoplaySequences` and inventing the
tools' side table would be machinery nothing exercises.

The general shape, now seen four times in this port: **a symbol that was
one-per-DLL upstream becomes a choice when everything is one image, and the
linker only tells you there is a choice - not which answer is right.**

### 9.10.11 Where "swap the whole file" stops working: `.ani`

**Step 4 is done and verified under Cemu** - but only after the whole-file `.ani`
swap turned out to be unusable and had to be replaced with a port-owned one. The
diagnosis below is kept in full because it took four wrong answers to get to,
and because the conclusion - *which parts of a file to swap, and when, is a
property of how the consumer reads it* - is the one genuinely new idea in this
phase. The outcome is in 9.10.11.3.

Everything up to the decode works, and the trace says so plainly:

```
anim: trace [85] models/humans/group01/female_07.mdl bones=72 inc=4
studio: trace loaded models/humans/female_shared.mdl   (333112 bytes)
studio: trace loaded models/humans/female_ss.mdl        (79540 bytes)
studio: trace loaded models/humans/female_gestures.mdl (151804 bytes)
studio: trace loaded models/humans/female_postures.mdl  (64484 bytes)
anim: trace   hdr ok, seqAvail=1 numseq=597
anim: trace   seq=2
anim: trace   setup ok
anim: trace   initpose ok
studio: trace GetAnimBlock(1) numanimblocks=47 name='models/Humans\female_shared.ani'
studio: trace ByteswapANI ENTER models/humans/female_shared.ani (1398248 bytes)
                        <- 75 seconds of silence, then the run was killed
```

`CStudioHdr` built, `virtualmodel_t` pulled in all four include models and
merged them into **597 sequences**, and an idle was found. The glue is right,
including the part most likely to be wrong: the anim block is named
`models/Humans\female_shared.ani` - a backslash and a capital in a path that has
to resolve on a case-sensitive lookup - and it resolved.

**`StudioByteSwap::ByteswapANI` is what does not return**, and *why* is not yet
known. The first explanation written here was wrong, and it is worth recording
what it was, because it was extremely plausible: `ByteswapANIFile` loops over
`pHdr->numlocalanim`, which is **456** for `female_shared`, so "an offline build
step doing offline-sized work in a load path" looked like the whole answer.

It is not. Measured against the actual content, host-side, off the same files
the port reads:

| | |
|---|---|
| `mstudioanim_t` chains walked | 401 of 401 **terminate cleanly**, 0 cycles |
| total `mstudioanim_t` records | 12,115 (longest single chain 53) |
| RLE groups consumed | 12,558 of 12,558 **terminate**, 0 hit `num.total == 0` |
| groups overrunning the file | 0 |
| sectioned animations | 55, **393 sections** total, largest 11 |

Two specific non-termination hypotheses were tested and both are dead. The
`mstudioanim_t` chain is walked through `nextoffset` and never loops. The inner
RLE loop -

```c
while ( encodedFrames < totalFrames )
    ...
    encodedFrames += pDestAnimvalue->num.total;   // total == 0 spins forever
```

- never sees a zero `num.total` anywhere in the file. The struct layout is not
the problem either: `sizeof(mstudioanim_t)` is **4** on this toolchain, matching
the on-disk record exactly (the `ALIGN16` on its declaration expands to nothing
here), and `Quaternion48`/`Quaternion64`/`Vector48`/`mstudioanimvalue_t` all
measure 6/8/6/2 as they should.

So the data is healthy and the work is small - roughly 25,000 short records
across 1.4 MB. **That is not 75 seconds under any emulation speed.**

### 9.10.11.1 The actual cause: one endianness flag, two operands

Found by instrumenting `ByteswapANIFile` and `ByteswapAnimData` on device.

`StudioByteSwap` carries a single module flag, `g_bNativeSrc`, set by
`SourceIsNative()`. Everything reads through it:

```c
T SrcNative( T *idx )
{
	T ret = *idx;
	if ( !g_bNativeSrc )
		g_Swap.SwapBuffer( &ret, idx );      // swap only when source is foreign
	return ret;
}
```

**`ByteswapANI` is the only swapper that takes an external header**, and that is
the whole problem. Compare the signatures:

| swapper | where its header comes from | needs `g_bNativeSrc` |
|---|---|---|
| `ByteswapMDL( dest, src, size )` | derived from the **foreign** source buffer | `false` |
| `ByteswapVVD( dest, src, size )` | derived from the **foreign** source buffer | `false` |
| `ByteswapVTX( dest, src, size )` | derived from the **foreign** source buffer | `false` |
| **`ByteswapANI( pHdr, dest, src, size )`** | **passed in - already native** | conflicting |

In the ANI path the two operands have *different* byte order: the `.ani`
payload is foreign, while `pAnimDesc` points into the `.mdl` this port has
already swapped to native. One flag cannot describe both, and both settings were
tried on device:

- **`false`** - `SrcNative( &pAnimDesc->numframes )` swaps an already-native
  value. `numframes` of 1 becomes `0x01000000`, so
  `while ( encodedFrames < totalFrames )` runs 16 million times over garbage.
  This is the original hang.
- **`true`** - `totalFrames` comes back correct (traced at 2 and 31), but
  `SrcNative( &pAnimation->nextoffset )` becomes a no-op on a *foreign* short,
  so the `mstudioanim_t` chain advances by a byte-swapped offset. Traced RLE
  headers degrade exactly as that predicts - `valid=15 total=17`,
  `valid=1 total=5`, `valid=7 total=9` while still near the real data, then
  `valid=188 total=244`, `valid=249 total=229`, `valid=184 total=0` once the
  walk has wandered. Still hangs.

The control case proves the function itself is fine: `ByteswapMDLFile` calls the
same `ByteswapAnimData` for animations stored inline in a `.mdl`, where both
operands are foreign and consistent, and it traces clean - `valid=1 total=101`,
`enc=101/101`, terminating.

**So this is not a bug in `StudioByteSwap`.** It is an assumption: the offline
pipeline runs on a little-endian PC reading little-endian `.mdl` and `.ani`
files, so *everything* is host-native, `g_bNativeSrc` is `true` throughout, and
the question never arises. This port is the case Valve never had - foreign
source files plus a header it has already converted.

Note this also rules out the obvious workaround. Passing a *foreign* (unswapped)
header to make both operands consistent does not work either, because
`ByteswapANIFile` reads `pHdr->numlocalanim`, `pAnimDesc->animblock` and
`pAnimBlock->datastart` **raw**, without `SrcNative` - so those need the header
native, while `ByteswapAnimData` needs it foreign. The file is self-consistent
only when source and host share byte order.

**So `ByteswapANI` cannot be used from this port at all** - not tuned, not
narrowed, not called differently. What replaces it is a port-owned swap of the
animation actually being decoded: `pAnimDesc` read from the native `.mdl`, the
payload treated as little-endian, the `mstudioanim_t` chain walked swapping
`nextoffset` and the RLE spans explicitly. That is the body of
`ByteswapAnimData` with its two operands given separate treatment, and
`ani_rle.py` - the host script that proved the data healthy - was already a
working reference for the walk.

It is worth being clear about what that costs against section 9.10.6's goal.
The *decode* still comes from Valve - `ExtractAnimValue`, `CalcBoneQuaternion`,
`InitPose`, `CalcPose` and the `virtualmodel_t` skeleton merge. What the port
owns is the **swap schedule** for one file type, because Valve's is expressed in
a form that assumes something untrue here. That is a far smaller concession than
the 695-line decoder it retires.

### 9.10.11.2 Four wrong answers, and what actually found the right one

Worth recording, because the failures were all of one kind:

| # | hypothesis | killed by |
|---|---|---|
| 1 | memory exhaustion from resident include models | measuring the closure: 3.16 MiB |
| 2 | inherently too expensive - offline tool, offline-sized work | host walk: 401/401 chains and 12,558/12,558 RLE groups terminate |
| 3 | v44 vs v49 struct incompatibility | `sizeof(mstudioanim_t)` == 4, and every related type measures correctly |
| 4 | `SourceIsNative` was set wrong and just needs flipping | device trace: flipping it fixes `totalFrames` and breaks `nextoffset` |

Every one was plausible, and **#2 was written into this document as established
fact before it was checked** - which is the failure worth naming, because the
document is what a later reader trusts. It survived one revision before the
measurement that killed it.

What found the answer was not a better hypothesis. It was instrumenting the two
functions and reading the numbers they actually produce - and even that took two
passes, because the first trace was capped by a static counter that
`ByteswapMDLFile` exhausted during normal model loading before the call under
test ever ran. A diagnostic shared with an unrelated caller measures the wrong
thing silently; gating it on `SetVerbose` fixed that.

Section 8.7.9 already says *finding a plausible bug is not the same as finding
the bug*. The addition here: **when vendored code has a default you are
overriding, the burden of proof is on the override.** `ActivateByteSwapping()`
sets `SourceIsNative( IsPC() )` on its own, and `EnsureStudioSwapConfigured`
overrode it with a confident comment claiming that was wrong. It was right for
three of the four swappers, and the fourth cannot be satisfied by either value.

---

### 9.10.11.3 The outcome: step 4 lands, and every bone poses

`studio_glue.cpp` swaps animation data itself, a block at a time, on demand.
`GetAnimBlock` keeps each `.ani` resident, swaps only the blocks asked for, and
marks them so a block is never swapped twice - swapping is done in place, so
doing it twice would undo it. `mdl_anim.cpp` is now ~200 lines that pick a
sequence and call `InitPose` / `AccumulatePose` / `Studio_BuildMatrices`.

Measured on `d1_trainstation_01`, against the hand-rolled decoder on the same
map and camera:

| model | hand-rolled | via `bone_setup` |
|---|---|---|
| `female_07` | `idle_subtle` **50/72** | `idle_subtle` **72/72** |
| `male_02`, `male_03` | `idle_subtle` **50/56** | `idle_subtle` **56/56** |
| `breen_monitor` | `idle_subtle` **51/68** | `idle_subtle` **68/68** |
| `vortigaunt_slave` | `Idle01` **41/54** | `Idle01` **54/54** |
| `pushbroom`, `woodwall..._bars` | left in bind pose | `idle`, posed |
| **totals** | **11 posed, 4 bind** | **15 posed, 0 bind** |

**The bone counts are the result.** The hand-rolled version matched bones by
name against the include model's smaller skeleton and silently left every miss
at bind - 22 of a citizen's 72. Those are the procedural bones section 9.10.6
predicted would be gained, and they are gained. Nothing was refused as
malformed, which says the transcription of the chain and RLE walks agrees with
the data `ani_rle.py` had validated host-side.

Four `.ani` libraries load for this map - `female_shared` (1365 KiB, 47 blocks),
`male_shared` (1784 KiB, 62), `breen_anims` (314 KiB, 12), `vortigaunt_anims`
(842 KiB, 31). **Cost: 7 MiB** (745 -> 738 MiB free after a map load). Frame
time unchanged at ~17.9 ms, and the whole `mdl:` census - 153 models, 280
materials, 48 in a secondary directory, 0 tristrips, bind deviation 0.000023 -
is byte-identical to before, which is what says the loader was not disturbed.

Two things this did *not* fix, both pre-existing and now more visible: the
multi-bone props below stretch under the skinned path, and they are now posed
rather than sitting at bind, so whatever that fault is has a real pose behind it
for the first time. And this is still one frame of one sequence baked at load -
`AccumulatePose` can decode any cycle, but nothing advances one.

### 9.10.13 Section 1's option B, re-measured

Section 1 rejected the "vendored world slice" - compiling `gl_rsurf.cpp`,
`matsys_interface.cpp` and `gl_matsysiface.cpp` - on the grounds that "every one
of those files includes `client.h`, `server.h`, `host.h`, `cdll_engine_int.h`
and reaches `host_state`, `cl`, `g_ClientDLL`, `EngineVGui()`,
`g_pQueuedLoader`, `g_pMDLCache`, `OverlayMgr()`, `StaticPropMgr()`".

That assessment was made by reading includes, which is the method 8.6.1 and
9.10.6 both record producing confident wrong answers - about `gameui`, and about
the studio code. So it was worth re-asking with a compiler.

All three **compile with 0 errors**. The meaningful number is what they need
that the linked image does not already provide:

| file | symbols needed | **missing from the image** |
|---|---|---|
| `gl_matsysiface.cpp` | 45 | **17** |
| `matsys_interface.cpp` | 121 | **51** |
| `gl_rsurf.cpp` | 107 | **67** |

The raw "undefined" count of a single object is not the cost - most of it
resolves against tier0, tier1, mathlib and materialsystem, which are linked. And
the three resolve a great deal of *each other*: `SurfSetupSurfaceContext`,
`SurfComputeTextureCoordinate`, `BuildMSurfaceVertexArrays` and every
`CMSurfaceSortList` method show as missing only because they were measured
separately.

**Section 1 was right about `gl_rsurf.cpp` and wrong about
`gl_matsysiface.cpp`.** `gl_rsurf.cpp`'s 67 include exactly the subsystems
section 1 named - `OverlayMgr()`, `DecalSurfaceAdd`, `R_DLightStartView`,
`DispInfo_RenderList`, `R_MarkLights`, `CM_PointLeafnum`, `cl` - so bringing it
up really does mean bringing up decals, overlays, dynamic lights and
displacements. That part of the argument stands.

`gl_matsysiface.cpp` reaches none of them. Its 17 are mostly
`matsys_interface.cpp`'s own exports plus two view globals, `g_pFileSystem`,
`developer`, and - startlingly - `g_p4factory`, a Perforce handle. Of
`matsys_interface.cpp`'s 51, roughly twenty are debug wireframe material
globals that a port would define as NULL and never use.

**Not attempted, and the reason is specific rather than general.**
`matsys_interface.cpp` defines `materialSortInfoArray`, which `bsp_load.cpp`
already defines - the same duplicate-definition collision as
`studiohdrstub.cpp` in 9.10.10, where the wrong winner would have failed
silently rather than loudly. Linking it means deciding which copy owns the
lightmap sort table and unpicking the loader's relationship to it. That is a
real piece of work, not a drop-in, and it should follow a committed baseline
rather than ride on top of unmerged changes.

What this does settle is the *shape* of the remaining opportunity: the surface
math and the sort list are reachable; the surface *renderer* is not, and will
not be until decals, overlays and dynamic lights exist.

### 9.10.12 The skybox, handed back to `gl_warp.cpp`

`sky_draw.cpp` was 199 lines that drew a textured cube around the camera.
`engine/gl_warp.cpp` is that, written by Valve, and it compiles for this target
unmodified - so the port's copy is now a 134-line adapter - about 60 of which are the
three glue definitions and the notes on why they exist - and the engine file
is linked.

Measured before attempting it, which is the rule 8.6.1 and 9.10.6 both record
learning the hard way. It compiles with 0 errors, and of the symbols it needs
only **three** are not already in the image:

| symbol | owned upstream by | why it is missing |
|---|---|---|
| `g_CurrentViewOrigin` | `engine/gl_draw.cpp` | not linked |
| `g_CurrentViewForward` | `engine/gl_draw.cpp` | not linked |
| `mat_loadtextures` | `engine/modelloader.cpp` | not linked |

`ConDMsg`, `materials`, `g_pMaterialSystemHardwareConfig` and the
`Generate*IndexBuffer` helpers all looked missing too, and were not: an
undefined-symbol dump of a single object says what that object *needs*, not what
the link lacks. They resolve against tier0, materialsystem and tier2. The three
above are defined in `sky_draw.cpp`, the same arrangement `bsp_load.cpp` uses for
`host_state`, and carry the same note to delete them if the owning engine file
is ever linked.

**What this buys beyond one fewer copy.** Face ordering now comes from
`gl_warp.cpp`'s own `skytexorder` table rather than a mapping worked out by
hand. Section 9.8.1 records getting that exactly wrong - "lf" and "rt" swapped -
and why it was hard to see: the box stays closed and UV-continuous, so the only
symptom is one vertical brightness step where two images that were never
adjacent are stitched together. Nobody is choosing which image goes on which
axis any more, so that class of bug is gone rather than fixed. `R_DrawSkyBox`
also rejects faces pointing away from the view before binding their material, so
a frame binds three or four rather than six; the port's version always drew all
six.

**Verified only at log level, and that is worth stating.** `sky: 'sky_day01_01'
- 6 of 6 face(s)`, a sky material reaching `DrawMeshInternal`, no new warnings,
frame time flat at 17.5 ms. What none of that shows is whether the sky *looks*
right, because `requestFrameDump` reads zeroes under Cemu - and the one bug the
old implementation ever had was visual. The reason for confidence here is
structural rather than observational: the decision that was wrong is no longer
being made.

### 9.10.11.4 The prop "stretch" is not a stretch

The open bug below deferred itself on the grounds that the remaining suspect was
"the strip assembly in `mdl_load.cpp` - which is code step 2 above deletes".
Step 2 did **not** delete it; the strip assembly was kept byte-for-byte on
purpose, so that reason expired and the question was worth reopening.

It cannot be chased by eye - `requestFrameDump` reads zeroes under Cemu, which
keeps render targets in host GPU memory - so it was measured instead. Every
vertex is run through the skinning matrix the draw will use,
`posedToModel * poseToBone`, and compared against the bounds the VVD gave. That
product is the identity in the bind pose, which is why 9.10.4's pixel diff could
never see this; with a real pose behind it, a vertex on the wrong bone goes
somewhere its geometry never goes.

Of 15 skinned models, 2 exceed half their own size:

| model | outside bind | worst bone | root moved | root turned |
|---|---|---|---|---|
| `breen_monitor` | 72% | `Bip01_L_Wrist` | 59% | **180 deg** |
| `props_lab/blastwindow` | 53% | `BlastWindow.Frame` (the root) | 0% | **68 deg** |

**Neither is deformed. Both are displaced by baked root motion**, and the
citizens - 72 bones each - are clean, as is `pushbroom`, which is one of the
props the report named. So the strip assembly is exonerated: if it were
mis-assembling vertices, a 72-bone character would show it long before a
two-bone broom.

Two things about how that was measured are worth keeping.

**The first version of the discriminator was wrong, and said so itself.** It
compared only the translation column, reported `blastwindow`'s root as "still",
and simultaneously named bone 0 as the worst offender - which cannot both be
true, because if a bone's posed transform equals its bind transform then its
skinning matrix is the identity and its vertices cannot move at all. A
self-contradictory reading means the instrument is wrong rather than the data.
Adding the rotation term resolved it: the root turns 68 degrees without
translating, and a turn throws every vertex of a wide flat object outside its
*axis-aligned* bind box while deforming nothing.

**`breen_monitor` was predicted to be a false positive and was not.** The
reasoning was that a monitor showing a face carries a full ValveBiped rig, so
its small visible geometry would make any arm swing look enormous - a rerun of
the flat-40-unit mistake in 9.10.5. Its root had moved 59% and turned 180
degrees. The prediction was comfortable and wrong, which is the same failure
9.10.11.2 records four times over.

**What this leaves is a design question rather than a defect**, and it is a real
one. 9.9.6 states that the reference pose faces an arbitrary direction and that
it is the *animation's* root bone which turns a character to face their entity
yaw. So root motion is exactly what a character wants and exactly what a placed
prop does not: the entity already carries `origin` and `angles`, and baking the
root applies placement twice. Neutralising bone 0 when baking - rebasing every
bone by `bind0 * inverse(posed0)` - fixes the props and reintroduces 9.9.6's
complaint for the characters. Picking one is a decision about what the port
wants from a pose, not a bug fix, and it is left open deliberately.

**Open bug, deliberately not chased further:** multi-bone *props* (a pushbroom,
a blast window, wasteland bars) stretch under the skinned path even in the bind
pose, where every matrix is the instance matrix and a stretch should be
impossible. Ruled out by measurement: the assembled vertices stay inside the
VVD bounds, no vertex slot is out of range, every vertex is near its own bone,
the UNORM bone-index round trip is exact for all 256 values, and filling all 53
slots with the instance matrix does not fix it. The remaining suspect is the
strip assembly in `mdl_load.cpp` - which is code step 2 above deletes, so
finishing the diagnosis would be work spent on something already scheduled for
removal.

---

## 9.7 The original plan (kept)

Deferred deliberately, and the largest remaining chunk of world geometry:
terrain, cliffs and most outdoor surfaces in HL2 are displacements, so the map
will have visible holes until this lands.

`LUMP_DISPINFO` + `LUMP_DISP_VERTS` + `LUMP_DISP_TRIS`, tessellated from the base
face's four corners. `disp_common.cpp` / `disp_helpers.cpp` carry the
tessellation and are more self-contained than the rest of `disp*.cpp` — check
before committing to a rewrite. Neighbour stitching (`CDispNeighbor`) only
matters for cracks between adjacent displacements; ship without it and fix the
seams after.

Displacements also want `WorldVertexTransition`, which is already built and
verified.

---

## 9.11 Phase 15 — Five reported faults, and what each one actually was

Reported together, from a real run: the controller could not work the menu,
some surfaces ignored depth, most entities never appeared, the sky was a
multi-coloured test pattern, and there was no sound. They turned out to be five
separate causes with almost nothing in common, so they are written up
separately. The one thing they do share is worth saying first: **four of the
five were invisible to the log**, and the fix for each begins with a line that
would have named it.

### 9.11.1 The sky: an uninitialised vertex colour

Section 9.10.12 replaced the port's own `sky_draw.cpp` box with Valve's
`engine/gl_warp.cpp`, and recorded that it could be verified only at log level
because the frame dump reads zeroes under Cemu. The part that could not be
verified was the part that was wrong.

`gl_warp.cpp` builds its sky quads with `Position3fv` and `TexCoord2fv` and
nothing else, which is correct: Valve's real `sky` shader declares exactly
position and one texture coordinate. The port's `sky` falls back to
`UnlitGeneric` → `TexturedWiiU`, and `TexturedWiiU` declared
`VERTEX_POSITION | VERTEX_COLOR` unconditionally, with a pixel shader
(`tex_vertexcolor.psh`) that multiplies the sampled texel by the interpolated
colour. Nothing wrote that colour. `CGX2Mesh::Lock` does not initialise the
vertices it hands out - it only zeroes a buffer when it first allocates it - so
the sky was modulated by whatever the dynamic vertex buffer happened to hold
from earlier draws in earlier frames. Different bytes per vertex, interpolated
across each face: a multi-coloured test pattern.

The port's own retired sky code wrote `Color4ub( 255, 255, 255, 255 )`
explicitly at every vertex, which is why this appeared exactly when that file
was replaced and not before. A vendored file was not at fault; a port
assumption it was handed to was.

The fix follows Valve's own rule rather than adding the colour back.
`unlitgeneric_dx6.cpp` adds `SHADER_DRAW_COLOR` only when
`MATERIAL_VAR_VERTEXCOLOR` is set, so `TexturedWiiU` now decides the same way,
and selects static combo 1 when it is not. Combo 1 is the same microcode with
the `aColour` attribute fetched through `GX2_SEL_MASK(SEL_1, SEL_1, SEL_1,
SEL_1)` - a constant opaque white, substituted by the fetch shader. No second
program, no change to the vertex layout, and the multiply becomes an identity
instead of a lottery. Every vgui material sets `$vertexcolor` (both
`MatSystemSurface.cpp` and `TextureDictionary.cpp` do), so the UI is untouched
and still takes combo 0.

Confirmed in the log: the sky's first draw now resolves
`program 'wiiu_textured_vs' (static 1, dynamic 0)`, and vgui's resolves
static 0.

### 9.11.2 Depth: a bring-up assumption that outlived its bring-up

`TexturedWiiU` and `VertexColorWiiU` both opened their shadow state with

```
pShaderShadow->EnableDepthTest( false );
pShaderShadow->EnableDepthWrites( false );
pShaderShadow->EnableCulling( false );
```

under a comment saying there was no depth buffer for anything else to write to.
That was true when this shader only ever drew UI. Two things then stopped being
true at once: the world started writing depth, and `TexturedWiiU` became the
stand-in for `UnlitGeneric` - which is real world geometry. `Sky`,
`UnlitTwoTexture` and `Refract` all fall back to it, and about 2% of the map's
texdata name it outright. Every one of those drew through walls from every
angle.

The fix is to say nothing. `CBaseShader::SetInitialShadowState()` has already
run by the time `SHADOW_STATE` does: it resets to depth test on, depth writes
on and backface culling on, and then turns depth off for `$ignorez`, culling
off for `$nocull`, and so on. Those are exactly the materials that want it -
every vgui material sets both, and so do the six sky faces. Overriding it was
the bug; deleting the override is the fix.

Blending got the same treatment. It was unconditional `SRC_ALPHA` /
`ONE_MINUS_SRC_ALPHA`, which made an opaque world material whose texture
happens to carry an alpha channel come out semi-transparent with nothing in the
material to explain it. It is now conditional on `$translucent`,
`$vertexalpha`, or `IsAlphaModulating()` (which is `$alpha`, a parameter rather
than a flag, and would otherwise be missed), and a translucent pass turns its
own depth writes off.

Visible in the log as a change in kind: every `TexturedWiiU` snapshot used to
report `db_depth_control=0x...730` (Z_ENABLE 0, Z_WRITE 0). The frame now
carries a mix of `730` (the sky and the UI, via `$ignorez`), `732` (depth test
on, writes off) and `736` (both on).

### 9.11.3 Entities: two different populations, both missing

"Not all entities are drawn" was two faults that look identical from the sofa.

**Brush entities were not drawn at all.** A mapper builds a door, a lift, a
breakable window or a piece of `func_brush` detail out of brushes like the rest
of the level and then turns it into an entity; vbsp moves those brushes into a
submodel of their own and leaves the entity referencing it as `"*N"`. The faces
stay in the same `LUMP_FACES` array - `bspfile.h` says it plainly, "submodels
just draw faces without walking the bsp tree" - but no leaf's marksurfaces
point at them any more. `RecurseWorld` visited every leaf it could reach and
gathered every surface those leaves named, and was complete by its own measure
while a third of the map's faces sat outside it. Nothing could report that,
because from inside the traversal there is nothing to notice.

`LoadSubmodels` had thrown the list away, under a comment saying brush models
need it and the world does not. It keeps it now (`world::Submodel_t`), and
`DrawBrushEntities` draws each referenced submodel's face run with the entity's
origin and angles as the model matrix - which is what `R_DrawBrushModel` does
with `g_BrushToWorldMatrix`. The batching is the world's own: the surface loop
was lifted out of `DrawWorld` unchanged into `DrawSurfaceList` and both callers
use it, so a brush entity gets the same material batching, the same lightmap
pages and the same skip rules for `NODRAW` and `SKY`.

On `background01`: 32 submodels, **237 brush-entity faces** that had never been
drawn, across 14 `func_brush`, 7 `func_door`, 5 `trigger_multiple`, 3
`func_monitor` and more.

**Studio-model entities were filtered by classname.** `IsDrawableClass` was a
whitelist of prefixes - `prop_dynamic`, `prop_physics`, `npc_`, `item_`,
`weapon_` and a few others. That is the wrong question asked of the wrong
field. With no game DLL, a classname carries no behaviour worth branching on;
what decides whether something can be drawn is whether it names a model. The
whitelist silently dropped every `prop_door_rotating`, `prop_vehicle`,
`combine_mine`, and anything a mod names differently. It is now
`NamesStudioModel()`: a `model` key that is not `"*N"` and ends in `.mdl`. That
also correctly excludes `env_sprite`, whose model is a `.spr` - a real file,
but not one to hand to the MDL loader.

**A measurement that looked like a third bug and was not.** The default
`background01` camera reports `0 entity model(s) drawn of 353`, both before
these changes and after. That number is correct: the map's only three NPCs
stand 280 units off-axis at 56 units' range, which is outside a 75-degree
frustum. Pointing at one (`lookat male_01`) gives `2 entity model(s) drawn`
and `17 skinned batch(es)`. Worth recording because "0 drawn" was read as a
fault twice, and the entity census - which says how many are drawable, not how
many are in view - is what settles it.

After the menu loads `d1_trainstation_01`: **20 entity models and 5 brush
entities (78 surfaces, 46 PVS-culled)**, where both were previously zero.

### 9.11.4 Sound: there was none, and now there is

`IEngineSound` was a stub whose `PrecacheSound` returned true so gameui would
stop warning about a subsystem that did not exist. There was no audio device,
no mixer and no decoder, and the sound VPKs were deliberately not mounted.

`src/audio/snd_wiiu.{h,cpp}` is the port's own, because Source's audio stack
(`engine/audio/private`) is the closed half of the engine and the parts that
are in this tree only make sense underneath it. It is one AX device at 48 kHz,
two voices over a pair of looping ring buffers, a 24-channel software mixer,
and PCM WAV sources resampled per channel.

Three facts shaped it, and all three were measured rather than assumed:

- **Every sampled sound in HL2 is PCM.** Sampling 300 of the 2911 WAVs in the
  shipped VPKs finds format tag 1 for all of them - 8- or 16-bit, mono or
  stereo, at 11025/22050/44100 Hz. No codec is needed. The 54 `.mp3` files are
  the music, and they are refused with one line rather than silently doing
  nothing.
- **Mixing belongs in the AX frame callback, not the game frame.** AX runs
  every 3 ms and the callback mixes exactly one AX frame
  (`AXGetInputSamplesPerFrame`, 144 samples), so the write cursor stays ahead
  of the play cursor on its own clock. A game-thread mixer would need a buffer
  longer than the worst frame hitch - this port renders at ~17 ms and spikes
  far past that during a load - and would still break on the ones it guessed
  wrong about.
- **The sound VPK directories are small.** They were left unmounted as "the
  largest thing on the card", which is true of the archives and irrelevant to
  mounting: the directory files are 113 KiB and 97 KiB, a sixth of
  `hl2_misc`'s. The bulk is read one sound at a time, on demand.

The DSP reads RAM and Espresso's caches are not coherent with it, so every ring
write is followed by `DCFlushRange` over exactly the range written - the same
rule the GX2 vertex path follows, and the same class of failure when skipped.

**The menu was silent for a second reason, after the device came up.** vgui
does not play sounds itself: `Button::SetArmed` and `PlayButtonReleasedSound`
call `ISurface::PlaySound`, which forwards to a function pointer the host
installs with `InstallPlaySoundFunc` and *does nothing at all* when that
pointer is null. In the engine that is `VGui_PlaySound`. Nothing here installed
one, so gameui's own `CGameMenuItem` - which sets
`UI/buttonrollover.wav`, `UI/buttonclick.wav` and
`UI/buttonclickrelease.wav` in its constructor (`BasePanel.cpp:164`) - asked
for those three sounds several times a second into a null check.

And installing it exposed a third thing: `vguimatsurface` registers only
`VGUI_SURFACE_INTERFACE_VERSION` through `EXPOSE_SINGLE_INTERFACE_GLOBALVAR`
and answers for `MatSystemSurface008` from its own `QueryInterface` override
instead. Asking the factory returns NULL and reads as "the surface is
missing" rather than "it is registered under one name". Take it off the surface
(`g_pVGuiSurface->QueryInterface(...)`), which is the route the engine takes.

Verified: `snd: AX up at 48000 Hz, 144 samples/frame, 24 mix channel(s)`, then
`2 sound(s) resident, 4 started, 0 dropped, 0 refused` across a scripted menu
navigation - the rollover on arming an item, the click on activating it.

### 9.11.5 The controller and the menu: what is proved and what is not

Two genuine defects were found in the VPAD path.

**`VPADInit()` was never called.** Cemu is forgiving about this and returns
samples anyway, which is why the log had always said "GamePad on VPAD_CHAN_0
reading ok". Real hardware reports `VPAD_READ_UNINITIALIZED` forever, and
downstream that is indistinguishable from a pad that is connected and not being
touched - the exact confusion the log line in that file exists to prevent.

**`VPAD_READ_NO_SAMPLES` was treated as a full release.** The GamePad produces
a sample every 1/60 s and the port polls once per rendered frame, which is
close to but not locked to that rate. `PollInputState` was releasing every held
joystick button on any read that did not return a fresh sample. A held button
would then stutter press/release/press at the frame rate - in a vgui menu, one
tap on the stick walking several items down the list, and an A press activating
the highlighted item more than once. "No new sample" means the state is
unchanged, not that everything was let go; it now returns having queued
nothing.

**How much that second one actually fires is now measured rather than argued
about.** The frame report carries `input: N poll(s), M with no new sample
(X%), K event(s) queued`. On Cemu the honest answer is **0%** - Cemu always has
a sample ready - so this defect is real but was not what the reporter was
hitting there. It will fire on hardware.

**The vgui half is proved end to end and was not the fault.** The `uitest`
script drives the same queue a real press fills, and each press now logs the
panel holding keyboard focus:

```
input: press code 148 -> vgui focus 'GameMenu'
input: press code 114 -> vgui focus 'GameMenu'
input: press code 114 -> vgui focus 'Play'
```

Focus resolves, the menu navigates, the item arms (and now makes a sound), A
opens the chapter picker, and its Play button takes focus and loads the map.
`SetPanelForInput` - the fix for the class of bug where no panel ever holds key
focus - was already in the tree and is working.

**What is not proved: a real pad press, end to end.** That is the one link a
scripted event cannot cover, and it cannot be driven from a build script. The
two log lines above are what close it on the next run with a controller in
hand, and they split the remaining possibilities cleanly:

- `0 event(s) queued` while buttons are being pressed → nothing is bound on the
  emulated controller, or it is not set to "Wii U GamePad". No code is
  involved.
- events queued but no `press code ... -> vgui focus` line → the queue is not
  reaching `CMatSystemSurface::RunFrame`.
- a focus line naming `(none)` → key focus, not input.
- a focus line naming a panel, and still nothing happens → the panel is
  receiving the press and ignoring it, which is a `vgui::Menu` question.

---

## 9.12 Phase 16 — The controller that was never read, and the joints that tore

Two follow-ups to §9.11, both reported from a real session: the controller
still did nothing, and models were still "stretched in weird ways". §9.11.5
closed by saying the vgui half was proved and a real pad press was not, and
listed the log lines that would separate the remaining possibilities. This is
what they separated.

### 9.12.1 The port read one controller and the player was holding another

`VPAD_CHAN_0` is the GamePad. Not "controller one" — the GamePad, the tablet,
specifically. A Wii U Pro Controller is a different device on a different
stack: KPAD, over WPAD, with its buttons in `KPADStatus::pro.hold` and its own
channel numbering. Reading VPAD will never see it, however many times you read
it.

The port read VPAD and nothing else. `%APPDATA%\Cemu\controllerProfiles\
controller0.xml` said:

```xml
<type>Wii U Pro Controller</type>
```

So every button the player had mapped was being delivered to a device the port
never opened.

**Why the log said the opposite.** `input: GamePad on VPAD_CHAN_0 reading ok`
had been printing on every run, and it was true: Cemu always presents a GamePad
on VPAD channel 0 whether or not anything is routed to it, so `VPADRead`
succeeds and returns a structure with nothing held. The line proved the call
worked and was read as proving input worked. This is the failure the file's own
comment had predicted — "with it set to a Pro Controller or a Classic
Controller this read fails every frame" — and it was wrong in the one way that
mattered: the read does not fail, it succeeds and returns silence.

**Why the scripted test passed anyway.** `uitest` injects through
`IInputSystem::PostUserEvent`, which appends straight to the event queue. It
enters the path *after* the controller read, so it exercises the queue, the
poll count, `CMatSystemSurface::RunFrame`, focus resolution and
`Button::DoClick` — everything §9.11.5 claimed — and nothing whatsoever about
reading a controller. The two halves were independently true: the menu worked,
and the controller was never read. Nothing in the port compared them, and the
one line that looked like it did was measuring the wrong thing.

**The fix is to read the other devices.** `PollInputState` now merges every
source into one logical button set before deciding transitions:

- `ReadGamePad` — VPAD, as before.
- `ReadKPad` — KPAD channels 0..3, dispatching on `extensionType`:
  `WPAD_EXT_PRO_CONTROLLER`, `WPAD_EXT_CLASSIC` (and the MotionPlus variants),
  and otherwise a bare Wii Remote held sideways, with the Nunchuk's stick and
  Z/C when one is attached.

Merging rather than choosing means a player can put the GamePad down and pick
up a Pro Controller mid-session without the port noticing. Sticks merge by
magnitude, not by sum, so two devices at rest cannot cancel one in use and two
pushed the same way cannot double the deflection.

`KPADInit()` and `WPADEnableURCC(TRUE)` are both required and neither was being
called. The second is the one that is easy to miss: without it a Pro Controller
connects, is visible, and reports nothing through KPAD.

**The census now names the thing that was invisible.** The frame report carries

```
HL2U: input: 451 poll(s), 0 with no new sample (0%), 0 with a button held, 3 event(s) queued
```

`with a button held` is the number that would have found this in one run. Zero
while the player is pressing buttons means the bits are not arriving, and no
amount of looking at vgui will explain it.

**Still not verified end to end.** Driving a real press needs synthetic input
injection into the emulator, which is not available from a build script, so
what is proved here is that the port now reads KPAD, initialises it correctly,
and reports what it finds. Whether the player's specific mapping arrives is one
run away, and `with a button held` answers it.

### 9.12.2 Every vertex had one bone, and joints tear when they do

`SetNumBoneWeights( 1 )`, pinned, in the model draw. And in the loader:

> The dominant bone: the one carrying the most weight. Only the dominant one is
> kept, which is what a rigid one-bone shader can use. At a joint, where a
> vertex genuinely belongs to up to three bones, it snaps to one of them - **a
> real quality loss with a real fix (the weighted combo, which exists)**,
> recorded here rather than discovered at an elbow later.

It was discovered at an elbow later. That is the stretching: at every joint the
surface belongs partly to two bones, and giving each vertex wholly to one pulls
the two halves apart as the joint bends. Shoulders, elbows, hips, waists.

The weighted shader had existed the whole time and was exercised by
`DrawWeightedStrip` in main.cpp, which is why it looked done. Nothing in the
model path asked for it.

What changed:

- `ModelVertex_t` carries three bone slots and two weights instead of one bone.
  The third weight is derived in the shader (`w0 + w1 + w2 == 1`), which is why
  the two stored have to be the two largest — the loader sorts by weight
  descending, and renormalises, because a rounded sum slightly under 1 leaves
  the derived third weight slightly positive on a two-bone vertex and drags it
  toward a bone it does not belong to.
- The VTX strip walk assigns a slot to **every** bone a vertex references, not
  only its dominant one. The batch's bone table has to name every bone any of
  its vertices blends or a weighted vertex indexes a slot holding somebody
  else's matrix. The bound is unchanged: studiomdl's `maxBonesPerStrip` counts
  the bones the whole strip references, which is exactly this set.
- `SetNumBoneWeights` takes the largest any vertex in the batch needs, per
  batch. A strip of single-bone vertices still draws through the cheaper rigid
  combo — on `d1_trainstation_01` that is 11 of 17 batches, which are the doors
  and the broom.

**And a clamp that would have made the fix worse than the bug.**
`vertexlitweighted.vsh` clamped the scaled bone index to 45:

```
; MAX_BONE_MATRICES is 16, so 15 * 3 = 45 is the largest legal scaled index.
```

That is not what this backend holds. The constant file runs from register 58 to
217 — 159 registers at three each, so **53** matrices — and
`shaderapiwiiu.cpp` says `MAX_BONE_MATRICES = 53` outright. The 45 silently
folded every bone past the sixteenth onto the sixteenth. Harmless for exactly as
long as nothing drew a real character through the shader, and catastrophic the
moment something did: `female_07` has 72 bones. Raised to 156.

Verified on `d1_trainstation_01`:

```
HL2U: world: skinning ON - 17 skinned batch(es), 6 weighted
HL2U: program 'wiiu_vertexlit_vs' (static 0, dynamic 3) resolved
```

Frame time unchanged at 16.8 ms.

**What is NOT fixed, and is a decision rather than a bug.** The port's own
posed-bounds check still reports two models displaced rather than deformed:

```
anim: models/breen_monitor.mdl   posed 72% outside its bind bounds
anim:   root 'ValveBiped.Bip01_Pelvis' moved 59% / turned 180 deg -> DISPLACED by baked root motion
anim: models/props_lab/blastwindow.mdl  posed 53% outside its bind bounds
anim:   root 'BlastWindow.Frame' moved 0% / turned 68 deg -> DISPLACED by baked root motion
```

This is §9.10.11.4's open question and it is still open. Neutralising bone 0
(`bind0 * inverse(posed0)`) puts both back where they belong and reintroduces
§9.9.6's complaint, because the animation's root bone is also what turns a
character to face their entity yaw. The two cannot both be satisfied without
doing what the engine does — extracting root motion with `Studio_SeqMovement`
and applying it to the entity rather than to the mesh — which needs a movement
model this port does not have.

Worth noting before anyone "fixes" `breen_monitor`: it is a ValveBiped
skeleton (its bone 57 is `ValveBiped.Bip01_L_Wrist`), so it is Breen's body
rigged inside a monitor prop, and a pelvis 59% of the way across the model's
bounds may well be where that content puts it.

### 9.12.3 A false positive worth not chasing

`mdl: furthest vertex from its own bone 88% of the model's size - MISASSIGNED`
fires on `d1_trainstation_01`, and the models it names are `blastwindow` (88%),
`pushbroom` (66%), `door01_left` and `door03_slotted_left` (61%) and
`woodwall030b_window02a_bars` (52%).

Every one is a single-bone prop whose bone sits at a hinge or a base. A door's
far edge really is 61% of the model's diagonal from its hinge; that is what a
door is. The heuristic measures distance from a vertex to its dominant bone's
origin, which is a good detector of a wrong bone table on a character and a
poor one on a prop. The bone names it reports are the giveaway that nothing is
wrong: `bone 0 door` for a door, `bone 0 PushBroom.base` for a broom.

Left as it is, because it earns its keep on characters, but it should be read
as "look at this" rather than as a verdict - and ideally skipped for models
whose skeleton is a single bone.

---

## 9.13 Phase 17 — The map's own atmosphere: fog and ambient sound

Two things a level carries that nothing was reading. Both are small, both are
the map telling the port what it should look and sound like, and in both cases
the machinery underneath already existed and was idle.

### 9.13.1 Fog: implemented everywhere except where it is decided

§9.8.4 recorded fog as open, saying "the port has no fog implementation of any
kind". That was stale in both directions. The GX2 backend has `SceneFogMode`,
`SceneFogColor3ub`, `FogStart`/`FogEnd`, and a `CommitFog` that packs linear
fog into `VERTEX_SHADER_FOG_PARAMS` and the colour into pixel constant 0 on
every draw submit; `lightmapped`, `vertexlit`, `vertexlitskinned`,
`vertexlitweighted`, `vertexlitenvmap` and `worldvertextransition` all read
them. RENDERER.md §2.1 said so. None of it had ever run, because the only code
that touched fog was in main.cpp and read:

```c
if (!world::WorldBrush()) {
    ... the test scene's green fog ...
} else {
    pRC->FogMode(MATERIAL_FOG_NONE);
}
```

A map loaded meant fog off. The `else` is now `world::ApplyWorldFog(pRC)`.

**Where the numbers come from.** `env_fog_controller` carries fogenable,
fogcolor, fogstart, fogend; `sky_camera` carries its own set for the 3D
skybox. Colour is accepted in both spellings Source accepts, 0..255 and 0..1,
discriminated the way Valve does it: any component above 1 means the triple is
in 0..255.

**Which controller.** A level ships several and switches between them as the
player moves - `d1_trainstation_01` has three, one per area - and switching is
game-DLL logic. Source picks the one with spawnflag 1 (Master) and falls back
to the first it finds; none of HL2's early maps sets that flag, so the fallback
is what actually runs. The port takes **the first with `fogenable 1`**, which
is the same rule with the switched-out ones skipped - and that matters, because
two of trainstation's three are disabled and taking the first regardless would
fog the level with a controller the map has turned off. The choice is logged,
so a wrong pick is visible rather than mysterious.

**The 3D skybox gets its own, and this is the point of the feature.** The
miniature's far edge is a model of a horizon, and a horizon ending in a hard
silhouette against the sky reads as a wall; fogging it to the sky colour is
what makes it read as distance. `sky_camera`'s range is in miniature units and
cannot share the world's - background01 asks for **-2300..20000** against the
world's **512..20000**. A negative start means fog from behind the camera
outwards, with no clear near band at all, which is not a number anyone arrives
at by accident.

Implemented as a `g_pActiveFog` pointer that `DrawSky3D` swaps around its own
pass and restores afterwards, because the 3D skybox calls straight back into
`DrawWorld` - a second camera AND a second fog, and the two have to move
together or the miniature is fogged for the playable level's distances.

Verified on background01:

```
HL2U: ent: fog 512..20000 colour (0.87 0.85 0.68)
HL2U: ent: 3d sky fog -2300..20000 colour (0.87 0.85 0.68)
```

(223/255 = 0.874, so the 0..255 path is being taken correctly.) Frame time
unchanged - fog is two vertex constants and a pixel constant that were being
committed every draw anyway.

### 9.13.2 Sound: the soundscript layer, taken vendored

§9.11.4 built a mixer and got the menu making noise. The world stayed silent,
and the reason is that **almost nothing in Half-Life 2 names a wav file**. A
map says `Trainyard.train_idle`; a soundscript says that means
`ambient/machines/train_idle.wav` at `VOL_NORM` and `SNDLVL_60dB`. HL2 ships
**5140** of those across 61 files listed in
`scripts/game_sounds_manifest.txt`.

Writing a resolver for that was the obvious move and the wrong one. Per the
rule in this document, the vendored file was compiled first:

- `soundemittersystem/soundemittersystembase.cpp` — **0 errors.**
- `public/SoundParametersInternal.cpp` (the `VOL_NORM` / `SNDLVL_60dB` /
  `PITCH_LOW` string parsing) — **0 errors.**
- `game/shared/interval.cpp` (`ReadInterval`, for the `"0.5,0.8"` range
  spellings) — **0 errors.**

The only thing that looked like a coupling was `interval.h` living under
`game/shared`, which usually means the game DLL and `cbase.h` - and which is
exactly the shape of the objection that §9.10.6 and §9.10.13 record getting
wrong twice. It is a standalone two-function header. Compiling it settled the
question in a minute; reading the include line would have got it wrong a third
time.

So the port now runs Valve's own `CSoundEmitterSystemBase`: the manifest walk,
the `rndwave` handling, the volume and soundlevel parsing, all of it. Brought
up lazily on the first soundscript lookup, so a map that never asks does not
pay the ~1 MiB of script parsing, and it sidesteps any question about whether
the filesystem's search paths are complete when the mixer starts.

It goes in `HL2U_WHOLE_ARCHIVE_LIBS`, not the plain link line: it registers
`VSoundEmitter002` from a static initialiser and nothing calls into the library
by symbol, so an ordinary link drops the object and the factory lookup returns
NULL. Same trap as `cvar.cpp`.

### 9.13.3 ambient_generic, and two bugs found by one number

An `ambient_generic` is a sound at a place: a train idling, wind over a
platform, the hum of a shield wall. `message` names the sound, `health` is
volume 0..10, and the spawnflags decide the rest - bit 16 START_SILENT (the map
triggers it later, which needs a game DLL), bit 32 NOT_LOOPING, bit 1
SF_AMBIENT_SOUND_EVERYWHERE (no falloff, no pan).

The port starts the ones the map starts itself and holds the rest. Starting the
held ones anyway would play every one-shot in the level simultaneously on the
first frame.

Looping went into the mixer for this: a looping channel wraps `m_flPos` back by
the source length rather than stopping, **keeping the fractional part**, so the
loop does not gain or lose a sample per pass and drift against the source rate.

**The first run said `1 started, 19 held, 1 failed, of 21`, and the 1 was
mine.** `ambience/wind1.wav` exists and decodes; what failed was the design.
Gains were computed once, at `Play` time, from the listener position - and
ambients are started during `FinishMapLoad`, before any frame has positioned
the listener. So a sound bed got a volume measured from wherever the camera
happened to be when the level finished loading, and **held it forever**. A
train you walked up to never got louder. On top of that, a positioned sound
whose gain came out zero was *refused*, which is how a perfectly good file
became a failure.

Both are the same mistake - treating a placed sound's gain as a property of the
moment it started rather than of where the listener is - and both are fixed by
keeping the origin, the attenuation and the base volume on the channel and
re-levelling every positioned channel when the listener moves. That runs once a
frame over at most 24 channels rather than in the 3 ms mix callback, which
holds a lock the game thread also wants; a sound bed does not need its gain
updated at 333 Hz. A positioned sound that is inaudible now is started anyway,
because the listener moves. A one-shot at zero volume still is not - nothing
will ever make it audible.

```
HL2U: snd: soundscripts loaded, 5140 entry(ies)
HL2U: snd: ambients - 2 started, 19 held for a trigger, 0 failed, of 21
HL2U: snd: device UP - 3 sound(s) resident, 2 active, 3 started, 0 dropped, 0 refused
```

Both beds still playing three seconds later, frame time 16.76 ms.

**Still open.** The 19 held ambients need entity I/O to fire, which is the game
DLL. `.mp3` is still refused, so the game's music does not play. And nothing
re-evaluates which `env_fog_controller` is active as the camera moves, for the
same reason.

---

## 9.14 Phase 18 — Lighting models: the ambient cube and the map's own lights

A lightmap lights world surfaces and does nothing for a model. A prop has no
lightmap coordinates and never did; Source shades one from a six-sided ambient
cube sampled at the leaf it stands in, plus up to four local lights. The port
had neither. `DrawStaticProps` set a flat 0.55 grey cube once per frame and
`MATERIAL_LIGHT_DISABLE` on all four light slots, with a comment saying the real
cube "is the obvious next step and is why the loader keeps them".

It was the obvious next step, and it took four separate mistakes to land.

### 9.14.1 The cube: right data, wrong conversion, wrong sample point

The leaf ambient cubes were already loaded - `worldbrushdata_t::m_pAmbientSamples`
has had them since the leaf lump was first read - and background01 is leaf
version 0, which carries a cube inline in every one of its 1140 leaves. Nothing
read them.

**Mistake one: the conversion.** The obvious consistent choice is the one the
lightmap upload uses, `TexLightToLinear`. That is wrong here by a factor of 255.
The two conversions target different spaces: a lightmap goes into an 8-bit
texture where 1.0 means fully lit, so it uses `c * 2^e / 255`; an ambient cube
is a light value in the same units as a `LightDesc_t` colour, so Source uses
`ColorRGBExp32ToVector`, which is the same expression times 255. (Its own source
carries the comment `// FIXME: Why is there a factor of 255 built into this?`,
which is fair.)

The first run reported `model ambient - 52 sampled, luminance 0.00..0.00` -
every prop black, worse than the grey it replaced. The census line was added in
the same change purely to make that visible, and it earned itself on the first
run: one number cannot say whether a cube is *right*, but a spread of exactly
zero says every prop is getting the same light, which is what the flat stand-in
did and what a silently failing lookup does again.

**Mistake two: the sample point.** A prop's origin is at its base, which is on
the floor, and `PointInLeaf` at floor level lands in the solid leaf below about
as often as in the room above. vrad does not light the inside of the world, so
those leaves have no sample. Sampling at the model's bounds centre - which is
also what the engine does - lifts the point into the open leaf. A solid-leaf
result is now rejected explicitly rather than returning whatever is in the
struct.

With both fixed: `luminance 0.037..0.550` across 52 props. The 0.550 is the grey
fallback, so a few props do still land somewhere without a sample; the rest
vary by more than a factor of ten, which is the point.

### 9.14.2 The lights: a struct that is two structs

An ambient cube alone would have been a regression. It is the indirect term -
bounce - and on an outdoor map most of what lights a prop is the sun. So
`LUMP_WORLDLIGHTS` had to come with it, and it was not being read at all.

**Mistake three, and the interesting one: `dworldlight_t` is versioned.**
Version 1 carries `shadow_cast_offset` and is 100 bytes; version 0 predates it
and is 88. Reading one at the other's stride puts every field after `normal`
twelve bytes out of step. background01's lump is 528 bytes over 6 entries - 88
each, version 0, as most HL2 maps are.

The symptom was quiet in exactly the way that matters: the lights loaded, the
count was right, and every model still came out lit by its ambient cube alone,
because the garbage `type` values matched no branch and every light contributed
nothing. The first census read

```
worldlights 6 (2 surface, 0 point, 0 spot, 0 sky, 0 sky-ambient)
```

Six lights, two of which had a type inside the enum. That "2 of 6" is the whole
tell, and it is only visible because the histogram was printed. It now warns
outright when a type falls outside the enum, because that means the stride is
wrong and nothing else will say so.

bsp_swap.cpp already dispatched on this version for the byteswap - §9.10's note
records LUMP_WORLDLIGHTS v0 as one of the two upstream bugs fixed there - so the
loader was the only place that had not learned it. After the same dispatch:

```
worldlights 6 v0 (0 surface, 0 point, 4 spot, 1 sky, 1 sky-ambient)
```

Four spotlights, one `emit_skylight` - the sun - and one `emit_skyambient`.
That is exactly the shape of an outdoor HL2 map.

### 9.14.3 Mistake four: a falloff formula that does not apply

With the lights loading correctly, every model still looked wrong, and the
census said why: `light cull built - 1273 light(s), 1211 with no cutoff`.

Reading the lump on the host explains it. 1210 of trainstation's 1273 lights
store constant/linear/quadratic attenuation of **exactly zero** - they are the
`emit_surface` lights, the patches vrad makes out of every glowing texture.
Only the 63 point and spot lights carry a real `q = 1.0` inverse-square curve.

So the obvious falloff - `1 / (c + l*d + q*d*d)` for everything - divides by
zero for 95% of a level's lights. Clamping the denominator, which is what the
first version did, made every surface light in the map look infinitely bright,
and "the four brightest lights near this model" became "the first four in the
lump".

Valve does not use one formula. `Engine_WorldLightDistanceFalloff`
(engine/l_studio.cpp:447) switches on the type: `emit_surface` is plain
`InvRSquared`, ignoring the stored coefficients entirely; `emit_skylight`
returns 1; only `emit_point` and `emit_spotlight` use the c/l/q expression.
`LightDistanceFalloff` is now a transcription of that function, which is the
rule this document keeps re-learning: the vendored answer was thirty lines away
and correct, and the guess was wrong in a way that no amount of staring at the
output would have explained.

One deliberate divergence, marked in the code: `emit_skyambient` returns 0 here
where Valve returns 1. The sky's diffuse term is already in the lightmaps and
in the leaf ambient cubes that light these models; adding it again as a light
would count it twice. The engine can afford to include it because its ambient
cube comes from a different path.

Selection is by contribution at the model's position, not by distance: a bright
lamp across a room beats a dim one beside it, and that is what decides how a
prop looks.

Surface lights and spotlights are treated as point lights for the *upload*.
Both really do point somewhere and a point behind one gets nothing, which is
honoured in the scoring; but `LightDesc_t`'s spot needs stopdot/exponent
handling in the shader that this backend does not have, so what they get is the
right light in the right place with slightly too much spill. That is a better
failure than an unlit prop.

### 9.14.4 The cost, which was real

Scoring 1273 lights against every model, in the draw, cost **11.12 ms a
frame** - on a 17 ms budget. It hid behind vsync: the frame total stayed at
17 ms and only the `props` line moved.

Two fixes, both obvious once measured:

- **Choose once per instance, at gather time**, not at draw time. A model is
  drawn twice, once for its opaque meshes and once for its translucent ones,
  and the answer cannot change between them. The four `LightDesc_t` now ride on
  `VisibleModel_t` beside the ambient cube.
- **A reject radius per light, computed once per map** from the same falloff
  the scoring uses. The inner loop becomes a squared-distance compare and only
  the survivors pay for a square root. This is only possible *because* the
  falloff is now right: with the broken formula, 1211 lights had no computable
  cutoff and the cull rejected nothing.

```
before:  light cull built - 1273 light(s), 1211 with no cutoff   props 11.12 ms
after:   light cull built - 1273 light(s),    2 with no cutoff   props  2.57 ms
```

The two remaining are the skylight and one spot that states no falloff at all,
both of which genuinely reach everywhere.

Style 0 only, for the same reason the lightmaps take style 0 only: the others
are animated and need a lightstyle table ticking every frame.

Both the cube and the lights are resolved **per instance** - since §9.14.6, once,
the first time the instance is gathered, and cached - because which light
reaches a model is a property of where it stands. Two crates in the same room but different corners
are lit differently, and that is what stops a prop reading as a sticker on the
scene.

```
background01:        6 world lights, 52 props, luminance 0.037..0.550
d1_trainstation_01:  1273 world lights, 29 props, luminance 0.147..0.171
```

### 9.14.5 Still open

- **A few props still fall back to grey** (the 0.550 in the range above). Source
  searches neighbouring leaves when a leaf has no sample
  (`Mod_LeafAmbientColorAtPos`); this takes the leaf it lands in or nothing.
- **Spotlight cones** are spill, per above.
- ~~**2.57 ms is still 2 ms above the unlit baseline.**~~ Superseded by §9.14.6:
  selection now runs once per instance per map and is replayed from a cache,
  so the steady-state cost is a lookup, not a scan.
- **Leaf version 1 maps** store several samples per leaf with positions, and the
  loader still collapses them to one per leaf. The nearest-sample walk in
  `SampleAmbientCube` is written for the multi-sample case already, so this is a
  loader change only. The v1 read also had a stride bug of its own -
  `dleafambientlighting_t` is 28 bytes, not the cube's 24 - which is fixed here;
  it had never fired because nothing sampled these and the guard only accepted a
  one-sample-per-leaf map.

### 9.14.6 Mistake five: no visibility test - indoor models lit by the sun

Reported on d1_trainstation_01: props and NPCs inside the station looked sunlit.
The selection in §9.14.3 ranks by falloff and facing and nothing else, and the
skylight has a falloff of 1 everywhere, so the sun was in the top four of every
model on the map - under a roof or not. The backend makes this worse than it
sounds: `CommitLights` (shaderapiwiiu.cpp) honours **only directional lights**
and writes the rest as black, so the one light that actually reached a model's
pixels was precisely the wrong one.

**Valve's rule** is in `AddStaticLighting` -> `AddWorldLightToLightingState`
(engine/lightcache.cpp:1822, :1350), now transcribed in `SelectModelLights`:

| light | Valve | port now |
|---|---|---|
| any, `style != 0` | cached separately (lightstyles) | skipped, as before |
| `emit_surface` with `DWL_FLAGS_INAMBIENTCUBE` | skipped when the leaf cube was used (lightcache.cpp:1855) - vrad already baked it into that cube | same; "leaf cube used" = not the grey fallback |
| `emit_skylight` | only one counts; `FastRejectLightSource`: rejected unless the point's **leaf** has `LEAF_FLAGS_SKY`/`SKY2D`; then a ray from the point **against** the light's direction, `COORD_EXTENT * 1.74` long, must hit a sky surface first | same, ray through `R_LightVec` (below) |
| `emit_skyambient` | always ignored | same (§9.14.3) |
| point / spot / surface | rejected unless `cluster >= 0` and in the point's cluster PVS; then a point -> light ray, blocked if `(1 - frac) * dist > 8` | same, ray through `R_LightVec` |

Two facts measured on the BSP that the rule depends on. The skylight's cluster
is **-1** on d1_trainstation_01, so the obvious "PVS-test every light" drops the
sun everywhere - Valve PVS-tests every light *except* the sky, which goes
through the leaf flags instead. And **1072 of the 1208** `emit_surface` lights
carry `DWL_FLAGS_INAMBIENTCUBE`: most of what §9.14.3 was ranking was already in
the cube, counted twice.

**The trace.** Valve traces against the collision BSP (`CM_BoxTrace`,
`MASK_OPAQUE`, world only). Measured, not read: link probes against hl2u's own
link line, with the symbols forced live by `-Wl,--undefined`:

- `engine/cmodel.cpp` + `cmodel_bsp.cpp` + `cmodel_disp.cpp` (`CM_LoadMap`,
  `CM_BoxTrace`): 15 `CMapLoadHelper` methods plus `Sys_Error`, `Hunk_Alloc`
  and `g_iServerGameDLLVersion` undefined. Supplying those from their vendored
  homes (`modelloader.o`, `nilusr_engine_bootstrap`, `libnilusr_engine.a`)
  gives exactly ENGINE_BRINGUP §3.3's 23 duplicate definitions plus 48 new
  undefined symbols (DMX, zip, UDP sockets, curve-editor panels). That is
  ENGINE_BRINGUP §9.4 tasks 9-10, not a lighting fix; the only other way is a
  port-written byteswapping `CMapLoadHelper` and a second resident copy of the
  brush data. Rejected.
- `engine/gl_rlight.cpp` (`R_LightVec`, Valve's ray against the *render* BSP,
  which Valve's own ambient sampler uses to ask "did this ray reach the sky",
  `ComputeAmbientFromSurface`): **0 duplicate definitions** and a handful of
  undefined symbols. Taken: it is compiled unmodified as `hl2u_rlight`
  (engine_port/CMakeLists.txt, on the `hl2u_glwarp` precedent) and
  `nilusr_engine` excludes it by name.

Compiled with `hl2u_rlight`'s flags, `gl_rlight.o` needs exactly **five**
symbols nothing linked provides, defined at the top of bsp_render.cpp, each
marked `// HL2U:` with where its real definition lives:

| symbol | real definition | stand-in |
|---|---|---|
| `r_surfacevisframe` | engine/gl_rsurf.cpp:138 | plain counter; R_LightVec's only use is per-trace displacement de-dup |
| `d_lightstylevalue[256]` | engine/matsys_interface.cpp:65 | all 264 (`R_ResetLightStyles`, gl_rmisc.cpp:131 = style 'm', `LightStyleValue` 1.0), written at map change; read only on R_LightVec's colour path |
| `CDebugOverlay::AddLineOverlay` | engine/debugoverlay.cpp:739 | no-op; only reached with `r_visualizelighttraces` |
| `SurfHasBumpedLightmaps` | engine/gl_matsysiface.cpp:554 | verbatim copy |
| `DispInfo_IndexArray` | engine/disp_interface.cpp:1287 | `Error()`s if reached. Only path is `MLeaf_Disaplcement` from `AddDisplacementsInLeafToTestList`, looping `dispCount` times, and the port's `LoadLeafs` writes `dispCount = 0` for every leaf of every map - unreachable, including on maps with displacements |

`r_avglight` (engine/lightcache.cpp:262) is *not* among them: gl_rlight.cpp reads
it only under `#ifdef USE_CONVARS`, which these flags do not define, so the
object compiles to the average-colour branch (what its default of 1 selects)
and does not reference it - `powerpc-eabi-nm -u` on the object. **These five
belong in ENGINE_BRINGUP §3.3's port-vs-engine table** as future duplicate
definitions for when the full engine links (they are listed here until that
document is free to edit); like sky_draw.cpp's `g_CurrentView*`, they go
when the engine's own lightcache.cpp replaces this module's model lighting.

`R_LightVec` walks `host_state.worldmodel`, which the port leaves NULL, so
`LightVecTrace` points `R_LightVecUseModel` at a port `model_t` for the length
of one call and clears it straight after - nothing can dangle across a map
unload.

**Where R_LightVec answers differently from a brush trace**, found by a host
witness (a script that reads the BSP and applies Valve's rule with a real
brush trace, `MASK_OPAQUE`, for the device's own sample points):

- It does not stop at solid. Valve's ray stops at the first solid and asks if
  that surface is sky; R_LightVec walks the whole 28,000-unit segment, and
  `FindIntersectionSurfaceAtNode` does not cull by facing. The sun ray is cut
  two units past the first solid leaf it enters (`FirstSolidLeafFrac`, the
  point case of `CM_RecursiveHullCheckImpl`'s descent over render-leaf
  contents). It changed no answer on this map; it is there because it is what
  Valve's trace does.
- **Lit non-opaque brushes block it.** `MASK_OPAQUE` passes `CONTENTS_WINDOW`
  and `CONTENTS_GRATE`; R_LightVec reports any face with a lightmap. The
  trainstation's alpha-tested truss lattices are grates, so 3 of the 19 models
  around train002 lose the sun the brush trace gives them.
- **Displacement base faces block it** when a sample point is below them: the
  base face of a terrain displacement sits on a node and is tested like any
  other. Traintrack006c's bounds centre is under the grass displacement, 5 units
  below its base face. (A brush trace would meet the displacement's own
  collision there, so Valve may shadow it too; not verified against PC.)
- It does not see displacement *surfaces* at all (no `IDispInfo`, above), nor
  props - Valve's static-prop path does not either (`fFlags` 0, world filter).

Result: 53/53 sun decisions agree with the witness in the female_07 view (every
one "occluded" - the station interior), 15/19 in the train002 view.

**Cost.** Selection used to run per instance per frame. It now runs once per
instance per map: `ResolveModelLighting` caches the cube, the four lights and
the census per sample point (models do not move in the port), cleared when the
map changes. Traces are made only for lights that would enter the current top
four, which cannot change the answer. Cemu instance B, same build pair, same
views:

```
view            props before   props after   one-time resolve (first frame)
female_07       6.03 ms        1.16 ms       14.97 ms, 53 instances, 263 traces
lockers         0.62 ms        0.15 ms        5.11 ms, 12 instances
train002        0.96 ms        0.21 ms        5.50 ms, 19 instances
```

(6.03 rather than §9.14.4's 2.57: the map has gained skinned NPCs since.) The
one-time cost lands in the frame that first sees an instance - the boot frame,
already ~40 ms for loading.

**Census.** A new line beside `model ambient`, which is unchanged:

```
HL2U: world: model lights - 1287 PVS-culled, 236 occluded, 6856 in leaf cube; sun on 0,
  sun cut by leaf 0 / by trace 53; 0 trace(s), 0 resolved, 53 cached; resolve 0.00 ms
  this frame, 14.97 ms worst
```

plus one `HL2U: world: modellight <model> at (x y z) - sun LIT|occluded|
no-sky-leaf, N PVS-culled, N occluded, N in cube; kept N: sun pt ...` line per
instance the first time it is resolved (capped at 256 per map) - the input the
host witness reads. `slot(s) filled` in `model ambient` fell from 212 to 27 in
the female_07 view: the ones that remain are the lights that really reach.

**What it looks like.** Screenshots (B, before/after, 20 s after boot): the
world is unchanged - in the female_07 view the floor and wall regions have the
same mean values to the unit, and the changed-pixel mask is exactly the models. Indoors the citizen and the cage fences lose the
yellow sun; the push cart beside the lockers loses its sunlit orange top;
around train002 the tank car keeps the sun, as it should.

**The cube, checked rather than assumed.** With the sun gone, indoor models are
lit by the leaf cube alone - and, because `CommitLights` drops point lights, by
nothing else. The host decode of leaf 491 (female_07) gives a mean luminance of
0.166 against the device's 0.147..0.172 across the view, so the right leaf and
the right conversion are being read. Whether that is the right *brightness*
relative to the lightmapped world is not settled: the cube's up face is 0.458
there while the floor luxel below, through `TexLightToLinear`, is 0.230, and the
two pass through different shaders and different overbright conventions. The
citizen reads darker than the floor beside her.

**Still open from this** (the first three are settled in §9.14.7):

- ~~**Point and spot lights do not render**~~ - they do now (§9.14.7 A).
- ~~**Sample points under terrain**~~ - models are lit from Valve's lighting
  origin, and static props take Valve's 162-sample ambient (§9.14.7 C); the
  black ground under the tracks was a displacement-lightmap bug.
- ~~Valve folds the lights that do not make the four into the ambient cube;
  the port drops them~~ - folded now (§9.14.7 B).
- **Grates and windows** block the sun here and not in Valve (above).

### 9.14.7 The rest of the lighting model: what Valve actually draws

§9.14.6 was right about *which* lights may reach a model and wrong about the
result: indoors the citizen and the cage fences went from sunlit to nearly
black, and outdoors the track props went black while standing in sun. Four
separate things, each settled against Valve's source rather than by eye.

**A. Point and spot lights never rendered.** `CommitLights` (shaderapiwiiu.cpp)
honoured only directional lights, in two slots, so every light §9.14.6 chose
correctly indoors was uploaded as black. It is now a transcription of
`CShaderAPIDx8::CommitVertexShaderLighting` with `SetLight`'s
`LightDesc_t` -> `D3DLIGHT` step folded in: four lights, five registers each at
C27..C46 (colour + directional code, direction + spot code, position, spot
parameters, attenuation) - including Valve's "if theta gets too close to phi we
get no light at all" clamp, without which a 180-degree surface light comes out
dark. The four vertexlit Latte shaders evaluate Valve's own HLSL
(`common_vs_fxc.h` `VertexAttenInternal` * `CosineTermInternal` * colour) for
each slot. That HLSL is already branchless - it lerps on the two w codes - so
it transcribes into straight-line ALU groups, one ALU clause per light to stay
under the clause limit, with `pow` as `EXP_IEEE(LOG_CLAMPED(x) * e)`. A disabled
slot is a black *directional* light with a far position and constant
attenuation 1: Valve skips disabled lights with a loop count, this shader
evaluates all four, and black times NaN is NaN.

The lights themselves now come out of `WorldLightToMaterialLight`
(l_studio.cpp:176), transcribed: a surface light is a 180-degree spot with
quadratic 1, a light with no attenuation gets constant 1. The port had been
uploading surface lights as points with three zero coefficients.

And the light data had a loader gap under it. Valve's `Mod_LoadWorldlights`
ends with a fixup (modelloader.cpp:1209) the port never had: a point or spot
stating no attenuation gets quadratic 1, a spot exponent of 0 becomes 1, and
**every radius below 1 is replaced by `ComputeLightRadius`**. Every one of
d1_trainstation_01's 1273 lights is stored with radius 0, and Valve's selection
tests a light's reach against that radius - so without the fixup almost nothing
reaches anything. It is now in `LoadWorldLights` (bsp_load.cpp), verbatim.

**B. Lights that do not make the four go into the cube.** The selection is now
a transcription of `AddWorldLightToLightingState` (lightcache.cpp:1350) with
`LightIntensityAndDirectionInBox` (r_oldlightselection 0), the slot
replacement by `FindDarkestWorldLight`, the `illum` grey-scale ranking and
`AddWorldLightToLightCube` for whatever is ejected or too dim. The female_07
view folds 4605 lights into cubes that §9.14.6 simply dropped.

**C. Static props are lit the way Valve lights static props.** Two differences,
both Valve's and both measured before building:

- *Where from.* Not the bounds centre: the lump's lighting origin when
  `STATIC_PROP_USE_LIGHTING_ORIGIN` is set (7 props on this map), otherwise the
  model's `$illumposition` moved into place (`R_ComputeLightingOrigin`,
  l_studio.cpp:336) - entities too.
- *The ambient term.* At `r_radiosity` 4 (Valve's default) a static prop does
  not use the leaf ambient cube at all: `ComputeAmbientFromSphericalSamples`
  (lightcache.cpp:628) casts 162 `R_LightVec` rays (`g_anorms`) and takes each
  hit surface's average lightmap colour times its reflectivity, or the sky
  ambient light where it reaches sky. That is what makes a prop look like the
  surfaces around it. Transcribed, through the same vendored `R_LightVec`.
  Since this cube does not contain vrad's surface lights, a static prop does not
  skip `DWL_FLAGS_INAMBIENTCUBE` lights; an entity, on the leaf cube, still does.
- Baked prop lighting was checked first and does not exist here:
  d1_trainstation_01 is BSP version 19, its pak lump holds 384 .vmt and 77 .vtf
  and no `.vhv`, and there are no prop-lighting lumps. Runtime lighting is what
  Valve draws on this map.

The black ground under the tracks was not lighting at all: the two terrain
displacements were drawn with no lightmap, because the upload's size guard
(`UploadLightmaps`) was still the brush cap of 35 luxels from before
displacements existed ("2 surface(s) skipped, lightmap larger than 35x35").
It is now `MAX_LIGHTMAP_DIM_INCLUDING_BORDER` (128).

**D. Ambient vs lightmap brightness, settled from the shaders.** Neither half
was Valve's. In Valve's LDR path everything is linear in the shader and
encoded once by the sRGB framebuffer write:

- World: the lightmap page holds `0.5 * L^(1/2.2)` (`LinearToLightmap`,
  overbright 2); LightmappedGeneric reads it **through sRGB** (dx9 helper:
  `EnableSRGBRead( SHADER_SAMPLER1, true )` when HDR is off) and multiplies by
  `LIGHT_MAP_SCALE = GammaToLinearFullRange(2.0)`, which gives back exactly `L`.
  Displayed: `albedo_gamma * L^(1/2.2)`.
- Models: `albedo_linear * (cube + lights)`, encoded:
  `albedo_gamma * (cube + lights)^(1/2.2)`.

This port has no sRGB anywhere (`SupportsSRGB()` is false; textures and
framebuffer are plain RGBA8), so it was computing `albedo_gamma * texel` for the
world - **half** of Valve's brightness - and `albedo_gamma * L` for models,
linear light applied to gamma albedo, which crushes everything below 1. Now
`lightmapped.psh`, `lightmapped_detail.psh` and `worldvertextransition.psh`
double the lightmap term (exactly Valve's result in gamma space), and the
vertexlit shaders raise the summed lighting to `1/2.2` per vertex. Check: the
female_07 floor luxel is `TexLightToLinear` 0.230 (§9.14.6); `0.230^(1/2.2)` =
0.513, and the floor went from a mean of 33 to 65 - the doubling, as computed.

**Cost.** A static prop's full resolve is ~460 `R_LightVec` traces (162 ambient
samples plus every visible light), about 20 ms on Espresso; the first frame of
the female_07 view met 31 of them and took 664 ms. So full static resolves are
rationed to 6 ms of each frame (always allowing one); a prop not yet resolved
draws that frame on provisional lighting (the entity path) and settles a few
frames later. Cemu C, same three views:

```
                        before (b4ed825)   9c5ae0e (9.14.6)   this
props, frame 120         6.59 ms            1.34 ms            1.75-2.10 ms
worst frame resolving       -                 16.9 ms          27.6 ms (664 ms unrationed)
resolve total, 120 frames   -                    -             678 ms (female_07)
frame TOTAL, frames 1-120  17.69 ms           17.56 ms          21.93 ms
```

The higher TOTAL is the resolve time spread over the first 120 frames
(678 / 119 = 5.7 ms); the port only reports twice, at frame 1 and frame 120, so
there is no later steady-state number. `props` rose ~0.7 ms: 20 light
constants per draw instead of 4.

**What it looks like** (`compare3_*.png`: before | 9.14.6 | this, Cemu C).
Region means, before / 9.14.6 / this:

```
female_07  floor           33 / 33 / 65        citizen face   158 / 18 / 54
           fence post     156 / 11 / 42
lockers    locker side      3 /  3 / 96-171    cart top        75 /  8 / 49-61
train002   ground between tracks   0 / 0 / 96 (drawn at last)
           tie row         55 /  5 / 58        tank car        71 / 71 / 62 (sunlit)
```

Census: the `model lights` line gains `folded into cube` and `static prop(s) on
162 samples`; a second line, `model light cache`, carries traces, resolves,
deferred and resolve time (one line was long enough for OSReport to cut it
off). The per-instance `modellight` line says which ambient path a model took
and its cube luminance.

**Not verified / still open:**

- **Read-port constraints.** The new ALU groups keep to the patterns the
  existing shaders use (per source position, one register or distinct
  channels), but Cemu recompiles Latte and would not show a violation. Real
  hardware has not run these shaders.
- **$halflambert** (HL2's characters set it) is not applied: Valve's vertex
  shader takes it per material, the Wii U combos do not have it.
- **Lightstyle (switchable) lights** are still skipped (style != 0).
- **Grates and windows** still block the sun's trace here (§9.14.6).
- No PC reference images; the comparison is against Valve's code, not its
  pixels.
- The world doubling changes every lit surface in the game. It is Valve's
  arithmetic, but nothing else has been re-checked against it yet (decals,
  overlays, water use other shaders).

---

## 9.15 Phase 19 — The idle actually plays

§9.10.11.3 replaced the hand-rolled frame-0 decoder with Valve's
`InitPose`/`AccumulatePose` and recorded the win: 72/72 bones on a citizen
instead of 50, the procedural bones the name-matcher had silently left at bind.
What it did not change was the call:

```c
setup.AccumulatePose( g_Pos, g_Q, nSeq, 0.0f, 1.0f, 0.0f, NULL );
```

That `0.0f` is the cycle. `ApplyIdlePose` ran once, at map load, and decoded
exactly one frame of the idle - so every citizen in every level stood in the
first frame of `idle_subtle` forever. The port had the decoder, the skeleton,
the sequence table, the weighted skinning from §9.12.2 and 597 merged sequences
per character, and was using one frame of it.

### 9.15.1 What is per-frame and what is not

Almost nothing in `ApplyIdlePose` is per-frame work. Finding the resident
header, constructing the `CStudioHdr` - which pulls the `$includemodel` chain
through `virtualmodel_t` and merges the sequence and bone tables by name - and
choosing which sequence is the idle are all answers that do not change while
the map is loaded. What changes is the cycle; what has to be redone is the
decode and the matrix build.

So `ApplyIdlePose` now keeps a `PosedModel_t` per animated model with the
`CStudioHdr` heap-allocated and alive, and `AdvancePoses` does only
`InitPose` + `AccumulatePose(cycle)` + `Studio_BuildMatrices` + the copy into
`m_PosedToModel`. Constructing the `CStudioHdr` per frame would have put the
virtual-model merge in the frame loop, which is the expensive half.

Each model runs at its own sequence's rate - `Studio_Duration` - so a fidgety
idle and a slow breathing one do not share a guessed period. The delta is wall
clock, clamped to 0.1 s so a map load or a texture-upload storm cannot
fast-forward the animation by a second, and the first call after a load
establishes the clock instead of stepping by however long loading took.

```
HL2U: anim: playing - 17 model(s) animating, 0.50 ms
HL2U: frame   TOTAL 17.30
```

Half a millisecond for seventeen skeletons - 56 to 72 bones each, fully decoded
and rebuilt every frame. Frame time unchanged. *(Re-measured 2026-09-28 on the
same map: 1.03-1.09 ms over five runs, the build before and after 9.15.2's
change alike. What moved it since this was written is not known.)*

`noanim` in `hl2u_map.txt` freezes it at cycle 0, which is exactly what every
previous build produced, so the A/B is a frame diff against the old behaviour.

### 9.15.2 One cycle per model, a phase per instance

*(Rewritten 2026-09-28. This section used to record that every instance of a
model animates in lockstep.)*

The cycle still advances once per model, in `AdvancePoses`, and the shared
`CStudioModel::m_PosedToModel` is still the pose at that cycle. On top of it
each drawn instance gets a stable phase, 0..1 - an FNV-1a hash of the model
name, origin and angles (`HashInstancePhase`, `bsp_render.cpp`) - and
`DrawModelMeshes` asks `BuildInstancePose` (`mdl_anim.cpp`) for the pose at
*cycle + phase* before its first skinned batch. That is the same
`InitPose` / `AccumulatePose` / bind-seeded `Studio_BuildMatrices` decode,
written into a scratch array, and the batch's bone slots read from it instead
of from the shared matrices. It stands in for the per-entity `m_flCycle` a
game DLL would own; it is not that.

Three rules, each one a bug in the first version of this (never committed):

- **Once per instance, not per skinned batch.** A citizen is eight or nine
  skinned batches (one per mesh), so rebuilding at every batch did 17
  decodes for the 2 citizens in the default `d1_trainstation_01` view and put
  the `props` timing up from 2.33 ms to 3.49 ms - more than the whole shared
  decode. Once per instance: 2 decodes, 0.12 ms, `props` 2.43-2.44 ms; in the
  `lookat female_07,1.9,0.5` view (44 skinned batches, 5 instances) 5 decodes,
  0.32 ms. The report line
  `HL2U: anim:   instance phase: N instance pose(s) built last frame, X ms`
  carries it.
- **Never written back into the shared model.** `AdvancePoses` measures each
  frame's bone step against `m_PosedToModel`; a phased pose left there reads
  as a jump. Writing it back moved `last decode` from 53 bones / 0.074 units
  to 138 bones / 1.85 units and `fastest bone` from 0.157 to 1.880
  units/frame on an unchanged scene. With the scratch array the numbers are
  back to 53 / 0.075 and 0.131-0.156.
- **Only for models that animate.** `nopose` and `noanim` get the shared pose
  (so `noanim` is still exactly cycle 0 - a `d1_trainstation_01` frame is
  pixel-identical to the pre-change build, apart from the few window-corner
  pixels that differ between any two Cemu launches; the first version moved
  5,203 pixels on the two citizens), and so does a model whose idle has no
  duration: its load-time pose is the answer. The first version reset those
  to the bind pose instead. `d2_coast_04`'s buggy is one - a one-frame idle
  that poses it 903% outside its bind bounds (see 9.12.2) - and a run with
  the first version drew it as a black silhouette in front of the camera,
  which neither the build before nor this one draws.

Measured that it is visible, not just running: with the `noanim` guard lifted
for one test build, the default view differs from cycle 0 in 5,203 pixels, all
on the two citizens (the same count the first version produced), and the
per-instance log gave the two `female_06` instances phases 0.0044 and 0.3789
and pose checksums 19418.8 and 19326.8 (one run, one camera). A capture with
both of one model's instances on screen was not obtained: the second
`female_06` is behind a wall from the `lookat` view.
With the guard back in, two captures 3 s apart differ in 5,109 pixels on the
citizens, as they did before the change (5,746).

### 9.15.3 Culling a moving model against a still model's box

Animation made an existing bug matter. `GatherModel` culled against
`m_vMins`/`m_vMaxs`, which come from the VVD - the bounds of the geometry **as
authored**, in the bind pose. The port's own posed-bounds check has been
reporting for some time that an idle takes a citizen 24% outside that box, and
some props much further.

A model whose true extent is outside the box it is culled against pops out at
the edge of the screen while part of it is still visible. Static, that is a
latent bug nobody trips over; animated, it is a citizen's arm vanishing as you
turn.

studiomdl records per-sequence bounds (`mstudioseqdesc_t::bbmin`/`bbmax`) for
exactly this. `CStudioModel` now carries `m_vCullMins`/`m_vCullMaxs` separately
from the bind bounds: they start equal, and `ApplyIdlePose` merges the chosen
sequence's box into them. Merged rather than replaced - a sequence box
describes where the animated bones go, and a model can carry geometry that no
bone moves.

Kept separate from `m_vMins`/`m_vMaxs` deliberately. Those are what the
load-time checks measure against - "furthest vertex from its own bone as a
fraction of the model's size", "posed bounds vs bind bounds" - and widening
them would have quietly moved the goalposts on every one of those numbers.

### 9.15.4 Still open

- **One cycle per model**, per above.
- **No blending.** `AccumulatePose` takes a weight and this passes 1.0 always;
  there is nothing to blend between without a game DLL choosing sequences.
- **Sequences are chosen once, by name**, from a preference list. A character
  with no recognisable idle is still left at bind and reported.
- The posed-bounds and `mdl:` censuses still measure cycle 0 only, because they
  run at load. They are load-time integrity checks rather than per-frame ones,
  so that is the right scope - but it does mean a sequence that misbehaves only
  at cycle 0.6 would not be caught by them.

---

## 9.16 Phase 20 — Looking at the screen

Every section of this document up to here was verified from the log. §9.10.12
records the reason: "cannot verify visually, frame dump reads zeroes under
Cemu". That was true of `wiiu::requestFrameDump()`, which reads host GPU memory
the emulator does not write back - and it quietly became the reason nothing was
ever looked at.

There is a much cruder route that works: screenshot the Cemu window off the
desktop and look at the PNG. It costs nothing, needs no support in the port,
and it found a regression in the first frame it captured.

### 9.16.1 The sky was full of the word TRIGGER

The first capture of `background01` showed the plaza, the menu, the lighting
and the props all correct - and the sky replaced by a pale surface tiled with
mirrored text. Magnified, the text read **TRIGGER**: `tools/toolstrigger`, the
material Hammer puts on a trigger volume.

§9.11.3 taught the port to draw brush entities, and it drew all of them. Six
trigger volumes on this map, each a box tens of metres across, sitting between
the camera and the sky.

The log for that frame read:

```
HL2U: world: 10 brush entit(ies) drawn, 42 surface(s) (1 PVS-culled)
```

which is exactly what success looks like. There is no number in that line, or
any other, that distinguishes a door from a trigger volume. §9.11.3's own text
recorded the worry - "triggers use the tools texture, which is nodraw in-game"
- and dismissed it on the assumption that `SURFDRAW_NODRAW` would handle it.

### 9.16.2 Two separate reasons it was not handled

**`SURFDRAW_NODRAW` was checked in three places and set in none.** The face
loader translates `SURF_NOLIGHT`, `SURF_NOSHADOWS`, `SURF_WARP` and `SURF_SKY`
into their `SURFDRAW_*` equivalents, and never did `SURF_NODRAW`. It had no
visible consequence for the world pass, because nodraw faces sit inside solid
brushes and the leaf walk does not reach them - which is precisely why it
survived. `DrawBrushEntities` draws a submodel's whole face run with no tree
between it and the geometry, so it was the first caller that could see the
omission. Fixed, along with `SURF_SKIP` and `SURF_HINT`, which mean the same
thing to a renderer.

**And it made no difference, because triggers do not carry that flag.** Reading
the texinfo lump directly:

```
TOOLS/TOOLSNODRAW      flags=0x0480 -> NODRAW, NOLIGHT
TOOLS/TOOLSSKIP        flags=0x0680 -> NODRAW, SKIP, NOLIGHT
TOOLS/TOOLSSKYBOX      flags=0x0404 -> SKY, NOLIGHT
TOOLS/TOOLSTRIGGER     flags=0x0400 -> NOLIGHT
TOOLS/TOOLSAREAPORTAL  flags=0x0400 -> NOLIGHT
```

A trigger's faces carry **no renderer-visible "do not draw" flag at all**. The
engine never draws them for a reason that is invisible from inside the BSP:
`trigger_*` is a server-side entity and the client is never given a renderable
for one. With no game DLL the classname is the only information there is, so
`IsNonRenderableVolume` is a list of prefixes - `trigger_`, `func_areaportal`,
`func_occluder`, `func_ladder`, `env_`, and so on.

That is a classname list, which §9.11.3 deleted one of. The difference is the
direction. The one that was deleted decided what MAY be drawn, so anything not
on it was silently lost; this one decides what must NOT be, so anything not on
it still draws. A list that fails open is a different object from a list that
fails closed.

```
before: 10 brush entit(ies) drawn, 42 surface(s)
after:   6 brush entit(ies) drawn, 12 surface(s); 14 volume-only skipped
```

And the sky is the sky: the overcast cloud of `sky_day01_01`, with the 3D
skybox's distant tower behind the catwalk. Confirmed against the VTF, decoded
from the VPK to a PNG and compared by eye.

### 9.16.3 Two ways the screenshot lied, and how to tell

**Stale captures.** `Graphics.CopyFromScreen` on a Vulkan-rendered window
sometimes returns the previous composite. One diff of two captures three
seconds apart came back `changed=0 max=0` - not one pixel, not even the FPS
counter, which changes every frame by construction. That is the tell: **diff
the FPS overlay as a liveness control**. If the frame counter is identical, the
capture is stale and the rest of the image says nothing. Capturing right after
`ShowWindow`/`SetForegroundWindow` is when it happens; let the window settle
first and do not touch it between captures.

**"It changed" is not "you can see it".** The animation from §9.15 reported
`3 model(s) animating, 0.10 ms` and a cycle advancing at 0.108/s, and two
captures of a citizen were pixel-identical. Adding a pose checksum turned that
into `pose changed on 346 decode(s), repeated on 11` - so the decode was
producing a different answer every frame. Both statements were true and neither
answered the question, because a pose that changes by a micrometre and a statue
render identically.

What settled it was making the thing bigger: temporarily multiplying the cycle
rate by twenty. At 20x, two captures 0.7 s apart differ by **114,873 pixels,
30,234 of them on the citizen**. The decode, the bone matrices, the constant
upload, the skinned shader and the weighted blend all work end to end. At the
time this was written, 1x `idle_subtle` over a 9.3-second cycle looked like it
moved the mesh less than a pixel in three seconds at that zoom, and ×20 was
taken to be the only way to see it move at all.

*(Corrected 2026-09-28: it is not sub-pixel. e07ba00 measured normal-rate
`idle_subtle` directly on `d1_trainstation_01` - no amplification - and got
5,100-5,700 pixels changing over 3 s on the citizens, both before and after
that commit's own change. The ×20 experiment above is kept as history of how
the question was first settled; only its "less than a pixel at 1x" reading was
wrong, not the 20x measurement itself.)*

The general lesson, which this document has now learned in three different
shapes: **a counter that says a thing happened is not evidence that the thing
had its intended effect.** §9.12.1 had it as "the pad is read" vs "vgui acts on
it"; §9.14 had it as "lights loaded" vs "lights contribute"; this is "the pose
changed" vs "the mesh moved". Each time the fix was to measure the effect
rather than the action - and here, to amplify it until it could not be missed.

### 9.16.4 How to do it

No code in the port. From the host:

1. Launch Cemu, wait for a log line that only appears in steady state.
2. Screenshot the desktop (`CopyFromScreen`), save a PNG.
3. Read the PNG.
4. For anything small, crop and magnify with nearest-neighbour first - the
   TRIGGER text was three pixels tall in the full frame and unreadable until
   magnified 5x.
5. For motion, capture twice and diff, with the FPS overlay as the control.

Worth doing after any change that can be seen. The log is still the better
instrument for counts and costs; it is a very poor one for "is this the right
picture".

---

## 9.17 The spikes: a relative constant read that stops at AR 92

Citizens tore. Long black triangles reached out of the shoulder, the hand, the
knee and the heel and converged on one point far off the bottom-right of the
frame - three or four ribbons, on an otherwise intact and correctly shaded
model.

### 9.17.1 Why `nopose` makes this a one-bit question

The whole investigation turns on one property of `nopose`, and it is worth
stating before any of the evidence. **With the bind pose, all 53 slots hold the
identical instance matrix**, so a vertex that reads the *wrong* slot lands in
exactly the right place. §9.10.5 recorded that as the hole a bind-pose test
cannot cover. It is also what makes a bind-pose test decisive once something
does tear:

> A `nopose` frame can only tear if a read lands **outside** the table
> altogether. "The bone index is wrong" is not on the list of possible causes,
> because no in-range index is distinguishable from any other.

That retires the whole class of suspects the CPU-side censuses were built for,
before running anything.

### 9.17.2 What was eliminated, and with what number

| Hypothesis | Test | Result |
|---|---|---|
| The per-vertex data is wrong | load census | `9541 vertex(es), w0+w1 in 0.7004..1.0000, 0 over 1.0; 0 slot(s) out of range` |
| The matrices differ between slots | per-batch dump, every batch | **worst slot deviation from the instance matrix 0.000015**, over every slot of all 17 batches |
| Something else writes registers 61..216 | read every constant this backend sets | viewproj C8-11, fog C16, ambient cube C21-26, lights C27/28 and C32/33, debug draw C4-7. Nothing above 33 |
| One 636-dword `GX2SetVertexUniformReg` is too big | chunk `FlushConstants` to **one register per call** - 215 calls per draw | unchanged, still torn |
| The upload does not reach high registers | rigid shader temporarily reads `C160/C161/C162` *absolutely* | rigid batches drew in exactly the right place - register 160 is written and readable |
| The bone index attribute is not normalised | the only multi-slot batch on this model is weighted, and the weighted shader clamps | cannot produce the observed picture |

The per-batch dump is the one worth keeping. The old `dumpskin` printed the
first batch only, and on `male_01` the first batch is a one-slot eyeball. The
new one prints a deviation per batch, and a slot census at load:

```
mdl: skinmesh models/humans/group01/male_01.mdl m6 - 41 slot(s) from 10, mw 3, 1684 vert(s), idx 0..40
skin: models/humans/group01/male_01.mdl m6 - 41 slot(s) from 10, mw 3, ..., worst slot dev 0.000015 (slot 1)
```

**41 slots, indices 0..40, on one strip** - and that strip is the body. The
other seven batches are one- and three-slot strips. So one batch was reaching
high slot numbers and every other batch was not, which is exactly the shape of
"most of the model is fine and a few ribbons are not".

### 9.17.3 `forceslot`, which asks the question directly

`flatbones` gives every vertex slot 0. Slot 0 is the one slot a broken relative
read still resolves, so it proves the least of any value that could have been
chosen. `forceslot <k>` generalises it: every vertex reads slot k, and with
`nopose` a working read of *any* k has to reproduce the `noskin` picture.

| `forceslot k` | AR = 3k | registers | citizen |
|---|---|---|---|
| 1 | 3 | 61..63 | correct |
| 20 | 60 | 118..120 | correct, pixel-identical to k = 1 |
| 30 | 90 | 148..150 | correct, pixel-identical to k = 1 |
| **31** | **93** | 151..153 | **gone** - 23,677 pixels of silhouette absent |
| 32, 33, 35, 40 | 96..120 | 154..180 | gone, identically |

A sharp boundary between AR 90 and AR 93. That leaves two readings: an absolute
register limit somewhere at 151, or a limit on the address register itself.

**Moving the table settles it.** The bone base was moved from 58 to 96, in both
skinned shaders and in `LoadBoneMatrix`, and the same two values run again:

| base | `forceslot 30` (AR 90) | `forceslot 31` (AR 93) |
|---|---|---|
| 58 | registers 148..150, correct | registers 151..153, gone |
| 96 | registers 186..188, **correct** | registers 189..191, **gone** |

Register 186 resolves and register 151 does not, so it is not the register. The
same two AR values pass and fail from either base, so it **is** the address
register, measured as a distance from the operand's own base:

> Under Cemu, `C<base>[AR.x]` resolves for AR ≤ 90 and reads **zero** by
> AR ≥ 93.

A zero matrix puts the vertex at the world origin. Every vertex whose bone
landed past the limit went to that one point, and the triangles that straddle
the boundary - one vertex on a low bone, one on a high one - stretched between
the body and it. That is the spike, and the single convergence point is the map
origin rather than anything in the scene.

### 9.17.4 The fix: store the table by row, not by matrix

Three registers per matrix makes AR **three times** the bone index, so bone 31
asks for AR 93 and everything from the thirty-first bone up reads zero. On a
56-bone citizen whose body strip declares 41 slots, that is the back quarter of
the skeleton: a shoulder, a hand, a knee, a heel.

The table is now three parallel arrays - row 0 of every bone at C64..C116,
row 1 at C117..C169, row 2 at C170..C222 - so **AR is the bone index itself,
0..52**, and one matrix is three reads at the same AR from three different
bases. Same 159 registers, same single upload, three one-register writes in
`LoadBoneMatrix` instead of one three-register write. AR now peaks at 52, which
would still be inside the limit if the limit were a third of what it is.

Two constants in the shaders follow from it. The UNORM byte is scaled by **255**
rather than 765, the stride of three having gone, and the clamp is **52** rather
than 156. The scale is exact: `float32(255 * float32(k/255))` floors to exactly
k for all 256 byte values, so `MOVA_FLOOR` cannot land on the bone below. So did
765 to 3k - the old scale was never the bug, and that was checked before it was
replaced rather than after.

The table also stopped sitting on `VERTEX_SHADER_MODEL`. Overlapping them is
Source's idea and a good one while a matrix is three consecutive registers; with
the rows split it would put bones 0, 1 and 2 on top of the model matrix.
C61..C63 sitting empty is the cheaper trade.

### 9.17.5 A second bug the diagnostic exposed

`forceslot` deleted every static prop in the frame, which it had no business
doing. What this commit changed is a per-batch `SetNumBoneWeights( 0 )` for a
batch with no skeleton; `CommitModelMatrix`'s "do not write while skinning"
guard went with it, along with the register overlap that needed it.
`VertexLitGenericWiiU` picks its combo from `GetCurrentNumBones()` alone, so a
stale count really does select a skinned combo for a draw that uploaded no
bones.

**The reason first given for that was wrong, and is corrected here.** This
section used to say `SetNumBoneWeights` "was never set back to zero", so that
the first skinned batch of a frame left *every later draw in the frame* asking
for a skinned combo. `bsp_render.cpp` contradicts it, and did so before the
change: `git show 0c44712:engine_port/src/world/bsp_render.cpp` has the reset
twice already - once after `DrawModelMeshes`' mesh loop, once more before the
model pass gathers. The real window was narrower by a lot:

> A batch with **no bone table**, drawn **after a skinned batch of the same
> model**, kept the skinned combo - because the reset was per model, not per
> batch.

That is a real fault and the per-batch reset is the right fix for it. It is not
a frame-wide one, and it cannot reach a static prop, which is its own model and
so always started from a reset count.

Which leaves the props **unexplained**, and they do not reproduce. Measured on
`d1_trainstation_01` from one frozen camera, with and without `forceslot 1`:
**31 of 298 static props drawn, 38,235 triangles, 106 prop draw calls** in both,
and the 19,893 pixels that differ are all inside the citizen, who deforms
exactly as the flag intends. Something in this commit fixed it - the register
overlap is the likelier half - and nothing measured says which, so nothing here
claims to.

That is §9.16.3's lesson in a third shape, and then in a fourth. The third: the
counter said 17 skinned batches and it was true, and it said nothing about the
unskinned draws that had quietly joined them. The fourth is this paragraph's own
history - a *mechanism* was written down from that counter and from a symptom,
without reading the file it was a claim about.

### 9.17.6 What is still open

- **The exact bound is between AR 91 and AR 92.** Only multiples of three were
  testable while a matrix occupied three registers, and the row-major layout
  caps AR at 52, so the shader can no longer reach the boundary to measure it.
  What is measured is AR 90 good, AR 93 zero.
- **Whether real hardware has the same limit is unknown.** Everything here was
  measured under Cemu. The row-major layout is correct on either, uses the same
  registers and costs the same, so it is not a workaround that has to be undone
  - but the limit itself should be re-measured on device, because if it is
  emulator-only it belongs in the Cemu notes rather than in the design.
- ~~**Skinned models are darker than the unskinned path.**~~ **Closed.**
  `vertexlit.vsh` evaluated two directional lights (C27/C28 and C32/C33) and the
  two skinned shaders evaluated one. On `background01`, where the second light
  carries most of the illumination, that was the whole remaining difference
  between the skinned and `noskin` captures: 19,614 pixels over a threshold of
  16, every one of them inside the citizen's silhouette, **3** outside it - the
  silhouettes coinciding exactly is what said the geometry was already fixed.
  The second light is now in both skinned shaders, and the same A/B
  (`nopose` against `nopose noskin`) measures **8 pixels**, six of which are a
  Cemu overlay artefact in the bottom-right corner. Both shaders still assemble
  inside the 128-slot ALU clause limit with room to spare: `vertexlitweighted`
  measures two clauses of **54 and 88** slots and `vertexlitskinned` one of
  **91** (`python tools/gsh_dump.py` on the built `.gsh`).

---


---


---


---


---


---


---

## 9.18 The idle that stopped after two seconds

§9.17's acceptance runs left one result nobody could account for. `nopose` and
posed differed by **7 pixels** on a threshold of 16, from the same frozen camera
`(-2623 -1936 140)` angles `(-0 180 0)`, while the animation census reported
`posing ON - 3 model(s) posed`, `3 model(s) animating`, `pose changed on 348
decode(s)` and `fastest bone 32.287 units/frame`. A bone moving 32 units per
frame cannot leave a frame unchanged, so one of those statements was false.

### 9.18.1 The cheap half: it is not the upload

Two captures of the posed run four seconds apart differ by **53 pixels at
threshold 0** - not 16, *zero*, any difference at all - and every one of them is
inside the FPS overlay at x 661..667, y 21..30. Nothing in the scene changed by
a single bit across 43% of the idle's cycle. That is not "subtle", which is what
§9.16.3 concluded the last time this looked like a still picture. It is stopped.

`dumpskin` on the posed run then eliminated the whole upload path in one run:

```
skin: models/humans/group01/male_01.mdl m6 - 41 slot(s) from 10, mw 3, ..., worst slot dev 31.282349 (slot 25)
skin: models/humans/group01/male_01.mdl m0 -  1 slot(s) from  0, mw 1, ..., worst slot dev  3.647461 (slot 0)
```

`worst slot dev` is how far a slot's uploaded matrix is from the instance
matrix, and in the bind pose it must be ~2e-5 for every slot (§9.17.2). At 31
units it is emphatically not the bind pose, so the CPU built posed matrices and
`LoadBoneMatrix` received them. Whatever was wrong was upstream of the draw, and
every register, shader and `FlushConstants` question §9.17 had just finished
answering could be left alone.

### 9.18.2 The instrument that lied, and the one-line fix to it

Every census in `mdl_anim.cpp` was a **running maximum**, kept for the life of
the run and never reset. `fastest bone 32.287 units/frame` therefore does not
mean "a bone is moving 32 units per frame". It means "at some point in this run,
some bone moved 32 units in one frame, once". Those are different sentences and
only the second is supported.

So the report now carries the decode that just ran, beside the peak:

```
HL2U: anim:   clock 67.252, ...; pose changed on 348 decode(s), repeated on 9; fastest bone 32.286 units/frame
HL2U: anim:   last decode: 0 bone(s) moved over 0.01 units, fastest 0.0000 units
```

**Zero bones, 0.0000 units.** One line, and the contradiction resolves: the
skeleton was not moving now, it had moved once. The 32-unit peak and the
`worst drift from bind ... at 36% of the model` are the *same* displacement
reported twice - one jump, early, and then a statue.

This is §9.16.3's lesson again and it is worth stating in its general form,
because the port has now paid for it four times: **a maximum answers "did this
ever happen" and cannot answer "is it happening", and those are not close
enough to substitute.** The counter was honest; it was read as something it
never said.

### 9.18.3 Sweeping the cycle

With the decode under suspicion, ask it directly. A temporary probe decoded
`@idle_subtle` at 21 fixed cycles in one frame, built each into model space, and
measured every bone against its bind position:

| cycle | anim frame | worst bone from bind | total over 56 bones |
|---|---|---|---|
| 0.00 | 0 | 31.293 | 763.317 |
| 0.10 | 28 | 32.049 | 774.494 |
| 0.20 | **56** | 32.258 | 780.188 |
| 0.25 | **70** | **0.000** | **0.001** |
| 0.50 | 140 | 0.000 | 0.001 |
| 0.95 | 266 | 0.000 | 0.001 |
| 1.00 | 280 | 31.293 | 763.317 |

Not a smooth curve and not a dead one: a **step**. The pose decodes through
anim frame 56 and is *exactly* the bind pose from frame 70 onward, then wraps
and decodes again. `@idle_subtle` is 280 frames with `sectionframes 30`, so
section 2 begins at frame 60 - inside the gap. Sections 0 and 1 worked and
nothing after them did.

Which makes the section table the thing to print:

```
section  0 -> block 1 index 0
section  1 -> block 1 index 3696
section  2 -> block 0 index 0
...
section 10 -> block 0 index 0
```

Nine of the eleven sections read **block 0, index 0**, which is not a section
descriptor, it is zeroed memory.

### 9.18.4 Two integers read in the wrong byte order

`ByteswapMDLFile` (`common/studiobyteswap.cpp`, the vendored swapper the port
runs over every `.mdl` at load):

```c
int numsections = 0;
if ( pAnimDesc->sectionframes != 0 )
{
    numsections = pAnimDesc->numframes / pAnimDesc->sectionframes + 2;
    SET_INDEX_POINTERS( pData, pAnimDesc, sectionindex )
    DECLARE_OBJECT_POINTERS( pSection, pData, mstudioanimsections_t )
    WriteObjects( pSectionDest, pSectionSrc, numsections );
}
```

`DECLARE_OBJECT_POINTERS` aliases `pAnimDesc` to `pAnimDesc**Src**`, so those
two fields are still in the *source* file's byte order - little-endian, on a
big-endian host. Read raw:

| field | true value | bytes in file | read big-endian |
|---|---|---|---|
| `sectionframes` | 30 | `1E 00 00 00` | 503,316,480 |
| `numframes` | 280 | `18 01 00 00` | 402,718,720 |

`402718720 / 503316480` is **0** in integer arithmetic, so `numsections` comes
out **2** where it should be 11, and `WriteObjects` copies exactly two section
entries into the native buffer. Sections 2..10 are never written and stay as the
destination buffer found them, which is zero.

This is not a bug in Valve's code so much as an assumption in it, the same one
§9.10.11 hit from the other side: the offline pipeline runs little-endian over
little-endian files, where the source order *is* the host order and a raw read
is correct. `ByteswapAnimData` twenty lines away already reads the same field as
`SrcNative( &pAnimDesc->sectionframes )`, which is what the fix does here.

**Why the failure is silent, and why it is exactly the bind pose.** A zeroed
section names animblock 0, and block 0 means "inline in the .mdl at this
offset":

```c
if (block == 0) { panim = (mstudioanim_t *)(((byte *)this) + index); }
```

With `index` also zero, `panim` points at the animdesc header itself - not NULL,
so none of Valve's "block not resident" fallbacks fire. `mstudioanim_t` opens
with a one-byte bone index, the first byte there belongs to `baseptr`, and it
reads as 255. `CalcAnimation`'s walk is `while (panim->bone < numbones)`, 255 is
past a 56-bone citizen, and the loop body never runs. So the decode returns with
`pos`/`q` exactly as `InitPose` left them: the bind pose, to the bit, every
frame, with no warning anywhere.

Two reads were corrected, both in `ByteswapMDLFile`:

- `numsections`, through `SrcNative` - this is the one that was measured.
- `pSection( i )->animblock` / `animindex` in the `animblock == 0` branch below
  it, which compounds a raw `sectionindex` with a raw `animindex`. Reached only
  by an animation that is both inline in the `.mdl` and sectioned; the human set
  keeps sectioned data in the `.ani`, so unlike the first this one is corrected
  by inspection and has **not** been exercised.

The identical `numsections` expression in `ByteswapANIFile` was left alone: the
port does not call it, for the reasons in `studio_glue.cpp`'s note above
`GetAnimBlock`.

### 9.18.5 What it is worth

Same sweep, after:

```
cycle 0.00 -> frame   0.00, worst bone 31.293 from bind, total 763.317
cycle 0.25 -> frame  70.00, worst bone 32.357 from bind, total 780.492
cycle 0.60 -> frame 168.00, worst bone 32.836 from bind, total 776.007
cycle 0.95 -> frame 266.00, worst bone 31.199 from bind, total 762.011
```

Continuous across the whole cycle, and `GetAnimBlock(2)` is now asked for and
mapped where before only block 1 ever was. The per-decode census reads
`6 bone(s) moved over 0.01 units, fastest 0.0101 units` on `background01` and
`55 bone(s) moved over 0.01 units, fastest 0.0832` on `d1_trainstation_01` with
17 citizens posed.

On screen, from the same frozen camera, threshold 16:

| A/B | pixels |
|---|---|
| posed, two captures **4 s** apart | **7,494** |
| posed against `nopose` | **32,648** |
| `d1_trainstation_01`, two captures 4 s apart | 76,440 |

And it settles a loose end §9.17 left open. An earlier session had a posed
capture of a citizen facing the camera and an unposed one standing side-on, with
different backgrounds, so it could not be told whether that was the pose or two
different shots. It is the pose: same map, same entity 191, same frozen camera,
the only difference being the flag. A ValveBiped bind pose faces -y (§9.9.6) and
the idle's root rotation turns the body, so "side-on" *is* the bind pose seen
from this camera. That is also why the broken build's captures looked like the
bind pose - taken three seconds in, they were.

### 9.18.6 Still open

- **Bone 51, `ValveBiped.Bip01_R_Finger11`, sits 31-32 units from its bind
  position at every cycle** - about 35% of the model - and bone 26
  `L_Finger4` reports a 180° local rotation from its bind local. Both are
  *constant* across the sweep, so they are the shape of the decoded pose rather
  than a decode that fails partway, and the fix above does not touch them. A
  finger a third of a body from where the bind pose puts it is not obviously
  right; it is also not visible at any camera used here, which is why it has not
  been chased. The censuses name it on every run.
- **The check is one-sided.** `mdl_anim.cpp` now warns when a section table
  reads block 0 / index 0 past section 0, which catches this exact failure
  loudly. It catches nothing about a section table that is complete and wrong.

## 9.19 Phase 21 — Models through the engine's model cache

`src/world/studio_glue.cpp` is gone. The port loads `.mdl` and `.vvd` through
`g_pMDLCache` (datacache's `CMDLCache`), the same way the engine does, and
the five `studiohdr_t` / `virtualgroup_t` methods `studio.cpp` leaves to its
host are now datacache's own. The bring-up record, with link, size and
module-boundary numbers, is docs/ENGINE_BRINGUP.md §9.8. This section covers
what it means for the model path §9.10.8–§9.10.11 built.

### 9.19.1 What moved where

| was (studio_glue.cpp) | is now |
|---|---|
| `FindOrLoadGroupFile`: read, `ByteswapMDL`, keep resident, keyed by path | `IMDLCache::FindMDL` + `GetStudioHdr`; the swap is an `// HL2U:` step in `CMDLCache::ReadFileNative` |
| `ReadAndSwapVVD` | `IMDLCache::GetVertexData`; `ByteswapVVD` in `ProcessDataIntoCache`, then Valve's `Studio_LoadVertexes` |
| `ReadAndSwapVTX` | `mdl_load.cpp` reads the `.vtx` itself and calls `StudioByteSwap::ByteswapVTX` (why: §9.19.3). The cache's own `.vtx` path swaps too, for when studiorender uses it |
| the `virtualmodel_t` side table keyed on `studiohdr_t *` | `CMDLCache::GetVirtualModelFast`, keyed on the handle in the header |
| the five methods (flat-cache versions) | `datacache/mdlcache.cpp`'s, exported from the module for hl2u only |
| `GetAnimBlock`: whole `.ani` resident, block swapped on first use | `CMDLCache::GetAnimBlock` reads one block; `world::SwapAnimBlock` (`src/world/ani_swap.cpp`, compiled into datacache) swaps it before the cache owns it |
| `EnsureStudioSwapConfigured` | `CMDLCache::Init`, `// HL2U:` branch next to the 360's |
| `UnloadStudioGlue` | `IMDLCache::Release` on each model's handle in `UnloadModels` |

### 9.19.2 Where the handle lives on a v44 model

§9.10.9 recorded that 2061 of HL2's MDLs have no `studiohdr2_t`, so
`SetVirtualModel()` has nowhere to store anything, and that this is why the
flat cache kept a side table. Datacache has the answer already, and it is
the reason the engine can run this content at all: `ReadFileNative` pads any
header whose `studiohdr2index` is 0 with a zeroed `studiohdr2_t`, fixes
`studiohdr2index` and `length`, and `ReadMDLFile` then stores the
`MDLHandle_t` in its `virtualModel` slot. (Stock Source 2013 kept
`virtualModel` in `studiohdr_t` itself; this tree moved it into
`studiohdr2_t` for 64-bit, and added the padding to keep old models working.)

On this host the one constraint is order. The padding reads
`studiohdr2index` and writes `length`, so it must see native fields. The
`// HL2U:` swap therefore runs inside `ReadFileNative`, after `ReadFile` and
before the padding. After that, every model the cache loads has a
`studiohdr2_t` and a handle, and the methods that key on `VirtualModel()`
work unchanged.

Content checks made before relying on this, host-side over every MDL in the
mounted VPKs (`scratchpad` scripts, not in the tree):

- `Studio_ConvertStudioHdrToNewVersion`, which the cache runs and the flat
  cache never did, changes nothing here. It disables sectioned animations
  in models older than v46 (0 such models: every sectioned animation is in
  a v46 or v48 file) and zeroes zero-frame fields and `unused4` below v47
  (all already 0 in all 2131 such models).
- The per-block `.ani` walk, bounded by the block rather than the whole
  file as before, over all 68 models that have anim blocks: 10,611
  animations or sections walk cleanly, 0 would be refused.

### 9.19.3 Why the `.vtx` does not come from the cache

`IMDLCache` has no accessor for the `.vtx`. Its only consumer is
`GetHardwareData`, which hands the file to studiorender's `LoadModel`,
builds studiorender's static meshes and material bindings, and frees the
file. The port draws models through its own GX2 path, built from the strips,
so asking for hardware data would build a second copy of every model's
meshes, through a renderer nothing here drives yet. `mdl_load.cpp` reads the
file and calls the same vendored `ByteswapVTX`. The swapper is configured by
`CMDLCache::Init`, so there is still one configuration site. The day
studiorender draws models, `GetHardwareData` is the path, and its
`// HL2U:` swap is already in place.

### 9.19.4 What the cache does differently

- **The `.vvd` is not kept.** `GetVertexData` returns the cache's copy after
  `Studio_LoadVertexes` has applied the fixup table. `mdl_load.cpp` copies
  what it needs and flushes it (`MDLCACHE_FLUSH_VERTEXES`), as the old
  transient buffer was dropped. The port's own fixup walk (§8.5) is gone:
  Valve's does the same thing in the same order.
- **Every anim block of every loaded model is read at load.**
  `mod_forcedata` is `1` whenever `AsyncMdlCache()` is 0, which is PC
  behaviour, so each model load builds its virtual model and reads all of
  its own anim blocks. The flat cache read four `.ani` files whole and
  swapped only the blocks an idle touched. The cache reads every block of
  every include model's `.ani`. For the 17 skeletal models the two test
  maps' anim census lists, that is 16 `.ani` files and 8.49 MB of blocks,
  against 4 whole files and 4.41 MB before (computed host-side from the
  headers; `citadel_pods.ani` is among them, because its idle is inline and
  the flat cache never needed its blocks). That is Valve's default and was
  kept rather than tuned away.
- **The four `studio: anim library …` log lines are gone.** They were the
  flat cache's. A refused animation still logs, from `SwapAnimBlock`.

---

## 10. The other half: renderer → engine

Independent of the BSP work, and mostly small. These are the changes that stop
`main.cpp` from being the engine.

| Change | Why now | Where |
|---|---|---|
| **`Present()` owns `WHBGfxFinishRender()`** | The engine calls `IShaderDevice::Present()`; `main.cpp` calls `wiiu::endFrame()`. Both is a hang, not a glitch — move them in one change | RENDERER.md §3.2 |
| **Reconcile resolution** | The framebuffer reports the real TV surface (1080p) while `main.cpp` hardcodes 720p, which is why the VGUI root panel came up 1920×1080. Lock 720p before laying out anything | RENDERER.md §3.5 |
| **Sub-rect and stencil-obeying clears** | The engine clears sub-rectangles constantly — viewports, 3D skybox. `GX2ClearColor` clears the whole surface. Needs the full-screen-quad clear path | RENDERER.md §3.3 |
| ~~**`ComputeVertexFormat`**~~ | ~~Returns `VERTEX_POSITION` regardless of snapshot~~ — done: aggregates the formats the passes' shaders declare, with the DX9 backend's logic (RENDERER.md §10) | `shaderapiwiiu.cpp` |
| **`GetDynamicMesh` override args** | Ignores `pVertexOverride`/`pIndexOverride`, which is how the engine batches static props | `shaderapiwiiu.cpp` |
| **`BeginCastBuffer` 32-bit indices** | Silently ignored. A large static world mesh is where 16 bits stops being enough | `gx2_mesh.cpp` |
| ~~**`ModInit()` / `UpdateConfig()`**~~ | ~~Deliberately skipped~~ — done: `main.cpp` now runs them on Valve's route and in Valve's order (ENGINE_BRINGUP §9.9, task 7) | `main.cpp` |
| **Render targets** | Blocks water reflection, refraction and monitors. `SetRenderTarget` only ever binds the back buffer. Also blocks `CopyRenderTargetToTexture` and `SetHeightClipMode` from RENDERER.md §10.1 | M6 |

The last row is the only genuinely large one, and no world phase above depends on
it — `WaterWiiU` already stands in.

---

## 11. Picking a map

Measured, rather than guessed — `bsp_probe` lists what is on the card and these
are the numbers it reports for stock HL2:

| Map | Size | Faces | Verts | Materials | Displacements |
|---|---|---|---|---|---|
| **`credits.bsp`** | **41 KB** | **16** | **35** | **2** | **0** |
| `background05` | 1.3 MB | 673 | — | — | 0 |
| `background01` | 3.4 MB | 1811 | 4519 | 348 | 0 |
| `background03` | — | 1301 | — | — | 31 |
| `d1_trainstation_01` | 9.7 MB | 6829 | — | — | 3 |
| `d2_coast_03` | 24 MB | 6185 | — | — | 597 |

**Start with `credits.bsp`.** It is the end-credits room: one 512×512×416 box,
16 faces, 35 vertices, two materials, 29 leaves, 4576 luxels, no displacements,
BSP version 19. Every number in it is small enough to check by hand, which is
the property that matters for Phases 1–4 — a wrong vertex index in a map with
35 vertices is findable; in one with 4519 it is not.

Then `background05` (673 faces, still no displacements), then `background01`
(348 materials, so the first real test of material resolution at scale). Save
anything with displacements until Phase 7 — `background03` has 31 and
`d2_coast_03` has 597, and until that phase lands those faces are simply
missing.

Stock HL2 is BSP version 19 for most maps and 20 for the later Episode-era
ones; the port's range is 19–21 (`bspfile.h:24-25`).

One thing the listing turned up worth knowing: a zero-byte `d2_coast_02.bsp`
can exist on a card from an interrupted copy. The probe reports it as too short
to hold a header rather than crashing, but it will sort first by size, so do not
let "the smallest map" pick itself blindly.

---

## 12. What this deliberately does not do

Named so a later reader does not go looking for them: entities, AI, physics,
sound, saved games, static props, dynamic lights, lightstyles, decals, overlays,
area portals, water volumes, the 3D skybox, and anything requiring the client or
server DLL. A map will render and you will be able to fly through it. Nothing in
it will move.

The handoff to the real engine is the point at which those become cheaper than
continuing to re-implement — most likely at static props, since they need
`studiorender` and the MDL/VVD/VTX loaders regardless. Building
`worldbrushdata_t` rather than a port-owned structure is what keeps that handoff
a link-time question instead of a rewrite.

---

## 13. Dependency order

```
Phase 0  endianness + map pak mount        <- DONE, verified
Phase 1  BSP -> worldbrushdata_t           <- DONE, verified
Phase 2  materials                         <- DONE, verified
Phase 3  lightmaps (fullbright, then lit)  <- DONE, verified
Phase 4  first draw, unculled              <- DONE, verified (M4 MET)
Phase 5  culling, sorting, batching        <- DONE, verified (static meshes deferred, 7.3)
Phase 6  camera (via IInputSystem)         <- DONE, verified (readout, 8.6.7)
Phase 8  static props: list                <- DONE, verified (8.5)
Phase 8  static props: MDL/VVD/VTX models  <- DONE, verified (8.5.1)
Phase 9  controller input end to end       <- DONE, verified (8.6)
Phase 10 Valve's gameui, hosted            <- DONE, verified (8.7)
Phase 11 map entities + NPCs (bind pose)   <- DONE, verified (8.8)
Phase 12 static meshes for models           <- DONE, verified (8.9)
Phase 7  displacements                     <- DONE, verified (9)
NPC skinning / animation                   <- DONE, verified (9.10.11)
Weighted (multi-bone) skinning             <- DONE, verified (9.12.2)
Pro Controller / Classic / Wii Remote      <- DONE, log-level only (9.12.1)
2D skybox (six faces)                      <- DONE, verified (9.8, 9.11.1)
3D skybox (sky_camera pass)                <- DONE, verified (9.8.2)
Brush entities (func_door, func_brush...)  <- DONE, verified (9.11.3)
Sound: AX device + mixer + PCM WAV         <- DONE, verified (9.11.4)
Soundscripts (Valve's soundemittersystem)  <- DONE, verified (9.13.2)
ambient_generic beds                       <- DONE, verified (9.13.3)
Fog (world + 3D skybox)                    <- DONE, verified (9.13.1)
Per-model ambient cube + world lights      <- DONE, verified (9.14)
Idle animation playing (not frame 0)       <- DONE, verified (9.15, visually 9.18.5)
Visual inspection via screenshot            <- DONE (9.16) - the log is not enough
```

§10's renderer/engine items are independent of all of it except the two that
block static world meshes (`ComputeVertexFormat` - done since - and 32-bit
indices), which Phase 5 needs.

M4 is met at the end of Phase 4. Everything after it is the difference between
"a map renders" and "a map renders well".
