# Physics: vphysics over IVP, running on Espresso

> **Status (2026-12-12).** This file records the *smoke test*: the port's own
> harness (`src/physics/phys_smoke.cpp`, default path, switched on by `physics`
> words in `hl2u_map.txt`) that first made vphysics execute on this target. On the
> **engine path** vphysics runs for real inside Valve's server and client code,
> on Cemu and on the console, and the smoke test is not involved. The byte-order
> fixes in §2 apply to both. Later engine-path fixes, not covered below:
>
> - **Ragdolls** spun at thousands of degrees a second and flew apart until the
>   build used `-fno-strict-aliasing`, as upstream does: IVP and Havana pun
>   types everywhere (2113b813; root `CMakeLists.txt`).
> - **Legacy `.phy` headers**: `ByteswapPHY` read `legacysurfaceheader_t::
>   byte_size` through a bitfield laid out for the 360, so on big-endian GCC
>   it got the wrong bits and the header walk ran off the file. Usually the
>   prop silently lost its collision; sometimes `VCollideLoad` threw
>   `bad_alloc`, which froze the whole console (d2_prison_06). Fixed and
>   bounds-checked in 1183beb7.
> - **`host_thread_mode`**: client and server physics run concurrently; the
>   shared box-collide cache takes a mutex (RENDERER.md §17).
>
> Sections 4-6 are the smoke test's measurements and are unchanged; the "not
> verified" list in §6 is annotated where the engine path has since covered an
> item.

Valve's physics had never executed on this target (ENGINE_BRINGUP.md §6:
"vphysics actually running"). This is the record of the first time it did:
what was stood up, what was wrong on a big-endian host, how each fault was
found at runtime, and what the simulation measured once it ran.

Everything here ran under Cemu (instance B), on `d1_trainstation_01`, with
the image built from a scratch copy of the tree plus the changes below: runs
1-8 on `52ad458`/`a4e5de3`, and a confirmation run (run 9) on `aadb466` that
reproduced run 3's verdicts to the hundredth of a unit.

## 1. The smoke test

`engine_port/src/physics/phys_smoke.cpp`, armed by a word in `hl2u_map.txt`:

| word | effect |
|---|---|
| `physics` | the drop scenario (below) |
| `physicsall` | the scenario, plus every `prop_physics` in the map at its own placement and every static prop as static collision |
| `physslow <n>` | one tick every *n* frames, for screenshots of the fall |

It is called from three places in `main.cpp`: `SmokeTestMapLoaded` at the end
of `FinishMapLoad`, `SmokeTestShutdown` at the start of `ChangeMap`, and
`SmokeTestFrame` once per frame before the world is drawn. Off, it costs one
flag test per frame.

What it stands up is what the server stands up, transcribed with the source
named at each site so a later switch to the real game DLL is a deletion:

- **Surface properties**: `scripts/surfaceproperties_manifest.txt` through
  `IPhysicsSurfaceProps::ParseSurfaceData` (`PhysParseSurfaceData`,
  `game/shared/physics_shared.cpp`). 2 files, 92 properties.
- **The environment**: `CreateEnvironment`, `physics_performanceparams_t`
  defaults with `maxCollisionsPerObjectPerTimestep = 10`, a 0.015 s timestep,
  gravity `(0, 0, -600)` (`CPhysicsHook::LevelInitPreEntity`,
  `game/server/physics.cpp`).
- **The world**: `LUMP_PHYSCOLLIDE` model 0 through `VCollideLoad(...,
  swap=true)`, then `PhysCreateWorld_Shared`: solid 0 static, the
  `staticsolid` blocks with their contents, the material table. Solids 3-5 of
  d1 are MOPPs, which vphysics is built without (as on PC), so they load as
  NULL; displacement collision would come from the virtual terrain, which is
  not created here.
