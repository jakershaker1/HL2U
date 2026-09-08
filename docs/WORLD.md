# The world: linking the renderer to the engine, and rendering a BSP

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

## 9. Phase 7 — Displacements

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

## 10. The other half: renderer → engine

Independent of the BSP work, and mostly small. These are the changes that stop
`main.cpp` from being the engine.

| Change | Why now | Where |
|---|---|---|
| **`Present()` owns `WHBGfxFinishRender()`** | The engine calls `IShaderDevice::Present()`; `main.cpp` calls `wiiu::endFrame()`. Both is a hang, not a glitch — move them in one change | RENDERER.md §3.2 |
| **Reconcile resolution** | The framebuffer reports the real TV surface (1080p) while `main.cpp` hardcodes 720p, which is why the VGUI root panel came up 1920×1080. Lock 720p before laying out anything | RENDERER.md §3.5 |
| **Sub-rect and stencil-obeying clears** | The engine clears sub-rectangles constantly — viewports, 3D skybox. `GX2ClearColor` clears the whole surface. Needs the full-screen-quad clear path | RENDERER.md §3.3 |
| **`ComputeVertexFormat`** | Returns `VERTEX_POSITION` regardless of snapshot. Benign while the fat vertex ignores it; wrong the moment anything sizes a vertex from it — which static world meshes will | `shaderapiwiiu.cpp` |
| **`GetDynamicMesh` override args** | Ignores `pVertexOverride`/`pIndexOverride`, which is how the engine batches static props | `shaderapiwiiu.cpp` |
| **`BeginCastBuffer` 32-bit indices** | Silently ignored. A large static world mesh is where 16 bits stops being enough | `gx2_mesh.cpp` |
| **`ModInit()` / `UpdateConfig()`** | Deliberately skipped because they funnel into a full material reload that was unsafe with nothing mounted. Content is mounted now; revisit | `main.cpp` |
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
Phase 6  camera (via IInputSystem)         <- BUILT (stick response unverified, 8)
Phase 8  static props: list                <- DONE, verified (8.5)
Phase 8  static props: MDL/VVD/VTX models  <- DONE, verified (8.5.1)
Phase 7  displacements
```

§10's renderer/engine items are independent of all of it except the two that
block static world meshes (`ComputeVertexFormat`, 32-bit indices), which Phase 5
needs.

M4 is met at the end of Phase 4. Everything after it is the difference between
"a map renders" and "a map renders well".