- **Props**: the model's `.phy` through `StudioByteSwap::ByteswapPHY` (Valve's
  own 360 swapper, foreign-to-native direction - datacache's `Init` already set
  `SourceIsNative(false)`), then `VCollideLoad(..., false)`, then the `solid`
  block's mass and surface property and `CreatePolyObject`
  (`PhysModelParseSolid` + `PhysModelCreate`). Static props use
  `CreatePolyObjectStatic` (`CStaticProp::CreateVPhysics`).

The test borrows `prop_physics` entities from the map and writes their origin
and angles from the physics object each tick, so the renderer draws the
simulated pose. It gives them back their placement on shutdown.

### The scenario

The site is d1's second `info_player_start` (-4096, -1984), where the BSP puts
the floor at z = -32.

| body | model | start |
|---|---|---|
| A | `wood_crate001a` (30 kg, `wood_crate`) | 1 m (39.37 units) above the floor |
| B | `wood_crate001a` | 100 units above A, 6/4 units off centre, yawed 20° |
| C | `oildrum001` (30 kg, `metal_barrel`) | 1 m above the floor, 80 units east |
| D | `wood_crate001a` | 90 units up, 80 west, pitched/yawed/rolled (35, 20, 25) |

It runs 350 ticks (5.25 s simulated), judges, holds, resets and replays.
A body passes when it ends within 3 units of the analytic resting height
(floor minus the collide's `CollideGetAABB` minimum z), never went below the
floor by more than 2 units, never exceeded 2000 units/s, and is still.

## 2. Byte order: what was wrong, and how it was found

The PC content is little-endian and the port reads it directly. Host-side,
a throwaway script (not committed) parsed d1's `LUMP_PHYSCOLLIDE` and three `.phy`
files both ways: read little-endian, the first solid's `vphysicsID` is
`VPHY` and `version` 0x0100; read big-endian they are `0x56504859` / 0x0001
and every size is nonsense. So the data is little-endian, as expected, and
needs swapping on this host. The script also walked IVP's compact surfaces and
recorded reference numbers (node, ledge, triangle and unique-point counts,
point bounds, the first ledge's fields) for the device to match.

`IPhysicsCollision::VCollideLoad(..., swap)` is Valve's hook for this. With
`swap=true` it copies each solid and calls `IVP_Compact_Surface::byte_swap_all`.
It expects each solid's `size` and collide header to be native already: that
is how bsplib's offline swapper loads a foreign lump (`g_bSwapOnLoad`), and how
`ByteswapPHY` loads a foreign `.phy`.

Three faults, found in this order, each by a run:

### 2.1 `byte_swap_all` swapped almost nothing (IVP gate)

`ivp_compact_surface.cxx` and `ivp_compact_ledge.cxx` order their swaps under
`#if defined (__POWERPC__)` (swap, then follow offsets: the big-endian host
reading little-endian data, the 360's case) and `#elif defined (WIN32)` (follow,
then swap). devkitPPC's GCC predefines `__PPC__`, not `__POWERPC__`. The probe
(`src/physics/ivp_probe.cpp`, compiled with IVP's own flags) logged it:

```
HL2U: phys: ivp: gates __POWERPC__=0 WIN32=0 POSIX=1 LINUX=1 __BIG_ENDIAN__=1 VALVE_BIG_ENDIAN=1
```

So neither branch compiled and only the points were ever swapped. **Run 1**
faulted on the first `.phy` (`wood_crate001a`): Cemu's crash log puts the PC
in `IVP_Ledgetree_Node::get_compact_hull` (`ivp_compact_ledge.hxx:230`) called
from `IVP_Compact_Surface::byte_swap_all` (`ivp_compact_surface.cxx:62`),
following `offset_ledgetree_root` in disk order: 384 is `80 01 00 00` on disk,
0x80010000 read natively.

**Fix:** the three order gates in `byte_swap_all` (ledge, ledgetree node,
surface) take `|| defined( VALVE_BIG_ENDIAN )`. The per-structure
`byte_swap()` functions are untouched: their `__POWERPC__` branch is empty and
behaves the same as "neither".

### 2.2 Only the root hull was ever swapped (IVP walk)

**Run 2** (2.1 fixed) faulted one step later: `ivp_byte_swap4` from
`IVP_Compact_Ledge::byte_swap` from `IVP_Compact_Ledge::byte_swap_all`, on a
ledge pointer of `0xcc23ff1f`, with `r9 = 0xb0feffff`. That is -336
(`0xfffffeb0`) in disk order: `IVP_Compact_Surface::byte_swap_all` read the
root node's `offset_compact_ledge` to find "the root hull" *before* the node
itself had been swapped (the node walk swaps it later).

Reading the walk for that fault showed the larger one, confirmed against the
host census: `byte_swap_all` swapped the root's hull and then only *nodes*.
No terminal ledge below the root was ever swapped. A single-convex prop hides
this (its root is terminal and its one ledge is "the root hull"), but d1's
world solid 0 has 4065 nodes and 2033 terminal ledges and no root hull, so
upstream would have swapped none of its 2033 ledges, 25288 triangles or 10952
points.

**Fix:** `IVP_Compact_Ledgetree_Node::byte_swap_all` swaps the ledge each node
points at (terminal ledge or inner hull), between its own `byte_swap()` on the
swap-first path and the one on the WIN32 path, so the offset is native on both;
`IVP_Compact_Surface::byte_swap_all` no longer swaps the root hull separately
(that would now be twice).

### 2.3 `p_double_ieee` read the wrong word (IVP float gate)

`ivu_float.hxx` picks a union that overlays bitfields and two ints on a double
by `#if defined(POSIX) || defined(WIN32)` (little-endian layout) versus a list
of big-endian platforms. POSIX is defined here, so the little-endian layout was
used on a big-endian CPU. **Run 1** logged:

```
p_double_ieee(1.0): bytes 3ff00000 00000000, ln.exp=0x0 (want 0x3ff), ln2.h=0x00000000 (want 0x3ff00000)
PFM_LD(8.0)=-1023 (want 3)  PFM_LD(0.3)=-614 (want -2)
IVP_Fast_Math::isqrt(100,3)=-3.18985e+204 (want 0.1)  isqrt(0.0004,3)=7.54811 (want 50)
```

`PFM_LD` is the long-range clustering's `log_base2` (broadphase), and `isqrt`
is used in 15 places. **Fix:** the little-endian union is excluded and the
big-endian one selected under `VALVE_BIG_ENDIAN`. **Run 3:** `ln.exp=0x3ff`,
`PFM_LD` 3 and -2, `isqrt` 0.1 and 50.

All three edits are marked `// HL2U:` and carry the evidence in the comment.

### 2.4 After the fixes: device = host

Run 3 walked every loaded collide through IVP's own accessors, from the
native bytes `CollideWrite` gives back, and checked that every node, ledge,
triangle and point offset lies inside the surface, every triangle's
`tri_index` is its index, and every edge's opposite points back at it:

| collide | nodes | ledges | triangles | point bounds (IVP m) | checks | host |
|---|---:|---:|---:|---|---|---|
| world solid 0 | 4065 | 2033 | 25288 | (-403.149 -182.474 -390.144)..(105.664 105.766 156.464) | CONSISTENT | identical |
| world solid 1 | 81 | 41 | 516 | (-305.765 -8.128 -292.100)..(-82.906 39.776 2.667) | CONSISTENT | identical |
| world solid 2 | 35 | 18 | 232 | (-305.765 -4.877 -329.184)..(-86.157 40.030 2.667) | CONSISTENT | identical |
| wood_crate001a | 1 | 1 | 12 | (-0.509 -0.500 -0.505)..(0.507 0.507 0.505) | CONSISTENT | identical |
| oildrum001 | 1 | 1 | 60 | (-0.356 -1.143 -0.356)..(0.356 0.000 0.356) | CONSISTENT | identical |

The first ledge of world solid 0, raw on disk then native on device:
`90ab0600 00000000 04150000 0c000000` becomes `0006ab90 00000000 10000015
000c0000`: `c_point_offset` 437136, 12 triangles, 336 bytes, terminal;
triangle 0 `pierce_index` 11, `material_index` 1, start points 0 1 2,
opposites 6 15 8 - the host's values. (`10000015` is GCC's big-endian bitfield
layout of the same fields; IVP reads it through its own accessors.)

## 3. The BSP side

`LUMP_PHYSCOLLIDE` was a `LUMP_TODO` in `bsp_swap.cpp`. It is now bespoke:
`SwapPhysCollide` swaps each `dphysmodel_t` and each solid's collide header in
place, through a local copy (they sit at arbitrary alignment), and leaves the
IVP data for `VCollideLoad(..., true)`. The headers are bsplib's, flattened the
way `studiobyteswap.cpp` already declares them (a derived datadesc in an
anonymous namespace makes `DataMapAccess` ambiguous). `bsp_load` gains
`ReadPhysCollideLump`, which reads and header-swaps the lump on demand; the
renderer's load does not read it. d1's lump: 1,049,058 bytes, read and
header-swapped in 1.0 ms; model 0 is 6 solids, 776,782 + 473 bytes.

## 4. What the simulation did (run 3, normal speed)

**Free fall.** All four bodies fall together until contact. Velocity at
t = 0.075/0.150/0.225/0.300 s: -53.9, -98.5, -142.4, -185.6 units/s. The
increments are 44.6, 43.9, 43.2 per 75 ms: 595, 585, 576 units/s², against
sv_gravity 600 minus air drag (vphysics' default air density) that grows with
speed. The reported velocity leads `-600 t` by about one tick (9 units/s): it is
`speed + speed_change`, the velocity the next tick will apply.

**Contact and rest.** A lands at t ≈ 0.36 s with a small bounce (+20 units/s),
rocks, and is asleep by t ≈ 3 s. The verdicts:

```
body A: z -11.57 vs floor rest -12.05 (+0.48) | asleep | min z -11.78 | max speed 202.5 -> PASS
body B: z 28.56 = floor +60.56              | asleep | min z 28.24  | max speed 323.2 -> PASS
body C: z -31.57 vs floor rest -32.00 (+0.43) | asleep | min z -31.64 | max speed 204.8 -> PASS
body D: z -11.55 vs floor rest -12.05 (+0.50) | asleep | min z -11.68 | max speed 239.3 -> PASS
```

B came to rest **stacked on A**: 40.13 units above it (the crate is 39.64
tall), 5.8 units from where it was dropped and yawed to 26.6°. D tumbled and settled flat
(pitch/roll < 0.1°). Nothing tunnelled. Every body rests 0.40-0.50 units above
the analytic height; that is consistent with IVP's collision distance
(`set_collision_tolerance(0.01)`, `ivp_mindist.cxx`: 1 cm = 0.39 units) plus
the 1/32-unit shell the trace below sees, but that split was not instrumented.

**The trace against the BSP.** `IPhysicsCollision::TraceBox` against world
solid 0, straight down from four points, against the BSP's own answer (a point-
contents walk of `worldbrushdata_t`'s node tree, bisected to 1/65536 unit):

| point | vphysics ray hit z | normal | 16³ box bottom | BSP floor |
|---|---:|---|---:|---:|
| site (-4096, -1984) | -31.969 | (0, 0, 1) | -31.969 | -32.000 |
| info_player_start (-4690, -1186) | -31.969 | (0, 0, 1) | -31.969 | -32.000 |
| drum room (-3200, -104) | -71.969 | (0, 0, 1) | -71.969 | -72.000 |
| crate (-4084.5, -3059.2) | -31.969 | (0, 0, 1) | -31.969 | -32.000 |

The collide is 1/32 unit above the brush plane everywhere sampled.

**Repeatability and endurance.** The first cycle is the same in every run
that started from a fresh environment (A at -11.57/-11.57/-11.58 in runs 3, 5
and 8). Run 8 (`physicsall`) ran 102 cycles, 35,700 ticks, about 22 minutes:
every cycle 4 PASS, 0 FAIL, no crash.

### `physicsall` (run 8)

296 static props became static objects (2 have no `.phy`), 174 `prop_physics`
became bodies (126 distinct collides loaded through `ByteswapPHY`), 47 of
them motion-disabled (spawnflag 8) and 34 put to sleep (spawnflag 1) the way
`CPhysicsProp` does. After 5.25 s, 172 of 174 are asleep and 45 have moved
more than 2 units from the map's placement (worst 106.9). None is below the
BSP floor. Those 45 are not explained one by one. Two causes are visible in the
log: the test borrowed the oil drum at (-3200, -104), and the bottles that
stood on it fell 55-60 units to the floor; and nothing creates brush entities
(doors, `func_brush`), the virtual terrain or any game logic, so whatever props
rest on those has nothing under it. A clean census needs the server.

## 5. Cost

Measured with `Plat_FloatTime` around `IPhysicsEnvironment::Simulate(0.015)`:

| | avg / step | max / step |
|---|---:|---:|
| scenario, 4 bodies (runs 3, 5) | 0.05-0.08 ms | 0.3-1.1 ms |
| `physicsall`, 178 bodies + 296 static props, cycle 1 | 1.24 ms | 46.0 ms (tick 1, 109 awake) |
| `physicsall`, later cycles | 0.6-1.0 ms | 15-25 ms |

The first tick of `physicsall` is the expensive one (46 ms; ticks 2 and 3 are
4.2 and 4.1 ms with 109 awake): every awake prop's first contacts at once.

Load-time costs: world collide `VCollideLoad(swap=true)` 595-620 ms; one prop
`.phy` through `ByteswapPHY` + `VCollideLoad` 0.85-0.90 ms. The world load is
dominated, by reading the code, by `byte_swap_all`'s point de-duplication: a
linear search of an `IVP_U_BigVector` per triangle vertex (75,864 lookups into
up to 10,952 points). That is not instrumented and not changed; Valve only ever
ran this swap offline.

Memory: the platform's counter is coarse (8 MiB chunks). Largest free block
722 MiB before the world collide, 720 MiB after the environment and all
bodies, in both the scenario and `physicsall`.

## 6. Not verified

- **Real hardware**, for the smoke test itself (everything above is Cemu).
  The engine path's physics runs on the console.
- **Constraints, ragdolls** in the smoke test (multi-solid `.phy`: only solid
  0 of a model is created here; ragdolls on the engine path work, see the
  status note), **vehicles, shadow controllers** (the player's physics
  shadow: created on the engine path, ENGINE_BRINGUP §9.15, not examined here), **motion controllers, fluids** (the world's `fluid` blocks are
  skipped), **friction snapshots, collision events** (no handlers are set:
  vphysics' empty listener receives them), **save/restore**.
- **Virtual terrain** (displacement collision) and **MOPPs**.
- **Triggers and `IPhysicsCollision` queries** beyond `TraceBox` (no
  `TraceCollide`, no convex sweeps of props).
- **The IVP code paths this did not reach.** Only `byte_swap_all` and
  `ivu_float.hxx` were found and fixed; every other IVP source file compiled
  and ran without visible fault in these scenes, which is not the same as
  correct. The swap-first `#if` gates outside `byte_swap_all` (the per-structure
  `byte_swap()` bodies) were left as they are because they behave the same.
- **`physicsall`'s 45 movers**, individually (§4).
- **The world-load cost's cause** (§5).
- **mdlcache's `.phy` path.** *Done since:* `datacache/mdlcache.cpp` runs
  `StudioByteSwap::ByteswapPHY` before `VCollideLoad` (ENGINE_BRINGUP §9.15,
  item 3), so the engine path loads props' `.phy` through the cache. This test
  still calls `ByteswapPHY` itself.
