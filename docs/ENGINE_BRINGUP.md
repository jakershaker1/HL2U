# Bringing up the real engine: the measured distance

## Current state (2026-10-14)

This file is a running log: sections 1-8 are the original measurement (a link
probe built to fail), section 9 is the work that followed, in the order it
happened, and its older sections describe what was true *then*. Read this
block first; the sections it links to hold the evidence.

**What runs.** With the word `engine` in `sd:/wiiu/hl2u/hl2u_map.txt`
(for example `d1_trainstation_01 engine`), Valve's own engine runs on the
console: `Host_Init` returns (§9.14), `d1_trainstation_01` loads through
Valve's loader with a listen server and the local client (§9.15), the player
spawns (§9.15), the map's frames run (§9.16), scenes play and the train car is
on screen (§9.17), the intro hands over and the player walks with the pad
bound (§9.19, §9.20), vphysics runs for real (the turnstile turns, §9.21),
`save`/`load` work (§9.22), the level changes to `d1_trainstation_02` and
console commands reach the player (§9.26). Audio plays through an AX
`IAudioDevice` (docs/AUDIO.md; no MP3). The runs at §9.18, §9.21 and §9.26
report 60 frames a second under Cemu, at 1280x720 (docs/RENDERER.md §3.5).
Without the word, `main()` runs the port's own "default path" renderer
(docs/WORLD.md), kept for A/B comparisons. No run on real hardware is recorded
in these docs.

**The start-up sequence as it is now.** `engine_port/src/engine/engine_launcher.cpp`,
`appsystem_group.cpp` and `main.cpp` hold it.

1. `main()` brings up the platform (GX2/WHBGfx) and the *base* app system
   group: cvar system and filesystem. Its `PreInit` mounts the search paths by
   running Valve's `FileSystem_LoadSearchPaths` over the port's own
   `gameinfo.txt` (§9.7 for the two-group split, §9.10-§9.12 for the search
   paths).
2. `main()` reads `hl2u_map.txt`. If it contains `engine`, it loads the
   optional `padscript` and `cmdscript` test scripts and calls `HL2U_RunEngine`,
   which returns only when the engine does (§9.14, §9.20, §9.26).
3. `HL2U_RunEngine` appends `+mat_queue_mode 0` (or `2` with the map-file
   word `qms`; RENDERER.md §13), `+joystick 1` (§9.19) and `+map <name>`; switches
   to an 8 MiB fiber stack; and runs `CHL2UEngineGroup`, a child of the base
   group.
4. That group is Valve's launcher sequence: Create (`VCvarQuery001`, input,
   materials, datacache, studiorender, vphysics, vguimatsurface, vgui2,
   `CEngineAPI`), Connect, `PreInit` (`AllowThreading(false)`,
   `SetStartupInfo` with mod `hl2`, §9.18), Init, then `CEngineAPI::Run` ->
   `RunListenServer` -> `ModInit` -> `CModAppSystemGroup` (loads the client and
   server code linked into the image) -> `Sys_InitGame` -> `Host_Init` ->
   `CEngineAPI::MainLoop` (§9.14).
5. `stuffcmds` turns `+map` into the `map` command; the engine then does
   everything. Anything not Valve's is a `// HL2U:` or `__WIIU__` patch in the
   vendored tree.

**Where the bugs came from (the recurring families).**

- Big-endian bitfield order (GCC puts the first field in the high bits):
  `Voxel_t`, `CPrecacheUserData`, `dleaf_t` (§9.18), `float16`.
- Little-endian PC content read unswapped: BSP, `.phy`, `.ani`, `.vfe`, scenes,
  `.ain`, `.pcf`, captions, WAV/ADPCM, the LZMA id (§9.14-§9.26, docs/AUDIO.md).
- Three Cemu emulator faults, each with a workaround in the build: lost wakeup
  in `OSFastMutex`/`OSFastCond` (worked around by backing `CThreadEvent` with
  `OSEvent`, 2aaa6eb, §9.7); newlib `realloc` dropping a word (link wrap,
  §9.12); the recompiler losing a condition-register field
  (`-fno-gcse -fno-cse-follow-jumps`, docs/CEMU_RECOMPILER_CR_BUG.md); and
  PowerPC trap instructions hanging Cemu
  (`-fno-isolate-erroneous-paths-*`, 7877ca3, docs/AUDIO.md). When a fault shows
  only under a recompiler mode, rerun with `--force-interpreter` first
  (docs/TESTING.md §4).

**How it is tested.** `padscript` and `cmdscript` in `hl2u_map.txt`, `hl2u_mem`
for heap lines, four Cemu instances (docs/TESTING.md §4.1, §4.3).

**Open items** are in README.md ("Port status: the engine path"). The plan
table in §9.4 below is annotated with where each task ended up.

---

[WORLD.md](WORLD.md) §1 chose option **C** — a port-owned world module — over
option **A**, "compile `engine`, `client` and `server`, run `host`, type `map
d1_trainstation_01`", and priced A at "months" and "unreachable from here".
That price was an estimate. This document replaces it with a measurement.

The measurement is a CMake option, `HL2U_FULL_ENGINE`, that compiles the rest of
the vendored engine, both HL2 game DLLs, IVP/vphysics, studiorender, datacache
and soundsystem into static libraries, and a target `hl2u_linkprobe` that links
an empty `main()` against all of them with `--whole-archive`. **The probe is
built to fail.** Its undefined-reference list, and the duplicate definitions the
linker reports alongside it, are the numbers below.

Nothing here is linked into `hl2u`. The option defaults to OFF.

*(As written on 2026-09-19. Since §9.8 and §9.13 `hl2u` links the engine in every
configuration; `HL2U_FULL_ENGINE` now only adds the probe target and the
soundsystem. See the Current state block above.)*

---

## 1. What compiled

Everything in this section is a real compile — preprocess, codegen, assemble,
archive — not `-fsyntax-only`. It supersedes the syntax survey it was planned
from, which is cited per row because the survey is where the exclusion reasons
come from.

| target | sources | compiled | archive | survey it came from |
|---|---:|---:|---|---|
| `nilusr_engine` | 208 | **208** | 72 MB | engine survey: 253 attempted, 228 clean |
| `nilusr_engine_bootstrap` (unchanged) | 22 | **22** | 6.6 MB | — |
| `nilusr_game_client` | 487 | **487** | 330 MB | client survey: 512 resolved, 510 clean |
| `nilusr_game_server` (unchanged) | 553 | **553** | 365 MB | server survey: 553/553 clean |
| `nilusr_studiorender` | 11 | **11** | 11 MB | support survey: 11/11 clean |
| `nilusr_datacache` | 2 | **2** | 2.1 MB | support survey: 2/2 clean |
| `nilusr_soundsystem` | 4 | **4** | 364 KB | support survey: 4 of 7 clean |
| `nilusr_ivp` | 172 | **172** | 32 MB | support survey: 172/172 of the official set |
| `nilusr_vphysics` | 22 | **22** | 8.8 MB | support survey: 23 of 25 clean |
| **new this pass** | **906** | **906** | | |

1459 objects total across the nine archives, 906 of them newly compiled.

### 1.1 The physics source is now vendored

`engine_port/nilusr/ivp/` was an empty directory. The IVP/Havana source it
should hold was already pinned — `third_party/nilusr/.gitmodules` declares
`ivp` as a nested submodule at `nillerusr/source-physics`, commit
`47533475` — but had never been checked out into the tree the CMake build
actually reads (`vphysics.vpc`'s `$AdditionalIncludeDirectories` resolve
`$SRCDIR\ivp\...` to the vendored mirror, not to `third_party`).

481 files were copied in verbatim from the checked-out submodule.
`tools/sync_nilusr_vendor.ps1` was deliberately **not** used: it overwrites the
whole mirror.

184 of those files are `.cpp`/`.cxx`; the five `.vpc` projects in the tree
(`ivp_physics`, `ivp_compactbuilder`, `havana_constraints`, `hk_base`,
`hk_math`) declare 172 of them. The other 12 are orphaned demo and example code
that no upstream build target referenced either, and `nilusr_ivp` excludes them
by name with a reason each.

**No fix needed:** `ivp/ivp_compact_builder/ivp_surbuild_q12.cxx` is correct as-is.
The byte-swap helpers gate on `#ifdef __BIG_ENDIAN__` (line 46); GCC predefines
`__BIG_ENDIAN__ 1` on PowerPC, so the big-endian versions are selected, which
correctly make `LittleShort`/`LittleLong` perform byte-swaps (converting little-endian
file data to host order). The platform-name gates at lines 168 and 341 deliberately
distinguish two asset types: SUN/GEKKO use the `BigLong` identity path for assets
that were pre-swapped to big-endian, while every other big-endian host (including
Espresso) takes the `#else` path which calls `LittleLong` to swap little-endian
files — the right choice for Source's `.phy` files, which ship little-endian on disk.
(The Q12 builder is unused by vphysics anyway; Source ships pre-built compact ledges.)

### 1.2 The only vendored file edited

**`engine_port/nilusr/public/materialsystem/imesh.h`** — three preprocessor
conditions, 14 lines including comments.

`CVertexBuilder::FastVertex(const ModelVertexDX7_t&)`,
`CVertexBuilder::FastVertex(const ModelVertexDX8_t&)` and
`CVertexBuilder::Fast4VerticesSSE` each start with

```c
#if defined(__arm__) || defined(__aarch64__) || defined(PLATFORM_WINDOWS_PC64)
	FastVertexSSE( vertex );
#else
	... x86 MMX inline asm: movq / movntq / emms ...
```

PowerPC fell through to the MMX branch. This is exactly the class of failure a
syntax-only survey cannot see: GNU inline asm is an opaque string to the C++
front end, so `-fsyntax-only` accepts it and the *assembler* rejects it —
`Error: unrecognized opcode: 'movntq'`, 200+ times, in
`studiorender/r_studiodraw.cpp`. `__PPC__` was added to all three conditions,
joining the branch upstream's own ARM port already added, whose
`FastVertexSSE` body is `_mm_load_ps`/`_mm_stream_ps` — implemented for
PowerPC by devkitPPC's `xmmintrin.h` portability shim. (devkitPPC predefines
`__PPC__`/`_ARCH_PPC`, not `__powerpc__`; the first attempt used the latter and
changed nothing, which the assembler said again.)

`hl2u` was rebuilt after this edit and still links and converts to `.rpx`.

### 1.3 What was excluded, and why

Every exclusion is spelled out with its reason at the point of use in
`engine_port/CMakeLists.txt`. Summary:

| where | count | reason |
|---|---:|---|
| `engine/` | 19 | already compiled by `nilusr_engine_bootstrap`; kept there |
| `engine/gl_warp.cpp` | 1 | already compiled into `hl2u` itself by the world module |
| `engine/audio/` | 13 | SDL / DirectSound / winmm / XAudio2 / XMA / OpenAL / CoreAudio device backends, plus `snd_win.cpp`'s backend-selection `#error` and `snd_stubs.cpp`'s nonexistent include path |
| `engine/sys_getmodes.cpp`, `sys_mainwind.cpp` | 2 | window and video-mode plumbing; only `WIN32` and `USE_SDL` branches exist |
| `engine/cdll_engine_int.cpp`, `vgui_baseui_interface.cpp` | 2 | small Win32-only feature branches (`FlashWindowEx`, `IsIconic`) inside otherwise portable files |
| `engine/logofile_shared.cpp`, `sv_logofile.cpp`, `vgui_budgetfpspanel.cpp`, `voice_codecs/minimp3/mp3codecs.cpp` | 4 | incomplete vendoring — missing class declarations or headers that exist nowhere in the tree; these would not build on any platform |
| `engine/sv_rcon.cpp`, `sv_uploadgamestats.cpp`, `sv_steamauth.cpp`, 3 voice codecs | 6 | one-line fixes (`MSG_NOSIGNAL`, a missing `<arpa/inet.h>`, a Steam `#if`, an include path). Left untouched so the measurement is of unmodified source |
| `game/client/mumble.cpp` | 1 | `mmap` through `<sys/mman.h>`; a desktop voice-chat integration |
| `game/client/in_mouse.cpp` | 1 | calls `IVEngineClient::GetMouseDelta`, declared only `#if USE_SDL`, and its `#if` chain ends in a bare `#error`. Upstream assumes "not Windows" implies SDL |
| `game/client` replay / sixense / mp3player | 23 | `$Folder` conditionals that are false upstream. `vpc_parser.py` evaluates `[$TAG]` only on the line it is written on, so folder-level gates do not propagate — see §8 |
| `ivp/` | 12 | orphaned files in no `.vpc` project; two of them are also the only two files in the tree that do not compile |
| `soundsystem/` | 3 | Win32 `waveOut` device and its `mmreg.h` wave-format/ADPCM helpers; the port has `src/audio/snd_wiiu.cpp` |
| `vphysics/perftest`, `vphysics/traceperf` | 3 | separate benchmark `.vpc` projects, not the vphysics module |

No file was excluded because it was inconvenient; every entry above is either
another platform's code, another target's code, or source that does not exist.

---

## 2. The link probe

```
powerpc-eabi-g++ ... -o hl2u_linkprobe.elf main.o
  -Wl,--whole-archive
    libnilusr_engine.a libnilusr_engine_bootstrap.a
    libnilusr_game_client.a libnilusr_game_server.a
    libnilusr_studiorender.a libnilusr_datacache.a libnilusr_soundsystem.a
    libnilusr_vphysics.a libnilusr_ivp.a
    <the nine libraries already in HL2U_WHOLE_ARCHIVE_LIBS>
  -Wl,--no-whole-archive
    <the rest of hl2u's link line, in hl2u's order, tier0 last>
```

`--whole-archive` on the new libraries is what makes this a measurement rather
than a smoke test: it forces every object of every archive onto the link line,
so nothing is hidden by the linker simply not needing it.

Result:

| | count |
|---|---:|
| distinct undefined symbols | **436** |
| undefined reference sites | **2189** |
| distinct duplicate definitions | **1801** |
| duplicate-definition reports | **1964** |

Full output: `build_full/linkprobe_link.log` (6731 lines).

Two honesty notes about those numbers.

- **436 is a lower bound in one direction and an over-count in another.** Files
  excluded in §1.3 leave their symbols undefined here (that is most of the
  engine families below), so compiling them would remove some — while also
  adding whatever *they* reference. Conversely the linker resolves against the
  first definition it sees, so where a duplicate exists the reference is
  satisfied and never appears in this list.
- **This says nothing about running.** Every symbol resolving is necessary for
  `Host_Init` to exist. It is not remotely sufficient for it to work.

### 2.1 Undefined symbols by family

| family | distinct symbols | reference sites |
|---|---:|---:|
| `game/shared/choreo*.cpp` — scenes and VCDs | 97 | 484 |
| `common/netmessages.cpp` — the wire protocol | 64 | 357 |
| `engine/cdll_engine_int.cpp` — the client-DLL host | 23 | 292 |
| `particles/` — never compiled by any target | 44 | 185 |
| `vgui2/matsys_controls/` — only `matsyscontrols.cpp` is built | 60 | 139 |
| Steam (`engine/sv_steamauth.cpp`, `common/steamid.cpp`) | 16 | 125 |
| `dmxloader/` — never compiled by any target | 9 | 118 |
| `engine/vgui_baseui_interface.cpp` — `EngineVGui()` | 1 | 97 |
| `public/` displacement + collision sources | 32 | 79 |
| `engine/sys_getmodes.cpp` — `IVideoMode` | 3 | 68 |
| client files excluded from `nilusr_game_client` | 22 | 48 |
| `engine/sys_mainwind.cpp` — `IGame`, VCR hooks | 5 | 41 |
| `tier0/` sources not in the `nilusr_tier0` list | 7 | 37 |
| engine audio device backends | 7 | 36 |
| `public/` zip, lumpfiles, `blockingudpsocket` | 13 | 33 |
| `appframework/` — `CAppSystemGroup` | 11 | 18 |
| `engine/sv_rcon.cpp` | 9 | 13 |
| newlib/wut libc gaps | 5 | 7 |
| port objects that live outside any library | 3 | 6 |
| `engine/gl_warp.cpp` — in `hl2u`, not in a library | 3 | 4 |
| `mathlib/polyhedron.cpp` — excluded by name today | 2 | 2 |
| **total** | **436** | **2189** |

The shape of that table is the finding. **Fourteen of the twenty-one families
are "another vendored file that no CMake target compiles yet."** Together they
account for 305 of the 436 symbols. Not one of them is a Wii U problem: the
source is in the tree, it is not Windows-specific, and nothing has asked CMake
to build it.

The genuinely platform-shaped families are much smaller:

- **`IVideoMode` (3 symbols, 68 sites).** `sys_getmodes.cpp` is the window and
  video-mode module, and it has exactly two branches: `WIN32` and `USE_SDL`.
  This is the one place where "write new Wii U code" is the honest answer —
  `videomode->` is how the engine asks for the framebuffer, the screen size,
  mode changes, and the material-system restart. See §5.
- **`IGame`/window (5 symbols, 41 sites).** `game->` is the message-pump and
  window-ownership object. `sys_stubwind.cpp` — already in
  `nilusr_engine_bootstrap` — is upstream's leaner stand-in for exactly this
  and already compiles; it just does not define the `game` global the rest of
  the engine reaches for.
- **Audio device backends (7 symbols, 36 sites).** `g_AudioDevice`,
  `IAudioDevice::AutoDetectInit`, `SNDDMA_Shutdown`. The port already has an AX
  backend; this is an adapter, not a port.
- **newlib/wut gaps (5 symbols, 7 sites).** `alarm`, `getuid`, `getrusage`,
  `getpwuid`, `pthread_kill` — all in `tier0`, all in code paths (watchdog
  timer, user lookup, thread liveness probe) that a console does not need.
- **Steam (16 symbols, 125 sites).** `Steam3Server()` alone is 66 sites.
  `stub_steam/steam_api.cpp` already exists for gameui; the server's Steam3
  surface is larger and would want the same treatment.

### 2.2 The thirty largest individual symbols

| # | refs | symbol | family |
|---:|---:|---|---|
| 1 | 137 | `g_ClientDLL` | `cdll_engine_int.cpp` |
| 2 | 97 | `EngineVGui()` | `vgui_baseui_interface.cpp` |
| 3 | 66 | `Steam3Server()` | Steam |
| 4 | 65 | `videomode` | `sys_getmodes.cpp` |
| 5 | 65 | `g_pParticleSystemMgr` | `particles/` |
| 6 | 58 | `entitylist` | `cdll_engine_int.cpp` |
| 7 | 55 | `CDmxElement::LockForChanges(bool)` | `dmxloader/` |
| 8 | 45 | `CChoreoEvent::GetParameters()` | choreo |
| 9 | 33 | `CChoreoScene::GetTime()` | choreo |
| 10 | 31 | `CChoreoScene::GetNumActors()` | choreo |
| 11 | 30 | `game` | `sys_mainwind.cpp` |
| 12 | 30 | `engineClient` | `cdll_engine_int.cpp` |
| 13 | 28 | `vtable for NET_SetConVar` | `netmessages.cpp` |
| 14 | 28 | `CDmxElement::AddAttribute(char const*)` | `dmxloader/` |
| 15 | 28 | `CChoreoEvent::GetType()` | choreo |
| 16 | 27 | `g_AudioDevice` | audio backend |
| 17 | 26 | `vtable for NET_SignonState` | `netmessages.cpp` |
| 18 | 22 | `CParticleCollection::GetName() const` | `particles/` |
| 19 | 21 | `CDmxAttribute::AllocateDataMemory(DmAttributeType_t)` | `dmxloader/` |
| 20 | 20 | `vtable for NET_Tick` | `netmessages.cpp` |
| 21 | 19 | `g_pClientSidePrediction` | `cdll_engine_int.cpp` |
| 22 | 19 | `CDispUtilsHelper::VertIndexToInt(CVertIndex const&) const` | `public/` displacement |
| 23 | 18 | `g_ClockSpeedMillisecondsMultiplier` | `tier0/` |
| 24 | 17 | `vtable for NET_StringCmd` | `netmessages.cpp` |
| 25 | 16 | `CChoreoEvent::GetName()` | choreo |
| 26 | 15 | `vtable for MM_Checkpoint` | `netmessages.cpp` |
| 27 | 14 | `CChoreoEvent::GetStartTime()` | choreo |
| 28 | 13 | `CChoreoScene::ResetSimulation(bool, float, float)` | choreo |
| 29 | 12 | `vtable for MM_JoinResponse` | `netmessages.cpp` |
| 30 | 12 | `vtable for MM_ClientInfo` | `netmessages.cpp` |

`vtable for X` means the class's key function is not defined in any translation
unit on the link line — i.e. its `.cpp` is simply not compiled. All 64
`netmessages` entries are that: one uncompiled file,
`engine_port/nilusr/common/netmessages.cpp`.

### 2.3 What the port's existing code would satisfy

The probe does not link `hl2u`'s own objects, so the question "how much of this
does `engine_port/src/` already answer?" has to be asked separately. Taking the
strong (non-weak) definitions in every `hl2u.dir/*.o` and intersecting them
with the 436:

```
R_DrawSkyBox(float, int)   R_LoadSkys()   R_UnloadSkys()
dlclose   dlsym   __sync_bool_compare_and_swap_8   pthread_kill
```

**Seven of 436.** Three are `gl_warp.cpp`, which the port compiles into the
executable rather than into a library. Four are `platform/wiiu/` compat objects
that are likewise not in any archive — a link-line placement question, not
missing code.

That is the honest shape of it: the port's engine-facing code
(`src/engine/engine_client.cpp` and friends) implements *interfaces* the engine
also implements — `IVEngineClient`, `IEngineVGui`, `IGameUIFuncs`,
`IXboxSystem`, `IEngineSound`, `IMatchmaking` — for gameui's benefit. The real
engine's internals do not reach those through `CreateInterface`; they reach
`g_ClientDLL`, `EngineVGui()`, `videomode` and `entitylist` as globals. The
port's shims and the engine's internals do not meet.

### 2.4 Step 1 result (2026-09-18)

Section 5's step 1 — compile the vendored directories no CMake target built
yet — is done. Each addition below is a real static library (or, where noted,
an addition to one), added inside `if(HL2U_FULL_ENGINE)`, built and
re-measured with the same `hl2u_linkprobe` before moving to the next:

| directory | undefined before | undefined after | Δ symbols | sites before | sites after | Δ sites |
|---|---:|---:|---:|---:|---:|---:|
| `common/netmessages.cpp` | 436 | 372 | **-64** | 2189 | 1813 | -376 |
| `game/shared/choreo{actor,channel,event,scene}.cpp` | 372 | 275 | **-97** | 1813 | 1329 | -484 |
| `particles/` (9 of 10 files) | 275 | 245 | **-30** | 1329 | 1230 | -99 |
| `dmxloader/` | 245 | 228 | **-17** | 1230 | 1075 | -155 |
| `vgui2/matsys_controls/` (20 of 21 files) | 228 | 167 | **-61** | 1075 | 935 | -140 |
| `public/` displacement (4/5), zip, lumpfile, UDP | 167 | 123 | **-44** | 935 | 819 | -116 |
| `engine/sys_getmodes.cpp`\* | 123 | 121 | **-2** | 819 | 746 | -73 |
| `mathlib/polyhedron.cpp` + `tier0/{cpumonitoring,systeminformation}.cpp` | 121 | 116 | **-5** | 746 | 737 | -9 |
| **total** | **436** | **116** | **-320** | **2189** | **737** | **-1452** |

\* Not on step 1's original list. A second agent gave `sys_getmodes.cpp`
`__WIIU__` branches alongside its `WIN32`/`USE_SDL` ones (commit `7fbd382`);
once that landed, this pass dropped it from `nilusr_engine`'s exclusion list
rather than leave a file that compiles sitting in the excluded set. `-D__WIIU__`
is already in the global `CMAKE_CXX_FLAGS` (confirmed via `nilusr_tier0`'s
logged `WAF_CFLAGS` string), so no new define was needed.

Duplicate definitions did not move: **1801 distinct / 1964 reports**, before
and after every row above. Nothing added in this pass is `game/shared` or a
second copy of anything already on the link line — the number the doc's
section 3 is about is a section 2 problem, not a section 1 one.

**Every step but two removed less than its line-item estimate, and every step
added something back.** Section 5's estimates were symbol-family counts read
off the original 436; compiling the file that defines a family also compiles
whatever *that file itself calls*, and some of those calls land on symbols
that were not undefined before because nothing referenced them yet:

- `particles/` predicted 44/185; measured -30/-99. `particles.cpp` and
  `builtin_initializers.cpp` call into `dmxloader/` (not compiled until the
  next row, so those call sites stayed undefined and were counted against
  this step, not credited to it), and `particles.cpp` calls
  `AddBuiltInParticleForceGenerators()` — defined in
  `builtin_particle_forces.cpp`, which is excluded (see below) and stays
  undefined.
- `dmxloader/` predicted 9/118; measured -17/-155 — larger, not smaller,
  because `particles/` (added the row before) had already added call sites
  into it.
- `vgui2/matsys_controls/` (-61/-140) and `public/` displacement+net (-44/-116)
  landed close to their 60/139 and 45/112 estimates.
- `mathlib/polyhedron.cpp` + `tier0/` extras predicted 2+7=9; measured -5.
  `polyhedron.cpp` itself resolved clean, but compiling it was the first thing
  in this build to call `mathlib/randsse.cpp`'s `RandSIMD`/`NoiseSIMD`/
  `SeedRandSIMD`/`GetSIMDRandContext`/`ReleaseSIMDRandContext` — a file
  excluded from `nilusr_mathlib` since bring-up as "nothing built so far
  references [it]" (§1, `nilusr_mathlib` source list comment). Something
  finally does: **5 new symbols, 48 sites**, net against the 2 this step
  removed.

**New families that appeared, none of them present in the original 436:**

| family | symbols | sites | source |
|---|---:|---:|---|
| `mathlib/randsse.cpp` — SIMD RNG, uncompiled | 5 | 48 | newly referenced by `polyhedron.cpp`, not by anything compiled before it |
| `particles/builtin_particle_forces.cpp` — excluded (below) | 1 | 1 | `particles.cpp` calls `AddBuiltInParticleForceGenerators()` |
| `public/dispcoll.cpp` — excluded (below) | — | — | no undefined-symbol trace; `CDispCollTree` is simply not called yet by anything on the link line |
| `wiiu::getTVSize(int&, int&)` | 1 | 1 | port-only function `sys_getmodes.cpp` now calls; lives in `platform/wiiu/platform_wiiu.cpp`, which the probe does not link — the same link-line-placement gap §2.3 documents for `dlclose`/`dlsym`/`__sync_bool_compare_and_swap_8`/`pthread_kill`, one more instance of it |

Two files this pass touched were left out, and neither is a `__WIIU__`/PPC
question — both are recorded rather than fixed, the same way §1.3 records
`sv_rcon.cpp` and its neighbors:

- **`particles/builtin_particle_forces.cpp`.** `#include`s
  `"../common/blobulator/Physics/PhysParticle.h"`,
  `PhysParticleCache_inl.h` and `PhysTiler.h`. No `common/blobulator`
  directory exists anywhere in this tree (`find . -ipath '*blobulator*'`
  from the repo root: nothing, not even under `third_party`). The source was
  never vendored; no include-path fix makes this compile.
- **`public/dispcoll.cpp`.** One error, found with a standalone
  `-fsyntax-only` pass against `nilusr_public_disp`'s exact flags:
  `CDispCollTree::GetNodeIndexFromComponents` declares `int shift` in one
  `for`-loop's init-statement, then reuses the bare name `shift` in a second,
  later loop — relying on the pre-standard MSVC for-scope leak
  (`/Zc:forScope-`) where a `for`-loop's variable survives into the
  enclosing block. Standard C++ scopes it to the loop, so GCC rejects it —
  on any ISO-conformant compiler, x86 included. Not a Wii U problem.

No other vendored file needed a `__WIIU__`/`__PPC__` fix, or any fix, in this
pass. `mathlib/polyhedron.cpp` — excluded since bring-up with the reason
"real tier1 support, not a mathlib concern... revisit once tier1 gets its own
WiiU port pass" — turned out to already have that pass: the file needs
`<dlfcn.h>` through `tier1/interface.h`, and `platform/wiiu/compat/dlfcn.h`
has existed since bring-up. `nilusr_mathlib` itself just never had that
directory on its include path, because nothing else under `mathlib/` reaches
`tier1/interface.h`. Fixed by giving the one new library that compiles
`polyhedron.cpp` (`nilusr_mathlib_polyhedron`, kept separate from
`nilusr_mathlib` itself so this pass changes nothing `hl2u` links — see
`engine_port/CMakeLists.txt`) that one include directory, not by editing the
source.

**Family table, after this pass** (compare with §2.1's 436-symbol table;
families absent below were fully resolved):

| family | distinct symbols | reference sites |
|---|---:|---:|
| `engine/cdll_engine_int.cpp` — the client-DLL host | 21 | 266 |
| `engine/vgui_baseui_interface.cpp` — `EngineVGui()` | 1 | 90 |
| Steam (`sv_steamauth.cpp`, `common/steamid.cpp`) | 17 | 127 |
| client files excluded from `nilusr_game_client` (`in_mouse.cpp`, `mumble.cpp`, `mp3player.cpp`) | 22 | 50 |
| `engine/sys_mainwind.cpp` — `IGame`, VCR hooks | 5 | 42 |
| engine audio device backends | 6 | 32 |
| `mathlib/randsse.cpp` — SIMD RNG, uncompiled (new, see above) | 5 | 48 |
| `tier0/fasttimer.cpp` — clock-speed globals, still uncompiled | 4 | 30 |
| `engine/sv_rcon.cpp` | 9 | 13 |
| `appframework/` — `CAppSystemGroup` | 11 | 18 |
| newlib/wut libc gaps | 6 | 8 |
| port objects outside any library (`platform/wiiu/` compat, §2.3) | 3 | 6 |
| `engine/gl_warp.cpp` — in `hl2u`, not in a library | 3 | 4 |
| `particles/builtin_particle_forces.cpp` — excluded (above) | 1 | 1 |
| `public/dispcoll.cpp` — no trace, simply uncalled (above) | 0 | 0 |
| `wiiu::getTVSize` — port-only, not linked into the probe | 1 | 1 |
| **total** | **116** | **737** |

`mathlib/polyhedron.cpp` and `engine/sys_getmodes.cpp`'s `IVideoMode` family
are gone from this table entirely — both fully resolved. What is left is
almost exactly §2.1's "genuinely platform-shaped families" list minus
`IVideoMode`, plus the two-file `mathlib/randsse.cpp` and `tier0/fasttimer.cpp`
gaps this pass's own compiles surfaced. Section 5's step 2 (the
client/server shared-code policy) and step 3 (everything past
`IVideoMode`) are unchanged by this pass; the default `HL2U_FULL_ENGINE=OFF`
configure (§7's first `cmake` invocation, minus `-DHL2U_FULL_ENGINE=ON`) was
re-checked after this row and still succeeds.

### 2.5 Step 4 result (2026-09-18)

Section 5 is finished. Everything it lists — step 1's uncompiled directories,
step 2's client/server policy, step 3's `IVideoMode` and the ordered list
after it — is done, and the probe is one undefined symbol and fourteen
duplicate-definition reports away from linking. What is left is section 6,
which is not a link problem at all.

Two kinds of work landed. Six commits on this branch gave vendored files
`__WIIU__` branches and changed no CMake target (they are listed as "landed
before this pass" below); this pass is the CMake half of those, plus four
more families compiled, plus the two structural changes — the port's own
objects becoming libraries, and the game modules becoming symbol tables.

Every row below is a separate configure, build and link of `hl2u_linkprobe`,
measured the way section 7 describes.

| step | undefined | sites | duplicates | reports |
|---|---:|---:|---:|---:|
| 2.4, end of step 1 | 116 | 737 | 1801 | 1964 |
| baseline: the six source commits, no CMake change | 110 | 694 | 1799 | 1958 |
| **A** `cdll_engine_int`, `vgui_baseui_interface`, `sv_steamauth`, `steamid`, `SourceAppInfo`, `in_mouse`, `mumble`, `mp3player`, `in_touch` | 50 | 157 | 1800 | 1959 |
| **A2** `snd_win.cpp`, `basepresence.cpp`, `nilusr_soundsystem` off the line | 43 | 129 | 1789 | 1946 |
| **B** `randsse`+`ssenoise`, `fasttimer`, `sv_rcon`, `appframework` | 14 | 20 | 1789 | 1946 |
| **C** `hl2u_platform`, `hl2u_glwarp`, the libc shims | **1** | **1** | 1789 | 1946 |
| **D** `nilusr_public_shared` — the compile-once `public/` sources | 1 | 1 | 1758 | 1908 |
| **E** the two localised game modules | 1 | 1 | **13** | **14** |

The baseline row is worth its own line: the six source commits alone, with no
CMake change, already removed 6 symbols, 43 sites and 6 duplicate reports.
`sys_stubwind.cpp` now compiles non-empty under `__WIIU__` and supplies
`game`, the VCR globals and `VCR_EnterPausedState()` — the whole `IGame`
family — from a file that was already in `nilusr_engine_bootstrap`, and
`bd1f327`'s `CEngineBasePanel` rename took the `CBasePanel` reports with it.

#### What is left

**One undefined symbol, one reference site:**
`AddBuiltInParticleForceGenerators()`, called from
`particles/addbuiltin_ops.cpp`. Its definition is in
`particles/builtin_particle_forces.cpp`, which section 2.4 already recorded as
unbuildable: it includes `../common/blobulator/Physics/PhysParticle.h` and
two neighbours, and no `common/blobulator` directory exists anywhere in this
tree. Not a Wii U problem, and no include path fixes it — the source was
never vendored.

**Fourteen duplicate reports, thirteen distinct symbols** (the IVP one is
reported twice), none of them involving a game module, every one of them in a
class section 3.2 already described:

| symbols | pair | what it is |
|---|---|---|
| `studiohdr_t::{GetVirtualModel,FindModel,GetAnimBlock,GetAutoplayList}`, `virtualgroup_t::GetStudioHdr` | `engine/ModelInfo.cpp` vs `datacache/mdlcache.cpp` | section 3.3's four-way collision, now two-way: the client's and server's copies are private |
| `mstudiomodel_t::CacheVertexData` | `engine/l_studio.cpp` vs `studiorender` | same family |
| `physcollision` | `engine/cmodel_bsp.cpp` vs `vphysics` | a concrete engine singleton against a module's cached pointer of the same name — section 3.2's second row |
| `developer`, `cl_language`, `mat_debugalttab` | engine vs `datacache`, `vgui_surfacelib/linuxfont.cpp`, `cmaterialsystem.cpp` | engine-owned ConVars a module declares again — section 3.2's first row |
| `g_pSourceVR` | `engine/sys_dll2.cpp` vs `gameui` | **the whole of the engine-vs-gameui collision now.** `CBasePanel` went with `bd1f327`; `nm` over both archives, strong symbols only, finds zero others |
| `COM_GetModDirectory()` | `engine/common.cpp` vs `materialsystem/shadersystem.cpp` | see the compile-once note below |
| `IVP_Controller_Raycast_Airboat_Vector_of_Cores_1`'s constructor | `vphysics/physics_airboat.cpp` vs `ivp` | a container instantiated from `ivu_vector.hxx` in both modules |

**The 23 port-vs-engine collisions of section 3.5's second table still cannot
appear in the probe**, because `src/world/` and `src/engine/` are `hl2u`'s own
objects and not a library — the probe does not link them. Re-measured
directly with `nm` after this pass: still exactly 23, and the same 23. Moving
`gl_warp.cpp` out of the port's object set (step C) did not change that
intersection, because `nilusr_engine` never compiled `gl_warp.cpp` either.

#### Step A — the files bring-up step 4 unblocked

`cdll_engine_int.cpp` (266 sites), `vgui_baseui_interface.cpp` (90),
`sv_steamauth.cpp` and `audio/snd_win.cpp` came off `nilusr_engine`'s
exclusion list; `common/steamid.cpp` and `common/SourceAppInfo.cpp` joined it
unmodified (`engine.vpc` lists both, and nothing else in the tree defines
`CSteamID::Render`/`SetFromString` or `GetAppSteamAppId`/`GetAppModName` —
`stub_steam/steam_api.cpp`, which stays on `nilusr_gameui`'s line, supplies
the flat `SteamAPI_*` C functions only). `mumble.cpp`, `in_mouse.cpp` and
`mp3player.cpp` came off the client's `--exclude` list; `mp3player.cpp` had
compiled all along, its `$Folder "MP3" [$WIN32||$POSIX]` gate being true for
this build, so unlike the `replay/` and `sixense/` entries it was never a
folder-gate artefact.

Two client files no VPC-driven build of this tree can reach:

- **`game/client/in_touch.cpp`** is named explicitly in the target. This is
  **not** section 8's `$Folder` parser quirk: no `.vpc` anywhere under `game/`
  mentions `in_touch` at all, while the sibling `touch.cpp` **is** listed
  (`client_base.vpc:500`). The only build file that names it is nillerusr's
  own waf script, `game/client/wscript:72`, which prepends it
  unconditionally (`source = [ 'in_touch.cpp' ]`) before appending the
  VPC-derived list. The upstream fork added `touch.cpp` to the vpc and
  `in_touch.cpp` only to the wscript. It is not optional: `input.h:139`
  declares `CInput::TouchMove` and `in_main.cpp:951` calls it with no `#if`
  around either.
- **`game/client/basepresence.cpp`** comes back by adding `POSIX` to
  `tools/vpc_sources.py`'s `game/client` define list — the one platform tag
  that file's own header note says is deliberately absent. Measured: with
  `POSIX` defined the resolved list grows by exactly one file and loses none,
  because `client_base.vpc:422` gates `basepresence.cpp [$WIN32||$POSIX]`. It
  is the only definition of `IPresence *presence`, which
  `cdll_client_int.cpp` dereferences five times through `ipresence.h`'s
  unconditional `extern`.

**`nilusr_soundsystem` came off the probe's link line**, and that is a
finding rather than a convenience. `soundsystem/` is Source's standalone
`soundsystem.dll` for the tools (Hammer, Faceposer); the engine's own audio
is `engine/audio/`, which `nilusr_engine` compiles. Measured with `nm` across
every `build_full` archive: of the 116 external symbols
`libnilusr_soundsystem.a` defines, 64 are defined nowhere else, and **not one
of those 64 appears in any other archive's undefined list**. The 52 it shares
are duplicates of `engine/audio`'s own `CAudioMixerWave` family — section 3's
12 engine-vs-soundsystem reports. Its two outstanding undefined symbols,
`Audio_CreateWaveDevice()` and `Audio_CreateMemoryWave()`, are referenced
only from its own `soundsystem.cpp` and `snd_audio_source.cpp`. It is still a
compiled target; it is simply not part of the image being measured.

#### Step B — the last four uncompiled families

| target | what | note |
|---|---|---|
| `nilusr_mathlib_simd` (new) | `mathlib/randsse.cpp`, `mathlib/ssenoise.cpp` — 5 symbols, 48 sites | `nilusr_mathlib` excluded them as "nothing built so far references" them; section 2.4's `polyhedron.cpp` row is where that expired. They compile **untouched**: their SSE intrinsics route through `common/sse2c.h`, the same portable stand-in `sse.cpp`/`powsse.cpp`/`sseconst.cpp` already build against. `simdvectormatrix.cpp`, the third name in that comment, also compiles clean and is still not built — nothing references `CSIMDVectorMatrix` |
| `nilusr_tier0_extra` | `+ tier0/fasttimer.cpp` — 4 symbols, 30 sites | needed a real fix, below |
| `nilusr_engine` | `+ engine/sv_rcon.cpp` — 9 symbols, 13 sites | one missing name, below |
| `nilusr_appframework` (new) | `appframework/AppSystemGroup.cpp`, `appframework/posixapp.cpp` — 11 symbols | both compile unmodified. `appframework.vpc`'s other sources are `[$WIN32]`/`[$SDL]`/`[$OSXALL]`; its `public/filesystem_init.cpp` is deliberately not repeated. `posixapp.cpp` defines `AppMain`, not `main()`, so it can share a link line with the probe's own `main()`. Whether the port should ever *run* under a `CAppSystemGroup` is section 6's question and is not decided by compiling this |

#### Step C — the port's own objects were never in a library

`dlclose`, `dlsym`, `__sync_bool_compare_and_swap_8`, `pthread_kill`,
`wiiu::getTVSize` and `gl_warp.cpp`'s `R_DrawSkyBox`/`R_LoadSkys`/
`R_UnloadSkys` have been undefined in every measurement since the first, for
one reason: `hl2u` compiled them into the executable and the probe had
nowhere to get them. Section 2.3 counted this as "port objects that live
outside any library" and called it a link-line-placement question. It was.

- **`hl2u_platform`** (new, static) holds every `platform/wiiu/*.cpp`, and
  both `hl2u` and `hl2u_linkprobe` link it. It is **first** in
  `HL2U_WHOLE_ARCHIVE_LIBS`, for two reasons beyond that list's usual one
  (although `inputsystem_wiiu.cpp` does register `IInputSystem`, so the usual
  one applies too). `tls_wiiu.cpp` defines
  `__syscall_tls_create/set/get/delete`, which libsysbase resolves as **weak
  references** — nothing references them strongly, so an ordinary archive
  link would not pull that object in at all, the weak references would
  resolve to zero, and tier0's thread-local `g_nThreadID` would kill the
  process before `main()` with `Error("Out of thread local storage!")`: the
  README's TLS failure, reintroduced silently. And being first keeps these
  objects as close as possible to where they were — at the front of the link
  line, as `hl2u`'s own sources — which on this toolchain is what decides
  constructor order, `.ctors` being walked backward. tier0 stays last, which
  is the invariant the README's `init_priority` note actually depends on.
- **`hl2u_glwarp`** (new, static) is `nilusr/engine/gl_warp.cpp` with `hl2u`'s
  own include set verbatim, so the flags it has always had are the flags it
  still has. Not whole-archived: it registers no interface and every symbol
  in it is referenced by name.
- **`platform/wiiu/libc_compat_wiiu.cpp`** (new) is the POSIX entry points
  newlib declares but never defines — the companion to
  `pthread_compat_wiiu.cpp`, written to the same rule. `alarm` (tier0's
  watchdog; Cafe OS has no signal delivery, so an expiring alarm could not
  call anything), `getuid` + `getpwuid` (`host_phonehome`'s user lookup;
  there is no user database, and the NNID is not a uid), `getrusage`
  (`baseserver`'s CPU-percentage stat; no per-process accounting exists, and
  reporting wall clock as CPU time would be worse than reporting nothing — it
  fails, which is the branch Valve's caller already handles) and `futimes`
  (`XUnzip` stamping an extracted file's mtime; it reports success, because
  `TUnzip::Unzip` treats a failure as a failed extraction and the content is
  correct). Each names a facility this console genuinely lacks.

`hl2u` was rebuilt in `build_full` after the move and still links and
converts to `.rpx`. Audited on the resulting `hl2u.elf`:
`__syscall_tls_create/set/get/delete` are present, the README's
`grep '_reg$'` interface audit still shows 37 registrations with no duplicate
string, and `dlclose`/`dlsym`/`pthread_kill`/`wiiu::getTVSize` are still in
the image. The libc shims are **not**, which is correct — `wut.specs` links
with `--gc-sections` and nothing the shipping image calls reaches them.

#### Step D — the compile-once `public/` sources

`nilusr_public_shared` is section 3.5's "compile once" row, built. Every file
in it is a `public/` source that several `.vpc` projects list by `$File`
because on PC each of those projects is a separate DLL with its own symbol
table. The copies are identical; the duplicate the linker reports is the DLL
layout showing through.

| source | was compiled by | what it is |
|---|---|---|
| `filesystem_init.cpp` | `nilusr_engine_bootstrap` **and** `nilusr_vgui2` | 33 reports — the largest non-game pair in the log |
| `filesystem_helpers.cpp` | `engine_bootstrap`, `materialsystem`, both game DLLs | `ParseFileInternal`, four copies |
| `networkvar.cpp` | `engine_bootstrap`, both game DLLs | `g_bUseNetworkVars`, three copies |
| `dt_recv.cpp`, `sentence.cpp` | the game client only | but `engine.vpc` lists both (`:265`, `:334`), and the engine's `RecvProp`/`RecvTable`/`CSentence` references were being satisfied out of the client archive |
| `collisionutils.cpp`, `dt_send.cpp`, `registry.cpp`, `dt_utlvector_common.cpp`, `interpolatortypes.cpp` | the game DLLs | found by step E, below |

Placing the target needed measurement, not taste: `nm` says its consumers are
`appframework`, `engine`, `engine_bootstrap`, `game_client`,
`matsys_controls`, `vgui_controls` and `vphysics`, while it needs only
`tier0`, `tier1` and `mathlib` — so it goes after the vgui archives and
before the tier stack. Put ahead of `vgui_controls`, where it first went, and
`AnimationController.o`'s `ParseFileInternal` calls do not resolve.

Two rows of section 3.5's resolution table are **not** `public/` sources and
stay duplicated, reported rather than fixed: `COM_GetModDirectory` is
`engine/common.cpp` against `game/shared/achievementmgr.cpp` and
`materialsystem/shadersystem.cpp`, and the `player_info_s` datamap is emitted
from a `DECLARE_DATADESC` in a header by `engine/host.cpp` and
`game/client/cdll_client_int.cpp`. Neither has a single file to move.

#### Step E — the module boundary

Section 3.5's option B2, exactly as its "The CMake shape this implies"
paragraph describes: per game target an `add_custom_command` running
`${CMAKE_LINKER} -r --whole-archive <archive>` into `<name>_partial.o` and
then `${CMAKE_OBJCOPY} --keep-global-symbols=<name>_exports.txt` into
`<name>_module.o`, with an `add_custom_target` to sequence it. The probe
links the two module objects instead of the two archives, and neither is in a
`--whole-archive` group any more — an object file is always fully linked, so
the interface-registering static constructors cannot be dropped.
`nilusr_choreoobjects` is named explicitly now that it no longer arrives as
the game targets' dependency.

**1946 duplicate reports become 14.** Both module objects report zero defined
external symbols.

Three things this pass learned that section 3.5 could not have.

1. **Both exports lists are empty, and that is measured.** Take every symbol
   a module defines, intersect with every undefined reference in the rest of
   the image, subtract everything another module also defines: nothing is
   left. Section 3.5 predicted thirteen survivors and said they would go away
   once the `public/` sources were compiled once. They did — and localising
   for the first time turned up **thirty-seven more of exactly the same
   kind**, invisible until then because the linker had been resolving them
   silently against whichever game archive it reached first.
   `collisionutils.cpp` (29 symbols: `IsPointInBox`, the
   `IntersectRayWithOBB` and `IsBoxIntersectingRay` families — wanted by the
   engine *and* by `nilusr_public_disp`), `dt_send.cpp` (`SendProp`,
   `SendTable`, `g_StandardSendProxies` — the exact mirror of `dt_recv.cpp`,
   wanted by the engine), `registry.cpp` (the `IRegistry *registry` global,
   wanted by the engine and the bootstrap), `dt_utlvector_common.cpp`
   (`AllocateStringHelper`) and `interpolatortypes.cpp` (wanted by
   `nilusr_choreoobjects`) all joined `nilusr_public_shared`, and the lists
   went to nothing. B1's "37 renamed symbols are still referenced under their
   old name by other libraries" (section 3.5) was the same population seen
   from the other side; localisation turns it into a link error instead of a
   silent rebind, which is the whole argument for B2 in one measurement.
2. **`public/client_class.cpp` is the one section 3.5 got wrong in the other
   direction.** It listed `g_pClientClassHead` as a required export; since
   step A the engine defines its own in `cdll_engine_int.cpp:1669`, so the
   client's copy is simply private — which is what PC has: two `ClientClass`
   lists, with `ClientDLL_GetAllClasses()` preferring the client's through
   `g_ClientDLL`. It stays in the client module and is **not** in
   `nilusr_public_shared`, where a third definition would be a new permanent
   duplicate.
3. **A comment-only exports file does not work.** binutils ignores
   `--keep-global-symbols` entirely when the parsed list is empty
   (`objcopy.c` gates the localise on
   `htab_elements (keepglobal_specific_htab) != 0`), so section 3.5's "the
   `--keep-global-symbols` file reduces to a comment" would have left the
   boundary unenforced with the build still reporting success. Verified both
   ways on one object: 31 externals in, 31 out with a comment-only file, 0
   out with one name in it. Each exports file therefore carries a single name
   that nothing defines, `__hl2u_module_exports_nothing`, with the reason
   written above it. The audit that catches a regression here is
   docs/TESTING.md section 9.

   `rand` is the one symbol the export measurement flags that must **not** be
   exported: `common/randoverride.cpp` defines it, `mathlib` and `vstdlib`
   reference it, but they mean newlib's — which is what they already get,
   since `hl2u` does not link the game archives at all.

#### Vendored files edited in this pass

Two, both with `// HL2U:` comments, neither deleting or reordering anything.

- **`tier0/fasttimer.cpp`** (2 hunks, 20 lines). This is not a compile fix.
  `g_ClockSpeed` has to be the rate of the counter `CCycleCount::Sample()`
  reads, and on PowerPC `Plat_Rdtsc()` (`platform.h`) reads the time-base
  register with `mftbu`/`mftb`, which on Espresso advances at the bus clock /
  4 — about 62.16 MHz — not at the 1.243125 GHz core clock
  `cpu_posix.cpp`'s `CalculateCPUFreq()` returns. Left uncorrected, every
  `CFastTimer` duration reads twenty times short. The fix sets
  `g_ClockSpeed = OSTimerClockSpeed` (coreinit's
  `OSGetSystemInfo()->busClockSpeed / 4`) immediately after — and exactly
  parallel to — Valve's own `if ( IsX360() ) g_ClockSpeed /= 64L;`, which is
  the same correction for the same reason on the same architecture.
- **`engine/sv_rcon.cpp`** (1 hunk, 8 lines). Its section 1.3 exclusion note
  was right that `MSG_NOSIGNAL` was the blocker and understated how little
  else was wrong: compiled against `nilusr_engine`'s exact flags, that name is
  the file's **only** error. Every socket facility it uses — `<sys/socket.h>`,
  `<netinet/in.h>`, `<netinet/tcp.h>`, `<sys/ioctl.h>`,
  `send`/`recv`/`close`/`ioctl` — comes from wut's nsysnet unchanged and
  needed no addition to `platform/wiiu/compat`. `__WIIU__` now joins `OSX` on
  the file's own `#define MSG_NOSIGNAL 0` line; `0` is correct here for the
  same reason it is on OSX and Win32, the flag only suppressing SIGPIPE,
  which Cafe OS does not raise.

Landed before this pass and used by it, for the record:
`engine/cdll_engine_int.cpp` (776209f), `engine/vgui_baseui_interface.cpp`
(592bf0b), `engine/sys_stubwind.cpp` (abd3f66), `engine/sv_steamauth.cpp`
(ea85ef0), `game/client/in_mouse.cpp` and `mumble.cpp` (aa6bb2e),
`engine/vgui_basepanel.*` (bd1f327), `engine/audio/snd_win.cpp` and
`voice.cpp` (05a390e).

#### A measurement-hygiene note

One duplicate-count reading in this pass was wrong by a factor of seven, and
it is worth writing down because nothing about it looked wrong. An
incremental build reported 11578 distinct duplicates against 1799 the run
before. The cause was not the change under test:
`libnilusr_game_client.a` contained **978 members, 487 of them twice** —
CMake's Makefile generator had not run its `cmake_clean_target` step, and
`ar qc` appends to an existing archive rather than truncating it, so a
rebuild that added four source files re-appended all 487 old objects
alongside the 491 new ones. The archive had grown from 348 MB to 694 MB. The
tell is a report whose two sides name the *same* object of the *same*
archive:

```
libnilusr_game_client.a(activitylist.o): in function `ActivityList_Init()':
  multiple definition of `ActivityList_Init()';
  libnilusr_game_client.a(activitylist.o): first defined here
```

Before trusting any duplicate count, check:

```sh
for a in build_full/engine_port/libnilusr_*.a; do
  powerpc-eabi-ar t "$a" | sort | uniq -d | grep -q . && echo "STALE: $a"
done
```

Deleting the archive and rebuilding that one target fixes it.

#### Configure check

The default `HL2U_FULL_ENGINE=OFF` configure (§7's first `cmake` invocation,
minus `-DHL2U_FULL_ENGINE=ON`) was re-run in a scratch directory after every
step above and still succeeds. It matters more this pass than last: step C
moved `platform/wiiu/*.cpp` and `gl_warp.cpp` out of `hl2u`'s own source list
and into libraries defined inside the `HL2U_USE_VENDORED_NILUSR` block, and
step D changed what `nilusr_materialsystem`, `nilusr_vgui2` and
`nilusr_engine_bootstrap` compile — all of it on the shipping target's link
line. (`find_package(Python3)` needs `-DPython3_EXECUTABLE=` passed
explicitly in the devkitPro MSYS2 shell, as §7 already notes.)

---

## 3. Duplicate definitions

1801 distinct symbols are defined more than once on the probe's link line, in
1964 reports. Re-parsing `build_full/linkprobe_link.log` with the linker's
line-wrapping accounted for (the archive of the *second* definition is printed
on the preceding `ld.exe:` line, so a naive grep attributes a fifth of the
reports to the wrong pair) gives:

| first defined in | duplicated by | reports |
|---|---|---:|
| `nilusr_game_client` | `nilusr_game_server` | 1789 |
| `nilusr_engine_bootstrap` | `nilusr_vgui2` | 33 |
| `nilusr_engine` | `nilusr_game_client` | 26 |
| `nilusr_game_client` | `nilusr_soundemitter` | 26 |
| `nilusr_engine` | `nilusr_game_server` | 16 |
| `nilusr_game_client` | `nilusr_gameui` | 15 |
| `nilusr_engine_bootstrap` | `nilusr_game_client` | 12 |
| `nilusr_engine` | `nilusr_soundsystem` | 12 |
| `nilusr_engine_bootstrap` | `nilusr_game_server` | 7 |
| `nilusr_engine` | `nilusr_datacache` | 5 |
| `nilusr_game_client` | `nilusr_materialsystem` | 4 |
| (13 more pairs) | | 19 |

24 pairs, 1964 reports.

Three groups matter and they are answered separately below: client vs server
(§3.1, 1789), engine vs a game DLL (§3.2, 61), and the port's own objects vs
the engine (§3.3, 23, invisible to the probe). §3.4 covers the collisions the
linker cannot see at all. §3.5 is the decision.

### 3.1 client vs server — 91% of the total, and not a bug

1789 of the 1964 reports are `game/shared` compiled twice: once with
`GAME_DLL`, once with `CLIENT_DLL`. Upstream those land in two separate
modules with separate symbol tables, and never meet. Here they do.

The linker reports 1706 distinct demangled names. Intersecting the *strong
global* definitions of the two archives with `powerpc-eabi-nm` — which is the
mangled-name view the tools actually operate on — gives **1804**; the two
numbers differ because `ld` stops reporting a name once it has resolved it and
because several names have more than one mangling (constructor and destructor
variants).

Most of `game/shared` is genuinely two different classes (`CBaseEntity` vs
`C_BaseEntity`), which the `#if`-heavy shared headers rename apart — those do
*not* collide. What collides is everything the shared code spells the same way
in both builds. By client object:

| object | symbols |
|---|---:|
| `saverestore.o` | 137 |
| `bone_setup.o` | 130 |
| `gamemovement.o` | 85 |
| `studio.o` | 73 |
| `collisionproperty.o` | 63 |
| `util_shared.o` | 63 |
| `soundenvelope.o` | 62 |
| `baseachievement.o` | 61 |
| `hl2_gamerules.o` | 60 |
| `base_playeranimstate.o` | 54 |

### 3.2 engine vs game DLLs — 61 symbols

`engine`/`engine_bootstrap` against `game_client`/`game_server`: 26 + 16 + 12 +
7 = 61 reports. They are not all one thing. Itemised from the probe log:

| kind | symbols |
|---|---|
| ConVars the engine owns | `sv_cheats`, `developer`, `sv_alternateticks`, `sv_autosave`, `sv_maxreplay`, `sv_unlockedchapters`, `sv_noclipduringpause`, `skill`, `closecaption`, `mat_wireframe`, `mat_fullbright`, `mat_hdr_level`, `mat_colorcorrection`, `r_decals`, `r_drawmodeldecals`, `r_visualizetraces`, `r_flashlightdepthtexture`, `r_DrawBeams`, `building_cubemaps` |
| engine singletons vs the game's cached pointer of the same name | `modelinfo`, `modelrender`, `physcollision` |
| engine-owned globals the game also defines | `g_pSharedChangeInfo`, `g_bInCommentaryMode`, `g_bTextMode`, `g_pSourceVR`, `g_bUseNetworkVars` |
| `public/` sources compiled into every module | `COM_GetModDirectory()` (`common.cpp`), `ParseFileInternal` (`filesystem_helpers.cpp`), `g_bUseNetworkVars` (`networkvar.cpp`), the `player_info_s` datamap (4 symbols) |
| the five `studiohdr_t` accessors + `virtualgroup_t::GetStudioHdr` | see §3.3 — these are a *four*-way collision |
| `CBaseEdict::GetChangeAccessor()` (2 manglings) | `engine/pr_edict.cpp` vs `game/server/gameinterface.cpp` |
| **two different classes with the same name** | `CBasePanel` — `engine/vgui_basepanel.cpp` and `game/client/vgui_basepanel.cpp` define unrelated classes; 6 reports (ctor, 3 dtor variants, `OnTick`) |

Upstream each DLL declares its own copy of a ConVar it shares by *name*
through the cvar system; `ConVar_Register` links the duplicates by name into
one `ICvar`, and it does that on PC too, because `client.dll` and
`server.dll` both register into vstdlib's single list. **The duplicate-name
path is normal Source behaviour and is not the problem here.** The problem is
that the *storage* collides first, and the linker catches it.

`CBasePanel` is the one entry in this table that is a correctness hazard rather
than a link error: whichever definition wins, the other module's constructor
writes the wrong vtable into an object of the wrong size.

### 3.3 The port's world module vs the real engine — 23 symbols

These do not appear in the probe's output, because the probe does not link
`hl2u`'s objects. Re-measured for this pass by intersecting the strong
definitions in `build/engine_port/CMakeFiles/hl2u.dir/*.o` (22 objects, 399
strong globals) against every `build_full` archive — **exactly 23**, unchanged:

| symbol(s) | port | vendored engine |
|---|---|---|
| `host_state`, `CCommonHostState::SetWorldModel` | `src/world/bsp_load.cpp` | `engine/host.cpp` (in `nilusr_engine_bootstrap` today) |
| `materialSortInfoArray` | `src/world/bsp_load.cpp` | `engine/matsys_interface.cpp` |
| `g_CurrentViewOrigin/Forward/Right/Up` | `src/world/sky_draw.cpp` | `engine/gl_draw.cpp` |
| `mat_loadtextures` | `src/world/sky_draw.cpp` | `engine/modelloader.cpp` |
| `dheader_t`/`lump_t` byteswap datamaps (6 symbols) | `src/world/bsp_swap.cpp` | `engine/modelloader.cpp` |
| `studiohdr_t::GetVirtualModel/FindModel/GetAnimBlock/GetAutoplayList`, `virtualgroup_t::GetStudioHdr` | `src/world/studio_glue.cpp` | `engine/ModelInfo.cpp`, `game/{client,server}/studio_shared.cpp`, **and** `datacache/mdlcache.cpp` |
| `vgui_nav_lock`, `vgui_nav_lock_default_button` | `src/engine/engine_vgui.cpp` | `engine/vgui_basepanel.cpp` |

The `studiohdr_t` row is the interesting one. `engine_port/CMakeLists.txt`
already has a comment explaining why `tier3/studiohdrstub.cpp` is deliberately
not compiled: it routes all four `studiohdr_t` accessors through `g_pMDLCache`,
and "this port has no datacache, so `g_pMDLCache` is NULL". With
`nilusr_datacache` in the build that premise expires — `mdlcache.cpp` supplies
the real implementations, and `src/world/studio_glue.cpp` becomes the thing to
delete rather than the thing to keep. It is the clearest example of a port-owned
file whose whole reason for existing is a module that is now one CMake target
away.

### 3.4 Interface-registration collisions

These are invisible to the linker: `EXPOSE_SINGLE_INTERFACE_GLOBALVAR` creates
a file-local static, so two modules registering the same version *string* is a
silent runtime coin-flip, resolved by static-initialiser order —
`InterfaceReg` prepends and `CreateInterface` returns the first match.
Six interfaces are registered twice once the full engine is on the line:

| interface / version string | port | vendored engine | engine file compiled today? |
|---|---|---|---|
| `IEngineSound` / `IENGINESOUND_CLIENT_INTERFACE_VERSION` | `src/engine/engine_misc.cpp` | `engine/EngineSoundClient.cpp` | **yes** |
| `IMatchmaking` / `VENGINE_MATCHMAKING_VERSION` | `src/engine/engine_misc.cpp` | `engine/matchmakingshared.cpp` | **yes** |
| `IXboxSystem` / `XBOXSYSTEM_INTERFACE_VERSION` | `src/engine/engine_misc.cpp` | `engine/xboxsystem.cpp` | **yes** |
| `IGameUIFuncs` / `VENGINE_GAMEUIFUNCS_VERSION` | `src/engine/engine_misc.cpp` | `engine/sys_dll2.cpp` | **yes** (bootstrap) |
| `IVEngineClient` / `VENGINE_CLIENT_INTERFACE_VERSION` | `src/engine/engine_client.cpp` | `engine/cdll_engine_int.cpp` | no |
| `IEngineVGui` / `VENGINE_VGUI_VERSION` | `src/engine/engine_vgui.cpp` | `engine/vgui_baseui_interface.cpp` | no |

The four marked "yes" are live collisions the moment `nilusr_engine` joins
`hl2u`'s link line, with no diagnostic of any kind. The README's audit —
`powerpc-eabi-nm -C hl2u.elf | grep '_reg$' | sort` — does not catch these,
because the registration symbols are per-translation-unit statics with distinct
mangled names; only the strings collide. An audit that reads the string
arguments is worth writing before the first combined link.

One measured detail that constrains §3.5: `libnilusr_game_client.a` does not
define `CreateInterface` at all — `powerpc-eabi-nm` over every `build_full`
archive finds exactly one definition, `tier1 00000000 T CreateInterface`. On PC
each module links its own copy of `tier1/interface.cpp`; here there is one copy
of tier1, therefore **one**
`InterfaceReg::s_pInterfaceRegs` list and **one** `CreateInterface` shared by
the engine, both game DLLs, gameui and materialsystem. Whatever the module
boundary becomes, the registration list stays global, and the table above stays
a real problem.

### 3.5 Decision

Three candidates were on the table. All three were measured rather than argued.
Everything below is reproducible from
`build_full/linkprobe_link.log` and the archives in `build_full/engine_port/`;
the Cemu work was done in a scratch tree outside the repo.

#### A. Real dynamic modules (RPL) — works, and is not affordable yet

This devkitPro install **does** ship the machinery: `/c/devkitPro/cmake/Platform/CafeOS.cmake`
defines `wut_create_rpl`, `wut_add_exports` and `wut_link_rpl`, and
`$DEVKITPRO/tools/bin/{elf2rpl,rplexportgen,rplimportgen}` exist. A spike was
built from scratch (a `.rpx` plus three `.rpl`s) and run under Cemu 2.6.

**What worked.**

- An `.rpl` sitting next to the `.rpx` in a title's `code/` directory loads,
  both when the `.rpx` imports it statically and at runtime through
  `OSDynLoad_Acquire` with nothing referencing it:
  `Loaded module 'hello' with checksum 0x0812e320`.
- `OSDynLoad_FindExport` resolves both function and data exports, and calling
  through them works. The RPL has its own data segment: the spike's exported
  `CreateInterface` increments the RPL's `g_HelloCounter`, and reading the
  exported variable afterwards shows the increment —
  `B: FindExport(DATA g_HelloCounter) err=0x00000000 p=000000001001BC2C val=0x1235`.
- **An `.rpl` can import symbols from another module by mangled C++ name**,
  including a plain function, a non-static member function and an object
  reached through an accessor:
  `[RPX-tier0] Msg: hello from inside the RPL, through the RPX's Msg()` and
  `[RPX-tier0] CCvar::RegisterConVar("sv_cheats") in the RPX`.
- **Source's interface machinery works unchanged inside an RPL.** A C++
  translation unit using an `EXPOSE_SINGLE_INTERFACE_GLOBALVAR`-shaped macro,
  put in an archive and pulled onto the RPL's link line with
  `-Wl,--whole-archive`, registers from its static constructors at load time
  and is found through the RPL's exported `CreateInterface`:
  `[IFACE-RPL] static ctor registered "ServerGameDLL005"`,
  `CreateInterface("ServerGameDLL005"): 2 entries on this RPL's s_pInterfaceRegs`,
  `[SPIKE13] DLLInit() through the RPL vtable -> 0xD11`. `--whole-archive`
  behaves exactly as it does in the `.rpx` today.

**What did not work, and why A is not the answer for this step.**

1. **The `.rpx` cannot export.** Giving the main executable an `.fexports`
   section — which is what "tier0 and tier1 stay in the image and the game
   modules import them" requires — is not a working configuration under Cemu
   2.6. With no module importing from it, Cemu itself dies:
   `Exception 0xc0000005 at 0x7ff63171d183(+0x2cd183) in module Cemu.exe`, with
   the guest's `Default Core 1` thread entry pointing into Cemu's HLE stub
   range (`Ent 00e00340`) instead of the RPX. With an importer present it runs,
   but the RPX silently loses its C heap: `[SPIKE13] RPX-local malloc = 0000000000000000`,
   against `RPX-local malloc = 00000000100193C0` in the identical build with the
   export section removed. So tier0/tier1/vstdlib cannot stay in the image and
   be imported; they would each have to become RPLs of their own, and the `.rpx`
   would shrink to a launcher.
2. **wut's RPL entry point is broken in this install.** `libwut.a(crt0_rpl.o)`'s
   `__rpl_start` stores LR at `20(r1)` and then returns with
   `addi r1,r1,16 ; blr` and no `mtlr` — so `blr` jumps back to the instruction
   after its own `bl rpl_entry` and spins forever, growing the stack by 16 bytes
   a turn. Every RPL built with this toolchain hangs the instant its entry
   point returns; the first four spike runs all died there, after `rpl_entry`
   had printed. Two instructions (`lwz r0,20(r1) ; mtlr r0`) before the
   `addi`/`blr` fix it — the spike carries a replacement `__rpl_start` doing
   exactly that, and every positive result above is from a build carrying it.
   This is worth knowing independently of the decision: **nothing in this
   devkitPro install has ever successfully run an RPL.**
3. **Load path.** In Cemu's standalone mode ("Launching executable in
   standalone mode due to incorrect layout or missing meta files") no
   `OSDynLoad_Acquire` succeeds from anywhere — not by bare name, not by
   `/vol/content/...`, not from the SD card:
   `OSDynLoad_Acquire("fs:/vol/external01/wiiu/hl2u_spike/hello.rpl") -> err=0xFFFCFFE9 mod=0000000000000000`
   (eight paths tried). It only works once the tree is a real title with
   `meta/meta.xml`, `code/app.xml` and `code/cos.xml`, and the `.rpl` is in
   `code/`. HL2U ships a `.wuhb`, which carries exactly one `.rpx` and a content
   folder — so route A also changes how the port is packaged and launched.
4. **Every cross-module symbol must be enumerated by hand.** `rplexportgen`
   and `rplimportgen` take a flat `.def` list of literal (mangled) names. There
   is no "export everything" and no tooling in the tree to generate one. For
   scale: tier0 has 314 strong globals, vstdlib 119, tier1 965, mathlib 290,
   `vgui_controls` 3024. The client archive alone makes 1518 distinct
   references it cannot satisfy internally. And the 8019 weak/COMDAT symbols in
   the client (template and inline instantiations) cannot be exported
   meaningfully at all — each module gets its own copy, as it does on PC.

**Honest summary of A:** the mechanism is real and it does what Source needs —
separate images, separate globals, `CreateInterface` per module, `Sys_LoadModule`
becomes a genuine load. Two of the four obstacles are Cemu-shaped and hardware
*might* differ: the RPX-export crash and heap loss are almost certainly emulator
bugs (real Cafe OS RPXs are RPLs with a different type field and the loader does
process their exports), and Cemu's standalone mode is Cemu's own invention. The
other two are not: wut's entry-point bug is in the toolchain, and the hand-written
`.def` files are a permanent maintenance surface. None of this can be verified on
hardware from here. **A is the right long-term shape and the wrong thing to spend
bring-up step 2 on.**

#### C. One authoritative `game/shared` — incoherent, and the code says so

A listen-server-only build where `game/shared` is compiled once cannot be built,
for a reason that has nothing to do with taste:

- `game/shared/predictable_entity.h:162-188` makes `BEGIN_NETWORK_TABLE` expand
  to `BEGIN_RECV_TABLE` under `CLIENT_DLL` and to `BEGIN_SEND_TABLE` otherwise,
  and `IMPLEMENT_NETWORKCLASS_ALIASED(X, DT_X)` to
  `IMPLEMENT_CLIENTCLASS(C_X, DT_X, CX)` versus `IMPLEMENT_SERVERCLASS(CX, DT_X)`.
  A single compilation produces the RecvTable **or** the SendTable, never both.
  There are 149 `IMPLEMENT_NETWORKCLASS_ALIASED` sites across 146 files in
  `game/shared` and 159 `BEGIN_NETWORK_TABLE`/`BEGIN_NETWORK_TABLE_NOBASE`
  blocks in its `.cpp` files.
- Both halves are needed even with one player. The engine compiles
  `dt_send_eng.o` *and* `dt_recv_eng.o`, and a listen server still serialises
  through `NET_SendLoopPacket` (`engine/net_ws.cpp:846`) — the loopback carries
  real packets, not shared pointers.
- `game/shared/shared_classnames.h:17` is `#define CBaseEntity C_BaseEntity`
  under `CLIENT_DLL`, plus the same for `CBaseCombatCharacter`, `CBaseAnimating`
  and `CBasePlayer`, and five more headers alias `CBaseCombatWeapon` and
  `CBaseAnimatingOverlay`. The two compilations are two different class
  hierarchies that happen to share source text.
- The scale of the divergence: 1839 `CLIENT_DLL` preprocessor conditions across
  354 files in `game/shared`, 216 `GAME_DLL` ones, and 294
  `BEGIN_PREDICTION_DATA`/`DEFINE_PRED_FIELD` sites that exist only so the
  client can re-run the server's movement code against its own copy of the state.

The 1789 duplicates are not "the same code compiled twice". They are 1789 names
that happen to be spelled the same in two different programs. **C is rejected.**

#### B. Give each game module a symbol table — chosen

Keep one static image. Make `game/client` and `game/server` two disjoint symbol
namespaces, which is exactly what two DLLs give you on PC, and do it with the
linker instead of with a source rewrite.

Two variants were measured on a copy of `build_full/engine_port/libnilusr_game_client.a`
(345.8 MB, 487 members, copied to scratch; `build_full/` was not written to).

**B1, renaming.** Generate the collision list from `nm` rather than from the
link log — `ld` prints demangled names and `objcopy` needs mangled ones — giving
1804 symbols, and `powerpc-eabi-objcopy --redefine-syms=... client.a client_renamed.a`.
It works: 7.2 s, and afterwards **0** strong symbols are defined in both archives
and **0** renamed references dangle. But it is the wrong tool:

- **37 of the renamed symbols are still referenced under their old name by
  other libraries** — `IsPointInBox`, `IntersectRayWithOBB`, `IsBoxIntersectingRay`,
  `COM_GetModDirectory`, the `GetLanguage*` family — from `engine`, `gameui` and
  `vgui2`. Those references silently rebind to the *server's* copy. Renaming
  converts a linker error into a coin flip.
- **28 are three-way** (engine + client + server), including all five
  `studiohdr_t` accessors, `developer`, `engine`, `enginesound`, `matchmaking`,
  `g_bUseNetworkVars` and `mat_hdr_tonemapscale`. Renaming one side does not
  address §3.2 at all.
- The list is a snapshot of today's collisions, so it has to be regenerated
  every time a source file is added, and a name that is single-definition today
  and double-definition tomorrow reintroduces the collision silently. A
  whitelist of what a module *may* export does not have that failure mode.

**B2, localisation — the chosen mechanism.** A DLL does not rename its private
symbols; it simply does not export them. The static-link equivalent is a partial
link followed by a whitelist:

```sh
powerpc-eabi-ld  -r --whole-archive libnilusr_game_client.a -o client_partial.o
powerpc-eabi-objcopy --keep-global-symbols=client_exports.txt \
                     client_partial.o client_module.o
```

Measured on the same copy: 1.7 s for the partial link, 0.9 s for the localise,
and the result is one 320 MB relocatable object with

| | before | after |
|---|---:|---:|
| strong global symbols | 12534 | **13** |
| weak/COMDAT global symbols | 8019 | **0** |
| undefined references | 4434 | 1518 |
| strong collisions with `libnilusr_game_server.a` | 1804 | **0** |
| collisions with **every** other `build_full` archive | — | **0** |
| dangling internal references | — | **0** |

(Doing the `objcopy` on the archive *without* the `ld -r` first does not work —
`--keep-global-symbols` localises per object file, so 2823 references between
members of the same archive dangle. The partial link is what makes it correct,
and it is also what makes `HL2U_WHOLE_ARCHIVE_LIBS` unnecessary for these two
targets: an object file is always fully included, so the interface-registering
static constructors can no longer be dropped.)

The interface machinery is untouched by this, because it never used global
symbols: `EXPOSE_SINGLE_INTERFACE_GLOBALVAR`'s `InterfaceReg` objects are
file-local statics whose constructors run from `.ctors` and register into the
single shared list (§3.4). `CreateInterface` itself lives in tier1 and stays
global. That is the whole boundary: **`Sys_GetFactory(SYS_STATIC_SELF_MODULE)`
returning the one global factory, with each game module contributing
registrations and exporting nothing else** — the same shape §5's
`Sys_LoadModule` note already describes, now enforced by the symbol table.

**What has to move.** The 13 symbols that survive are not arbitrary: they are
the only client-archive symbols any other module references *and* no other
module provides.

| symbol | source | referenced by |
|---|---|---|
| `RecvProp::RecvProp()`, `RecvTable::RecvTable/~RecvTable` | `public/dt_recv.cpp` | `engine` |
| `g_pClientClassHead` | `public/client_class.cpp` | `engine` |
| `CSentence` (8 methods) | `public/sentence.cpp` | `engine` |

All three are `public/` sources that compile identically on both sides and are
duplicated into the game DLLs only because that is how VPC lays out a DLL
build. Compiled once into a small shared target and excluded from both game
targets, the client module's required export list becomes **empty**, and the
`--keep-global-symbols` file reduces to a comment.

**What B2 costs.**

- It does not make `Sys_LoadModule` real; the port keeps `SYS_STATIC_SELF_MODULE`.
- It does not reduce image size. Both `game/shared` compilations stay in the
  binary (the client archive is 330 MB of debug objects, the server 365 MB);
  §6's memory question is untouched and gets harder, not easier.
- Two `ConVar` objects named `sv_cheats` still construct and still both register.
  That is what PC does, and `CCvar::Connect` (README) already makes the
  duplicate-name path work — but it means 498 distinct ConVar names and 29
  ConCommand names from `game/shared` register twice, and any behaviour that
  depends on *which* object the console writes to is now decided by
  constructor order rather than by which DLL asked.
- It is a post-processing step outside the compiler's view. Anything that
  resolves symbols at runtime by name — which on this platform is nothing, but
  would include a future `OSDynLoad_FindExport` — stops seeing the module's
  internals.
- §3.4's interface-*string* collisions are completely untouched. They must be
  fixed by deleting the port's shims.

#### The CMake shape this implies

Described only; `engine_port/CMakeLists.txt` belongs to another change.

1. `nilusr_game_client` and `nilusr_game_server` stay ordinary `add_library(... STATIC)`
   targets. Each gains an `add_custom_command` that runs
   `${CMAKE_LINKER} -r --whole-archive $<TARGET_FILE:...>` into a
   `<name>_partial.o` and then `${CMAKE_OBJCOPY} --keep-global-symbols=<name>_exports.txt`
   into `<name>_module.o`, with an `add_custom_target` to sequence it.
2. `hl2u` links `<name>_module.o` (via `target_sources` on the generated object,
   or an `IMPORTED OBJECT` library) **instead of** the archive, and both targets
   come out of `HL2U_WHOLE_ARCHIVE_LIBS` — an object file needs no
   `--whole-archive`.
3. A new small target compiles `public/dt_recv.cpp`, `public/client_class.cpp`
   and `public/sentence.cpp` exactly once, and `tools/vpc_sources.py` excludes
   those three from both game manifests (its `--exclude` already hard-errors on
   a pattern that matches nothing, §8, which is what makes this safe).
4. The two `<name>_exports.txt` files start empty-but-for-a-comment once step 3
   lands, and are the one place where "this module is allowed to be visible"
   is written down.
5. A new check in `docs/TESTING.md`'s audit set: `powerpc-eabi-nm --extern-only
   <name>_module.o` must print only what its exports file lists. That is a
   cheap, exact regression test for the boundary — unlike the 1801-line link log.

#### Resolution table — the 61 engine-vs-game collisions

B2 removes all 61 as *link* errors, because after localisation the game modules
export nothing. The question that remains is which definition the engine's own
references bind to, and the answer is the same for every row: **the engine's**,
because the game's copy is now local to the game module.

| group | winner | what it means in practice |
|---|---|---|
| the 19 engine-owned ConVars (`sv_cheats`, `developer`, `mat_*`, `r_*`, `skill`, `closecaption`, …) | engine | the game keeps its own `ConVar` object, registers the same name, and gets linked to the engine's as a child by `ConVar_Register` — exactly the PC behaviour |
| `modelinfo`, `modelrender`, `physcollision` | engine | these are not the same type on both sides (a concrete engine singleton vs the game's `IVModelInfo*` filled from the factory). They must stay two objects; localisation is what lets them |
| `g_pSharedChangeInfo`, `g_bInCommentaryMode`, `g_bTextMode`, `g_pSourceVR` | engine | the game's copies become dead storage. Worth deleting later, harmless now |
| `COM_GetModDirectory`, `ParseFileInternal`, `g_bUseNetworkVars`, the `player_info_s` datamap | **compile once** | `public/` sources; the same fix as the three files in step 3 above. Leaving them duplicated is safe but pointless |
| the five `studiohdr_t` accessors + `virtualgroup_t::GetStudioHdr` | `engine/ModelInfo.cpp` | four-way (engine, client, server, datacache). The engine's is the one wired to `modelloader`; `datacache/mdlcache.cpp`'s and the game's become local copies |
| `CBaseEdict::GetChangeAccessor()` | engine (`pr_edict.cpp`) | the server's copy is an inline the engine also emits |
| `CBasePanel` | **engine's renamed to `CEngineBasePanel`** | three unrelated classes share this name, not two: `engine/vgui_basepanel.cpp`, `game/client/vgui_basepanel.cpp`, and `gameui/BasePanel.cpp`. Localisation (B2) resolves the engine/client pair — the client archive is partially linked and its `CBasePanel` symbols go private, so they stop colliding. `gameui`, like the engine, is linked whole-archive via `HL2U_WHOLE_ARCHIVE_LIBS` and is not localised, so `gameui`'s `CBasePanel` and the engine's still collide as GLOBAL symbols — measured: all three destructor variants (`D0`/`D1`/`D2`) are defined in both `libnilusr_gameui.a` and `libnilusr_engine.a`. Of that remaining pair the engine's is renamed, since it has fewer source references (4 files / 12 occurrences vs. `gameui`'s 8 files / 116) |

#### Resolution table — the 23 port-vs-engine collisions

Here the answer is not "localise"; the port's objects are `hl2u`'s own and have
no module boundary to hide behind. Each row is a deletion or a rename, and the
standing rule (prefer the vendored engine file over a port re-implementation)
decides all but one.

| symbols | winner | action |
|---|---|---|
| the five `studiohdr_t` accessors + `virtualgroup_t::GetStudioHdr` (`src/world/studio_glue.cpp`) | **engine** | delete `studio_glue.cpp`. Its stated reason for existing — "no datacache, so `g_pMDLCache` is NULL" — expires the moment `nilusr_datacache` is on the line. **Deferred (2026-09-28):** linking the datacache did not make it expire — §9.6 measures why and names the point where the deletion is forced |
| `host_state`, `CCommonHostState::SetWorldModel` (`src/world/bsp_load.cpp`) | **engine** (`host.cpp`) | the real `host_state` is what `Host_Init` drives; the port's must go when the world load moves to `modelloader.cpp` |
| `materialSortInfoArray` (`src/world/bsp_load.cpp`) | **engine** (`matsys_interface.cpp`) | same change, same file |
| `dheader_t`/`lump_t` byteswap datamaps, 6 symbols (`src/world/bsp_swap.cpp`) | **engine** (`modelloader.cpp`) | these are a deliberate verbatim copy (the comment in `bsp_swap.cpp` says so, because `bsplib.h` drags in the compile-tools world). With `modelloader.cpp` compiled, the copy is redundant — delete, do not rename |
| `g_CurrentViewOrigin/Forward/Right/Up`, `mat_loadtextures` (`src/world/sky_draw.cpp`) | **engine** (`gl_draw.cpp`, `modelloader.cpp`) | `sky_draw.cpp` is the port's re-implementation of `gl_warp.cpp`, which `hl2u` already compiles separately. Both go when the render path becomes `gl_rsurf.cpp`'s |
| `vgui_nav_lock`, `vgui_nav_lock_default_button` (`src/engine/engine_vgui.cpp`) | **engine** (`vgui_basepanel.cpp`) | the port's `engine_vgui.cpp` exists to host gameui; these two ConVars are the engine's and should simply be dropped from it |

Every row above points at the same file set: `src/world/` is the port-owned
world module that WORLD.md §1 always described as temporary, and the engine files
that replace it are now compiled. **None of the 23 needs a linker trick; all 23
need a deletion, gated on the corresponding engine file actually working.** That
is the honest reason this table is a plan and not a patch: `bsp_render.cpp` still
draws the world today and `gl_rsurf.cpp` has never run.

#### Prior art: Valve shipped a single-image build of this engine

`engine_port/nilusr/common/staticlink/system.h` is in the vendored tree, 544
lines, and it is Valve's own answer to exactly the problem section 3 is
about — written for the Xbox 360, where there are no DLLs at all.

Under `#if defined(_STATIC_LINKED)` it does two things. The first is a
`DynamicLibraryList`: a singly linked list of `(subsystem name,
CreateInterface)` pairs, populated from a static constructor by a
`PUBLISH_DLL_SUBSYSTEM()` macro that each module expands once against its own
`_SUBSYSTEM` define, so that code which expects to `dlopen` a sibling module
and call its exported `CreateInterface` gets a spoofed one instead. The
second is a block of **458 `MAKE_NAME_UNIQUE` renames** — `#define CBasePanel
MAKE_NAME_UNIQUE(CBasePanel)` at line 104 among them — that textually
suffix a colliding class or function name per translation unit before the
compiler ever sees it.

Two things follow from this being in the tree.

- **It is inactive in this build.** No target defines `_STATIC_LINKED`
  (`grep` over `engine_port/CMakeLists.txt` finds nothing), so every one of
  those 458 macros expands to nothing and the header's other half compiles to
  an empty list. Nothing above depended on it and nothing above was fighting
  it.
- **The port already has its first half.** `Sys_LoadModule` returning
  `SYS_STATIC_SELF_MODULE` and `Sys_GetFactory` mapping it to this image's
  own factory (README, "Porting notes") is the same idea with one entry
  instead of a list, and it works because — as section 3.4 measured — there
  is exactly one `CreateInterface` and one `InterfaceReg` list in this image
  anyway.

The half that is *not* reused is the renaming, and that is the whole of what
section 3.5 decided between. `MAKE_NAME_UNIQUE` is option B1 by another
name, and it carries B1's failure mode in its most concrete possible form: a
hand-maintained list of 458 names that has to be right, that says nothing
about the 1789 `game/shared` symbols this port collides on (Valve's list
predates none of them being a problem — on 360 the game DLLs were separate
`.xex` sections of the same build, with their own `_SUBSYSTEM`), and that
goes silently wrong the moment a name becomes a duplicate after the list was
written. B2 needed neither a list nor a source change and covered all 1789
automatically, which is why it was preferred.

None of that makes the header irrelevant. It is the proof that a single-image
build of this engine is something Valve shipped, not something this port is
inventing — and if `_SUBSYSTEM`-style per-module factories are ever wanted
(section 6's `CAppSystemGroup` question touches this), the machinery is
already vendored and only needs a define.

---

## 4. Reading the two numbers together

436 undefined symbols and 1801 duplicate definitions are not two instances of
the same problem, and the second is the harder one.

The 436 are mostly a build-system list: compile fourteen more directories and
most of them go away. The work is bounded and each step is independently
checkable.

The 1801 are an architecture question. Source is built as five or six shared
objects that each own their globals; this port is one static image. Every
`game/shared` file, every ConVar the engine and a game DLL both declare, and
every `studiohdr_t` accessor that each consumer supplies for itself, collides.
`HL2U_WHOLE_ARCHIVE_LIBS`, the `cmaterialsystem.cpp` `__DEVKITPPC__` guards on
the re-exported interface forwarders, and the `g_pShaderUtil` note in the README
are all prior instances of this same problem, solved one at a time. At the scale
of the full engine plus two game DLLs it needs a policy, not thirty more
one-offs.

---

## 5. Order of attack — all four steps are done (2026-09-18)

This section was written as a forecast, against the 436 undefined symbols of
§2.1, and it is kept below as written because the estimates are half the
record. Everything in it has landed. What actually happened to each step is
measured in §2.4 (step 1) and §2.5 (steps 2 to 4).

| step, as planned | state | measured in |
|---|---|---|
| **1.** Compile the modules that already exist (~305 symbols) | **done** — 436 undefined symbols to 116, across eight separately re-measured additions | §2.4 |
| **2.** Decide the client/server shared-code policy, then enforce it | **decided** — B2, one image with two symbol tables; option C, one authoritative `game/shared`, was measured and rejected — and now **enforced**: 1946 duplicate reports to 14 | §3.5, §2.5 step E |
| **3.** Write `IVideoMode` for GX2 (68 sites) | **done** — `sys_getmodes.cpp` carries `__WIIU__` branches alongside its `WIN32`/`USE_SDL` ones (`7fbd382`), and `IVideoMode` left the undefined table entirely | §2.4 |
| "then, in order" — `game`/`IGame` over `sys_stubwind.cpp` | **done** — that file now compiles non-empty under `__WIIU__` (`abd3f66`) and supplies `game`, the VCR globals and `VCR_EnterPausedState()` | §2.5, baseline row |
| — `cdll_engine_int.cpp` (266 sites) | **done** (`776209f` + the CMake half) | §2.5 step A |
| — `EngineVGui()` (90 sites) | **done** (`592bf0b` + the CMake half) | §2.5 step A |
| — an `IAudioDevice` over `src/audio/snd_wiiu.cpp` | **done differently** (`05a390e`): the engine selects `Audio_GetNullDevice()`, Valve's own headless fallback, **not** an adapter over the port's AX backend. It links; it makes no sound. The adapter is still owed | §2.5 step A |
| — a `stub_steam` expansion covering `CSteam3Server` | **done, and not as a stub** — `sv_steamauth.cpp` itself compiles now (`ea85ef0`), so `CSteam3Server` is Valve's | §2.5 step A |

The probe now fails on **one undefined symbol and fourteen duplicate
definitions**, down from 436 and 1801. The original text follows, then §5.1
replaces its last paragraph with what is actually left.

---

**1. Compile the modules that already exist.** `common/netmessages.cpp`,
`game/shared/choreo{actor,channel,event,scene}.cpp`, `particles/` (10 files),
`dmxloader/` (5), the rest of `vgui2/matsys_controls/` (20), `public/`'s
displacement, zip, lumpfile and UDP sources, `mathlib/polyhedron.cpp`, and the
`tier0/` files missing from `nilusr_tier0` (`cpumonitoring.cpp`,
`systeminformation.cpp`). ~305 symbols. No new code; the risk is that each new
directory brings its own undefined references, so re-run the probe after each.

**2. Decide the client/server shared-code policy, then enforce it.** The 1789
duplicates are not a bug to be fixed file by file. The likely answer for a
single-player console port is a listen-server build where one compilation of
`game/shared` is authoritative — but it is a decision, it changes what
`nilusr_game_client`/`nilusr_game_server` mean, and it should be made before any
more code is written against either.

**3. Write `IVideoMode` for GX2.** `sys_getmodes.cpp` has 18 `#if
WIN32`/`USE_SDL` sites and no third branch; `videomode->` is how the engine gets
its framebuffer, screen size, mode changes and material-system restarts. The
port already has all of that working in `main.cpp` and the GX2 backend — this
is re-expressing it behind Valve's interface, not new graphics work. 68 call
sites, and it is the gate on `Host_Init` doing anything visible.

Then, in order: `game`/`IGame` over the existing `sys_stubwind.cpp`;
`cdll_engine_int.cpp` (the client-DLL host — `g_ClientDLL`, `entitylist`,
`ClientDLL_*`, 292 sites) with its `FlashWindowEx` branch given a Wii U no-op;
`EngineVGui()`; an `IAudioDevice` over `src/audio/snd_wiiu.cpp`; and a
`stub_steam` expansion covering `CSteam3Server`.

Only after all of that does the *first* combined link attempt make sense, and at
that point §3.4's four silent interface collisions have to be resolved — by
deleting the port's shim, not by hoping about initialiser order.

### 5.1 What is actually left, in dependency order

That last paragraph is still the right shape and is still ahead of us. The
probe is not the combined link attempt: it links an empty `main()` against
every module, and `hl2u` links exactly what it linked before. Five things
stand between the two, and the first three are link work that can be finished
and measured without running anything.

#### 5.1.1 The one undefined symbol

`AddBuiltInParticleForceGenerators()`, one call site, from
`particles/addbuiltin_ops.cpp:29` inside
`CParticleSystemMgr::AddBuiltinSimulationOperators()`. Its definition is in
`particles/builtin_particle_forces.cpp`, which no target compiles because it
includes `../common/blobulator/Physics/PhysParticle.h`,
`PhysParticleCache_inl.h` and `PhysTiler.h`.

**Blobulator is not in this tree and it is not in the submodule either.**
`find . -ipath '*blobulator*'` from the repo root finds nothing, including
under `third_party/nilusr`, which is checked out at `ed8209cc`
(`1.16-110-ged8209cc`). So "vendor it from the submodule" is not an option
that exists; someone would have to find Valve's Blobulator source elsewhere
and vendor 30-odd files of fluid-surface tiling to get one function.

Two options, and they are not close:

1. **Stub the one function.** `AddBuiltInParticleForceGenerators()` registers
   the wind/attractor/drag force operators into the particle system's
   operator table. A `__WIIU__` definition that registers nothing costs one
   file and loses the builtin particle *forces* — not particles, not
   emitters, not renderers, all of which are in the nine files that do
   compile. Any `.pcf` that uses a force operator gets that operator missing
   by name, which the particle system already handles (it warns and skips).
2. **Vendor Blobulator.** Correct, and out of proportion: a multi-file
   third-party-shaped import to restore force operators that
   `d1_trainstation_01` does not obviously need, in a renderer that has never
   drawn a particle.

Recommendation: stub it, in a port-owned file, with the reason written down
and a pointer back here. This is the one thing on the list that must happen
before *anything* links.

#### 5.1.2 The fourteen duplicate definitions

All thirteen distinct symbols are vendored-library-against-vendored-library,
and every pair is two modules that upstream ships as separate DLLs. §3.5's B2
machinery — partial link with `ld -r --whole-archive`, then
`objcopy --keep-global-symbols=<exports>` — is exactly the tool for that, it
is already written as the `hl2u_add_game_module()` CMake function, and it
generalises: nothing in it is specific to `game/client` or `game/server`.

**Measured, and this is the finding that makes the recommendation easy:
`nilusr_datacache`, `nilusr_studiorender` and `nilusr_vphysics` would each
have to export nothing.** Taking every strong symbol each defines,
intersecting with every undefined reference in the rest of the image, and
subtracting everything another library also defines gives the empty set for
all three — the same test §2.5 step E ran on the game archives. Their
interfaces are reached by version string through `CreateInterface`, and
`g_pMDLCache`/`g_pStudioRender`/`g_pPhysicsCollision` are tier3 globals that
`ConnectTier3Libraries` fills at runtime, not link-time symbols.

| symbols | pair | resolution |
|---|---|---|
| `studiohdr_t::{GetVirtualModel,FindModel,GetAnimBlock,GetAutoplayList}`, `virtualgroup_t::GetStudioHdr` (5) | `engine/ModelInfo.cpp` vs `datacache/mdlcache.cpp` | **localise `nilusr_datacache`.** Both are real implementations, not a copy: the engine's route through `modelloader`, `mdlcache.cpp`'s through its own cache. They must stay two objects, and §3.3 already named the engine's as the one the engine should bind to |
| `developer` (1) | `engine/host.cpp` vs `datacache/datacache.cpp` | same change — an engine-owned ConVar `datacache.cpp` declares again |
| `mstudiomodel_t::CacheVertexData` (1) | `engine/l_studio.cpp` vs `studiorender/studiorendercontext.cpp` | **localise `nilusr_studiorender`.** Same shape: the vertex-data callback each module supplies for itself |
| `physcollision` (1) | `engine/cmodel_bsp.cpp` vs `vphysics/physics_collide.cpp` | **localise `nilusr_vphysics`.** §3.2's second row: a concrete engine singleton against a module's cached pointer of the same name. They are not the same type and must stay two objects |
| `IVP_Controller_Raycast_Airboat_Vector_of_Cores_1`'s constructor (1 symbol, reported twice) | `vphysics/physics_airboat.cpp` vs `ivp` | the same change covers it — a container macro-instantiated from `ivp/ivp_utility/ivu_vector.hxx` in two translation units with no COMDAT, so the vphysics copy simply goes private |

That is 10 of the 14 reports and 9 of the 13 distinct symbols, for three
`hl2u_add_game_module()` calls and three empty exports files.

The last four cannot be solved that way, because `nilusr_materialsystem`,
`nilusr_vgui_surfacelib` and `nilusr_gameui` are on `hl2u`'s link line and
other modules *do* reach into them by symbol. Each is one name:

| symbol | pair | resolution |
|---|---|---|
| `COM_GetModDirectory()` | `engine/common.cpp` vs `materialsystem/shadersystem.cpp` | **exclude one definition.** `shadersystem.cpp` carries its own copy of a function `engine/common.cpp` also defines and upstream's materialsystem.dll needs because it has no engine to ask. Here it does. Narrow `objcopy --localize-symbol=` on `nilusr_materialsystem`, or a `__WIIU__` guard on `shadersystem.cpp`'s copy — the first keeps the vendored file untouched and is the same tool at single-symbol granularity |
| `mat_debugalttab` | `engine/matsys_interface.cpp` vs `materialsystem/cmaterialsystem.cpp` | same, same archive, and the README already documents `cmaterialsystem.cpp` as the file where this port has had to `__DEVKITPPC__`-guard re-exported names before |
| `cl_language` | `engine/cl_main.cpp` vs `vgui_surfacelib/linuxfont.cpp` | same — the font backend reads the language ConVar and declares its own when there is no engine |
| `g_pSourceVR` | `engine/sys_dll2.cpp` vs `gameui/GameUI_Interface.cpp` | same, and this is now **the entire** engine-vs-gameui collision: `nm` over both archives, strong symbols only, finds no other. `CBasePanel` went with `bd1f327` |

For all four, the storage is what collides, not the behaviour: §3.2's point
stands that two `ConVar` objects with one name is normal Source and
`ConVar_Register` links them. Localising the non-owning copy makes the whole
of that library bind to the engine's object instead, which is closer to what
the code means than two objects were.

#### 5.1.3 The 23 port-vs-engine collisions

§3.5's second table. They cannot appear in the probe — `src/world/` and
`src/engine/` are `hl2u`'s own objects, not a library — and they become real
the instant `hl2u` links `nilusr_engine`. Re-measured with `nm` after this
pass: still exactly 23, still the same 23. None needs a linker trick; every
one is a deletion in `src/world/` or `src/engine/`, and every deletion is
gated on the engine file that replaces it actually working. That is not link
work, which is why it is third and not first.

#### 5.1.4 The first combined link attempt

Only after 5.1.1 to 5.1.3 does putting `nilusr_engine` and the two game
modules on `hl2u`'s own link line mean anything. At that point §3.4's four
silent interface-version collisions become live — `IEngineSound`,
`IMatchmaking`, `IXboxSystem` and `IGameUIFuncs` are registered by both
`src/engine/engine_misc.cpp` and a vendored engine file that compiles today,
with no diagnostic of any kind, resolved by static-initialiser order. They
have to be fixed by **deleting the port's shim**, not by reasoning about
constructor order. The audit that finds them reads the version *strings*
passed to `EXPOSE_SINGLE_INTERFACE_GLOBALVAR`, not the `_reg` symbol names
the README's existing check greps for, and it is worth writing before the
link rather than after.

#### 5.1.5 Everything in §6

None of the above makes anything run. §6 is unchanged and is the real
remainder: `CAppSystemGroup` or a deliberate decision not to have one (the
code compiles now — `nilusr_appframework` — which answers nothing about
whether `Host_Init` should run under it); `Host_Init`'s non-symbol
preconditions; `CEngineAPI::Run`/`Host_Frame` driving a frame instead of
`main.cpp`'s loop, which means the world render path becomes
`gl_rsurf.cpp`'s; vphysics and IVP executing their first instruction; the
entity system spawning `d1_trainstation_01`'s hundreds of entities; VPAD
input; and a memory budget nobody has drawn up. Linking really is the
smallest part of that list.

---

## 6. What "load `d1_trainstation_01` and walk" actually needs

Linking is the smallest part of this list.

- **A `CAppSystemGroup`, or a decision not to have one.** 11 undefined symbols
  today. `main.cpp` stands every system up by hand — cvar, filesystem,
  materialsystem, tier3, vgui, gameui, audio — in an order the README
  documents in detail because getting it wrong crashes before `main()`.
  `Host_Init` expects the app framework to have done that. Two hand-rolled
  startup sequences in one image is the kind of thing that works until it
  doesn't.
- **`Host_Init`'s own preconditions**, which are not symbols: a mounted
  filesystem (works), `gameinfo.txt` parsing (works), the client and server
  `CreateInterface` handshake (`Sys_LoadModule` returning
  `SYS_STATIC_SELF_MODULE` already makes this possible — untested at this
  scale), `NET_Init`, the string tables, and the datacache.
- **`CEngineAPI::Run`/`Host_Frame`** driving a frame instead of `main.cpp`'s
  loop. That means the world render path becomes `gl_rsurf.cpp`'s, not
  `src/world/bsp_render.cpp`'s — which is exactly what WORLD.md §1 designed
  for by building Valve's `worldbrushdata_t` rather than a port-owned
  structure, but it has never been exercised.
- **`vphysics` actually running.** It compiles (22 files) over an IVP that
  compiles (172 files). Neither has executed a single instruction on
  hardware. §1.1's `__BIG_ENDIAN__` finding is one identified byte-order bug
  in a library full of x86-era "portable" fallbacks, none of which a compile
  can check. Walking needs `CGameMovement` against real collision, which needs
  `vcollide_parse` reading real `.phy` data correctly.
- **The entity system.** `d1_trainstation_01` spawns hundreds of entities; the
  server DLL's 553 files exist to run them, and not one has been executed.
- **Input.** `in_mouse.cpp` is excluded and there is no VPAD mapping;
  `inputsystem_wiiu.cpp` is a stub that exists so `vguimatsurface` has
  something to dereference.
- **Memory.** The nine archives are 828 MB of debug objects. Stripped and
  linked that is much smaller, but HL2 on a 2 GB console with a 1 GB
  application partition is a budget nobody has drawn up yet.

The measured position: **906 files newly compile, 436 symbols short of a link,
1801 duplicate definitions short of a valid one, and every runtime question
still open.** WORLD.md's "months" was not wrong. It is now a list.

---

## 7. Reproducing this

```sh
# Configure (out of tree; the default build/ is someone else's)
cmake -S . -B build_full \
      -DCMAKE_TOOLCHAIN_FILE="$DEVKITPRO/cmake/WiiU.cmake" \
      -DWIIU_BUILD=ON -DHL2U_FULL_ENGINE=ON

# Build. This is ~900 new translation units; budget an hour at -j4.
cmake --build build_full -j4 --target hl2u_linkprobe   # expected to fail at the link

# The measurement
grep -o "undefined reference to \`[^']*'" <log> | sort -u | wc -l
grep -c "multiple definition of" <log>
```

`HL2U_LINKPROBE_ALLOW_MULTIPLE_DEFINITION=ON` adds
`-Wl,--allow-multiple-definition` for getting past a known set of collisions to
whatever is behind them. It is off by default on purpose: a duplicate
definition is a finding, and this probe exists to report findings.

If `find_package(Python3)` fails inside the devkitPro MSYS2 shell, pass
`-DPython3_EXECUTABLE=` explicitly; the VPC-derived source manifests for
`nilusr_game_server` and `nilusr_game_client` are generated at configure time by
`tools/vpc_sources.py`.

---

## 8. A tooling note

`tools/vpc_sources.py` grew a `game/client` project entry (`client_base.vpc` +
`client_hl2.vpc`) and an `--exclude` flag alongside the existing `game/server`
one. Two behaviours are worth knowing:

- An `--exclude` that matches nothing is a hard error. A silently-ineffective
  exclusion is exactly the failure this list exists to prevent, and the first
  version of this work had five of them (`replay/replaycamera.cpp` and friends
  did not match, because VPC spells the same file three different ways —
  `./mumble.cpp`, `replay/x.cpp`, `../../game/shared/y.cpp`). Matching is now
  against the resolved absolute path's tail.
- `vpc_parser.py` evaluates a `[$TAG]` conditional only on the line it is
  written on. A `$Folder "X" [$BUILD_REPLAY]` line is skipped, but its `{ ... }`
  block is still walked, so the files inside are collected regardless. That is
  why the 512 files the client VPC resolves to include 19 `replay/`, three
  `sixense/` and one `mp3player.cpp` that upstream does not build, and why
  `nilusr_game_client` names them in its exclusion list rather than trusting the
  parser.

---

## 2.6 The first full link (2026-09-19)

Section 2.5 left one undefined symbol and fourteen duplicate reports. Both
are gone. `hl2u_linkprobe` links — an empty `main()`, whole-archived against
the vendored engine, both game DLLs, and every other library section 1
through 2.5 brought onto the line, `-o hl2u_linkprobe.elf`, exit 0 — for the
first time since this measurement existed.

| step | undefined | duplicate reports | discarded-section errors |
|---|---:|---:|---:|
| §2.5 end (2026-09-18) | 1 | 14 | not measured\* |
| 1. compile `particles/builtin_particle_forces.cpp` for real | 0 | 14 | not measured\* |
| 2. localise `nilusr_datacache`/`studiorender`/`vphysics`, fix the weak-symbol side effect | 0 | 4 | 0 |
| 3. weaken the four single-symbol duplicates | **0** | **0** | **0** |

\* `discarded-section errors` is a category this pass discovered; §2.5's own
log already had 2148 of them (verified by grepping the log file that
measurement left on disk), but nobody had checked, because the 1 undefined
symbol and 14 duplicates were already enough to fail the link and stop
anyone from looking further. This section's own first re-run — before step
1 touched anything — reproduced exactly 1/14/2148, unchanged from the
committed baseline.

Full output of the final, clean build: `build_full/linkprobe_link.log` (61
lines — the whole log is now progress messages; grep for `undefined
reference`, `multiple definition` or `discarded section` and each returns
nothing).

### Step 1 — the one undefined symbol was never blocked by Blobulator

The recommendation on the table (§5.1.1, repeated in §2.4's exclusion
comment) was to stub `AddBuiltInParticleForceGenerators()` in a new
port-owned file, on the strength of "no `common/blobulator` directory
exists anywhere in this tree." That fact is true and was checked again
(`find . -ipath '*blobulator*'`: nothing). It does not mean what the
exclusion comment took it to mean.

`particles/builtin_particle_forces.cpp`'s three Blobulator `#include`s are
behind `#ifdef USE_BLOBULATOR`, and grepping the entire tree —
`engine_port/nilusr` included, every `.vpc`, every `wscript`, this
`CMakeLists.txt` before this pass — for `USE_BLOBULATOR` finds nothing that
defines it. Nillerusr's own `particles/wscript` compiles this exact file
with `defines = []`. The file's own second half makes the point moot even
if something did define it: `#undef USE_BLOBULATOR // TODO (Ilya): Must fix
this code` unconditionally disables the flag before the one class that
would need it, `C_OP_LennardJonesForce` — Valve's own comment, not this
port's. So the Blobulator-gated code is dead on every platform this file
has ever been compiled on, this port included, and
`AddBuiltInParticleForceGenerators()` itself is not inside any `#ifdef` —
it registers three real operators (`C_OP_RandomForce`,
`C_OP_TwistAroundAxis`, `C_OP_AttractToControlPoint`) unconditionally.

Verified rather than assumed: a standalone `-fsyntax-only` pass against
`nilusr_particles`'s exact flags (0 errors, 23 pre-existing `-Winvalid-offsetof`
warnings the neighbouring, already-compiling particle files also produce),
then a full compile to a real `.o`. `powerpc-eabi-nm` on that object shows
`_Z33AddBuiltInParticleForceGeneratorsv` defined (`T`, strong) and no
Lennard-Jones symbol of any kind.

**No stub exists, and none was written.** The task this pass started from
asked for one, with instructions to verify the particle system's
missing-operator handling first and say so if it turned out not to be
graceful. That verification was done anyway — `CParticleSystemDefinition::
ParseOperators()` (`particles/particles.cpp:448`), on a lookup miss, calls
`Warning( "Didn't find particle function %s\n", pOpName )` (suppressed
entirely if the whole operator list for that function type is empty, "don't
warn if no ops of that type defined (server)") and simply continues; it
never asserts or aborts — but it is not the mechanism in use here, because
nothing is missing. `nilusr_particles` now compiles ten of `particles.vpc`'s
ten files, not nine, and every builtin force `d1_trainstation_01`-class
content can reference resolves for real. The standing rule (keep-engine-1to1.md:
prefer vendored engine code over a port re-implementation) does not have an
exception case here; the premise for needing one was wrong.

`engine_port/CMakeLists.txt`'s `nilusr_particles` source list and comment
were updated accordingly; no vendored file was touched.

### Step 2 — three more libraries that export nothing, and a discarded-section bug the first two modules already had

§5.1.2's prediction was measured exactly: `nilusr_datacache`,
`nilusr_studiorender` and `nilusr_vphysics` each export nothing any other
module needs, by the identical test §2.5 step E ran on the two game
modules — take every strong symbol the archive defines, intersect with
every undefined reference in the rest of `build_full`'s archives, subtract
everything another archive also defines, and the result is empty for all
three. `hl2u_add_game_module()` — named for what it was first written for,
generalised exactly as §5.1.2 said it would — now also produces
`nilusr_datacache_module.o`, `nilusr_studiorender_module.o` and
`nilusr_vphysics_module.o`, linked into `hl2u_linkprobe` the same way as
the two game modules: as plain object files, outside any `--whole-archive`
group, never as the raw archive.

Three new exports files, same style as the two game modules' own,
committed at `engine_port/linkprobe/nilusr_datacache_exports.txt`,
`nilusr_studiorender_exports.txt`, `nilusr_vphysics_exports.txt`. All three
reduce to the same sentinel line the game modules' files use
(`__hl2u_module_exports_nothing`) for the same measured reason
(`--keep-global-symbols` ignores an empty list entirely — binutils gates
the localise on the parsed hash table being non-empty). Between them they
account for ten of the fourteen duplicate reports:

| symbol(s) | pair | resolved by localising |
|---|---|---|
| `studiohdr_t::{GetVirtualModel,FindModel,GetAnimBlock,GetAutoplayList}`, `virtualgroup_t::GetStudioHdr`, `developer` (6 reports) | `engine`/`engine_bootstrap` vs `datacache` | `nilusr_datacache` |
| `mstudiomodel_t::CacheVertexData` (1 report) | `engine` vs `studiorender` | `nilusr_studiorender` |
| `physcollision`, `IVP_Controller_Raycast_Airboat_Vector_of_Cores_1`'s ctor (reported twice) (3 reports) | `engine` vs `vphysics`; `vphysics` vs `ivp` | `nilusr_vphysics` |

`nilusr_matsys_controls` is the one archive in this file that links
`nilusr_studiorender` at all (`nilusr_datacache` and `nilusr_vphysics` have
no other consumer), and its own `target_link_libraries` call moved that one
edge from `PUBLIC` to `PRIVATE` so it cannot drag the raw, un-localised
archive back onto `hl2u_linkprobe`'s link line — `nilusr_matsys_controls`
has no consumer of its own, so nothing downstream loses anything.

**The weak-symbol bug.** Reaching 0 undefined / 0 duplicate reports for the
*first* time (with all five modules localised) did not produce a link.
`ld` still failed, on a class of error the log had never been read for:
"`X' referenced in section ... of A: defined in discarded section ... of
B" — thousands of them, every one naming a `*_module.o` on both sides.
Isolating it: `nm` on `nilusr_game_client_partial.o` (before objcopy) shows
`_ZN10CUtlMemoryIPciE4GrowEi` as `W` (weak); after `--keep-global-symbols`
it is `t` (local) in *both* `nilusr_game_client_module.o` and
`nilusr_game_server_module.o` independently. `--keep-global-symbols` does
not distinguish a weak (COMDAT/vague-linkage — template instantiations,
RTTI, key-function-less vtables) symbol from a strong one; it localises
anything not named in the exports file, and thousands of low-level
templates (`CUtlMemory<T>`, `CUtlVector<T>`, `CFmtStrN<N>`,
`CRefCounted1<T>`) are instantiated identically in every module. A weak
symbol's entire purpose is to let the *same* definition appear in more than
one translation unit and be folded into one, by name, across object files —
which needs that name to still be externally visible on both sides. Made
local independently in two different files, they are no longer, to the
linker, the same symbol, and `ld` discards one (by link order) while the
other file's own reference to its own copy resolves to nothing.

(Superseded in §9.13: keeping weak symbols global folds same-named but
different definitions across modules - gameui's `CGameUI` got the server
entity's vtable - so the modules are now partial-linked with
`--force-group-allocation` and keep nothing global.)

None of these weak duplicates were ever among the "multiple definition"
reports §3 catalogued — a weak duplicate has never been an error, which is
why the fix is to leave weak symbols alone rather than reconsider the
mechanism. `hl2u_add_game_module()` now runs `nm --extern-only
--defined-only` on the partial-linked object first, keeps every symbol
`nm` reports as weak (type `w`/`W`/`v`/`V`) global alongside the exports
file's own curated names, and only then applies
`--keep-global-symbols` to the combined list. This affects all five
modules the function produces, including the two from §2.5 step E — this
bug was already in `nilusr_game_client_module.o`/`nilusr_game_server_module.o`
before this pass touched anything, just never exposed, because the
undefined symbol and the other fourteen duplicates were already enough to
fail the link first.

One consequence worth recording for `docs/TESTING.md` section 9's audit: it
now sees every weak/COMDAT symbol `nm --extern-only` reports on a
`*_module.o`, not only the exports file's own names. That was always the
literal reading of "prints nothing this file does not list" if the file
were extended to include them; this comment is the record of why a
byte-for-byte match against the exports file alone would now be the wrong
check.

### Step 3 — the four single-symbol duplicates, and the fix that had to change twice

`COM_GetModDirectory()` (`engine/common.cpp`, compiled into
`nilusr_engine_bootstrap`, vs `materialsystem/shadersystem.cpp`),
`mat_debugalttab` (`engine/matsys_interface.cpp` vs
`materialsystem/cmaterialsystem.cpp`), `cl_language` (`engine/cl_main.cpp`
vs `vgui_surfacelib/linuxfont.cpp`) and `g_pSourceVR`
(`engine/sys_dll2.cpp` vs `gameui/GameUI_Interface.cpp`) are the four this
section's task handed down as decided in direction already — "the engine's
definition should generally win for engine-owned concepts" — and asked for
the per-symbol reasoning and an implementation. All four are the same
shape: a ConVar or a plain function the engine owns (`COM_` is the classic
Source common-utility namespace; `mat_debugalttab` is window/Alt-Tab state
`matsys_interface.cpp` owns; `cl_language` is client state
`cl_main.cpp` owns; `g_pSourceVR` is an engine-set VR hook
`sys_dll2.cpp` owns), duplicated defensively by a module that upstream
ships as a separate DLL with no engine to ask. All four are the *same*
concept on both sides, not two different things that share a name — so one
storage location should win, and it should be the engine's.

**First attempt: localise the non-owning copy, the same `objcopy` tool used
for step 2, applied in place with a POST_BUILD step instead of a separate
module object** (`nilusr_materialsystem`, `nilusr_vgui_surfacelib` and
`nilusr_gameui` cannot be swapped for a derived module object the way
`nilusr_datacache`/`studiorender`/`vphysics` were — `hl2u` itself links all
three directly, and materialsystem especially is a `PUBLIC`
`target_link_libraries` dependency of half a dozen other archives in this
file). This measured clean on `hl2u_linkprobe`: 0 duplicates, `.elf`
produced. It then broke `hl2u` itself, rebuilt in the same `build_full`
tree: `gameui/BasePanel.cpp`, `NewGameDialog.cpp` and
`SaveGameDialog_Xbox.cpp` all call `COM_GetModDirectory()`, and
`nilusr_engine_bootstrap` — the file that defines the engine's copy — is
"compile-only" (§1's own term for it): built, but never linked into `hl2u`.
`hl2u`'s universe had exactly one definition of `COM_GetModDirectory()`,
materialsystem's; localising it there did not choose between two
definitions, it deleted the only one `hl2u` could see. The "nothing outside
the pair references this" check run before trusting the localisation was
scoped to "every archive other than the three being edited" and missed
that `nilusr_gameui` — one of those three — is *also* a consumer of a
*different* one of the three.

**Second attempt, kept: `objcopy --weaken-symbols=<file>`, still applied in
place.** Weakening a symbol changes its binding without touching its
visibility: the definition is still there, still usable by anything that
needs it and nothing else provides — `hl2u`'s `gameui`, unaffected — but
when a strong definition of the same name is *also* on the link line, the
ordinary ELF rule (a weak symbol yields to a strong one, silently, the same
rule every C program linking against a libc weak default already relies
on) picks the strong one. In `hl2u_linkprobe`, where `nilusr_engine`'s
strong copies are on the line too, that is the engine's definition, exactly
as intended; in `hl2u`, where they are not, materialsystem's own weak copy
is what remains and gameui keeps working. Verified in the rebuilt `.elf`s
with `nm`: `hl2u.elf` shows all four names as weak (`V`/`W`) and present;
`hl2u_linkprobe.elf` shows exactly one strong (`T`/`B`) definition of each,
the engine's.

Weakening also removed a step localising needed: `nm -A` on
`libnilusr_gameui.a` shows `g_pSourceVR` defined in `GameUI_Interface.o`
*and* referenced as an undefined extern from two other members of the same
archive, `BasePanel.o` and `OptionsSubVideo.o` — exactly the intra-archive
cross-reference §3.5 warned `--keep-global-symbols` breaks if run without a
partial link first. Localising this archive correctly needed that partial
link (and, once merged into one object, re-wrapping the result as a
one-member `ar` archive, because a bare merged object linked twice — which
this one was, transitively, through several still-`PUBLIC` edges — self-
collides the way §2.5's own stale-archive tell describes, just produced by
this mechanism instead of a stale build). Weakening never removes a
definition, so `BasePanel.o` and `OptionsSubVideo.o`'s references keep
resolving through the ordinary archive-member mechanism unchanged, and
`objcopy` runs directly on the archive, in place, with no partial link and
no re-wrapping.

Three new files, `engine_port/linkprobe/nilusr_materialsystem_weaken.txt`,
`nilusr_vgui_surfacelib_weaken.txt`, `nilusr_gameui_weaken.txt` — deliberately
not named `*_exports.txt` like the module boundary's own files, because the
claim they make is the opposite kind ("must not win," not "may be
visible"). `engine_port/CMakeLists.txt`'s new `hl2u_weaken_symbols()`
function, gated inside `HL2U_FULL_ENGINE` like everything else this deep in
the file, attaches this as a `POST_BUILD` step on the three targets
themselves. `build/` never sets `HL2U_FULL_ENGINE`, so it never attaches
this, and `nilusr_materialsystem`/`nilusr_vgui_surfacelib`/`nilusr_gameui`
stay ordinary, untouched archives there.

### hl2u, rebuilt in build_full

Checked directly, not inferred: `cmake --build build_full --target hl2u`
after every change in this section, most importantly after the
weaken-instead-of-localise pivot. It links and converts to `.rpx`
(`Converting hl2u to .rpx format`, exit 0, `hl2u.rpx` present, 4.3 MB).
`build/` — the shipping configuration, `HL2U_FULL_ENGINE` off — was not
built or reconfigured by this pass at all; nothing in it depends on
anything the two `HL2U_FULL_ENGINE`-gated fixes above touch.

### What this does not mean

`hl2u_linkprobe` is an empty `main()`. Linking it proves every symbol the
vendored engine, both game DLLs and everything else on the line resolve to
exactly one definition each — a necessary condition for `Host_Init` to
exist as a single image, and, per §4, the *easy* half of the two numbers
this document has tracked since section 2. It proves nothing about section
6, which is unchanged and entirely open: no `CAppSystemGroup` decision has
been made or avoided, `Host_Init`'s own preconditions (a client/server
`CreateInterface` handshake at this scale, `NET_Init`, the string tables)
are untested, `CEngineAPI::Run`/`Host_Frame` has never replaced `main.cpp`'s
loop, vphysics and IVP have not executed one instruction, the entity system
has not spawned anything, there is no VPAD mapping, and the nine archives'
memory footprint against a 1 GB application partition has not been
measured. §3.4's four silent interface-version collisions
(`IEngineSound`, `IMatchmaking`, `IXboxSystem`, `IGameUIFuncs`, live the
moment `nilusr_engine` and the port's own `src/engine/engine_misc.cpp` are
both in the same image) and §3.3/§3.5's 23 port-vs-engine deletions are
also both still exactly where §5.1.3/§5.1.4 left them — real, both link-line
questions the probe cannot see because it does not link `hl2u`'s own
objects, and both still gated on `src/world/`'s replacement files actually
working, which has not been attempted. Nothing has run. Linking is still
the smallest part of the list in section 6.

## 3.6 Interface registration in one image (2026-09-19)

`tools/interface_audit.py` run against the newly-linked `hl2u_linkprobe.elf`
(§2.6) reports three collisions §3.4 did not — §3.4's table was built by
inspection, before the tool existed, against a shorter list of interfaces the
engine visibly reaches for. This section covers all three, using the tool for
the first time on a real combined image rather than on the `build/`-only
37-registration baseline its docstring verifies.

```
python tools/interface_audit.py build_full/engine_port/hl2u_linkprobe.elf
  'GameMovement001'   registered 2 times
  'IEffects001'        registered 2 times
  'ServerGameTags001'  registered 8 times
```

### `ServerGameTags001` × 8 — real, not a tool artefact, and out of scope here

Ground truth from source first: `INTERFACEVERSION_SERVERGAMETAGS`
(`"ServerGameTags001"`, `public/eiface.h:803`) has exactly one
`EXPOSE_SINGLE_INTERFACE` site in the whole tree —
`game/server/gameinterface.h:219-225`:

```cpp
class CServerGameTags : public IServerGameTags
{
public:
	virtual void GetTaggedConVarList( KeyValues *pCvarTagList );
};
EXPOSE_SINGLE_INTERFACE( CServerGameTags, IServerGameTags, INTERFACEVERSION_SERVERGAMETAGS );
```

The bug is that this is a `.h` file, not a `.cpp`. `EXPOSE_SINGLE_INTERFACE`
expands to a `static` singleton, a `static` factory function and a `static
InterfaceReg` (`public/tier1/interface.h:140-142`) — all three internal-linkage,
so nothing stops the header from being processed once per translation unit
that includes it, and nothing *does* stop it: the include guard only
suppresses a second inclusion *within the same TU*. Eight `game/server` `.cpp`
files include `gameinterface.h` in this build (`ai_playerally.cpp`,
`base_gameinterface.cpp`, `gameinterface.cpp`, `logicentities.cpp`,
`player.cpp`, `triggers.cpp`, `vote_controller.cpp`,
`ServerNetworkProperty.cpp`), and each one independently compiles its own
`CServerGameTags`, its own singleton and its own file-local `InterfaceReg` —
eight real registrations of the same string, from eight real, unrelated
static initialisers. This is a pre-existing defect in the vendored header:
it would already be eight redundant (but functionally harmless, since
`CServerGameTags` is stateless) registrations inside `server.dll` alone on
PC, where each DLL gets its own `InterfaceReg` list; nothing about the Wii U
single-image build creates it, it only makes it visible because there is now
a `CreateInterface` shared with everything else that could theoretically
collide with the same string from elsewhere.

Proved, not just argued: `tools/interface_audit.py --verbose
build_full/engine_port/libnilusr_game_server.a` — the archive, not the
linked image, read through the tool's *other* code path (§'s REL-mode
scanner, which reads the string directly off an `R_PPC_ADDR16_HA`/`_LO`
relocation's symbol+addend rather than walking backward through
instructions) — reports the identical eight object files
(`ai_playerally.o`, `gameinterface.o`, `logicentities.o`, `player.o`,
`ServerNetworkProperty.o`, `triggers.o`, `vote_controller.o`,
`base_gameinterface.o`) independently of the EXEC-mode scan used on
`hl2u_linkprobe.elf`. Two unrelated code paths — one reading relocations in
an unlinked `.o`, one walking resolved instructions in a linked `.elf` —
agree exactly, both on the count and on which eight translation units, which
is what "real" means here as opposed to "an artefact of one heuristic."
**On `hl2u_linkprobe.elf` the tool was already correct; nothing about
*this* finding needed a tool fix.**

Left unfixed at first, on the grounds that it is a different bug from the
two collisions below and conflating them would hide a distinct root cause
behind one "fixed the interface audit" commit — but a `FAIL` that is always
`FAIL` for a known, understood reason has no teeth: it trains whoever runs
`tools/interface_audit.py` to skim past the output, which is exactly how the
next *real* collision gets missed. Fixed in the same pass once that was
pointed out. Checked first whether anything else needs the class visible at
its current scope — `grep -rn "CServerGameTags\|IServerGameTags\|
GetTaggedConVarList"` over the whole vendored tree finds `CServerGameTags`
used nowhere outside `gameinterface.h`/`gameinterface.cpp`, and (worth
recording, since it changes "latent vs. live" for this one unlike
`GameMovement001`/`IEffects001` below) `IServerGameTags` *is* looked up by
the engine — `engine/sys_dll.cpp:1201`,
`serverGameTags = (IServerGameTags*)g_ServerFactory(INTERFACEVERSION_SERVERGAMETAGS, NULL)`
— by the abstract interface and the version string only, never by the
concrete class. So the class declaration itself is harmless to repeat per
translation unit (an ordinary type with no storage), and the `EXPOSE_SINGLE_INTERFACE(
CServerGameTags, IServerGameTags, INTERFACEVERSION_SERVERGAMETAGS )` line —
the one line that actually creates per-TU storage — is the only thing that
had to move. It now lives in `game/server/gameinterface.cpp`, directly after
`CServerGameTags::GetTaggedConVarList`'s definition (the file that was
always compiled exactly once), with the class declaration left in the header
exactly as it was and a `// HL2U:` comment at both ends explaining the
split. `game/server/gameinterface.h` no longer registers anything.

Re-measured after rebuilding `hl2u_linkprobe` in `build_full`:
`tools/interface_audit.py build_full/engine_port/hl2u_linkprobe.elf` now
reports **170 call sites, 170 version strings, PASS** (170, not 177 — the
seven redundant registrations are gone, one survives). `ar t
libnilusr_game_server.a | sort | uniq -d`, the module-boundary check for all
five localised modules (`nilusr_game_client`, `nilusr_game_server`,
`nilusr_datacache`, `nilusr_studiorender`, `nilusr_vphysics`), and
`build_full/linkprobe_link.log`'s 0 undefined / 0 multiple-definition / 0
discarded-section counts are all unchanged. This is an upstream bug, not a
Wii U one — it was already eight redundant, harmless registrations inside
`server.dll` alone on PC (`CServerGameTags` is stateless, so which of the
eight identical copies answered `GetTaggedConVarList` never mattered there);
it only became worth fixing here because this image has one shared
registration list and an audit that needs to be able to gate a build, not
because the vendored code is any more wrong now than it always was.

A real tool bug turned up anyway, one step later, cross-checking that same
eight-way collision directly against `nilusr_game_server_module.o` rather
than the linked probe (see docs/TESTING.md §9, "also check the archives ...
directly once they are linked"): `tools/interface_audit.py` reported **zero**
`InterfaceReg` call sites in that file — not a suspiciously low number, zero,
with nothing in the "unresolved" count either, i.e. a clean-looking `PASS`
that had scanned nothing. `Elf32.__init__` read `e_shnum`/`e_shstrndx`
unconditionally; `nilusr_game_server_module.o` — one `ld -r --whole-archive`
over ~490 `-ffunction-sections` archive members (§2.6/§3.5's B2) — has just
over 81500 sections, past the 16-bit field's `SHN_LORESERVE` (0xff00)
ceiling, which is the documented ELF32 trigger for "extended section header
indices": `e_shnum` reads as 0, the real count moves to section header index
0's `sh_size`, and a symbol defined in one of the sections past the ceiling
gets the matching treatment (`SHN_XINDEX` in `st_shndx`, real index in a
`.symtab_shndx` entry). `nilusr_game_client_module.o` (47355 sections) stays
under the ceiling and was never affected — which is why this did not show up
anywhere in this document's or `tools/interface_audit.py`'s own earlier
verification, all of it run against files that happened to stay small enough.
Fixed in `Elf32.__init__`: both fields are read normally, then corrected from
section 0 and `.symtab_shndx` exactly as the generic ABI specifies whenever
either hits its reserved sentinel value. Re-run after the fix,
`nilusr_game_server_module.o` alone now reports the real `ServerGameTags001`
× 8 (§ above), and every previously-verified input (`hl2u.elf` × 2, the
eleven-archive `HL2U_WHOLE_ARCHIVE_LIBS` set, `nilusr_game_client_module.o`)
reports the identical counts as before — none of them was ever close to the
section-count threshold, so the fix is additive, not a behaviour change for
anything already trusted.

### `GameMovement001` and `IEffects001` — real, expected, and fixed

Both are the shape §3.1 already named: a file that legitimately differs by
module, sharing an interface string that on PC is disambiguated by *which
DLL's* `InterfaceReg` list it landed on.

- `GameMovement001`: `game/shared/hl2/hl_gamemovement.cpp` is `game/shared` —
  compiled once with `GAME_DLL`, once with `CLIENT_DLL`, exactly like the
  1789 symbols §3.1 already covers — and both compilations reach the same
  `EXPOSE_SINGLE_INTERFACE_GLOBALVAR(CGameMovement, IGameMovement,
  INTERFACENAME_GAMEMOVEMENT, g_GameMovement)` line. The tool's own EXEC-mode
  output names the same enclosing-function symbol,
  `_GLOBAL__sub_I__ZN16CHL2GameMovementC2Ev`, at two different addresses —
  the two separate compilations of the one source file, exactly as §3.1
  predicts.
- `IEffects001`: `game/server/EffectsServer.cpp` (`CEffectsServer`) and
  `game/client/EffectsClient.cpp` (`CEffectsClient`) are two *different*
  files, each compiled once, each registering the same
  `IEFFECTS_INTERFACE_VERSION` — the ordinary two-DLLs-one-interface-name
  pattern, not the game/shared duplication pattern, but the same failure
  once both DLLs are one image.

**Who calls `CreateInterface` for either, and from where:** nobody, in this
tree. `grep` for `INTERFACENAME_GAMEMOVEMENT`/`"GameMovement001"` and
`IEFFECTS_INTERFACE_VERSION`/`"IEffects001"` outside the six registration/
`#define` sites above finds nothing — not in `engine_port/nilusr/engine`,
not in the port's own `src/`. Both interfaces are consumed exclusively
through the plain global pointers each registering file also defines
(`g_pGameMovement`, `g_pEffects`), which `player_command.cpp` (server) and
`prediction.cpp` (client) reach directly with an `extern` declaration, not
through the factory. Those globals are already correctly separated today —
they are ordinary strong symbols, not in either module's exports whitelist
(§3.5 B2), so `hl2u_add_game_module()`'s localisation already gives each
module its own private copy. **The `InterfaceReg` string collision was
latent, not live** — nothing was resolving to the wrong implementation
today, because nothing was resolving by string at all. It still had to be
fixed: the same collision shape recurs by construction everywhere
`game/shared` (or a client/server file pair) calls
`EXPOSE_SINGLE_INTERFACE*`, `CreateInterface` is the one lookup mechanism
this port has for anything that *does* start resolving interfaces by name —
which is exactly what section 6's `Host_Init`/`CAppSystemGroup` work is
expected to start doing — and a coin-flip that happens to land on the right
side today is not a fix.

**Mechanism chosen: suffix the registered string per module, not per
symbol.** Three options were on the table:

1. *Give client and server their own `InterfaceReg` list.* Correct in
   principle — it is what two DLLs already give you — but there is exactly
   one `tier1/interface.cpp` in this image (§3.4's own measurement:
   `powerpc-eabi-nm` over every `build_full` archive finds one
   `CreateInterface` and, with it, one `s_pInterfaceRegs`). Giving each
   module a private copy means compiling `tier1/interface.cpp` per module,
   which reopens exactly the "more than one `CreateInterface`" question B2
   was chosen to avoid, and needs a real per-module factory entry point nothing
   in this image has yet (that is route A's job, §3.5, not affordable now).
2. *Suppress one side's registration under a named `#if`.* Rejected: it
   directly contradicts the requirement that each module can still find its
   own implementation. Nothing calls `CreateInterface` for either string
   today, but silently deleting a registration is the wrong way to encode
   "nothing needs this yet" — it would have to be undone, not just extended,
   the first time something does.
3. **Make the string unique per module — chosen.** `EXPOSE_SINGLE_INTERFACE_GLOBALVAR`
   takes its version string as an ordinary C string; `game/shared` already
   uses `CLIENT_DLL`/`GAME_DLL` (never both defined in the same TU) as the
   standard discriminator for everything else that differs by module, so the
   same `#if defined(CLIENT_DLL)` gates the registered string too, appending
   `"_client"` or `"_server"` as an adjacent string literal the compiler
   folds into one `.rodata` entry — the exact pattern
   `tools/interface_audit.py`'s docstring already documents reading
   correctly (`cmaterialsystem.cpp`'s `CReplacementProxy`). This generalises
   without a hand-maintained list (unlike Valve's own `MAKE_NAME_UNIQUE`,
   §3.5's "Prior art" — rejected there for the same reason it would be wrong
   here): the next `game/shared`-shaped collision needs the same four-line
   `#if`/`#else` at its own registration site, not an entry added to a
   central table that can go stale.

This was **not** applied as a blanket change to
`EXPOSE_SINGLE_INTERFACE_GLOBALVAR` itself. Most interfaces registered in
this image (`IServerGameDLL`, `IServerGameClients`, `IBaseClientDLL`, …) are
looked up by their *plain* canonical version string across a real module
boundary — the engine asking the game DLL's factory for it — and suffixing
every registration unconditionally would break every one of those lookups
for a problem only three specific files have. The fix is three vendored
edits, each `// HL2U:`-commented and scoped to its own file:

| file | change |
|---|---|
| `engine_port/nilusr/game/shared/hl2/hl_gamemovement.cpp` | `INTERFACENAME_GAMEMOVEMENT` → `INTERFACENAME_GAMEMOVEMENT "_client"` / `"_server"` under `#if defined(CLIENT_DLL)` |
| `engine_port/nilusr/game/server/EffectsServer.cpp` | `IEFFECTS_INTERFACE_VERSION` → `IEFFECTS_INTERFACE_VERSION "_server"` |
| `engine_port/nilusr/game/client/EffectsClient.cpp` | `IEFFECTS_INTERFACE_VERSION` → `IEFFECTS_INTERFACE_VERSION "_client"` |

### Before / after

Three passes through `build_full`, each rebuilding only `hl2u_linkprobe`:
the two source fixes (`GameMovement001`/`IEffects001`, then
`ServerGameTags001`) and the one tool fix (ELF extended section numbering),
landing across three commits.

```
build/engine_port/hl2u.elf (unaffected — does not link the game modules)
  throughout: 37 call sites, 37 strings, PASS

build_full/engine_port/hl2u_linkprobe.elf
  original:      177 call sites, 168 strings, FAIL — GameMovement001 x2, IEffects001 x2, ServerGameTags001 x8
  after step 1:   177 call sites, 170 strings, FAIL — ServerGameTags001 x8 only
  after step 2:   170 call sites, 170 strings, PASS

build_full/engine_port/nilusr_game_server_module.o (needed the tool fix to be measured at all)
  original:      reported 0 call sites, PASS — the section-count bug above; not a
                 real measurement
  after tool fix: 24 call sites, 17 strings, FAIL — ServerGameTags001 x8, the same
                  eight object files as above
  after step 2:   17 call sites, 17 strings, PASS
```

`ar t libnilusr_game_client.a | sort | uniq -d` and the same for
`libnilusr_game_server.a` both print nothing throughout (no
stale/duplicated archive members — §2.5's own reason for that check); the
`--extern-only --defined-only … | awk '$2 ~ /^[TDBR]$/'` module-boundary
check (docs/TESTING.md §9) prints nothing for any of the five localised
`_module.o` targets (`nilusr_game_client`, `nilusr_game_server`,
`nilusr_datacache`, `nilusr_studiorender`, `nilusr_vphysics`) at every step;
and `build_full/linkprobe_link.log` has zero `undefined reference`, zero
`multiple definition` and zero `discarded section` lines after every
rebuild. `hl2u_linkprobe.elf` and `nilusr_game_server_module.o` both audit
clean as of the last commit — `interface_audit` has real teeth again on the
full-engine tree, not a permanent, skim-past `FAIL`.

---

## 9. Starting the real engine (2026-09-19)

§6's first bullet — "a `CAppSystemGroup`, or a decision not to have one" — is
the one that gates everything after it, because every other item on that list
runs *inside* a startup that does not exist yet. This section decides the
shape and writes down the order of work. It does not start the engine: nothing
here changes what `hl2u.rpx` does, and the only new code is a skeleton behind
a CMake option that defaults off (§9.5).

Two corrections to the framing this section began with, both measured before
anything else:

- **`VguiMatSysApp.cpp` is not a candidate.** It is not in
  `nilusr_appframework`'s source list (`engine_port/CMakeLists.txt`: the target
  compiles `AppSystemGroup.cpp` and `posixapp.cpp`), and the whole file is
  inside one `#ifdef _WIN32`, so it would be an empty translation unit if it
  were. `CVguiMatSysApp` is a *tool* app framework (Hammer, the model viewer),
  not the game's; the game's is `CSourceAppSystemGroup`.
- **`launcher/launcher.cpp` is vendored and no target compiles it.**
  `grep -n launcher engine_port/CMakeLists.txt` returns nothing. So
  `CSourceAppSystemGroup` — the class that actually builds the game's app
  system list — is source on disk and zero object files in `build_full`.

### 9.1 The two sequences, side by side

`engine_port/src/main.cpp` is 3002 lines; `main()` is 1937–3002, of which
1938–2551 is startup and 2559 is `while (wiiu::isRunning())`. Valve's is four
nested objects: `CSteamApplication` → `CSourceAppSystemGroup` → `CEngineAPI` →
`CModAppSystemGroup`, ending in `Sys_InitGame` → `Host_Init`.

| # | `main.cpp` today (line) | Valve's framework (file) | reads |
|---|---|---|---|
| 1 | `wiiu::init()` — GX2/WHBGfx up (1938) | *(none)* — the window is `CEngineAPI::OnStartup`'s `game->Init` + `videomode->Init`, far later | port-only, and necessarily first: there is no device to defer |
| 2 | `SpewOutputFunc`, `CommandLine()->CreateCmdLine` (1948–1949) | `LauncherMain` does both | same step, same place |
| 3 | tier0/tier1 smoke tests (1953–1984) | *(none)* | port-only, diagnostic |
| 4 | `BringUpCvarSystem` — `ICvar::Connect(factory)`, `Init()` (1988) | `CSteamApplication::Create`: `LoadModule( VStdLib_GetICVarFactory() )`, `AddSystem( …, CVAR_INTERFACE_VERSION )` | **same protocol, done by hand.** The group calls `Connect`/`Init` from `ConnectSystems`/`InitSystems`; `main.cpp` calls them directly |
| 5 | `BringUpFileSystem` — SD mount, `Connect`, `Init`, three path IDs, five VPKs, `platform/` tree (1991) | `CSteamApplication::Create` loads the filesystem module; `CSourceAppSystemGroup::PreInit` then does `FileSystem_SetupSteamEnvironment` + `FileSystem_MountContent` + `AddSearchPath("platform","PLATFORM")` | **same job, different source of truth.** Valve's reads `gameinfo.txt`; the port hardcodes the equivalent list |
| 6 | `snd::Init(pFileSystem)` (2000) | `S_Init()`, inside `Host_Init` | port-only mixer; the engine's audio is 40 steps later |
| 7 | `world::BspProbe` / `world::LoadBsp` (2012–2180) | `modelloader->Init()` in `Host_Init`, then `HostState_NewGame` | port-only, and the thing `src/world/` exists to replace (§3.5's 23-row table) |
| 8 | `BringUpMaterialSystem` (2186): `Init("shaderapiwiiu")`, `AllowThreading(false,-1)`, config built from `wiiu::getTVSize()`, `SetMode`, `ColorSpace::SetGamma`, `Begin/EndLightmapAllocation` | `AddSystem(MATERIAL_SYSTEM_INTERFACE_VERSION)` + `SetShaderAPI`, then `CEngineAPI::OnStartup`: `materials->ModInit()` + `InitMaterialSystemConfig()`, then `CEngineAPI::ModInit`: `videomode->CreateGameWindow` → `CVideoMode_MaterialSystem::SetMode` → `materials->SetMode` | **the substantive disagreement.** See below |
| 9 | `BringUpVGui` (2189): `ConnectTier3Libraries`, `IVGui::Connect/Init`, `ISurface::Connect/Init`, `VGui_InitInterfacesList`, root panel, `SetEmbeddedPanel`, `SetPanelForInput`, `InstallPlaySoundFunc`, `LoadSchemeFromFile` | `AddSystem(VGUI_SURFACE…)` then `AddSystem(VGUI_IVGUI…)`; `CSourceAppSystemGroup::PreInit` runs `ConnectTier1/2/3Libraries`; the panel tree is `EngineVGui()->Init()` in `Host_Init` | same order (surface before vgui2 — Valve's own comment, and load-bearing here for the same reason). The panel tree is the port's `enginehost::CreatePanelLayers` standing in for `CEngineVGui` |
| 10 | `enginehost::StartGameUI` (inside 9) | `ClientDLL_Init()` loads gameui's host in `Host_Init` | port-only shim, `engine_host.h` |
| 11 | materials/models/entities for the test scene (2196–2549) | *(none)* | port-only |
| 12 | `while (wiiu::isRunning())` (2559) | `CModAppSystemGroup::Main` → `eng->Load` → `Host_Init`, then `CEngineAPI::MainLoop` → `eng->Frame()` → `Host_Frame` | the loop this section's task list ends at |
| 13 | `gx2::DebugDrawShutdown`, `pFileSystem->Shutdown()`, `snd::Shutdown()`, `wiiu::shutdown()` (2993–3001) | `OnShutdown`: `ShutdownSystems()` then `PostShutdown()` then `DisconnectSystems()` then `RemoveAllSystems()`/`UnloadAllModules()`/`Destroy()`, all in reverse order | the port's teardown is forward-order and covers one of the five systems it stood up |

**Steps that exist in `main.cpp` and not in the framework** (seven): the GX2
device coming up first, the tier0/tier1 smoke tests, the `snd::` mixer, the
`src/world/` BSP path, `EndLightmapAllocation()` as a route to
`AllocateStandardTextures`, `ColorSpace::SetGamma` called directly, and the
whole test scene. Of these, only the first two are startup-order facts; the
rest are placeholders for engine code that is now compiled.

**Steps that exist in the framework and not in `main.cpp`** (nine):

| framework step | what it does | meaning on this platform |
|---|---|---|
| `AddSystems()` + an ordered `m_Systems` list | the Connect/Init order, and its reverse for teardown | real. The port's order is the same but is spelled as call order in one function |
| `CAppSystemGroup::GetFactory()` → `FindSystem` | a factory with a **`QueryInterface` fallback** | **real and currently missing** — see §9.2 |
| `ReportStartupFailure( stage, system )` | names the failing system and one of eight stages | real; strictly better than `Warning("X FAILED")` |
| `CSourceAppSystemGroup::PreInit`'s `ConnectTier1Libraries` / `ConnectTier2Libraries` | populates `g_pFullFileSystem`, `materials`, `g_pInputSystem`, … | already happens, indirectly: `CTier1AppSystem::Connect` and `CTier2AppSystem::Connect` call them, so `pFS->Connect()` and `materials->Init()` do it |
| `ConVar_Register()` | registers the deferred ConVar list | already happens: `CTier1AppSystem::Init` calls it, which is what `main.cpp:1986`'s comment is about |
| `FileSystem_SetupSteamEnvironment` / `FileSystem_MountContent` | Steam depot mounting | **no meaning here.** No Steam, no depots |
| `CEngineAPI::OnStartup`'s `game->Init` + `videomode->Init` | creates the OS window and enumerates video modes | **partly real.** `sys_stubwind.cpp`'s no-window `CGame` is `__WIIU__`-branched and compiled; `sys_getmodes.cpp`'s `CVideoMode_MaterialSystem::Init` has a `__WIIU__` branch that calls `wiiu::getTVSize()` — the *same* call `BringUpMaterialSystem` makes, for the same reason, in a comment that names the same bug |
| `CEngineAPI::InitRegistry` | Windows registry / vgui `ISystem` key store | no meaning here |
| `CEngineAPI::Run` → `RunListenServer` → `CModAppSystemGroup` | loads client + server DLLs and merges their shared-app-system lists | real, and `Sys_LoadModule` already makes it possible — see §9.3 |

**The substantive disagreement is row 8.** `main.cpp:1179`'s comment is
explicit: `ModInit()`/`UpdateConfig()` "crashed six different ways in a row,
each fix moving the fault a few instructions further along the same call
chain", so the port skips both and reaches `AllocateStandardTextures` through
`EndLightmapAllocation()` instead. `Host_Init` does not offer that choice:
`InitMaterialSystem()` (`engine/matsys_interface.cpp:1566`) calls
`UpdateMaterialSystemConfig()` → `materials->UpdateConfig( false )`
unconditionally, and `CEngineAPI::OnStartup` calls `materials->ModInit()`
before that. There is no `-noconfig`. Whatever shape is chosen, this has to be
re-attempted rather than avoided — with the difference that the six crashes
happened with **no content mounted**, and `Host_Init` runs it after
`COM_InitFilesystem` has mounted the mod tree. That is a plausible reason the
outcome would differ and it is not evidence that it will. **Resolved 2026-09-30 (§9.9): the premise was
wrong.** Content was not the variable; the GX2 backend reporting a device
before `SetMode` was. With content mounted and that answer restored to the
August one, the chain still crashes.

### 9.2 The decision: adopt the group, keep the sequence

**Chosen: (b), sharpened.** `main.cpp` stays the outer shell and keeps its
frame loop. It constructs one `CAppSystemGroup` subclass that owns the ordered
list and the Connect/Init/Shutdown protocol for the systems it already stands
up, driven by `Startup()`/`Shutdown()` rather than `Run()`. That group is what
`CEngineAPI::SetStartupInfo` is later handed as
`StartupInfo_t::m_pParentAppSystemGroup`.

Three measurements decided it.

**1. The static factory cannot answer one of the names `CEngineAPI::Connect`
requires, and the group's factory can.**
`vguimatsurface` registers exactly one version string —
`EXPOSE_SINGLE_INTERFACE_GLOBALVAR( CMatSystemSurface, ISurface,
VGUI_SURFACE_INTERFACE_VERSION, … )`, `MatSystemSurface.cpp:146`, the only
`EXPOSE_*` in that directory — and answers
`MAT_SYSTEM_SURFACE_INTERFACE_VERSION` only from its own `QueryInterface`
override (`MatSystemSurface.cpp:291`). tier1's `CreateInterfaceInternal`
(`tier1/interface.cpp:71`) is a `strcmp` walk of `s_pInterfaceRegs` and
nothing else. `ConnectTier3Libraries` (`tier3/tier3.cpp:101`) asks the factory
for `MAT_SYSTEM_SURFACE_INTERFACE_VERSION`; `main.cpp:1804` hands it
`Sys_GetFactoryThis()`. So **`g_pMatSystemSurface` is NULL in `hl2u` today** —
grep confirms tier3.cpp:101 is the only assignment to tier3's copy, and
`main.cpp:1889` works around it by calling
`g_pVGuiSurface->QueryInterface(...)` into a local. `CEngineAPI::Connect`
(`sys_dll2.cpp:1037`) tests that exact pointer and returns false with "Engine
wasn't able to acquire required interfaces!".

`CAppSystemGroup::GetFactory()` returns `AppSystemCreateInterfaceFn` →
`FindSystem`, which, on a dictionary miss, walks `m_Systems` calling
`QueryInterface( pName )` on each (`AppSystemGroup.cpp:235-253`). That is the
mechanism that makes vguimatsurface's single registration sufficient on PC,
and it is a property of the *group*, not of any system. It cannot be obtained
by fixing a shim or adding a registration without also creating a second
`MAT_SYSTEM_SURFACE_INTERFACE_VERSION` owner for §3.4/§3.6 to deal with.

**2. Candidate (c) — "implement `IAppSystem` on the port's systems" — is
already true, and does not help.** Every system `main.cpp` stands up is
Valve's own and already an `IAppSystem`: `CCvar`, `CBaseFileSystem`,
`CMaterialSystem`, `CVGui`, `CMatSystemSurface`, and
`platform/wiiu/inputsystem_wiiu.cpp`'s `CInputSystemWiiU`. The port's
*hand-rolled* code is `snd::` and `enginehost::`, neither of which `Host_Init`
asks for. More to the point, the Connect half of the protocol is already
running: `CTier1AppSystem::Connect` calls `ConnectTier1Libraries`,
`CTier2AppSystem::Connect` calls `ConnectTier2Libraries`
(`public/tier1/tier1.h:59`, `public/tier2/tier2.h:89`), and
`CTier1AppSystem::Init` calls `ConVar_Register` — which is exactly what
`main.cpp:1986`'s comment describes without naming. There is nothing to
retrofit; (c) is a description of the present, not an option.

**3. Candidate (a) — adopt `CAppSystemGroup` wholesale, delete `main.cpp`'s
sequence — costs more than it is worth in this step, for four separate
reasons.** `CSourceAppSystemGroup` is not compiled by any target. Its
`PreInit` needs `FileSystem_SetupSteamEnvironment`, `FileSystem_MountContent`,
`DetermineDefaultMod()` (which `Error()`s if neither `-game` nor
`-defaultgamedir` is on a command line this console does not have),
`reslistgenerator`, and `DebugLogger()->Init("engine.log")`. `CEngineAPI::Init`
→ `OnStartup` then runs `game->Init`, `videomode->Init`, `InitRegistry` and
`materials->ModInit` + `InitMaterialSystemConfig` in one call with a `goto`
error ladder and no way to take three of the four. And it is all-or-nothing:
there is no intermediate state in which the port both boots and is closer to
the engine, so the first thing that goes wrong goes wrong with nothing to
compare against. Two of those four are smaller than they look —
`sys_stubwind.cpp` and `sys_getmodes.cpp` both already carry `__WIIU__`
branches and both are already compiled — which is why §9.4's task list adopts
them individually rather than rejecting `CEngineAPI` forever.

**What (b) costs, honestly.**

- `CAppSystemGroup::ConnectSystems()` calls `Connect` on every system in the
  list. `ConnectTier1Libraries` opens with `Assert( !g_pCVar … )` ("Don't
  connect twice"). So the group has to *own* Connect and Init — the
  `BringUp*` functions' `Connect`/`Init` calls move into `Create()`/`PreInit()`
  rather than running before the group is built. That is a real edit to
  `main.cpp`, not an addition beside it.
- `CAppSystemGroup`'s constructor allocates (`m_SystemDict` is a `CUtlDict`),
  so it cannot be a file-scope object: the README's `init_priority` inversion
  makes construction order link order, and Source's allocator is 4th, not
  first. Construct-on-first-use, like `KeyValuesSystem()` and `FontManager()`.
- `s_pCurrentAppSystem` (`AppSystemGroup.cpp:344`) is a single global that
  `AppSystemCreateInterfaceFn` dereferences unguarded. `OnStartup()` sets it.
  Any code path that calls the group's factory before `Startup()` dereferences
  null.
- It does not fix §3.4/§3.6's registration collisions, and it makes one of
  them louder: with a group in play, `FindSystem` prefers its dictionary, so
  which of two same-string registrations wins stops being purely
  constructor-order and starts also depending on the `AddSystem` list. That
  work is another change's (§3.6, `tools/interface_audit.py`).

### 9.3 `Host_Init`'s preconditions

`Host_Init` is `engine/host.cpp:4077-4344` — 268 lines, 33 `TRACEINIT` pairs,
13 of them in the `!bDedicated` branch alone. Its preconditions are not
symbols. The engine files that contain all of this — `host.cpp`, `sys_dll.cpp`,
`sys_dll2.cpp`, `zone.cpp`, `net_ws.cpp` — are in `nilusr_engine_bootstrap`,
which §1 calls "compile-only": built, and **not on `hl2u`'s link line**
(`target_link_libraries(hl2u …)` lists ten whole-archive libraries; neither
`nilusr_engine` nor `nilusr_engine_bootstrap` is among them).

| precondition | satisfied today? | evidence | what happens if not |
|---|---|---|---|
| a mounted filesystem | **yes** | `HL2U: SD card mounted at /vol/external01` and `filesystem round-trip ok` (docs/TESTING.md:385) | — |
| `gameinfo.txt` parsed | **no — and never attempted** | `BringUpFileSystem` calls `AddSearchPath` directly; `FileSystem_LoadSearchPaths` has zero call sites in `engine_port/src/`. The file itself is on the card (it is part of Steam's `hl2/`) | `COM_InitFilesystem` (`common.cpp:871`) calls it during `CEngineAPI::SetStartupInfo`. Untested code reading an untested file; `com_gamedir` and the mod search path both come out of it |
| client/server `CreateInterface` handshake | **mechanically yes, never exercised** | `ClientDLL_Load` (`cdll_engine_int.cpp:1727`) calls `g_pFileSystem->LoadModule("client","GAMEBIN",false)`; `CBaseFileSystem::LoadModule` (`basefilesystem.cpp:5099`) falls through to `Sys_LoadModule(pFileName)` when no search path matches, and that returns `SYS_STATIC_SELF_MODULE` (`tier1/interface.cpp:319-326`), which `Sys_GetFactory` maps to `Sys_GetFactoryThis()`. So it works with **no** `GAMEBIN` path registered | `Sys_Error("Could not get client.dll interface from library client")` if `CLIENT_DLL_INTERFACE_VERSION` is not registered — i.e. if `nilusr_game_client_module.o` is not whole-linked |
| the module signature check | **yes, by being a no-op** | `Host_AllowLoadModule` (`host.cpp:4004`) opens `#if defined(SWDS) \|\| defined(OSX) \|\| defined(LINUX) return true;`, and `LINUX=1` is in this build's `CXX_DEFINES` (`flags.make`) | — |
| `Sys_InitMemory()` | **NO — hard stop** (a `__WIIU__` branch exists since 2026-09-28 and has never run — §9.4 task 3) | `sys_dll.cpp:681`, the `LINUX` branch: `open("/proc/meminfo")`, and `if (fd < 0) Sys_Error("Can't open /proc/meminfo")`. CafeOS has no `/proc`. This runs in `Sys_InitGame` immediately before `Host_Init` | `Sys_Error` — process dies before `Host_Init` is entered. Same class of bug as the README's `/proc/cpuinfo` CPU-count note, same fix shape |
| `Memory_Init()` (the hunk) | unmeasured, and there is no fallback | `zone.cpp:133` asks `g_HunkMemoryStack.Init` for 48 MB. Its retry loop halves and then errors if the result is below `MINIMUM_WIN_MEMORY`, which `zone.cpp:26` defines as `0x03000000` — 48 MB. So the first halving is already below the floor: it is 48 MB or `Error()`, on the first try. And on this platform that is a real allocation, not a reservation: `CMemoryStack::Init`'s non-`_WIN32` branch (`tier1/memstack.cpp:117`) is `MemAlloc_AllocAligned( m_maxSize, … )`, where Windows reserves address space and commits 2.5 MB | `Error("Failed to allocate minimum memory requirement for game (48 MB)")`. WORLD.md §7 measures 758 MB free with a level loaded, so 48 MB is plausible — but contiguous, from Valve's allocator, and nobody has asked for it |
| `g_pCVar->Init()` | **yes** | `BringUpCvarSystem` already calls `Connect` then `Init` (`main.cpp:912`) | `Host_Init` calls it a second time; `CCvar::Init` is idempotent, but this is one of the double-Connect hazards §9.2 lists |
| `NET_Init( false )` | **unmeasured — was "hard stop", and the reason given for that was wrong** | `net_ws.cpp:3305` calls `OpenSocketInternal( NS_CLIENT, …, bTryAny=true )` with default `flags = USE_IPNAME\|FAIL`; on failure that is `Sys_Exit("Couldn't allocate any client IP port")` (`net_ws.cpp:2633`). `-noip` does not help: its only effect is inside `#if defined(_WIN32)`, and the socket open below it is unconditional. This row used to say nothing calls wut's `socket_lib_init()` (`nsysnet/_socket.h:45`), on the strength of grep finding no call site in the port. **Corrected 2026-09-28:** wut calls it before `main()`. `__init_wut` tail-calls `__init_wut_socket` whenever that weak symbol is linked, and `__init_wut_socket`'s first call is `socket_lib_init`. It is linked here (it arrives with `WHBLogUdp`). Checked in `build/engine_port/hl2u.elf`: `nm` shows `__init_wut_socket` (`W`) and `socket_lib_init` (`T`), and `objdump` shows both calls. A temporary `socket()` probe at platform init (R8-A, 2026-09-28, not committed) returned fd 4 under Cemu. So the socket library is up. Whether `OpenSocketInternal`'s bind/`USE_IPNAME` path then succeeds has never been run | if the open fails: `Sys_Exit`. That is a clean quit with a message, so at least it is legible |
| string tables | unmeasured | `networkstringtable.cpp` is in `nilusr_engine_bootstrap`: compiled, never run. `sv.Init()` creates them | unknown |
| `g_GameEventManager.Init()` | unmeasured | `GameEventManager.cpp:126` loads `resource/serverevents.res`; no one has checked that it is in the mounted VPKs | returns true regardless (`LoadEventsFromFile`'s result is discarded) — a silent empty event table, which surfaces much later |
| the datacache | **no — not linked** (linked, not initialised, since §9.6) | `nilusr_datacache` is in `HL2U_LINKPROBE_NEW_LIBS`, not in `HL2U_WHOLE_ARCHIVE_LIBS`. §3.5 already names the consequence: `src/world/studio_glue.cpp` exists because "no datacache, so `g_pMDLCache` is NULL" | `CEngineAPI::Connect` tests `!g_pDataCache \|\| !g_pMDLCache` and returns false |
| `InitMaterialSystem()` | **half** (2026-09-30: its `UpdateConfig( false )` runs and returns "no change" — §9.9; `InitWellKnownRenderTargets` is still open) | it calls `UpdateMaterialSystemConfig()` → `materials->UpdateConfig(false)`, the call `main.cpp:1179` documents as having crashed six ways, and `InitWellKnownRenderTargets()`, which creates `_rt_PowerOfTwoFB` and the full-frame/teeny FB textures — render targets are README/WORLD.md §10's *open* item | the six crashes, or a null render target |
| `SV_InitGameDLL`, `CL_Init`, `EngineVGui()->Init`, `ClientDLL_Init`, `R_Init`, `SCR_Init`, `Decal_Init`, `S_Init` | unmeasured, all of them | every one is in an archive that compiles and has never executed an instruction | unknown, and that is the honest state |

Three of these are **stops before the first `Host_Init` line runs or during
it**: `Sys_InitMemory`'s `/proc/meminfo`, `NET_Init`'s socket, and
`CEngineAPI::Connect`'s `g_pMatSystemSurface`/`g_pDataCache`. All three are
small, all three are findable without running anything, and all three are
tasks below.

### 9.4 The order of work

Each task is finishable and verifiable on its own. None of them requires the
next one to have started.

| # | task | acceptance test |
|---|---|---|
| 1 | **Put the five missing systems on `hl2u`'s link line**: `nilusr_datacache`, `nilusr_studiorender`, `nilusr_vphysics` (module objects, §2.6) and whatever their `--whole-archive` needs are. Delete `src/world/studio_glue.cpp` at the same time — §3.5 already decided it, and its stated reason ("no datacache") expires here | `hl2u.rpx` builds; `tools/interface_audit.py hl2u.elf` reports no *new* collision; under Cemu the existing world/menu path renders exactly as it does today (same first-frame log lines). Size delta recorded. **Done 2026-09-28 (link and Cemu A/B); `studio_glue.cpp` not deleted — §9.6, task 2b** |
| 2 | **Stand up `CHL2UAppSystemGroup`** (§9.5's skeleton, filled in). `Create()` adds the ten systems; `PreInit()` holds the search paths; `main.cpp` calls `Startup()` instead of its `BringUp*` `Connect`/`Init` calls and `Shutdown()` at the end. Nothing else moves | `g_pMatSystemSurface` is non-NULL — log it. Every one of the ten `AddSystem` calls succeeds (the group names the failure otherwise). The port's frame output is unchanged: same menu, same map, same FPS line. **Done (2026-09-28, 45f83b9), as two groups rather than one — §9.7.** A base group (cvar, filesystem; `PreInit` mounts the search paths, now the only copy) is started where `BringUpFileSystem` ran. `CHL2UAppSystemGroup` is its child (input, materials, vguimatsurface, vgui2, plus datacache ×3, studiorender and vphysics in a `-DHL2U_FULL_ENGINE=ON` image) and is started where `BringUpMaterialSystem` ran. Every `AddSystem` succeeds in both images. `g_pMatSystemSurface` is non-NULL and logged. Under Cemu the `HL2U:` lines differ only in five new startup lines, the moved `cvar system connected` line, seven moved vguimatsurface lines, and timing-dependent `anim:` counters; both maps' pictures match outside the animated citizens and the FPS digits. `Shutdown()` runs child then parent, and was run once per image (§9.7) |
| 2b | **Route models through `g_pMDLCache`, and delete `src/world/studio_glue.cpp`** (inserted 2026-09-28; §9.6 has the reasons). Depends on 2, which is what Connects/Inits the datacache. Three parts, in one change. (a) `mdl_load.cpp`/`mdl_anim.cpp` load through `g_pMDLCache->FindMDL`/`GetStudioHdr`/`GetVertexData`/`GetHardwareData` instead of `world::FindOrLoadGroupFile`/`ReadAndSwapVVD`/`ReadAndSwapVTX`. (b) An `// HL2U:` edit to `datacache/mdlcache.cpp`. It swaps `.mdl`/`.vvd`/`.vtx` on read, before `ReadFileNative`'s studiohdr2 padding. It also moves the port's per-block `.ani` swap (`SwapAnimationData`) into the anim-block path, because Valve's `ByteswapANI` hangs here (WORLD.md §9.10.11). (c) Delete `studio_glue.cpp` and export the five `studiohdr_t`/`virtualgroup_t` methods from `nilusr_datacache_exports.txt`. That export is a bridge: it has to be undone when `nilusr_engine` brings `ModelInfo.cpp`'s copies. They must be one change: while both definitions are live, the studio code and datacache disagree about what `virtualgroup_t::cache` holds (§9.6 item 6) | `hl2u` links with no `studio_glue.o`. `d1_trainstation_01` shows the same models, poses and `mdl:`/`anim:` census lines as before. That includes a model with `$includemodel`s (a citizen), which is where the two `cache` meanings would part. Must land before the first task that links `nilusr_engine` (9 at the latest), which cannot link while `studio_glue.cpp` exists. **Done 2026-09-28 (b3cc479); Cemu acceptance met — §9.8.** Census identical on both maps and both images. Two pre-existing bugs it exposed were fixed on the way: e8c260c and cd1ef3a. `studio_glue.cpp` is deleted; the default build now links the three modules too (option (a)); the five methods are exported through a hl2u-only variant of the datacache module, because the probe links `ModelInfo.cpp`'s |
| 3 | **`Sys_InitMemory` and CPU count**: give `sys_dll.cpp`'s `LINUX` branch a `__WIIU__` branch that reports the application partition instead of reading `/proc/meminfo`, the same way the README's CPU-count note replaced `/proc/cpuinfo` with `OSGetCoreCount()` | a one-file test harness (or `hl2u` itself, behind an option) prints `host_parms.memsize` and does not `Sys_Error`. The number is checked against `wiiu::reportMemory`'s, not asserted. **Branch written, never executed (2026-09-28, 0a3b0a4).** `sys_dll.cpp` has a `__WIIU__` branch ahead of the `LINUX` one. It takes the application's MEM2 arena from `OSGetMemBound( OS_MEM2 )`, which R8-A measured at 1020 MiB under Cemu 2.6. That value then goes through the same quarter-and-clamp arithmetic as Linux's `MemTotal`, so ~255 MiB of `memsize` is expected, not observed. `sys_dll.cpp` is in the compile-only `nilusr_engine_bootstrap`, so no image runs it yet. The CPU-count half was already done (README) **Ran 2026-10-02 (§9.14):** `host_parms.memsize` = 256,791 KiB under Cemu, no `Sys_Error`; `Memory_Init`'s 48 MiB hunk allocated first try. |
| 4 | **`NET_Init`**: find out whether `OpenSocketInternal( NS_CLIENT, … )` succeeds under Cemu. The fix this row used to prescribe, calling `socket_lib_init()`, is already done: wut's `__init_wut` → `__init_wut_socket` calls it before `main()` (§9.3, corrected 2026-09-28), and a plain `socket()` has returned a descriptor under Cemu. That leaves the bind and the `USE_IPNAME` path, which nobody has run. If they fail, the fallback is still a `__WIIU__` branch on that one call that drops `OSOCKET_FLAG_FAIL` | `NET_Init(false)` returns without `Sys_Exit`, under Cemu, with the result of the socket open logged either way. `NET_ConfigLoopbackBuffers(true)` having run is the part a listen server actually needs **Ran 2026-10-02 (§9.14):** returns under Cemu with no `Sys_Exit` and no message; the bound address/port was not logged. |
| 5 | **`gameinfo.txt` for real**: replace `BringUpFileSystem`'s hardcoded path list with `FileSystem_LoadSearchPaths`, or prove the two produce the same search path set and keep the hardcoded one | `g_pFullFileSystem->PrintSearchPaths()` before and after are the same set, or the difference is enumerated and justified. This is the last point at which the two sequences can disagree about where content is. **Measured 2026-10-01, list kept — §9.10.** Valve's loader mounts no VPK here: the devoptab-prefixed `getcwd()` makes its base directory relative, and the card is not in the Steam layout its `gameinfo.txt` describes. Eight differences enumerated; the three changes that would close them are listed there **Update: done 2026-10-02, other way round — §9.12.** `PreInit` runs `FileSystem_LoadSearchPaths` over the port's own `gameinfo.txt`; the hardcoded list is gone from the engine path |
| 6 | **`videomode` and `game`**: add `CVideoMode_MaterialSystem` and `sys_stubwind.cpp`'s `CGame` to the image, call `game->Init(NULL)` and `videomode->Init()` from the group's `PreInit`, and let `videomode->CreateGameWindow()` do the `SetMode` that `BringUpMaterialSystem` does today | the GX2 device comes up at the same resolution by the same route (`wiiu::getTVSize` is what both call) and the frame still draws. `videomode->GetModeWidth()` agrees with `ISurface::GetScreenSize` — the "two answers to how big is the screen" check `main.cpp:1179` already documents. **Stopped at the link measurement 2026-10-01 — §9.11.** `sys_getmodes.cpp` pulls 188 of `nilusr_engine`'s 217 objects, leaves 80 symbols undefined and collides 32 times (21 with the world module): it is task 9's link **Update: done inside task 9 (§9.13, §9.14).** `hl2u` links `nilusr_engine`; `CEngineAPI::RunListenServer` calls `videomode->CreateGameWindow` as Valve's launcher does, over `sys_stubwind.cpp`'s no-window `CGame` |
| 7 | **`materials->ModInit()` + `InitMaterialSystemConfig()`**, with content mounted this time. This is the six-crash call chain, re-attempted on the premise §9.1 states and does not assume | it returns, and the standard textures exist without `EndLightmapAllocation()` being used as a lever. If it crashes, the *sixth* crash site is recorded — the previous attempt's value was thrown away when it was abandoned. **Done 2026-09-30 — §9.9.** The cause was not content: the GX2 backend answered `IsUsingGraphics()` true before `SetMode`, which sent the first config update down the live-device path. With that fixed, `ModInit`, the config and `UpdateConfig` run in Valve's order and return; `SetMode` creates the standard textures; `EndLightmapAllocation()` is no longer used as a lever; frames, census and memory unchanged |
| 8 | **`Sys_InitGame` up to but not including `Host_Init`**: `InitMathlib`, `Sys_Init`, `Sys_InitMemory`, with `host_parms` filled in from the group | the function reaches the `TRACEINIT( Host_Init… )` line. Logged, then returned from early behind a temporary flag **Done 2026-10-02 (§9.14),** without the temporary flag: `Sys_Init` and `Sys_InitMemory` logged entered/returned, and `Host_Init` follows. |
| 9 | **`Host_Init(false)`**, reached through `CModAppSystemGroup` so that `ClientDLL_Load`/`ServerDLL_Load` and the shared-app-system merge run for real | `host_initialized == true`. Every one of the 33 `TRACEINIT` steps logged as entered and returned; the first one that does not is the next task. **Link half done 2026-10-02 — §9.13:** `hl2u` links `nilusr_engine`, the bootstrap and both game modules in every configuration; 0/0/0 link log, audit 170/170 PASS, frame unchanged under Cemu. Nothing calls `Host_Init` yet **Run half done 2026-10-02 — §9.14:** `host_initialized == true` behind `engine` in `hl2u_map.txt`; all 27 non-dedicated `TRACEINIT`s (plus `S_Init`'s two nested) entered and returned. Six fixes on the way: scenefilecache, a `Wireframe_DX9` shader, `sv_uploadgamestats.cpp`, double-constructed weakened ConVars, `.pcf` and caption byte swaps. |
| 10 | **`Host_Frame` draws one frame**, replacing `main.cpp`'s loop body | one frame through `eng->Frame()`, with `gl_rsurf.cpp` drawing the world rather than `src/world/bsp_render.cpp` — which is what WORLD.md §1 built `worldbrushdata_t` for and has never been exercised **Update: done in substance (§9.15-§9.26).** The loop is Valve's `CEngineAPI::MainLoop` -> `Host_Frame`, the world is drawn by the engine's `gl_rsurf` path, and the map plays: spawn, intro, walking, saves, a level change. The open rendering and input bugs are listed in README.md |

**The riskiest step is 7**, and it is not close. Every other task either has a
named mechanism that has been read (1, 2, 2b, 4, 6, 8, 9), is a two-line platform
branch of a shape the port has made before (3), or is a comparison that can be
made without committing to either side (5). Task 7 is the only one whose last
attempt produced six consecutive crashes, each fix moving the fault a few
instructions further along the same chain — the signature of not understanding
the state the code is in, rather than of six separate bugs. It cannot be
skipped, because `Host_Init` calls `UpdateConfig` unconditionally from
`InitMaterialSystem()` and `CEngineAPI::OnStartup` calls `ModInit` before it;
there is no flag for either. And the one reason to think it goes differently
this time — content is mounted now, so `AllocateStandardTextures`'
freshly-created textures are no longer immediately unreferenced — is a
hypothesis about a crash nobody root-caused. If it is wrong, the fallback is to
make the port's `EndLightmapAllocation` route survive `Host_Init` rather than
be replaced by it, which means an `__WIIU__` branch inside
`InitMaterialSystem()` and a vendored edit this project's standing rule tries
hard to avoid.

**Task 10 is not the end of §6.** It is the end of *this* list. vphysics has
still executed no instructions, no entity has spawned, there is no VPAD
mapping, and the nine archives' footprint against a 1 GB partition is still
unmeasured.

### 9.5 What was added

One file, `engine_port/src/engine/appsystem_group.cpp`: `CHL2UAppSystemGroup`,
a `CAppSystemGroup` subclass with `Create`, `PreInit`, `Main`, `PostShutdown`
and `Destroy` stubbed and each one commented with what belongs in it and why
— including the `AddSystem` order (the launcher's, `launcher.cpp:668`, minus
the four entries that have no meaning here) as commented-out code, so task 2
starts from a list rather than from a paragraph.

It is built by `hl2u_appsystem_group`, an `OBJECT` library with **no
consumer**, behind `HL2U_APPSYSTEM_GROUP_SKELETON` (default OFF, and itself
inside `HL2U_FULL_ENGINE` because `nilusr_appframework` only exists there).
Nothing links it, so turning it on cannot change what `hl2u.rpx` does; the
acceptance test for the target is that it compiles, which is all it is for.

Verified rather than asserted: compiled standalone with
`nilusr_appframework`'s exact flags (`build_full/engine_port/CMakeFiles/nilusr_appframework.dir/flags.make`,
`/opt/devkitpro` → `/c/devkitPro`) — **0 errors, 0 warnings**,
a 135,376-byte object; `powerpc-eabi-nm -C` shows the five methods and
`HL2U_AppSystemGroup()` defined, the group object as a function-local static
with its guard variable (construct-on-first-use, per §9.2's third cost). Then
configured and built through CMake end to end —
`cmake --build … --target hl2u_appsystem_group` → `[100%] Built target
hl2u_appsystem_group` — in a scratch tree outside the repo, so `build_full`
was not written to.

`main.cpp` is unchanged. `build/` is unchanged and was not configured.

(Superseded by §9.7: the file is now on the boot path, and the option and
its object library are gone.)

### 9.6 Task 1 result (2026-09-28): three systems linked, `studio_glue.cpp` kept

**What is on the line now.** In a `-DHL2U_FULL_ENGINE=ON` tree (`build_full`),
`hl2u` links `nilusr_datacache_module.o`, `nilusr_studiorender_module.o` and
`nilusr_vphysics_module.o` — the same localised objects `hl2u_linkprobe` has
linked since §2.6, never the raw archives — plus the two archives the first
attempt's undefined list asked for: `nilusr_ivp` (124 members pulled) and
`nilusr_mathlib_polyhedron` (`GetTempPolyhedron`,
`CPolyhedron_AllocByNew::Allocate`, both from `physics_collide.cpp`). No
`--whole-archive` is involved: an object file is always linked whole, and
neither archive registers an interface. The default build (`build/`,
`HL2U_FULL_ENGINE` off) does not change: a scratch configure of the edited
`CMakeLists.txt` with the option off produces an `hl2u` `link.txt` and
`flags.make` byte-identical (modulo the binary-dir path) to `build/`'s.

Two placement details, both measured rather than chosen:

- **The two archives go in the middle of the line, not at the end.** They sit
  just ahead of `nilusr_mathlib` (through a `HL2U_FULL_ENGINE_HL2U_LIBS`
  variable that is empty when the option is off), because a
  `target_link_libraries` call appended after `nilusr_tier0` would put every
  member ld pulls from them after tier0's in `.ctors`, i.e. constructing
  *before* the allocator (README, init_priority note). The link map confirms
  the result: `.ctors` goes from 145 non-empty inputs to 154; the nine new ones
  are the three module objects (positions 14–16, so they construct last) and
  five IVP members plus `polyhedron.o` (136–141), all ahead of tier1's four
  and tier0's four, which are still the last eight before libstdc++/crtend.
- **By archive path, not target name.** `nilusr_ivp`'s include directories
  and defines (`VPHYSICS_EXPORTS`, `HAVANA_CONSTRAINTS`, `HAVOK_MOPP`,
  `IVP_VERSION_SDK`) are `PUBLIC`; linked by name they propagated into
  `hl2u`'s `flags.make` and recompiled all fifteen of its own sources with
  IVP's flags. `$<LINK_ONLY:>` would be the idiomatic fix and was tried: it is
  silently ignored, because it needs policy CMP0131 (CMake 3.24) and this
  file's `cmake_minimum_required(3.10)` leaves that policy OLD.
  `$<TARGET_FILE:…>` plus `add_dependencies` carries no usage requirements.

**The image is otherwise unchanged — proven, not inferred.** Relinking
`build_full`'s current `link.txt` with exactly the five new items removed
produces an `hl2u.elf` **byte-identical** to the baseline build made before
this change (same tree, same R8-A working-copy sources — their diff hash was
checked before and after). So every byte that differs is contributed by the
five items, and nothing they displaced.

**Link log:** 0 `undefined reference`, 0 `multiple definition`, 0
`discarded section`.

**Interface registrations:** `tools/interface_audit.py
build_full/engine_port/hl2u.elf` → 44 call sites, 44 strings, **PASS**. The
baseline was 37/37 PASS; the seven new strings are exactly the modules' own —
`MDLCache004`, `VStudioDataCache005`, `VDataCache003` (datacache),
`VStudioRender025` (studiorender), `VPhysics031`, `VPhysicsCollision007`,
`VPhysicsSurfaceProps001` (vphysics) — none registered by anything else.

**Module boundary** (docs/TESTING.md §9): `nm --extern-only --defined-only
<name>_module.o | awk '$2 ~ /^[TDBR]$/'` prints nothing for all five modules;
all five exports files still hold only the sentinel.

**Global symbols, before → after:** 18,476 → 22,274 defined globals. None
removed. 3,798 added — 1,833 `T`, 1,268 `W`, 673 `V`, 15 `B`, 9 `D`; every
strong one is IVP, qhull (inside IVP) or a newly pulled tier1/tier2/libc
member, and none is a duplicate (the link would have said). **Three changed
size**, all the same shape: `CFileSystemPassThru::{AsyncRelease,
AsyncReadMultiple, FreeOptimalReadBuffer}`, inline forwarders from
`filesystem_passthru.h`, whose COMDAT copy is now `nilusr_datacache_module.o`'s
(first on the line) instead of `libnilusr_filesystem.a`'s. Disassembled both:
each is GCC's speculative devirtualisation of the same one-line forwarder
("while the vtable slot is still the pass-through, unwrap one level; then
tail-call"), unrolled to a different depth. Same behaviour; not a
wrong-winner in the §9.10.10 / `materialSortInfoArray` sense.

**Two ConVars stop being dangling references.** Of the 25 ConVar/ConCommand
names the three modules declare, two already appeared in the baseline image
as *references* with no definition: `developer` (`tier1/KeyValues.cpp`'s
`ConVarRef r_developer`) and `r_rootlod` (`gameui/OptionsSubVideo.cpp`'s
`ConVarRef`; `mdlpanel.cpp`'s definition is in `nilusr_matsys_controls`, which
`hl2u` does not link). `datacache.cpp` and `mdlcache.cpp` define both, so once
`ConVar_Register` runs those refs bind to real ConVars. Both default to `"0"`,
the same value a `ConVarRef` to a missing variable reads, so no first-frame
behaviour should change; the video-options dialog's model-detail setting now
has a variable to write to. Nothing else in the modules shares a name with the
baseline.

#### Size

`build_full/engine_port/hl2u.elf`, same sources either side
(`powerpc-eabi-size -A`):

| | before | after | delta |
|---|---:|---:|---:|
| `.text` | 4,374,152 | 5,849,368 | +1,475,216 |
| `.rodata` | 1,142,928 | 1,242,316 | +99,388 |
| `.eh_frame` | 707,116 | 903,560 | +196,444 |
| `.data` | 85,968 | 103,476 | +17,508 |
| `.bss` | 587,044 | 4,305,012 | **+3,717,968** |
| loaded total (`size` dec) | 6,899,084 | 12,405,608 | **+5,506,524** (5.25 MiB) |
| `hl2u.rpx` | 4,398,125 | 5,512,958 | +1,114,833 |
| `hl2u.elf` (mostly DWARF) | 84,816,676 | 119,220,704 | +34,404,028 |

`.bss` is almost entirely one object: `g_StudioRender` (studiorender's
`CStudioRender` singleton, file-static), **3,686,960 bytes** — 99% of the
`.bss` growth. It is zero-fill, so it costs RPX nothing but is resident from
boot. Against the ~992 MiB free at boot, the whole delta is about 0.5%.

#### Why `src/world/studio_glue.cpp` was not deleted

(Deleted since, in task 2b: §9.8.)

§3.5 decided the deletion on the premise that `mdlcache.cpp` would supply the
real definitions once `nilusr_datacache` was on the line. It does not, for
seven measured reasons; the first two alone make the deletion a build break.

1. **Datacache's definitions are invisible to `hl2u`.** In
   `nilusr_datacache_module.o` all five —
   `studiohdr_t::{FindModel,GetVirtualModel,GetAnimBlock,GetAutoplayList}` and
   `virtualgroup_t::GetStudioHdr` — are `t` (local): §2.6's localisation, with
   an exports file that lists nothing. The link map (`-Wl,-Map`, relinked to a
   scratch path; the relinked `.elf` is byte-identical to the build's) puts
   all five of datacache's copies under *Discarded input sections*
   (garbage-collected: nothing live in the module calls them), and every
   global definition of the four that survive `--gc-sections` comes from
   `CMakeFiles/hl2u.dir/src/world/studio_glue.o`, at the same sizes as the
   baseline (`GetAnimBlock` 0x5a0, `GetVirtualModel` 0x328, `FindModel` 0x34,
   `GetStudioHdr` 0x8; `GetAutoplayList` is collected in both images).
   **Measured:** relinking with `studio_glue.o` removed fails with 25
   `undefined reference` lines plus ld's "more undefined references follow":
   18 for the four methods, from `public/studio.cpp` (12) and
   `public/studio_virtualmodel.cpp` (6), and 7 for all five `world::` helpers,
   from `mdl_load.cpp` (5) and `mdl_anim.cpp` (2).
2. **The `world::` helpers are the port's model loader, not glue.**
   `FindOrLoadGroupFile`, `ReadAndSwapVVD`, `ReadAndSwapVTX`,
   `SetStudioFileSystem` and `UnloadStudioGlue` are called from
   `src/world/mdl_load.cpp` (5 sites) and `src/world/mdl_anim.cpp` (2 sites).
   Nothing in datacache replaces them for *that* path; they live exactly as
   long as `mdl_load.cpp` is how models are loaded.
3. **Datacache's five are not a per-method drop-in even if exported.** Like
   `engine/ModelInfo.cpp`'s, they key on `VirtualModel()` —
   `studiohdr2_t::virtualModel` holding an `MDLHandle_t` — and read
   `virtualgroup_t::cache` as an `MDLHandle_t` (`VoidPtrToMDLHandle`,
   `& 0xffff`). Every `studiohdr_t` in `hl2u` today comes from
   `world::FindOrLoadGroupFile`: HL2-era, `studiohdr2index == 0`, so
   `VirtualModel()` is `nullptr` → handle 0; and the port stores a
   `studiohdr_t *` in `cache`. The five switch together with the loader, or
   not at all.
4. **Nothing initialises the cache.** No code calls
   `CMDLCache::Connect`/`Init`, so `m_pModelCacheSection` and its siblings are
   NULL (`CMDLCache::Init` is the only place `g_pDataCache->AddSection` runs)
   and `g_pMDLCache` itself is still NULL. That is task 2.
5. **Datacache cannot load a model on this host yet.** `CMDLCache::ReadFileNative`'s
   non-`IsX360()` branch reads the file raw; the only byteswap in
   `mdlcache.cpp` is the X360 `UpdateOrCreate` → `MdlcacheCreateCallback` →
   `StudioByteSwap::ByteswapStudioFile` route, which writes `.360.*` files and
   for `.ani` calls `ByteswapANI` — the call WORLD.md §9.10.11 measured never
   returning. Routing models through `g_pMDLCache` therefore needs an `// HL2U:`
   edit to `mdlcache.cpp` that swaps `.mdl`/`.vvd`/`.vtx` on read (with
   `studio_glue.cpp`'s `SourceIsNative( !bSwap )` override) and moves the
   port's per-block `SwapAnimationData` into the anim-block path. One thing
   this finds in the port's favour: `ReadFileNative` *synthesises* a
   `studiohdr2_t` when `studiohdr2index == 0` (padding the buffer and fixing
   `length`), so WORLD.md §9.10.9's "no studiohdr2, so `SetVirtualModel`
   cannot store the pointer" obstacle disappears for models datacache loads —
   provided the swap runs *before* that padding, since the padding reads
   `studiohdr2index` and writes `length` in native order.
6. **A silent hazard exists from the moment the cache is used, until
   `studio_glue.cpp` goes.** `nilusr_studio` is not inside the datacache
   module, so `CMDLCache::GetVirtualModelFast` → `virtualmodel_t::AppendModels`
   (`studio_virtualmodel.cpp`) → `studiohdr_t::FindModel` resolves to
   **`studio_glue.cpp`'s** global copy (stores a `studiohdr_t *` in
   `virtualgroup_t::cache`), while datacache's own code calls **its local**
   `virtualgroup_t::GetStudioHdr` (reads `cache` as a handle). The first
   `IMDLCache` call on a model with `$includemodel`s would build a virtual
   model of pointers and read it back as handles — no error, wrong skeleton.
   Task 2 may Connect/Init the datacache (that calls none of this) but must
   not route any model through `g_pMDLCache` while `studio_glue.cpp` exists.
7. **The deadline is fixed, and loud.** `engine/ModelInfo.cpp` (compiled
   into `nilusr_engine`, which is not localised) defines all five as strong
   globals, and registers `IVModelInfo`/`IVModelInfoClient` from static
   initialisers — so `nilusr_engine` will be whole-archived like every other
   registering library, and `ModelInfo.o` linked whether referenced or not.
   The moment it joins `hl2u`'s line — task 9 at the latest, since `Host_Init`
   is engine code throughout — those collide with `studio_glue.cpp`'s as
   `multiple definition` errors. §3.5's four-way row already names the
   engine's copy as the winner.

**So: what unblocks the deletion, and when.** Task 2 is necessary (item 4) and
not sufficient. The deletion belongs to a task this list did not have, now
inserted as §9.4 task **2b**: *route `mdl_load.cpp`/`mdl_anim.cpp` through
`g_pMDLCache->FindMDL`/`GetStudioHdr`/`GetVertexData`/`GetHardwareData`, with
the `// HL2U:` swap of item 5 in `mdlcache.cpp`, and delete `studio_glue.cpp`
in the same change* — the same change, because of item 6. Until `nilusr_engine`
is linked, the five methods then need a global home: listing them in
`engine_port/linkprobe/nilusr_datacache_exports.txt` is the bridge, and it has
to be undone when `nilusr_engine` brings `ModelInfo.cpp`'s copies in (that
pairing is exactly the §2.6 `engine` vs `datacache` duplicate the localisation
fixed). If that task is skipped, the first task that links `nilusr_engine`
cannot link, which is the right failure: loud and at build time.

#### Under Cemu: A/B, same sources (2026-09-28, HEAD 0a3b0a4)

**B** is `build_full/engine_port/hl2u.rpx`. **A** is its twin: the same
objects and archives relinked without the five task-1 items, then run through
`elf2rpl`. That relink was shown above to be byte-identical to a pre-change
build, so A is "today" for exactly B's sources. Each binary ran twice: once on
`background01 freeze`, which draws the menu over the world, and once on
`d1_trainstation_01 freeze`. Each run was captured twice, 3 s apart, and the
log was copied. Three launches hit the known flake (60 s at "SD card mounted",
then "Thread failed to initialize") and were relaunched: two of A's and one of
B's. `hl2u_map.txt` was restored afterwards, and `settings.xml` is unchanged
(md5).

- **Logs:** the two binaries print the same number of lines (menu 944/944,
  d1 1287/1287). Four kinds of difference were removed before comparing:
  timestamps, Cemu's per-binary identity lines (title ID, RPX hash, module
  name, shader-cache count), pointer values, and decimals.
  - The `HL2U:` lines then match exactly (580/580, 834/834). One d1 counter
    differs: the animation line's "pose changed on 1190 / 1189 decode(s),
    repeated on 119 / 120". That is a timing-dependent count.
  - Cemu's own lines match exactly.
  - Every line matching error/fail/warning/assert is the same list on both
    sides: 10 per run, six of them Cemu's `CreateDir … sdcard/fs:` noise. No
    module constructor printed anything.
- **Boot:** launch to `main()` took 2.97–2.99 s for both. `main()` to the
  first frame report:

  | | A | B |
  |---|---:|---:|
  | menu | 6.25 s | 6.28 s |
  | d1 | 7.63 s | 7.85 s |

- **Memory:** B has 4–5 MiB less in the largest block and 8 MiB less in the
  8 MiB-chunk total at every `mem` checkpoint. That fits the +5.25 MiB image.
  Figures are largest block / total in 8 MiB chunks:

  | checkpoint | A | B |
  |---|---|---|
  | before filesystem | 995 / 992 MiB | 991 / 984 MiB |
  | d1, after map load | 730 / 728 MiB | 726 / 720 MiB |
  | menu map, after map load | 841 / 840 MiB | 836 / 832 MiB |

- **Frame time:** the report's TOTAL was 17.86 / 17.07 ms (menu) and
  16.89 / 17.04 ms (d1). All four overlays read 60 FPS.
- **Screenshots:**
  - Menu, A vs B: 5 pixels differ, all in the window's bottom-left corner
    (x 0–2, y 717–719). The rest is identical, including the menu text and
    the FPS box.
  - d1, A vs B: 1,617 pixels differ by more than 8. 1,605 of them are inside
    the two animated citizens' box (x 259–347, y 353–488) and 12 are window
    corners. The second pair differs in 84 pixels: 24 on the citizens and 60
    in the FPS digits (A read 60.50, B 60.00).
  - Staleness: within each d1 run the two shots differ on the citizens, and
    A's FPS went from 60.00 to 60.50, so those are live frames. Within each
    menu run the two shots are pixel-identical: both read 60.00 and no
    animated model is in view. The menu captures are therefore not proven
    live by their pixels, only by the process being up and the log having
    passed its frame report.

**Task 1 acceptance: met, on Cemu.** Nothing the three modules add shows in
the log or the picture. The only measurable effects are the memory and the
image size.

#### Not yet verified

- Only Cemu has run this image. The seven new interfaces are registered and
  still never requested. The two `ConVarRef`s that now bind were not observed
  directly: the log has no line for them.
- No constructor in the three modules or the five IVP objects has been
  audited for what it does before `main()`; the placement guarantees only
  that they run after tier0's allocator exists.
- `hl2u_linkprobe` was not rebuilt: its `link.txt` and `flags.make` were not
  regenerated by this change (timestamps unchanged since 2026-09-18/19), so
  its inputs are unchanged by construction.

### 9.7 Task 2 result (2026-09-28): two groups, started by `main()`

`main()` no longer calls `Connect`/`Init` on any system. Commit 45f83b9
changed `engine_port/src/engine/appsystem_group.cpp`, a new
`appsystem_group.h`, `main.cpp` and `engine_port/CMakeLists.txt`:

- **`CHL2UBaseAppSystemGroup`** holds cvar and filesystem. It is the port's
  `CSteamApplication`. Its `PreInit` mounts the search paths: the three path
  IDs, the five VPKs and `platform/`. `main.cpp`'s copy is deleted, so
  `PreInit` is now the only list. `BringUpFileSystem` mounts the SD card,
  calls `Startup()`, then runs the round-trip probe.
- **`CHL2UAppSystemGroup`** is the port's `CSourceAppSystemGroup`. Its parent
  is the base group. Its list is input, materials, then datacache ×3,
  studiorender and vphysics, then vguimatsurface and vgui2. The five engine
  systems are compiled in only under `HL2U_LINKS_ENGINE_MODULES`. That define
  is set on this one source file in the task-1 block, so it is present
  exactly when the module objects are linked. `Create()` also calls
  `SetShaderAPI("shaderapiwiiu")`. `main()` starts the group where
  `BringUpMaterialSystem` used to be called.
- **What stayed in `main.cpp`.** Everything after the material system's
  `Init`: `AllowThreading`, the config from `wiiu::getTVSize`, `SetMode`,
  `SetGamma`, and `Begin`/`EndLightmapAllocation`. `ModInit`/`UpdateConfig`
  are still not called. `BringUpVGui` keeps its non-`Connect`/`Init` half.
  `VGui_InitInterfacesList` and `StartGameUI` still take the static factory.
- **The vgui sound hook** now uses tier3's `g_pMatSystemSurface` instead of
  the `g_pVGuiSurface->QueryInterface(...)` workaround.
- **Teardown** is `HL2U_AppSystemGroup()->Shutdown()`, then the base group's.
  This replaces `pFileSystem->Shutdown()`. `gx2::`, `snd::` and `wiiu::`
  teardown are where they were.
- **CMake.** `nilusr_appframework` is now defined outside
  `HL2U_FULL_ENGINE`, and `hl2u` links it in both configurations, ahead of
  `nilusr_public_shared`. It is not whole-archived: it registers no
  interface. `posixapp.o` is not pulled. The `HL2U_APPSYSTEM_GROUP_SKELETON`
  option and its object library (§9.5) are gone.
- **The factory.** `HL2U_AppSystemFactory()` exposes the groups' factory,
  `AppSystemCreateInterfaceFn`. `main.cpp` uses it for the filesystem and the
  material system. It is only valid after the base group's `Startup()`
  (§9.2's `s_pCurrentAppSystem` cost).

#### Why two groups, not the one this row asked for

`CAppSystemGroup::Startup()` is one call. It runs `Create`, `Connect` on every
system, `PreInit`, then `Init` on every system, with no stop in between
(`AppSystemGroup.cpp:410-446`; `ConnectSystems`/`InitSystems` are private).
With the filesystem and the material system in one list, `main()` could not
read a file until materials, vgui2 and vguimatsurface had all run `Init`.
That moves four things `main.cpp` orders on purpose:

1. `snd::Init` runs before the material system, per its comment, "so a
   failure here is unambiguously an audio failure".
2. The BSP probe and load run before it, per its comment, "so a fault in it
   is unambiguously a BSP fault".
3. `hl2u_map.txt`'s `vguimessages` word appends `-vguimessages`.
   `CVGui::Init` is its only reader (`vgui.cpp:1162`), and that `Init` would
   already have run. The switch would stop working without any error.
4. The "before material system" memory checkpoint would measure nothing.

Valve's launcher splits the same way. `CSteamApplication::Create`
(`posixapp.cpp:105`) adds exactly cvar (through `VStdLib_GetICVarFactory()`)
and the filesystem. `CSourceAppSystemGroup`'s list (`launcher.cpp:668`) has
no filesystem, and `FindSystem` reaches it through the parent. None of the
seven constraints in the task brief needed one group; the row's wording did.
If one group is wanted anyway, it costs the four items above, and the
"vguimessages" one is a silent loss.

#### `AddSystem`, as built

Every `AddSystem` call succeeds in both images. The group logs each list:

```
default image:
HL2U: app system group [base: cvar]: 1 system(s) added: VEngineCvar004
HL2U: app system group [base: filesystem]: 1 system(s) added: VFileSystem022
HL2U: app system group [main]: 4 system(s) added: InputSystemVersion001, VMaterialSystem081, VGUI_Surface030, VGUI_ivgui008

-DHL2U_FULL_ENGINE=ON image (base group identical):
HL2U: app system group [main]: 9 system(s) added: InputSystemVersion001, VMaterialSystem081, VDataCache003, MDLCache004, VStudioDataCache005, VStudioRender025, VPhysics031, VGUI_Surface030, VGUI_ivgui008
```

After `Startup()`, the port's tier3 globals are logged. Values are from the
full image's menu run:

```
HL2U: app system group up: g_pMatSystemSurface=0x1060f180 g_pInputSystem=0x1021471c g_pDataCache=0x102394f4 g_pMDLCache=0x102395a8 g_pStudioRender=0x105be460 g_pPhysicsCollision=0x105bf988
```

`g_pMatSystemSurface` is non-NULL in both images; the default image's value
was `0x1023bb80`. The four datacache/studiorender/vphysics pointers are `0x0`
in the default image, as they should be.

**Datacache is `Init`'d and loads nothing.** `CMDLCache::Init` creates its
three cache sections. `CStudioRender::Init` creates its debug materials.
Neither printed a line. `g_pMDLCache` in `hl2u`'s tier3 copy is now
non-NULL. Nothing in `hl2u` reads it: `src/world/mdl_anim.cpp:312` builds
its `CStudioHdr` with `NULL`, and `studio_glue.cpp` does not consult it. So
§9.6 item 6's hazard is not reached. Task 2b still owns the routing.

#### What runs differently

These are the only behavioural differences found. Each was measured, except
the cause given in the third.

- **The input system's `Init` runs for the first time.** Before this
  change, nothing called `CInputSystemWiiU::Init` (`inputsystem_wiiu.cpp:59`).
  So `VPADInit`, `KPADInit` and `WPADEnableURCC` had never been called,
  although that file's comment says real hardware needs `VPADInit`. Now the
  group calls it. Cemu logs two new lines, `Unsupported lib call:
  vpad.VPADInit` and `padscore.WPADEnableURCC` (Cemu stubs both). No input
  was exercised by these runs.
- **vguimatsurface's `Init` now runs before `SetMode`, not after.** That
  order is Valve's; the port's old order was the reverse. It shows in the log
  as seven lines that moved: `texture 32x32 …` and six `[shadow take -> 0]
  vs='wiiu_textured_vs' …` lines. They are the `VGUI_White` material and the
  first font page. They now print before the "app system group up" line
  instead of after "GX2 device up". The menu draws identically (below).
- **Mounting the search paths is about 1.3 s faster.** `PreInit` runs
  between `Connect` and `Init`, so the VPKs are added *before*
  `CBaseFileSystem::Init`. That is Valve's order too. Before, they were added
  after it. The seven mounts took 1.28 s after `Init` (100–320 ms each) and
  23 ms before it. `Connect`+`Init` itself went from 0.73 s to under 10 ms.
  The likely cause is that `Init`'s `InitAsync` starts the `IOJob` thread
  pool, and reads issued afterwards take the async path
  (`filesystem_async.cpp:800`, synchronous only when `!m_pThreadPool`). That
  is a reading of the code and was not instrumented. The mounted set is the
  same: all seven `mounted …` lines, and identical world/material/model
  census lines.

#### Under Cemu: A/B (2026-09-28)

A is HEAD before the change (`c85ec01` sources plus R9-D's comment-only
`mdl_anim.h`), built in both trees. B is 45f83b9. Each binary ran on
`background01 freeze` and `d1_trainstation_01 freeze`. Each run was captured
twice, 3 s apart, starting 6 s after the first frame report, and the log was
copied. The binaries tested are byte-identical to what `build/` and
`build_full/` now hold (`cmp`). `hl2u_map.txt` was restored afterwards.
`settings.xml` has the same MD5 before and after.

- **Logs.** Timestamps, pointers and decimals were stripped, and each log
  was compared up to its first frame report. B prints four more `HL2U:`
  lines in every run: menu 586 → 590, d1 840 → 844. The differences are
  exactly these:
  - `cvar system connected` now prints after the search paths, not before
    the first `mem` line. The cvar system is `Connect`ed inside the base
    group's `Startup()` now.
  - Five lines are new: the three `app system group […]` lists and
    `app system group up`.
  - The seven vguimatsurface lines moved, as described above.
  - The `anim:` census counters differ, in every A/A pair too. For example,
    "pose changed on 1191 / 1190 decode(s)" is timing, and so is "last
    decode: 6 / 0 bone(s)" on the menu map.

  Cemu's own lines match, apart from the two new `Unsupported lib call`
  lines and the shader-cache count, which is keyed by binary hash. Lines
  matching error/fail/warn/assert are the same list in A and B.
- **Screenshots** were compared on the client area (1280×718), counting
  pixels that differ by more than 8.
  - Menu, default image: 0 pixels differ, in both shots.
  - Menu, full image: 0 in the first shot. The second shot differs by 94
    pixels, all inside the FPS digits (x 654–667, y 20–29), because B's
    overlay changed between its two shots.
  - d1: 166 / 781 pixels differ (default) and 635 / 1,924 (full). Every
    differing pixel is inside the animated citizens' box (x 255–350,
    y 345–490) or the FPS box. None is outside them.
  - Liveness: within each d1 run the two shots differ on the citizens and
    the FPS overlay, so those frames are live. Within each menu run the two
    shots are identical, except the full image's FPS digits in B. So the
    menu captures prove liveness only by the process being up and the log
    having passed its frame report.
- **FPS / frame time.** Every overlay read 60.00–60.50. The first report's
  TOTAL was 17.0–17.9 ms on both sides.
- **Memory.** Every `mem` checkpoint is identical to the MiB on every map in
  both images. That includes "after material system", which now also covers
  vgui2's and vguimatsurface's `Init`. For example, default menu reads
  995/992, 987/984, 907/904 and 841/840 MiB (largest block / 8 MiB-chunk
  total) in both A and B. Full d1 after map load reads 726/720 in both.
- **Boot.** Launch to `main()` is 2.96–3.14 s on both sides. `main()` to the
  first frame report, excluding thread-stall runs:

  | | A | B |
  |---|---:|---:|
  | menu, default (11 A / 8 B launches) | 6.19–6.81 s | 4.48–4.82 s |
  | menu, full | 6.54, 6.60 s | 4.80 s |
  | d1, default | 7.83, 8.16 s | 5.93 s |
  | d1, full | 7.70 s | 6.05 s |

  The ~1.9 s saved is the mounting difference above.
- **Size.** Loaded size (`size`, dec) grew by 11,908 bytes (default) and
  11,896 bytes (full). `hl2u.rpx` grew by 9,289 and 9,719 bytes.
  `AppSystemGroup.o`'s one static initializer is an empty function (`blr`).
- **Link and audit.** Both links show 0 `undefined reference`, 0
  `multiple definition` and 0 `discarded section`. `tools/interface_audit.py`
  reports 37/37 PASS (default) and 44/44 PASS (full), the same as the
  baselines. The full default build (`cmake --build .`, all targets) also
  succeeds.

#### Teardown, run once per image

The groups' `Shutdown()` had never run: before this change the port's
teardown shut down only the filesystem. It was exercised with a temporary,
uncommitted build that called `wiiu::requestExit()` at frame 900 and logged
each step. In both images, the main group shut down in 19–24 ms and the base
group in 550–630 ms (stopping the `IOJob` pool). `snd::` and `wiiu::` then
ran, and Cemu logged `The title terminated the process by calling
coreinit.exit(0)`.

The only other line was `FSC: File create failed for
…/sdcard/fs:/vol/external01/platform/config/ingamedialogconfig.vdf`. That is
`CVGui::Shutdown` → `SaveUserConfigFile` writing to an `fs:`-prefixed path.
It is the same malformed prefix as the six `CreateDir … sdcard/fs:` lines
every run already logs at startup. It predates this change; the write simply
fails.

#### The start-up thread stall, counted

**Superseded (2aaa6eb): this was not a Cemu flake, and relaunching was the
wrong advice.** It is a lost wakeup in Cemu's `OSFastMutex`/`OSFastCond`,
which tier0's pthread-backed `CThreadEvent` sat on; on `__WIIU__` that event
now uses coreinit's `OSEvent`, and the stall went from 10/30 launches to
0/30. docs/TESTING.md, "The 60 s start-up stall", has the mechanism and the
counts. What follows is the record as it stood before that.

The known flake is a 60 s stall followed by `Thread failed to initialize`.
That message is `CThread::Start`'s (`public/tier0/threadtools.inl:191`),
printed when `WaitForCreateComplete` times out after 60 s. In every
occurrence it is inside the filesystem's `Init`, which is `InitAsync`
starting the `IOJob` pool. So it moved with `Init`. It used to follow `SD
card mounted`; it now follows `mounted platform_misc_dir.vpk`. The run then
continues normally, with one pool thread short.

Counted this session: B stalled on 6 of 19 launches, A on 2 of 19.
Task 1's A/B (§9.6) recorded 3 of 12 on the old order. Taken together, that
is 6/19 against 5/31. This is suggestive, not established, and nothing here
explains why the order of mounting and `Init` would change the odds. It is
recorded so the next person who counts has a baseline. The wait in
`CThread::Start` is also a latent use-after-scope: `createComplete` is a
stack `CThreadEvent` that the child thread signals, possibly after
`Start` has returned. That is pre-existing, and nothing here touches it.

#### Not verified

- Real hardware. In particular, the first real `VPADInit`/`KPADInit` call
  has only run under Cemu's stubs, and no controller input was exercised.
- `vguimessages` still turning the trace on. The order that keeps it
  working was checked by reading the code (`CVGui::Init` still runs after
  `hl2u_map.txt` is parsed), not by a run with the word set.
- The `uitest` scripted menu run, and any run with a pad.
- Failure paths: a missing SD card, or a group failing at a named stage.
  Neither was induced.
- `hl2u_linkprobe` was not rebuilt. `nilusr_appframework` moved in
  `CMakeLists.txt` with the same sources and flags, and the probe still
  links it by name.
- The cause of the faster mounting, and whether the stall rate really
  changed. (The stall is explained and fixed since: see the note at the top
  of "The start-up thread stall, counted".)

### 9.8 Task 2b result (2026-09-28): models through `g_pMDLCache`, `studio_glue.cpp` deleted

`src/world/studio_glue.cpp` and `studio_glue.h` are gone. `mdl_load.cpp`
gets the `.mdl` and `.vvd` from `g_pMDLCache`, and `mdl_anim.cpp` builds
its `CStudioHdr` from the cache's header. The five `studiohdr_t` /
`virtualgroup_t` methods are datacache's own. The default build links
datacache, studiorender and vphysics too, so there is one model path.
**Built, linked and accepted under Cemu in both configurations**
("Under Cemu" below).

#### The design

- **Accessors.** `FindMDL` gives a handle, and each `CStudioModel` holds
  that one reference until `UnloadModels` calls `Release`. `GetStudioHdr`
  returns the header, and `IsErrorModel` still counts a missing model as
  failed rather than drawing `error.mdl`. `GetVertexData` returns the
  `.vvd`, which is then flushed (`MDLCACHE_FLUSH_VERTEXES`): the port keeps
  its own copy of the vertices, and the old loader dropped its buffer too.
  `mdl_anim.cpp` passes `g_pMDLCache` to `CStudioHdr`, as the engine's own
  consumers do. The `.vtx` is **not** read through the cache. Its only
  `.vtx` consumer is `GetHardwareData`, which builds studiorender's meshes
  and frees the file, and the port does not draw through studiorender.
  `mdl_load.cpp` reads the `.vtx` itself and calls the vendored
  `StudioByteSwap::ByteswapVTX`. (WORLD.md §9.19.3.)
- **Where the handle lives on a v44 model.** It goes in a `studiohdr2_t`
  that datacache synthesises. `CMDLCache::ReadFileNative` already pads any
  header with `studiohdr2index == 0` with a zeroed `studiohdr2_t`, and
  `ReadMDLFile` stores the handle in its `virtualModel` slot. This tree
  keeps `virtualModel` in `studiohdr2_t`, not in `studiohdr_t` as stock
  2013 does, so without the padding its old models would have nowhere to
  keep one. That removes the reason for studio_glue's side table
  (WORLD.md §9.10.9). The one constraint is order: the byteswap has to run
  before the padding, because the padding reads `studiohdr2index` and
  writes `length`.
- **The byteswap, in `datacache/mdlcache.cpp` under `// HL2U:`.** There are
  seven edits, all gated on `IsByteswappedAssetPlatform()`, so a
  little-endian build compiles the file as before:
  1. `Init` configures `StudioByteSwap` once, next to the 360's branch:
     `ActivateByteSwapping(true)`, then `SourceIsNative(false)` because
     `ActivateByteSwapping` sets it from `IsPC()`, then `SetVerbose(false)`.
     These are the three calls `EnsureStudioSwapConfigured` made.
  2. `ReadFileNative` runs `ByteswapMDL` through a helper,
     `HL2U_SwapMDLBuffer`, before the studiohdr2 padding. The helper
     refuses anything that does not start `IDST`, so `ReadMDLFile`'s own id
     check still rejects non-models.
  3. and 4. `VerifyHeaders` swaps the fields it compares in its header-only
     `.vvd`/`.vtx` reads. This code runs only at `developer` ≥ 2. Without
     the swap, every model would fail verification there.
  5. `ProcessDataIntoCache`'s `MDLCACHE_VERTEXES` case runs `ByteswapVVD`
     into a temporary, before `BuildAndCacheVertexData` checks
     id/version/checksum. `Studio_LoadVertexes` then applies the fixup
     table, which makes the port's own fixup walk redundant. It was
     removed.
  6. `MDLCACHE_STUDIOHWDATA` runs `ByteswapVTX` the same way. Nothing
     reaches this case today; it is the path studiorender will take.
  7. `MDLCACHE_ANIMBLOCK` swaps the block in place with
     `world::SwapAnimBlock`, before `CacheData`. That is the port's
     per-block `.ani` swap (WORLD.md §9.10.11), moved verbatim into
     `src/world/ani_swap.cpp`. The cache reads one block at a time, so the
     walk is now bounded by the block, and it needs no "already swapped"
     flag: each load is a fresh read. `ani_swap.cpp` is compiled into
     `nilusr_datacache`, not into `hl2u`. That keeps the module object
     self-contained (`hl2u_linkprobe` links it without hl2u's sources) and
     keeps the function local. `.phy` is not swapped. `GetVCollide` would
     need it, and nothing calls it yet.
- **The five methods: exported, but only for hl2u.** The brief's plan was
  to export them from `nilusr_datacache_exports.txt`. That plan does not
  survive `hl2u_linkprobe`, which whole-archives `nilusr_engine`: its
  `ModelInfo.o` already defines all five as strong globals (`nm`), so a
  shared export would be five multiple definitions in the probe. So
  `hl2u_add_game_module` gained an optional variant name.
  `hl2u_add_game_module(nilusr_datacache hl2u)` localises the same archive
  against `linkprobe/nilusr_datacache_hl2u_exports.txt`, which lists the
  five, into `nilusr_datacache_hl2u_module.o`. Only hl2u links that
  variant. The probe keeps `nilusr_datacache_module.o`, whose exports file
  is unchanged and still exports nothing. **This is a bridge.** When
  `nilusr_engine` joins hl2u's line (task 9 at the latest), delete the
  variant and let `ModelInfo.cpp`'s copies win, as §3.5's table already
  says. That exports file carries the same instruction. The two sets
  differ only in `g_MDLCache` versus `g_pMDLCache`: they read the same
  handle and call into the same cache.
- **§9.6 item 6's hazard is closed by construction.** The one image now
  has a single definition of each method, and `FindModel` stores what
  `GetStudioHdr` reads: an `MDLHandle_t`, in both.

#### The default build: option (a), the modules link in every configuration

`studio_glue.cpp` could only be deleted if the default image had
somewhere else to get models. The alternative was to keep it for the
default build only: two model paths, with §9.6 item 6's two meanings of
`virtualgroup_t::cache` kept alive in one of them. That would have defeated
the task. So `nilusr_studiorender`, `nilusr_datacache`,
`nilusr_mathlib_polyhedron`, `nilusr_ivp`, `nilusr_vphysics`,
`hl2u_add_game_module` and the "hl2u: datacache, studiorender, vphysics"
block moved out of `if(HL2U_FULL_ENGINE)` unchanged, apart from the edits
named above. `HL2U_FULL_ENGINE_HL2U_LIBS` became the unconditional
`HL2U_ENGINE_MODULE_LIBS`. `HL2U_LINKS_ENGINE_MODULES` is now set in both
configurations, so the default image's main group Connects/Inits the same
nine systems §9.7 lists for the full image. vphysics cannot be left out:
`CMDLCache::Connect` fails unless `g_pPhysicsCollision` and
`g_pStudioRender` are connected.

What it costs, measured in a clean scratch tree built from `git archive
HEAD`, configured like `build/` (identical `link.txt` and `flags.make`
modulo paths), with R10-B's uncommitted instrumentation absent:

| default image | before (HEAD) | after | delta |
|---|---:|---:|---:|
| `.text` | 4,383,200 | 5,854,788 | +1,471,588 |
| `.rodata` | 1,144,592 | 1,244,184 | +99,592 |
| `.eh_frame` | 709,004 | 904,944 | +195,940 |
| `.data` | 85,976 | 103,484 | +17,508 |
| `.bss` | 593,396 | 4,311,284 | **+3,717,888** |
| loaded (`size` dec) | 6,918,044 | 12,420,560 | **+5,502,516** (5.25 MiB) |
| `hl2u.rpx` | 4,408,082 | 5,519,495 | +1,111,413 |

These are §9.6's task-1 numbers again, now paid by the default image:
`.bss` is almost entirely `g_StudioRender` (3.69 MB, zero-fill). Build
time at `-j8`: a clean default build of HEAD took 3 min 50 s, and the
incremental build to "after" took another 2 min 42 s, almost all of it
IVP's 172 files. The default image and the full image now differ by 64
loaded bytes (12,420,560 against 12,420,624). What still separates the two
configurations is the rest of the engine, the game DLLs and the probe, none
of which hl2u links.

#### Link, audit, symbols

- **Links.** Default `hl2u`, full `hl2u` and `hl2u_linkprobe` (full
  `cmake --build .`, all targets, 14 min 24 s from clean): 0 `undefined
  reference`, 0 `multiple definition`, 0 `discarded section`.
- **`tools/interface_audit.py`:** default **44/44 PASS** (was 37/37; the
  seven new strings are the three modules' own, as in §9.6). Full
  **44/44 PASS** (unchanged).
- **Who wins the five**, from a link map of the default image (relinked to
  a scratch path, byte-identical to the build's output). `FindModel`,
  `GetVirtualModel`, `GetAnimBlock` and `virtualgroup_t::GetStudioHdr`
  come from `nilusr_datacache_hl2u_module.o`, at 0x50, 0x40, 0x2c and 0x10
  bytes. `GetAutoplayList` is under "Discarded input sections", as it was
  before: nothing calls it. `studio_glue` appears nowhere in the map.
  `world::SwapAnimBlock` is live, from the same module. In
  `hl2u_linkprobe.elf` the five are `ModelInfo.o`'s, and the probe's
  `nilusr_datacache_module.o` still has them as `t`.
- **Module boundary.** `nm --extern-only --defined-only … | awk '$2 ~
  /^[TDBR]$/'` prints exactly the five for `nilusr_datacache_hl2u_module.o`
  and nothing for the other four modules. docs/TESTING.md §9 says "nothing
  for all five modules" and now needs that exception written in.
  `world::SwapAnimBlock` is `t`.
- **Full image size.** Against `build_full`'s HEAD image, identical to
  §9.7's: `.text` −3,628 bytes (studio_glue's code out; datacache's four
  methods kept, since they are now referenced; `ani_swap` and the
  `// HL2U:` helpers in). Loaded total 12,424,300 → 12,420,624. `.data`
  differs by a few hundred bytes of `__FILE__` strings because the after
  image was built under a longer path, so it is not a real delta.

#### Before Cemu: what the content says

Measured host-side over every MDL in the mounted VPKs, before relying on
the cache's behaviour. These are predictions from the files, not
observations of a run:

- The cache runs `Studio_ConvertStudioHdrToNewVersion`, which the flat
  cache never did. On this content it should change nothing. Its
  below-v46 branch disables sectioned animations, and there are none: all
  54 models with sectioned animations are v46 or v48. Its below-v47
  branch zeroes `unused4` and the zero-frame fields, and all of those are
  already 0 in all 2131 such models.
- The bounded per-block `.ani` walk accepts all 10,611 animations or
  sections in all 68 models that have anim blocks, and refuses none.
- `mod_forcedata` defaults to 1, so every model load builds its virtual
  model and reads **all** of its anim blocks. For the 17 skeletal models in
  the two test maps' anim census, that is 16 `.ani` files and 8.49 MB of
  blocks, against the flat cache's 4 whole files and 4.41 MB. So about
  4 MB more is expected after a map load, on top of the default image's
  5.25 MiB.

#### Under Cemu (2026-09-28): acceptance met

**Images.** `build/` (default) and `build_full` (full), built in-tree. The
census and memory runs used HEAD 2aaa6eb: b3cc479 plus R10-B's `OSEvent`
thread fix. The final confirmation runs used e8c260c plus the `mdl_anim.cpp`
fix below. Both images now differ in loaded size by 0 bytes (12,418,048
each). **Before** is §9.7's post-change logs and screenshots of the same two
maps (task 2's images). Each run was `background01 freeze` or
`d1_trainstation_01 freeze`, captured twice, 3 s apart, starting 6 s after
the first frame report. `hl2u_map.txt` and `settings.xml` were restored at
the end (MD5 checked). None of the 45 launches of an image carrying the thread fix stalled (the pre-2b image, which predates it, stalled 2 of 3), in line with the
thread fix.

- **Census.** `mdl:`/`world:`/`anim:` lines were compared with
  `scratchpad/r10a/census.py`, which drops the timing counters §9.7 already
  names (clock, decodes, cycle/pose checksum, last-decode bones).
  - **d1, both images: identical, 150 of 150 lines.** That covers 86 prop
    models loaded, 0 failed; 155 models, 307 materials, 0 unresolved; 48
    outside the first texture directory; 0 tristrips, 0 rejected; 17
    skeletons, most bones 72; `bind pose x poseToBone worst deviation from
    identity 0.000023 - OK`; 155 static meshes; `posing ON - 17 model(s)
    posed, 0 left in the bind pose`. Every per-model pose line matches,
    citizens included (`female_07 -> idle_subtle (72/72 bones)` and the
    rest).
  - **background01, both images:** 93 of 93 lines identical, once the fix
    below was in. Before it, the *first* frame's
    `frustum ON pvs ON - 967 of 1811 surface(s) gathered, drew 1004 … 2826
    triangle(s)` read 964 / 1001 / 2813 (with 4815 dynamic verts instead of
    4834) in 6 of 11 post-2b runs. The same HEAD with 2b reverted gave 967
    in 5 of 5. That is too consistent to call noise, although R8-A had once
    seen 963 at an older HEAD. The cause was not in the model path.
    `DrawWorld` grew `g_SurfaceVisFrame` with `EnsureCount`, which leaves
    new slots uninitialised, and `RecurseWorld` skips a surface whose slot
    equals the current pass number. So whatever the heap left there dropped
    visible surfaces from a map's first pass or two. The model cache
    changes what the heap holds, so it made the hit frequent. Fixed in
    **e8c260c** (new slots start at −1): 967 in 9 of 9 runs since.
- **No new warnings** in any run. There are no `MDLCache: Byteswap… failed`,
  `refused as malformed`, `would not load`, `no usable .vvd`, `fixup(s)`,
  `needs to be recompiled` or `Failed load of .VVD` lines. The four
  `studio: anim library …` lines are gone, as expected. Both images list
  9 systems in `app system group [main]`, and `g_pMDLCache` is non-NULL in
  both.
- **Pictures** were compared on the client area (the baselines are whole
  window captures, aligned at +8,+51), counting pixels that differ by more
  than 8.
  - Menu: 2 pixels, on the bottom edge row, in every pair.
  - d1: every other differing pixel is inside the animated citizens' box
    or the FPS digits.
  - The one exception was a Cemu toast ("default" / "Player 1: steam")
    caught top-left in one shot, which is Cemu's, not the port's.
- **Memory**, as largest block / total in 8 MiB chunks, after map load:

  | | before (§9.7) | after | |
  |---|---|---|---|
  | d1, full image | 726 / 720 MiB | 722 / 720 MiB | −4 MiB largest block, with the image unchanged: the extra anim blocks (8.49 MB read vs 4.41 MB, predicted +4.1 MB) |
  | d1, default image | 730 / 728 | 722 / 720 | −8: +5.25 MiB image plus the same blocks |
  | background01, full | 836 / 832 | 834 / 832 | −2 |
  | background01, default | 841 / 840 | 834 / 832 | −7 |

  "Before filesystem" moved 995/992 → 991/984 in the default image. That is
  the image growth §9.6 measured for the full image.
- **Time**, from launch timestamps. Launch to `main()` was 3.00 s both ways.
  `main()` to the first frame report went from 5.93 to 5.45 s (default d1)
  and from 6.05 to 5.40 s (full d1). BSP start to "posed" went from 2.41 to
  2.35 s and from 2.39 to 2.30 s. The citizens' phase is the only one that
  got slower, 0.54 → 0.75 s, which is every anim block now being read and
  swapped at load. The overall gain is the thread fix's mounting time, not
  this change's.

**Map change without a restart.** The port has one: `uitest` scripts NEW
GAME → chapter picker → Play, which execs `cfg/chapter1.cfg` → `map
d1_trainstation_01` → `ChangeMap` → `UnloadModels` (releases every handle) →
load.

- It works in both images: after the change, 86 props loaded, 0 failed, and
  17 models posed. The d1 load-census lines are identical to a fresh d1
  boot.
- It exposed a second pre-existing bug. `mdl_anim.cpp`'s three `worst …`
  censuses were run-long peaks that held `CStudioModel` pointers, so after
  `UnloadModels` they pointed at freed models. `ReportAnimation`
  dereferenced them, and the title froze about 3 s into the new map
  whenever the new map had not yet beaten the old peak. The pre-2b image
  froze the same way; the post-2b quit image froze 2 of 2. They are reset
  per map now (cd1ef3a). With that, 3 of 3 map changes stayed live and reached exit.
- **Handle release is shown directly.** A temporary build logged
  `CMDLCache::Shutdown`'s dictionary at exit. After `background01` → d1 it
  held **170 MDLs with 197 references outstanding**, exactly what a fresh
  d1 boot holds (155 loader models plus 15 `$includemodel`s). Nothing from
  the menu map survived the change.
- Memory after the change: 834 → 649 MiB. The same map change with the
  pre-2b image reads 841 → 657 MiB, so the 73 MiB that a changed-to d1 sits
  below a fresh d1 boot predates this and is not the model cache.

**Exit path.** A temporary, uncommitted build requested exit at frame 900
and logged each step.

- Fresh d1 run: the loop left with 155 models held, and
  `CMDLCache::Shutdown` flushed 170 MDLs / 197 references in about 6 ms.
  The main group shut down in 37 ms and the base group in 396–425 ms, then
  `coreinit.exit(0)`. The same happens after a map change (main group 39 ms,
  base group 236–362 ms).
- The only other line is the known `ingamedialogconfig.vdf` write failure
  (§9.7).
- `main()` never calls `UnloadModels` at exit. The cache's `Shutdown` frees
  everything with the references still held, and `Release` after that is a
  no-op, as designed.

#### Not verified

- Real hardware.
- The `.vtx` swap on the `GetHardwareData` path, which nothing calls yet.
  `.phy` is not swapped either, and nothing calls `GetVCollide` yet.
- `developer` ≥ 2, which is where `VerifyHeaders`' header swaps run.
- Maps other than the two above, and content that hits a refused animation
  (the host-side walk predicts none).

### 9.9 Task 7 result (2026-09-30): `ModInit` + the config, in Valve's order

`main.cpp` now runs the material system's part of `CEngineAPI::OnStartup`,
`CVideoMode_MaterialSystem::SetMode` and `Host_Init`'s
`UpdateMaterialSystemConfig`, in that order. All three return. The standard
textures come from `CMaterialSystem::SetMode`, and the
`Begin`/`EndLightmapAllocation()` lever and the direct `ColorSpace::SetGamma`
call are gone. Frames, census lines and memory checkpoints are unchanged on
both test maps.

The cause of the old crashes was one wrong answer in the GX2 backend.
`IShaderDevice::IsUsingGraphics()` returned `true` before `SetMode`. It was
not content. §9.1's premise, that mounted content might change the outcome,
was tested directly and is false (experiment X1c below).

#### The six crashes, reconstructed

Git holds less than the old comment implied. The crash sites were never
recorded. What survives is the following.

- **e7d1c79 (2026-08-16)** ran `Init("shaderapiwiiu")`, then `ModInit()`,
  `AllowThreading(false)`, `UpdateConfig(true)`,
  `GetCurrentConfigForVideoCard()` and `SetMode`. No content was mounted.
- **61263b7 (2026-08-19)** removed `ModInit` and `UpdateConfig`, added the
  "six different ways" comment, and landed the fixes made along the way.
  They are all in one squashed commit, so no intermediate state exists:
  1. `CWiiUShaderAPI::EnsureManagers()`, called from
     `CanDownloadTextures()`, `CreateTexture()` and `SetMode()`. It built
     the texture, shader and render-state managers and the dynamic mesh
     before `SetMode`, because the material system was creating, downloading
     and drawing before it.
  2. `CTextureManager::RemoveUnusedTextures` rewritten as collect-then-destroy.
     Its comment says the walk dereferenced element index `0xffff`
     (`InvalidIndex`).
  3. A NULL-entry diagnostic in `CTextureManager::ReleaseTextures`.
  4. A NULL guard in `RestoreNonRenderTargetTextures`.
  5. A NULL guard in `RestoreRenderTargets`.
  6. A NULL guard in `ReloadTextures`.

  It also added a `m_bInFrame` guard to `CGX2Framebuffer::Begin/EndFrame`
  ("the material system can call BeginFrame/EndFrame unevenly during
  startup").
- It is an inference, not a record, that these six fix sites are the six
  crashes. Every one of them is on one chain:
  `UpdateConfig` → `OverrideConfig` → `ReloadMaterials` →
  `CacheUsedMaterials` / `ReleaseShaderObjects` / `RestoreShaderObjects` →
  the texture manager's list walks. That is the code `OverrideConfig` runs
  only when it believes a device exists.

#### The state model

These are the questions `ModInit`, `UpdateConfig` and `SetMode` ask the
backend, and the answers that decide which branch runs:

| what the material system asks | `shaderapidx9` before `SetMode` | GX2 backend before this change | GX2 backend now |
|---|---|---|---|
| `IsUsingGraphics()`: does a device exist? `OverrideConfig` takes its no-device branch (store `g_config`, build the gamma tables, return) only on false. `SetMode` runs its first-mode-set work (restore earlier textures, `AllocateStandardTextures`, `WarmTextureCache`) only on false | false: `IsActive()` is `g_pD3DDevice != NULL`, and `SetMode` creates the device | **true, always** | true once `SetMode` has built the framebuffer |
| `CanDownloadTextures()`: can `CTexture::Download` and `ReloadMaterials` use the device? | false: same `IsActive()` | true from the first call (`EnsureManagers`) | same condition as `IsUsingGraphics()` |
| `GetRecommendedConfigurationInfo`: `GenerateConfigFromConfigKeyValues` returns early on false, before it writes the flags and convars or sets `m_bGeneratedConfig` | true. With no `dxsupport.cfg` it adds nothing | **false** | true, adds nothing (the no-cfg path) |
| `GetAdapterInfo` / `GetMaxDXSupportLevel`: dx level | from caps | 90 | 90 (unchanged) |
| `GetDynamicMesh`: `ForceAllTexturesIntoHardware` draws through it | a real mesh | `m_pDynamicMesh`, NULL until `EnsureManagers` | unchanged, but nothing draws before `SetMode` now |
| `ChangeVideoMode`, `SetDefaultState`, `SetAnisotropicLevel`, `DXSupportLevelChanged`, `SetHardwareGammaRamp` | real | no-ops | unchanged (no longer reached at boot) |

With the old answers, `ModInit` went like this. `GenerateConfig` stopped
early, so `g_config` stayed at the constructor's defaults plus dx level 90.
`UpdateConfig` then read the convars into a copy, and the copy differed from
`g_config` in four places: trilinear (1 against 0), anisotropy (0 against
1), AA samples (1 against 0) and `m_bShadowDepthTexture` (false against
`r_flashlightdepthtexture 1`). Because "the device exists", the shadow-depth
difference forced a full update: `ReloadMaterials` uncached and recached
every material. Then `CacheUsedMaterials` →
`ForceAllTexturesIntoHardware` drew one triangle per texture, and
`ReleaseShaderObjects`/`RestoreShaderObjects` released and re-created every
texture, the standard textures and the lightmaps. All of this ran before
`SetMode`, with no framebuffer and no TV render pass.

`SetMode` then saw `IsUsingGraphics()` true on entry, treated the call as a
second mode set, and skipped `AllocateStandardTextures`. That is why the port
needed the `EndLightmapAllocation()` lever. The same wrong answer is why
`ColorSpace::SetGamma` had to be called by hand: `OverrideConfig`'s
no-device branch is where it runs at boot.

#### Experiments, before any fix

Each experiment was one Cemu A run on `background01 freeze`. All of them
used temporary code, and none of it is committed.

- **X1**: HEAD b4ed825, plus `ModInit`, `OverrideConfig` and
  `UpdateConfig(false)` before `SetMode`, with the old backend and the old
  lever left in. **It returned.** The log shows the live-device path doing
  exactly what the model predicts:
  - 24 `Material "…" uses unknown shader` errors from the debug materials
    being recached;
  - `[draw] first DrawMeshInternal, material=engine/preloadtexture`, which
    is `ForceAllTexturesIntoHardware` drawing before `SetMode`;
  - all ten standard textures created inside `ModInit` by
    `RestoreShaderObjects`.

  The menu still rendered: outside the FPS digits, the picture matched
  baseline.
- **X1b**: X1 with 61263b7's `texturemanager.cpp` edits (items 2–6)
  reverse-applied. **It returned**, and the picture was again unchanged.
  So at HEAD those five vendored edits are not what keeps this path alive.
- **X1c**: X1b, with `EnsureManagers()` also removed from `CreateTexture`
  and `CanDownloadTextures`. That is e7d1c79's backend semantics on this
  chain, with content mounted. **It crashed.** Cemu raised a host access
  violation, with the PPC instance at `IP 0x0219d2dc`, `r3 = 0`. Mapped with
  `powerpc-eabi-addr2line -f -C -i` on that build's ELF (`.text` at
  `0x02000000`, as Cemu loads it):

  ```
  0x0219d2dc  CMeshBuilder::Begin                        public/materialsystem/imesh.h:3472
              inlined in ForceTextureIntoHardware        materialsystem/texturemanager.cpp:1916
  0x021a1994  CTextureManager::ForceAllTexturesIntoHardware  texturemanager.cpp:1961
  0x021c2d80  CMaterialSystem::ReloadMaterials           cmaterialsystem.cpp:3257 (CacheUsedMaterials, inlined)
  0x021cc0c0  CMaterialSystem::OverrideConfig            cmaterialsystem.cpp:2551 (the ReloadMaterials call)
  0x021ccc68  CMaterialSystem::UpdateConfig              cmaterialsystem.cpp:2659
  0x021c0748  CMaterialSystem::ModInit                   cmaterialsystem.cpp:989
  0x0200605c  main
  ```

  `pMesh` is NULL because `GetDynamicMesh` returns `m_pDynamicMesh`, and
  only `EnsureManagers` creates it. Cemu's own stack walk also names
  `CMaterialSystem::Unlock`, `free` and `KeyValues::RemoveEverything`
  frames. Those are stale words on the stack, not callers. This is the
  crash site the previous attempt threw away, or one of them. Content
  mounted, the material system draws before the device exists and faults
  the moment the backend stops papering over it.

#### The fix

It is in the port-owned backend, `shaderapiwiiu.cpp`. No vendored file is
edited.

- `IsUsingGraphics()` returns `m_pFramebuffer != NULL`, which is
  `shaderapidx9`'s "device exists". **This is the cause.** With it,
  `ModInit`'s `UpdateConfig` takes `OverrideConfig`'s no-device branch.
  `SetMode` takes its first-mode-set branch: it downloads the textures made
  before it, then calls `AllocateStandardTextures` and `WarmTextureCache`.
- `CanDownloadTextures()` follows the same condition, as
  `CShaderAPIDx8::CanDownloadTextures` does. `EnsureManagers` stays: it is
  idempotent, and `SetMode`/`CreateTexture` still call it. Its comment now
  records why it was added.
- `GetRecommendedConfigurationInfo` succeeds as
  `CShaderDeviceMgrBase::GetRecommendedConfigurationInfo` does without a
  `dxsupport.cfg`: false only above the max dx level. This one is a fidelity
  fix and not the cause, because with the device answer fixed, config
  differences no longer trigger anything before `SetMode`. It lets
  `GenerateConfigFromConfigKeyValues` finish, which sets
  `m_bGeneratedConfig`; `SetMode`, `OverrideConfig` and `BeginFrame` all
  assert that flag in a debug build. Only the build with both changes was
  run.
- A log line for each standard texture, `HL2U: standard texture [NAME] ->
  handle N (WxH)`. Bracketed debug names are `AllocateStandardTextures`'
  own; the lightmap pages (`[lightmap N]`) are left out.

`main.cpp`'s `BringUpMaterialSystem` now does the following, after
`AllowThreading(false)`:

1. `ModInit()`. Then the material-system half of
   `InitMaterialSystemConfig`: take `GetCurrentConfigForVideoCard()`, apply
   `OverrideMaterialSystemConfig`'s `mat_supportflashlight` rule, call
   `OverrideConfig`, then `ProcessQueuedMaterialThreadConVarSets`, then
   `UpdateConfig(false)`. The registry and command-line parts have no meaning
   here and are left out.
2. `SetMode` with a copy of the generated config and the TV size, as
   `CVideoMode_MaterialSystem::SetMode` does. Building it from a
   default-constructed config would make `SetMode` write mismatched values
   into the `mat_*` convars, and step 3 would then take the live-device path
   after all.
3. `UpdateConfig(false)`, `Host_Init`'s `UpdateMaterialSystemConfig`.

The block is marked as a placeholder for `matsys_interface.cpp` and
`sys_getmodes.cpp`, to be deleted when task 9 reaches `Host_Init`.
`ShaderSystem()->ModInit()` loads no mod shader DLLs. `COM_GetModDirectory()`
is `"hl2"` without `-game`, and `LoadModShaderDLLs` returns early for that.

What a run prints (menu; d1 is identical apart from the map):

```
HL2U: material system ModInit + config done (dxlevel 90, colour space tables built)
HL2U: TV surface is 1920x1080
HL2U: GX2Framebuffer initialized (1920x1080 format=0x0000001a)
HL2U: standard texture [FULLBRIGHT_LIGHTMAP_TEXID] -> handle 4105 (1x1)
HL2U: standard texture [BLACK_TEXID] -> handle 4106 (1x1)
HL2U: standard texture [WHITE_TEXID] -> handle 4107 (1x1)
HL2U: standard texture [GREY_TEXID] -> handle 4108 (1x1)
HL2U: standard texture [GREYALPHAZERO_TEXID] -> handle 4109 (1x1)
HL2U: standard texture [FLAT_NORMAL_TEXTURE] -> handle 4110 (1x1)
HL2U: standard texture [FULLBRIGHT_BUMPED_LIGHTMAP_TEXID] -> handle 4111 (1x1)
HL2U: standard texture [LINEAR_TO_GAMMA_LOOKUP_SRGBON_TEXID] -> handle 4112 (512x1)
HL2U: standard texture [LINEAR_TO_GAMMA_LOOKUP_SRGBOFF_TEXID] -> handle 4113 (256x1)
HL2U: standard texture [MAXDEPTH_TEXID] -> handle 4114 (1x1)
HL2U: GX2 device up at 1920x1080
HL2U: UpdateConfig after SetMode -> no change
HL2U: textures after mode set: error=yes white=yes black=yes grey=yes greyalphazero=yes normalize=yes _rt_FullScreen=no _rt_PowerOfTwoFB=no _rt_FullFrameFB=no
```

**`_rt_*` do not exist, and that is expected.** The material system's only
render target, `_rt_FullScreen`, is allocated only with
`MATERIAL_INIT_ALLOCATE_FULLSCREEN_TEXTURE`. The engine's videomode passes
that flag; the port does not. `_rt_PowerOfTwoFB`, `_rt_FullFrameFB` and the
others the shaders sample come from the engine's
`InitWellKnownRenderTargets`, the other half of `InitMaterialSystem()`
(§9.3). Both remain open. Task 7 did not cover them.

#### A/B under Cemu (2026-09-30)

- **Images.** Both sides are built at HEAD 9948995 (R11-L's lighting
  commit), in `build/`. A is HEAD as committed; B is HEAD plus this change.
  The binary tested is byte-identical to what `build/` holds after a full
  `cmake --build .` (md5 `daa66a0e…`).
- **Runs.** Each map (`background01 freeze`, `d1_trainstation_01 freeze`)
  ran twice per image, captured twice 3 s apart starting 12 s after the
  first frame report. (6 s was too early: Cemu's account toast and a
  0.00 FPS overlay were still on screen.) An earlier B build, differing only
  in the lightmap-page exclusion of the new log line, ran twice more per map,
  with the same results.
- **Census.** `mdl:`/`world:`/`anim:` lines are identical: menu 147/147,
  d1 181/181. The one exception is d1's `worst LOCAL rot delta …
  174.0` / `173.9 deg`, which flips the same way between two A runs (timing).
- **All `HL2U:` lines up to the first frame report.** These are the only
  differences:
  - **New lines:** the material-system line, the ten `standard texture` lines,
    `UpdateConfig after SetMode -> no change` and the `textures after mode set`
    line.
  - **Removed lines:** `colour space tables built (…)` and `standard textures
    allocated`.
  - **Textures made before `SetMode` are now downloaded inside it**, by its
    restore pass, not at creation. Their `texture WxH` lines moved from
    before `app system group up` to after `GX2Framebuffer initialized`.
  - **Two textures are no longer created:** the 512×1 lightmap page that the
    lever's `Begin`/`EndLightmapAllocation` made, and a 32×32 error texture
    from a debug material referencing `_rt_FullScreen` (`couldn't find
    materials/_rt_fullscreen.vtf` is gone; that material is no longer
    precached eagerly). As a result, later texture handles are one lower
    (lightmap 4192 → 4191 on the menu), and later `[snapshot N]` indices are
    one lower too, because one fewer distinct snapshot is created early.
  - **The six logged `[shadow take -> 0]` lines are now different
    materials.** `TakeSnapshot` logs only the first six snapshots. Before,
    those were materials precached eagerly during vguimatsurface's `Init`
    (`cull=0`). Now they are gameui's, precached at first use (`cull=1`).
    Materials created before `SetMode` are precached lazily, as on PC.
  - The `anim:` timing counters, as in every A/A pair.

  Lines matching error/warn/fail/assert are the same list in A and B, apart
  from the new `textures after mode set` line, which contains "error=yes".
- **Screenshots** (client area 1280×720, pixels differing by more than 8).
  The menu is identical except the FPS digits, and one pair is 0 pixels. In
  d1 every differing pixel is in the FPS digits or the animated citizens'
  box (x 250–355, y 340–495). Both pictures also differ by 6–22 pixels in
  the window's bottom corners (y ≥ 714, x ≤ 5 or ≥ 1274). That also happens
  between two A runs: it is Windows 11's rounded-corner compositing, not the
  game. d1's two shots differ on the citizens, so those frames are live; the
  menu with nothing animated proves liveness only by the FPS overlay
  changing.
- **Memory.** Every checkpoint is identical in every run. The menu reads
  991/984, 982/976, 903/896 and 834/832 MiB; d1 reads 991/984, 975/968,
  897/896 and 722/720.
- **FPS.** The first report's TOTAL is 16.96–17.55 ms on both sides.
- **Boot.** The "before material system" → "after material system" span went
  from 29–36 ms to 49–138 ms. About 90 ms of that falls between the last
  standard texture and `GX2 device up` in B. That is `SetMode`'s
  `WarmTextureCache`. This is attributed by position in the log, not
  instrumented. It runs because tier0's POSIX `GetMemoryInformation` returns
  false. It tries `tf2_texture_cache.vpk` (missing, so `AddVPKFile` adds no
  search path) and `texture_preload_list.txt`, and loads nothing. That is
  Valve's Linux behaviour; `-no_texture_stream` would skip it. `main()` to
  first frame was 4.2–4.9 s (menu) and 5.5–6.7 s (d1) across all runs. Cemu B
  was running on the same machine, so the spread is not a measurement of this
  change.
- **Link and audit.** `hl2u` and the full default build (all targets): 0
  `undefined reference`, 0 `multiple definition`, 0 `discarded section`.
  `tools/interface_audit.py build/engine_port/hl2u.elf`: 44/44 PASS.

#### Left as found, deliberately

- **61263b7's five `texturemanager.cpp` edits** (collect-then-destroy in
  `RemoveUnusedTextures`, and NULL guards in four walks). Boot no longer
  reaches them, and X1b shows that even the old live-device path survives
  at HEAD without them. They are vendored edits without a `// HL2U:` marker
  and are now candidates for reverting under the keep-1:1 rule. They also
  sit on the runtime path a `mat_*` change takes, so reverting them is its
  own change, with its own test (for example `mat_picmip` changed at the
  console).
- **WORLD.md's open-items row** "`ModInit()` / `UpdateConfig()` …
  revisit" is now stale. WORLD.md belongs to another change.

#### Not verified

- Real hardware.
- A debug build, where `m_bGeneratedConfig`'s asserts are live.
- A run with only the `IsUsingGraphics()` fix, without the
  `GetRecommendedConfigurationInfo` change.
- A runtime config change (`mat_*` from the console). That is now the only
  way into `OverrideConfig`'s live-device branch, and it is untested.
- Device loss and alt-tab paths (`Release`/`RestoreShaderObjects`). They
  have no meaning on this console and nothing calls them now.
- That the six historical crashes were each on this chain. The six fix
  sites are; the crash sites themselves were never recorded.

### 9.10 Task 5 result (2026-10-01): gameinfo.txt measured, hardcoded list kept

> Superseded by section 9.12: the loader now runs, over the port's own gameinfo.txt.

The port keeps its hand-written search paths in `CHL2UBaseAppSystemGroup::PreInit`.
Valve's `FileSystem_LoadSearchPaths` was run against the real card. It
mounted no VPK, so it cannot replace the hand-written list yet. The two
blockers are measured below, together with every difference between the
port's set and the set `gameinfo.txt` describes. `PreInit` now ends with
`PrintSearchPaths()`, so every boot logs the set it built. That printout is
the "before" that any switch has to reproduce.

#### What Valve's loader did here

There was one temporary experiment, an uncommitted build that replaced the
list with `FileSystem_LoadSearchPaths` (`m_pDirectoryName` =
`/vol/external01/wiiu/hl2u`, english, no low violence). Run on
`background01`, it logged:

```
HL2U: X5 getcwd='fs:/vol/external01' argv0='hl2u.rpx' exedir(1)='fs:/vol/external01/bin'
filesystem BaseDir: fs:/vol/external01
HL2U: X5 FileSystem_LoadSearchPaths -> 0 (ok) modpath='/vol/external01/wiiu/hl2u'
"/vol/external01/wiiu/hl2u/" "mod"
"/vol/external01/wiiu/hl2u/" "mod_write"
"/vol/external01/wiiu/hl2u/" "default_write_path"
"fs:/vol/external01/fs:/vol/external01/fs:/vol/external01/hl2/" "game"
"fs:/vol/external01/fs:/vol/external01/fs:/vol/external01/hl2/" "game_write"
"fs:/vol/external01/fs:/vol/external01/fs:/vol/external01/hl2/bin/" "gamebin"
"fs:/vol/external01/fs:/vol/external01/fs:/vol/external01/platform/" "platform"
```

It returned `FS_OK` and mounted nothing usable. The run then crashed later,
with no content. There are two independent causes:

1. **The base directory.** `FileSystem_GetBaseDir` builds it from
   `argv[0]` (`hl2u.rpx`, made absolute against `getcwd()`), appends `bin`,
   then strips that again. `getcwd()` on this platform is the SD root *with
   its devoptab prefix*, `fs:/vol/external01`. Source's POSIX path code does
   not treat `fs:/…` as absolute. `V_MakeAbsolutePath` and then the
   filesystem's own absolutisation each prepend the cwd again, which gives
   the triple nesting above. This is also the whole of the gameui CONFIG
   bug that WORLD.md §8.7.11 records. `CGameUI::Start` builds the platform
   directory from `getcwd()` + `platform/`, so it gets
   `fs:/vol/external01/platform/config`, which then becomes Cemu's
   `sdcard/fs:/vol/external01/platform/config`.
2. **The card layout is not the layout gameinfo.txt describes.** The card's
   `gameinfo.txt` is Steam's current one. Its paths are relative to an
   install root: `hl2/hl2_pak.vpk`, `hl2`, `hl2/bin`, and `platform` beside
   `hl2/`. This card keeps hl2's own files directly in `wiiu/hl2u`, which is
   also where `gameinfo.txt` sits, and keeps `platform/` *inside* that
   directory. So no choice of base directory makes `hl2/…` and `platform/`
   both resolve. Only the `|gameinfo_path|.` line (mod, mod_write,
   default_write_path) comes out right, because it is relative to
   `gameinfo.txt` itself.

#### The two sets, compared

The comparison is between the port's set (logged on every boot, in order)
and what `FileSystem_LoadSearchPaths` would build from this `gameinfo.txt`
on a Steam-shaped install (root `B`, `B/hl2` = this card's `wiiu/hl2u`,
`B/platform`):

| # | difference | port | gameinfo.txt | does it matter now? |
|---|---|---|---|---|
| 1 | search order | loose `wiiu/hl2u/` first, then the five VPKs | VPKs first, then loose `hl2` | Only where a file is both loose and packed. Measured host-side over all 29,925 VPK entries: 9 are. Six are `models/weapons/{v,w}_*.mdl` (missile, hands, crossbow, bugbait), plus `whitelist.cfg`, `modelsounds.cache` and `stats.txt`. Neither test map draws them. In-game weapon models would come from the loose copy here and from the VPK on PC |
| 2 | VPK path IDs | all five `GAME` | `hl2_sound_vo_english` and `hl2_pak` are `GAME`+`MOD`; the other three `GAME` | Only for lookups by `MOD` |
| 3 | `MOD` | the loose dir | the loose dir, plus the two VPKs above, and **by request only** | By-request-only means a `NULL` path-ID lookup skips it. Here every `NULL` lookup stats the same directory up to three times (GAME, MOD, EXECUTABLE_PATH) |
| 4 | `EXECUTABLE_PATH` | the loose dir | not from gameinfo: `FileSystem_SetBasePaths` sets it to the exe's `bin/`, by request only | Read by `dxsupport.cfg` lookup (not used, §9.9) and `LoadModule` (static here) |
| 5 | write paths | none | `mod_write`, `game_write`, `default_write_path` = the loose dir | Writes with no path ID have no default target. Nothing writes during these runs; saves and `config.cfg` will |
| 6 | `GAMEBIN` | none | `hl2/bin`, by request only | `Sys_LoadModule` is static here (§9.3) |
| 7 | platform | `wiiu/hl2u/platform/` and `platform_misc.vpk` under **`GAME`** | `platform/` and `platform_misc.vpk` under **`PLATFORM`** only | The port's choice is deliberate (the `#base "SourceSchemeBase.res"` note in `PreInit`). With PLATFORM only, the UI scheme loads empty unless something else adds platform to GAME |
| 8 | `custom/*`, `game_lv`, language variants | none | `hl2/custom/*` (none on the card), `hl2_lv.vpk` (low violence only), `_<language>` copies (english needs none) | No |

Path-ID case (`game` against `GAME`) is not a difference: path IDs go
through the filesystem's case-insensitive symbol table.

#### What switching would take

All three changes are needed. None is in this commit.

- **A cwd without the devoptab prefix**, and set to the install root. That
  is a platform-layer change, either a `getcwd` wrapper that strips `fs:` or
  a `chdir` plus such a wrapper. It fixes cause 1 and the CONFIG path
  together. It probably needs `-Wl,--wrap=getcwd`, which is a CMake change.
- **`argv[0]` pointing into the install root.** `main()` owns the command
  line it passes to `CreateCmdLine`. For example
  `/vol/external01/wiiu/hl2u/hl2u.rpx` gives base `…/wiiu/hl2u`.
- **The card in Steam's shape**: hl2's files moved down into
  `wiiu/hl2u/hl2/`, with `platform/` staying beside it. That is a change to
  user content shared by every Cemu run, and to every port path that names
  `wiiu/hl2u` directly (`hl2u_map.txt`, the BSP probe). It is the lead's
  call, not this task's.

Once all three are done, rows 1–6 come out Valve's way by construction.
Row 7 then needs its own decision.

#### A/B under Cemu (2026-10-01)

A is HEAD 9c5ae0e. Its image is byte-identical to §9.9's B, and those runs
are reused. B is A plus the `PrintSearchPaths()` call and the comment. One
run per map.

- **Log.** The only difference is the 12 new lines of the path printout.
  The census is identical (menu 147/147, d1 181/181).
- **Screenshots.** Pixels differ only in the FPS digits, the citizens and
  the window corners.
- **Memory.** Every checkpoint is identical.

The experiment build is not committed.

### 9.11 Task 6 (2026-10-01): stopped at the link measurement

Task 6 is not done. Nothing about it is committed except this record. It
asked for `CVideoMode_MaterialSystem` (`engine/sys_getmodes.cpp`) and
`CGame` (`engine/sys_stubwind.cpp`) on `hl2u`'s link line. It also said to
stop if that link turned out to be large or to collide with the world module
(§3.3), because then it is task 9's link. It is both.

#### What was measured

- `sys_getmodes.cpp` was compiled standalone with `nilusr_engine`'s flags.
  It compiles cleanly, as §5's note says, and needs 65 symbols. 16 of them
  are not in `hl2u.elf`:
  - `g_pMaterialSystemConfig`, `OverrideMaterialSystemConfig`,
    `InitStartupScreen` and `g_LostVideoMemory`, from `matsys_interface.o`
  - `ClientDLL_HudVidInit`, from `cdll_engine_int.o`
  - `CL_GetBackgroundLevelName` and `g_pVideoRecorder`, from `cl_main.o`
  - `Cbuf_AddText`, from `cmd.o`
  - `Shader_SwapBuffers`, from `gl_shader.o`
  - `Sys_Error` and `g_bTextMode`, from `sys_dll.o`
  - `va`, from `common.o`
  - `g_pFileSystem`, from `filesystem_engine.o`
  - `g_pHammer`, from `sys_dll2.o`
  - `game`, from `sys_stubwind.o`
  - `TGAWriter::WriteToBuffer`, from `nilusr_bitmap` (already linked)
- `sys_stubwind.o` on its own is self-contained. It needs only
  `operator delete` and two typeinfo vtables. Its `CGame::Init` is
  `return true`.
- **The probe link.** `hl2u`'s own `link.txt`, plus the two objects, plus
  `libnilusr_engine_bootstrap.a` and `build_full`'s `libnilusr_engine.a`,
  added as ordinary (not whole) archives so the linker pulls only what is
  referenced. The result:
  - **188 of `libnilusr_engine.a`'s 217 objects and 16 of the bootstrap
    archive's 19** are pulled in. That includes `cl_main`, `sv_main`,
    `host`, `cdll_engine_int`, `gl_rsurf`, `modelloader`, `snd_dma`,
    `matchmaking*` and `hltv*`. That is the engine, not a video-mode
    object.
  - **80 distinct undefined symbols.** They are libraries the engine needs
    and `hl2u` does not link: 33 from displacement/BSP common code
    (`CCoreDispInfo`, `CDispUtilsHelper`, `CPowerInfo`, …), 20 from
    `matsys_controls` (`CProceduralTexturePanel`, `CCurveEditorPanel`), 9
    from `dmxloader`, 8 from `zip_utils`, 5 tier0 platform functions (clock
    speed, page size, CPU frequency), 4 from `CBlockingUDPSocket`, and
    `Plat_GetPagedPoolInfo`.
  - **32 multiple definitions.** 21 are against the port's world module:
    - `bsp_load.cpp`: `host_state`, `CCommonHostState::SetWorldModel`,
      `materialSortInfoArray`
    - `bsp_render.cpp`: `r_surfacevisframe`, `d_lightstylevalue`,
      `SurfHasBumpedLightmaps`, `DispInfo_IndexArray`,
      `CDebugOverlay::AddLineOverlay`
    - `bsp_swap.cpp`: the `dheader_t`/`lump_t` datadesc transcription, 8
      symbols
    - `sky_draw.cpp`: `g_CurrentView*` and `mat_loadtextures`

    The other 11:
    - 5 are the §9.8 bridge: `studiohdr_t`/`virtualgroup_t` methods
      against `nilusr_datacache_hl2u_module.o`
    - 2 are against `engine_vgui.cpp` (`vgui_nav_lock*`)
    - 4 are against vendored libraries: `COM_GetModDirectory`
      (materialsystem's `shadersystem.cpp`), `mat_debugalttab`
      (`cmaterialsystem.cpp`), `cl_language` (vgui_surfacelib's
      `linuxfont.cpp`) and `g_pSourceVR` (gameui)

  `build_full`'s `libnilusr_engine.a` dates from 2026-09-28 and was not
  rebuilt for this probe. Its object list may lag HEAD by a file or two;
  the shape of the result does not depend on that.

#### Reading

`CVideoMode_MaterialSystem` cannot come in alone. Its first undefined
symbols reach `matsys_interface.o` and `sys_dll.o`, and from there the link
pulls in the client, the server and the renderer. Every one of the 21
world-module collisions is a symbol that §3.5's table already gives to the
engine. Resolving them is the world-module retirement, and the 80 missing
symbols are the libraries that `hl2u_linkprobe` already links. That is task
9's link.

Stand-ins for the 16 symbols, written into the port, would make task 6 link
on its own. They would be port re-implementations of `matsys_interface.cpp`,
`cmd.cpp` and `cl_main.cpp` functions, each one a future collision. The
keep-1:1 rule argues against that, and the lead's brief said to stop here.
`CGame` alone could be linked cheaply (`sys_stubwind.o` needs nothing).
That alone would buy a `game->Init(NULL)` that returns true, and it would
need `nilusr_engine_bootstrap` or that one object on `hl2u`'s line, which is
a CMake change.

#### State

- `main.cpp` still does `SetMode` itself, in Valve's order (§9.9).
- Its placeholder comment already names `sys_getmodes.cpp` as the file the
  block stands in for.
- No source change was made for this task.

### 9.12 Task 5 follow-up (2026-10-02): `PreInit` runs `FileSystem_LoadSearchPaths` over the port's own gameinfo.txt

§9.10 measured why Valve's loader mounted nothing. Both causes are now fixed
and `CHL2UBaseAppSystemGroup::PreInit` uses the loader. The hand-written
`AddSearchPath` list is gone.

#### What changed

- **`getcwd` without the devoptab prefix.** Measured under Cemu, with a
  throwaway probe after the SD mount: `getcwd()` returns `fs:/vol/external01`,
  `chdir()` accepts `/vol/external01/wiiu/hl2u`, `fs:/vol/external01/wiiu/hl2u`
  and a relative `wiiu/hl2u` alike, and `getcwd()` afterwards is always
  `fs:/vol/external01/wiiu/hl2u`; `fopen` takes the prefixed and unprefixed
  spellings alike. So the prefix carries nothing the filesystem needs, and
  stripping it is safe. `__wrap_getcwd` in `platform/wiiu/libc_compat_wiiu.cpp`
  does it, and `target_link_options(hl2u PRIVATE -Wl,--wrap=getcwd)` routes
  every call to it (commit a4e5de3). Nothing else about `getcwd` changes.
- **The working directory is the install root.** `PreInit` calls
  `chdir("/vol/external01/wiiu/hl2u")`. `argv[0]` needs no change: the loader
  makes `hl2u.rpx` absolute against the cwd at the moment it runs, so the
  executable dir is `<root>/bin` and the base dir is the root
  (`filesystem BaseDir: /vol/external01/wiiu/hl2u`). `main.cpp` is untouched.
- **`assets/gameinfo/gameinfo.txt`**, the port's own, replaces Steam's on the
  card (installed on Cemu A, B and C; Steam's kept beside it as
  `gameinfo_steam.txt`). Every path is `|gameinfo_path|`-relative.
- **`PreInit`** sets `FS_ERRORMODE_NONE` (the default runs vconfig and
  `Error()`), calls the loader with `m_pLanguage = "english"`, fails the group
  with the loader's message if it fails, and keeps `PrintSearchPaths()`.
- **`gameui_host.cpp`** asked `GetSearchPath("GAME")` for the game directory
  and took the first entry. With Steam's order that entry is a VPK, and gameui
  then crashed Cemu. It now asks `MOD_WRITE`, which the gameinfo.txt names as
  exactly `|gameinfo_path|.`.

#### The set, before and after

Before (hand-written, in order):

```
"/vol/external01/wiiu/hl2u/" "GAME"
"/vol/external01/wiiu/hl2u/" "MOD"
"/vol/external01/wiiu/hl2u/" "EXECUTABLE_PATH"
"GAME" (VPK) hl2_misc, hl2_textures, hl2_pak, hl2_sound_misc, hl2_sound_vo_english
"/vol/external01/wiiu/hl2u/platform/" "GAME"
"GAME" (VPK) platform/platform_misc.vpk
```

After (`FileSystem_LoadSearchPaths`, in order):

```
"game" (VPK) hl2_misc, hl2_textures, hl2_pak [also "mod"],
             hl2_sound_misc, hl2_sound_vo_english [also "mod"]
"/vol/external01/wiiu/hl2u/" "mod", "mod_write", "default_write_path", "game", "game_write"
"game" (VPK) platform/platform_misc.vpk
"/vol/external01/wiiu/hl2u/platform/" "game"
```

#### The two decisions, with the measurements

**(a) Search order: packed content first, as Valve.** Kept, with one
constraint found by measuring. Over the card, nine names exist both loose and
packed. Six are `models/weapons/{v,w}_{missile,hands,crossbow,bugbait}.mdl`
and are **0 bytes loose** (dated April, from card preparation), against
1.5 to 37 KB packed. Loose-first would serve an empty weapon model, so
VPK-first is not just Valve's order, it is the correct one for this card.
`whitelist.cfg` (loose 3,175 bytes, packed 18,563) and `modelsounds.cache`
(loose 11,648, packed 16) also differ in content; neither is read by the
default path. The five VPKs share no names (29,532 distinct entries), so
their order among themselves is behaviour-neutral.

The constraint: **platform/ must come after the loose root, not before it.**
`platform/resource/SourceScheme.res` is a full 19 KB scheme and the loose
`resource/SourceScheme.res` is the `#base` stub; whichever is searched first
wins. VPKs, loose root, platform was within noise of the old set on
`d1_trainstation_01`; VPKs, platform, loose root drew 5,407 differing pixels.

**(b) platform/ under GAME, not PLATFORM.** The port's choice stays, and
Valve's does not work on this card, for two reasons that were each measured:

- gameui does not look platform up for the scheme. `Scheme.cpp:383` loads
  `resource/SourceScheme.res` under the GAME path ID and the `#base` include
  inherits that ID. With platform mounted only as PLATFORM,
  `FileExists("resource/SourceSchemeBase.res", "GAME")` is 0; under PLATFORM
  it is 1, under NULL 1.
- **Mounting platform as PLATFORM changes the UI.** `VGuiSystemModuleLoader`
  looks `steam/games/PlatformMenu.vdf` up under PLATFORM (false before, true
  after) and tries to load the Steam server browser module:
  `Platform Error: module version ('serverbrowser.dll, VGuiModuleServerBrowser001)
  invalid, not loading`. On `d1_trainstation_01` the screenshot then differs
  in 511,764 pixels: the in-game menu's items are gone and the title logo and a
  dim layer appear, in a steady state (every 10 s from 20 s to 130 s).
  `platform+game` entries reproduce it; `game` alone does not.

#### Other differences from the old set (all expected)

| difference | effect here |
|---|---|
| `EXECUTABLE_PATH` absent | Valve's loader does not add it from gameinfo.txt (`FileSystem_SetBasePaths` does, and is not called). Nothing the default path does reads it |
| `MOD` is the loose dir plus pak and English speech, by request only | a NULL path-ID lookup no longer stats the same directory three times |
| write paths exist (`mod_write`, `game_write`, `default_write_path`) | `CreateDirHierarchy("", "CONFIG")` and later saves have a target |
| `gamebin`, `custom/*`, `game_lv`, language copies absent | nothing on the card; english needs none |

#### gameui's CONFIG path

`Steam config directory: /vol/external01/wiiu/hl2u/platform/config`, which
exists (`ingamedialogconfig.vdf`, `serverbrowser.vdf`). Before, with the cwd
at the SD root and the prefix on, it was `fs:/vol/external01/platform/config`
and every run logged six `CreateDir: Failed to create ...sdcard/fs:...` lines.
There are now none (0 `CreateDir` lines in every log of this task). The
`ingamedialogconfig.vdf` write at shutdown was not exercised: every run here is
ended by killing Cemu, so that half of the acceptance is unverified.

#### A/B under Cemu (2026-10-02, both images built at 7aca320)

A = HEAD, the old `PreInit` (with the getcwd wrap, so no `fs:` noise).
B = A plus this change, gameinfo.txt installed. Two runs of each per map.

- **Log.** Differences after removing timing counters: the search-path
  printout and its lead-in lines, and the CONFIG line. The census is
  identical (menu and d1), and so are all four `mem [...]` checkpoints
  (971/963/883/814 MiB largest block on the menu map).
- **Screenshots** (PrintWindow, so other Cemu windows cannot cover it). Below
  the title bar: `background01 freeze`, 0 pixels differ;
  `d1_trainstation_01 freeze`, 379 pixels in a 83x135 box around the two
  citizens (A against A: 148).
- **The link and the audit.** 0 undefined, 0 multiple, 0 discarded;
  `interface_audit.py` PASS (172/172 at 8edf91f).
- **Engine path.** With `engine` in the map file (§9.14) the run goes through
  `COM_InitFilesystem` over the same gameinfo.txt; `Host_Init` returns and
  `host_initialized=true`. Nothing interacts.

Two other measurements are worth keeping. The PLATFORM variant above also moved
the `mem [after material system]` largest block by 2 MiB (883 to 881, total
chunks unchanged); the final set does not. And two intermediate variants (the
loose root first, and `mod` IDs on the VPKs) matched the old set, so neither
the VPK `MOD` IDs nor request-only `MOD` matter.

#### The intermittent crash at the 41712a8 image: Cemu's recompiler drops a word in `realloc` (resolved 2026-10-05)

On the 41712a8 image, with Valve's loader in place and the `platform+game`
gameinfo variant on the card, about three runs in four died a moment after
`Steam config directory:`. Cemu either exited (0xc0000005 or 0xc0000409 in
`Cemu.exe`) or hung. Its crash log pins the guest to
`CBaseFileSystem::FindOrAddPathIDInfo`, reading an element of `m_PathIDInfos`
whose value is `0xff62725f`.

**It is not a guest bug.** The guest code is newlib's `_realloc_r`, it is
correct, and Cemu 2.6's PPC recompiler runs it wrongly. The same image under
`--force-interpreter` runs it correctly.

**What happens.** `m_PathIDInfos` is a `CUtlVector<CPathIDInfo*>`. It starts
at 8 elements (32 bytes, a 40-byte chunk) and grows to 16 on the ninth path
ID. With that gameinfo the ninth is `download`, from
`MarkPathIDByRequestOnly` at the end of `FileSystem_LoadSearchPaths`. The old
block cannot grow in place, so `_realloc_r` allocates a new one and copies the
old contents with newlib's unrolled word copy (`MALLOC_COPY`). The copy is
36 bytes, nine words. The nine-word arm is chosen by a `beq cr0` at
`_realloc_r+0x490`; `cr0` was set by `cmplwi r5,36` at `+0x114`, two `cr7`
compare-and-branch pairs earlier, and nothing between them writes `cr0`. Under
the recompiler that `beq` is not taken. Seven words arrive, not nine.

Element 7 of the new buffer (`gamebin`) is therefore whatever the chunk held
before. Here that was a freed buffer still holding raw bytes of
`hl2_sound_vo_english_dir.vpk`: `ff 62 72 5f` is the end of a `0xffff`
terminator followed by `br_`, from the entry `br_overwatch03` at file offset
0x134ee. Elements 0 to 6 are copied and element 8 is stored afterwards, so
both are valid. Nothing reads element 7 until a scan runs past it, and the
first one that does is the next new path ID: gameui's
`AddSearchPath(..., "CONFIG")`.

**Why it came and went.** The copy is only wrong once Cemu has recompiled
`_realloc_r`, and Cemu compiles in the background, so whether a given early
`realloc` runs interpreted or compiled varies between runs. It also needs a
block that moves rather than grows in place, and a stale word that is not a
readable address. A layout change alters all three. The final gameinfo has
eight path IDs after the loader, not nine, so by count the growth moves to gameui's
`CONFIG` add (not measured).

**Measurements** (Cemu A, `background01 freeze`, image rebuilt from 41712a8
plus the task's `appsystem_group.cpp` and `gameui_host.cpp` of that moment):

| what | result |
|---|---|
| the image as it was | 9 of 12 runs die or hang after `Steam config directory:` |
| a dump added to `FindOrAddPathIDInfo` | before the growth: 8 valid pointers, usable size 36. After: elements 0 to 6 and 8 valid, element 7 stale file bytes |
| probe in `PreInit`: 3,000 moving `realloc`s each of 32- and 36-byte blocks, recompiler, 6 runs | word 7 lost in every moved block once the code is compiled: 1,500 of 1,500 for 36 bytes in all 6 runs; for 32 bytes, from the iteration the compile lands (0 to 1,538) |
| the same probe, `--force-interpreter`, 6 runs | 0 bad of 36,000 |
| the same probe, 28- and 40-byte blocks | 0 bad in both modes |
| the same image with the workaround | 20 of 20 runs reach the menu; probe 0 bad of 18,000 in 3 runs |

A stand-alone assembly copy of the branch pattern (the three compares and
branches, with and without the loads and stores between them) returned the
right answer 20,000 times out of 20,000 under the recompiler. So the fault
needs more of `_realloc_r`'s shape than that, and this is not yet a minimal
reproducer for a Cemu report.

**The workaround.** `__wrap_realloc` in `platform/wiiu/libc_compat_wiiu.cpp`,
linked with `-Wl,--wrap=realloc`. A block that has to grow is moved with
`malloc`, `memcpy` and `free`, so newlib's copy is never reached. A null
pointer, a zero size and a request the block already covers go to the real
`realloc` unchanged (newlib shrinks by splitting the chunk, with no copy).
The cost is that growth never extends in place. It is harmless on hardware.

Two limits:

- It covers `realloc()` callers: the engine (`CStdMemAlloc::Realloc`, which
  `CUtlMemory::Grow` uses), freetype and libpng. newlib's own
  internal calls to `_realloc_r` are not covered.
- `_realloc_r` itself must not be wrapped or referenced from port code. Doing
  so makes the linker take `_malloc_r`, `_free_r` and `_realloc_r` from
  libwut's `wut_malloc.o`, a different allocator over the default heap that
  this image never initialises. That image hung before its first log line,
  20 runs of 20.

**What it means for earlier results.** Every image before this one had the
same fault. Any vector of 4-byte elements that grew past 8, or of 8-byte
elements past 4, by moving, after `_realloc_r` was compiled, lost its last
element. Most of the time the stale word was harmless or the block grew in
place. Unexplained run-to-run differences measured before this change should
be re-measured before they are investigated.

**HEAD with and without the workaround** (d83a708, `d1_trainstation_01
freeze`, two runs each): the census lines are identical, 97 of 97, but for one
memory checkpoint (`after material system`, largest block 877 MiB without,
876 with; total unchanged). Screenshots differ by 1,945 to 5,097 pixels
between the two images, against 3,160 between the two runs without it and
4,955 between the two with it, all in the citizens' box and the FPS overlay.

Not verified: real hardware (the wrapper is plain C and the fault is the
emulator's, but nothing here ran on a console), and whether other
compiler-generated code with the same branch shape is mis-run elsewhere.

### 9.13 Task 9, the link half (2026-10-02): the engine in `hl2u`'s image

`hl2u` now links the real engine in every configuration: `nilusr_engine`,
`nilusr_engine_bootstrap`, both game DLLs and the libraries they need. That
is the set `hl2u_linkprobe` has linked since §2.6. Nothing calls `Host_Init`.
`main()` still drives every frame through the port's renderer. Under Cemu the
frame, the census lines and the physics smoke test are unchanged. What the
engine adds at runtime is its static constructors and 23.6 MiB of image.

One defect in the module mechanism was found only by running the image. It
is fixed below ("The module boundary, corrected"). The others were link-time
questions with clean answers.

#### The link, as built

`target_link_libraries(hl2u ...)`, in order. New items are in **bold**:

1. `--whole-archive`: `HL2U_WHOLE_ARCHIVE_LIBS` (`hl2u_platform` first, as
   before), then **`nilusr_engine`, `nilusr_engine_bootstrap`**
   (`HL2U_ENGINE_WHOLE_ARCHIVE_LIBS`).
   - Whole-archived because nothing in `hl2u` calls the engine yet, so an
     ordinary archive link would pull nothing.
   - The engine's interfaces register from static constructors that only a
     whole-archive link keeps.
2. `hl2u_glwarp`, `hl2u_rlight`.
3. **`nilusr_particles`, `nilusr_matsys_controls`, `nilusr_dmxloader`,
   `nilusr_choreoobjects`, `nilusr_public_disp`, `nilusr_public_netutils`**
   (`HL2U_ENGINE_SUPPORT_LIBS`).
   - Ordinary archives. None of them registers an interface.
   - These cover §9.11's displacement/BSP, `matsys_controls`, `dmxloader`,
     zip and `CBlockingUDPSocket` families.
4. The existing vgui/appframework/public_shared/shader/tier3/tier2/studio
   archives.
5. `HL2U_ENGINE_MODULE_LIBS`: `nilusr_ivp` and `nilusr_mathlib_polyhedron`,
   plus **`nilusr_mathlib_simd`** and **`nilusr_tier0_extra`**.
   - `tier0_extra` is `fasttimer`, `cpumonitoring` and `systeminformation`.
     That covers §9.11's five tier0 platform functions and
     `Plat_GetPagedPoolInfo`.
   - The vendored files' non-Windows branches already give honest answers:
     `SYSCALL_UNSUPPORTED`, a zeroed `CPUFrequencyResults`, and the time-base
     rate for `g_ClockSpeed`.
   - So no port platform code was written.
6. `nilusr_mathlib`, `nilusr_tier1`, `nilusr_tier0`, which are still last.

The objects added as `hl2u`'s own sources are **`nilusr_game_client_module.o`**
and **`nilusr_game_server_module.o`**. `nilusr_datacache_module.o` replaces
`nilusr_datacache_hl2u_module.o`.

All new items are linked by archive path (`$<TARGET_FILE:>` +
`add_dependencies`), like IVP in §9.6. Linking by target name would push
`nilusr_engine`'s PUBLIC include directories (`engine/`, `public/tier0`,
`common/`, …) onto `hl2u`'s own sources.

`HL2U_FULL_ENGINE` now adds only `hl2u_linkprobe` and `nilusr_soundsystem`.
Nothing links `nilusr_soundsystem`. The engine block moved out of the option.
`hl2u_weaken_symbols` (§2.6 step 3) moved with it, because the four symbols it
handles now collide on `hl2u`'s line in both configurations.

**Link logs** (`build/` and `build_full/`, the latter including
`hl2u_linkprobe`):

- 0 `undefined reference`, 0 `multiple definition`, 0 `discarded section`.
- The link printed nothing at all.
- Relinking `build/`'s `link.txt` with `-Map` reproduces `hl2u.elf` byte for
  byte, so the map below is the build's.

#### The 32 collisions, resolved

Every symbol §9.11 listed is now defined once, by an engine object. The link
map shows:

| symbol(s) | was also defined by | winner now (link map) | what the port did |
|---|---|---|---|
| `host_state`, `CCommonHostState::SetWorldModel` | `src/world/bsp_load.cpp` | `libnilusr_engine_bootstrap.a(host.o)` | definitions deleted; the loader writes the engine's `host_state.worldbrush` (exception rule: the port fills the engine's object) |
| `materialSortInfoArray` | `bsp_load.cpp` | `libnilusr_engine.a(matsys_interface.o)` | deleted; `AllocateLightmaps` fills the engine's pointer (`gl_matsysiface.h` now included for the declaration) |
| `r_surfacevisframe` | `src/world/bsp_render.cpp` (R11-L's `hl2u_rlight` stand-ins, WORLD.md §9.14.6) | `gl_rsurf.o` | deleted |
| `d_lightstylevalue` | `bsp_render.cpp` | `matsys_interface.o` | deleted; `ResetModelLightCache` still writes 264 into it, now the engine's array |
| `SurfHasBumpedLightmaps` | `bsp_render.cpp` (a verbatim copy) | `gl_matsysiface.o` | deleted |
| `CDebugOverlay::AddLineOverlay` | `bsp_render.cpp` (empty) | `debugoverlay.o` | deleted; reached only with `r_visualizelighttraces` set |
| `DispInfo_IndexArray` | `bsp_render.cpp` (an `Error()` guard) | `disp_interface.o` | deleted; unreachable because `LoadLeafs` writes `dispCount = 0` for every leaf, which is now the only guard |
| `dheader_t`/`lump_t` datadescs (8 symbols) | `src/world/bsp_swap.cpp` | `modelloader.o` | deleted; field for field identical to bsplib's |
| `g_CurrentViewOrigin/Forward/Right/Up` | `src/world/sky_draw.cpp` | `gl_draw.o` | `extern`; `DrawSky` writes the port's camera into them before each draw |
| `mat_loadtextures` | `sky_draw.cpp` | `modelloader.o` | deleted (same name, default and flags) |
| `studiohdr_t::{FindModel,GetVirtualModel,GetAnimBlock}`, `virtualgroup_t::GetStudioHdr` | `nilusr_datacache_hl2u_module.o` (the §9.8 bridge) | `libnilusr_engine.a(ModelInfo.o)` | bridge removed (next section); `GetAutoplayList` is discarded as unreferenced, as before |
| `vgui_nav_lock`, `vgui_nav_lock_default_button` | `src/engine/engine_vgui.cpp` | `vgui_basepanel.o` | `extern`; `DecayNavLocks` still decays them each frame, because nothing ticks the engine's `CBasePanel` yet |
| `COM_GetModDirectory` | materialsystem (weakened) | `bootstrap(common.o)` | §2.6's weakening, now in every configuration |
| `mat_debugalttab` | materialsystem (weakened) | `matsys_interface.o` | same |
| `cl_language` | vgui_surfacelib (weakened) | `cl_main.o` | same |
| `g_pSourceVR` | gameui (weakened) | `bootstrap(sys_dll2.o)` | same |

Rule 4's question was which copy Valve's PC build treats as canonical. For
the last four, the engine.dll copy is the owner each time:

- `COM_` is `engine/common.cpp`'s utility namespace.
- `mat_debugalttab` is the engine's Alt-Tab state.
- `cl_language` is client state that `cl_main.cpp` sets from Steam or
  `-language`.
- `g_pSourceVR` is the hook `sys_dll2.cpp` fills.

In this tree each pair is also the same definition: same body, same ConVar
default and flags, same `NULL`. So the winner changes nothing a reader of the
symbol sees.

`bsp_load.cpp`'s new `ComputeLightRadius` (aadb466) does not collide. It is in
an anonymous namespace and takes a different signature from
`gl_drawlights.cpp`'s.

#### The §9.8 bridge, removed

`hl2u_add_game_module` lost its VARIANT argument. `hl2u` links the same
`nilusr_datacache_module.o` as the probe, with all five methods local, and
`linkprobe/nilusr_datacache_hl2u_exports.txt` is deleted.

The engine's methods and datacache's differ only in calling through
`g_pMDLCache` instead of `&g_MDLCache`:

- the group logs `g_pMDLCache=0x107305a0`, the registered `MDLCache004`
  object;
- `MDLHandleToVirtual` and the engine's `(void*)(uintp)handle` are the same
  conversion.

The Cemu census below shows the same models, poses and `mdl:`/`anim:` lines.
That includes `d1_trainstation_01`'s citizens, which carry `$includemodel`s.

#### Interface registration: the port's six shims stop registering

`engine_client.cpp`, `engine_vgui.cpp` and `engine_misc.cpp` registered
`VEngineClient013`, `VEngineVGui001`, `VENGINE_GAMEUIFUNCS_VERSION`,
`XBOXSYSTEM_INTERFACE_VERSION`, `IEngineSoundClient003` and
`VENGINE_MATCHMAKING_VERSION`. The engine registers the same six (§3.4).

The engine is the authority for the strings, so the port yields them:

- The six `EXPOSE_SINGLE_INTERFACE_GLOBALVAR` lines are gone.
- Each file answers `Find*Interface(version)` for its own objects.
- `gameui_host.cpp`'s `StartGameUI` hands gameui a factory that asks
  `FindPortInterface` first and `Sys_GetFactoryThis()` for everything else.

gameui is the only consumer of the six. A grep over every library `hl2u`
linked before finds the `factory(...)` calls in `CGameUI::Initialize` and
nothing else. So gameui talks to exactly the objects it talked to before.
This retires when the engine starts gameui itself (`EngineVGui()->Init`,
after `Host_Init`).

`tools/interface_audit.py`, both images:

- **170 call sites, 170 strings, PASS** (was 44/44).
- The set is exactly `hl2u_linkprobe`'s 170.
- Nothing `hl2u` registered before is missing.

Two of the 126 new strings are reachable from code the port already runs:

- **`VCvarQuery001`** (`engine/cvar.cpp`). `CCvar::Connect` asks its factory
  for it, and used to fall back to vstdlib's default query. It now gets the
  engine's `CCvarQuery`, as on PC, where the launcher connects that first.
  - The engine's `AreConVarsLinkable` refuses some duplicate-name links that
    the default allowed.
  - It prints a `ConMsg` when it does.
  - No such line appeared in any run.
  - Every engine and game ConVar is in the one `ConCommandBase` list, so the
    first `ConVar_Register` registers all of them.
- **`EngineClientReplay001`** (`engine/engine_replay_int.cpp`). gameui's
  `Initialize` resolves it through the fallback, so `g_pEngineClientReplay` is
  now non-NULL.
  - Its only use is `CGameUI::IsInReplay`.
  - That returns `demoplayer == g_pReplayDemoPlayer && ...`.
  - The two point at different static players, so it is false, as before.

The 61 `*_IMaterialProxy003` strings from the client are unreachable.
`CMaterialSystem::GetMaterialProxyFactory()` is NULL, because no one sets a
proxy factory until the client DLL's init.

#### The module boundary, corrected (B2's weak-symbol rule)

**The fault.** The first Cemu run of this image crashed in
`StartGameUI` → `g_pGameUI->PostInit()`. That call landed in
`CGameUI::~CGameUI` from `game/server/game_ui.cpp` (the `game_ui` entity),
then in `CBaseEntity::~CBaseEntity`, then in `CEntityList::DeleteEntity`.

- gameui's `CGameUI` and the server entity `CGameUI` both have a weak vtable,
  `_ZTV7CGameUI`.
- §2.6's fix keeps every weak symbol of a module global.
- So the two vtables were folded by name. The server module's won, because
  module objects are first on the line.
- gameui's object was constructed with the entity's vtable.

**It is not one symbol.** Comparing `nm -S` sizes of the weak names each
module defines against the same names elsewhere in `hl2u`:

| between | weak names in common | size differs |
|---|---:|---:|
| `vphysics` / rest of `hl2u` | 71 | 1 |
| client / rest of `hl2u` | 396 | 7 (incl. `vtable for CBasePanel`) |
| server / rest of `hl2u` | 218 | 14 (`CGameUI`, `CMessage`, …) |
| client / server | 1136 | 47 (`CSoundEmitterSystem`, `CCollisionEvent`, `CPlayerLocalData`'s vtable, …) |

A size check finds only some mismatches. Two different inline functions of
the same size are just as wrong and cannot be counted this way. Weak-global is
an ODR violation generator between two DLLs' worth of code. A DLL's own link
never exports these symbols.

**The fix: DLL semantics.** `hl2u_add_game_module` now runs
`ld -r --force-group-allocation` (binutils 2.46 has it).

- That dissolves the COMDAT section groups and folds duplicates inside the
  module, as a DLL's link would.
- `objcopy --keep-global-symbols=<exports>` then keeps only the exports
  file's names.
- The weak-keep list is gone.
- §2.6's discarded-section failure came from group signatures, which survive
  localisation. With no groups left there is nothing to discard by.
- All five modules now print **nothing** for
  `nm --extern-only --defined-only`, weak or strong. That is docs/TESTING.md
  §9's audit read literally again. Its "exception" note from §9.8 can go.

What DLL semantics un-shares was measured as weak *data* a module defines and
something outside also defines:

- vphysics: none.
- datacache and studiorender: one assert-once flag each.
- The game modules: assert-once flags, `CUtlRBTree::Links` sentinels, const
  lookup tables, the `AllocTempVector` ring, and vgui `GetMessageMap`/
  `GetKBMap` pointers. The vgui pointers are filled from vgui_controls' one
  global dictionary (`FindOrAddPanelMessageMap`) either way.

None of these carries state that must be shared. typeinfo is compared by name
on this target (`__GXX_MERGED_TYPEINFO_NAMES` is 0), so `dynamic_cast` across
a module boundary still works.

**What it costs.** Each module keeps its own instantiations. Loaded size
grows by 1,051,496 bytes, of which 719,468 are `size`'s text.

`datacache`, `studiorender` and `vphysics` have been linked weak-global since
§9.6. Their change is covered by the A/B below, including the physics smoke
test.

#### Startup: constructors

| | before | after |
|---|---:|---:|
| `.ctors` slots | 176 | 1196 |
| non-empty `.ctors` inputs | 157 | 334 |

The largest new contributors are the server module (465), the client module
(380), `nilusr_engine` (140 objects) and `nilusr_engine_bootstrap` (15).

The last four inputs before libstdc++/crtend are still `libnilusr_tier0.a`'s
`commandline`, `dbg`, `memstd` and `threadtools`, so tier0's allocator still
constructs first (README, `init_priority` note). No object pulled from the
transitive tail after `nilusr_tier0` contributes a constructor.

Under Cemu, no constructor printed anything. The `[OSConsole]` line count up
to the first frame is identical: 680/680 on `background01`, 908/908 on
`d1_trainstation_01`. No assert appeared either.

#### Size

`build/engine_port/hl2u.elf`, HEAD 41712a8 against this change, both built
from scratch copies with the same `tools/bin/latte-assembler.exe`
(`powerpc-eabi-size -A`):

| | before | after | delta |
|---|---:|---:|---:|
| `.text` | 5,905,404 | 21,428,908 | +15,523,504 |
| `.rodata` | 1,255,964 | 3,911,220 | +2,655,256 |
| `.eh_frame` | 910,364 | 3,170,660 | +2,260,296 |
| `.data` | 104,336 | 686,432 | +582,096 |
| `.bss` | 4,316,036 | 8,005,956 | +3,689,920 |
| loaded (`size` dec) | 12,494,020 | 37,205,204 | **+24,711,184 (23.6 MiB)** |
| `hl2u.rpx` | 5,569,724 | 20,697,288 | +15,127,564 |

The largest new `.bss` object is the engine's `blocklights` (1 MiB). The full
image is the same size as the default one.

#### Under Cemu: A/B (Cemu C, 2026-10-02)

The two images are `base.rpx` (HEAD 41712a8, a clean `git archive` tree with
the latte assembler copied in) and `new.rpx`. Each run's map line was written
with `Set-Content -NoNewline -Encoding ascii`, read back, and confirmed from
the log's `map from hl2u_map.txt` line.

| run | `HL2U:` census to first frame | screenshot (second capture) |
|---|---|---|
| `background01 freeze` | identical apart from the RPX name, the mem lines and two timing counters | **0 px** differ |
| `d1_trainstation_01 freeze` | identical apart from the RPX name, the mem lines and timing/`anim:` counters | differences only in the animated citizens (325 px) and the window corner (10 px) |
| `d1_trainstation_01 freeze physics` | identical; smoke test cycle 1 and cycle 2 `4 PASS, 0 FAIL` with the same end positions | — |

On `background01`, the new image's first capture caught Cemu's own
"loading…" window in front. That is a capture artefact; the second capture is
the comparison.

Memory checkpoints (largest block, MiB):

| checkpoint | before | after |
|---|---:|---:|
| before filesystem | 991 | 971 |
| before material system | 975–982 | 956–963 |
| after material system | 897–903 | 877–883 |
| after map load (`d1_trainstation_01`) | 722 | 703 |
| after map load (`background01`) | 834 | 814 |

That is 19–20 MiB less free at every checkpoint, against 23.6 MiB more loaded
image.

Boot, from the first log line to the first `TOTAL` frame report:

| | before | after |
|---|---:|---:|
| `background01` | 7.5 s | 6.6 s |
| `d1_trainstation_01` | 9.6 s | 10.0 s |
| physics run | 9.9 s | 10.0 s |

From `main()`'s first line to the first frame, the spread is 4.6/4.7, 6.7/6.9
and 6.9/6.8 s, which is within run-to-run noise. Cemu's own `RPL link time`
goes from 47 to 125 ms and `HLE scan` from 15 to 63 ms.

#### Not verified

- **Exit and teardown.** Runs were killed, as always. The image now has about
  1000 more static objects with destructors, and none of them has been run.
- **Real hardware.** All of this is Cemu. A 20.7 MB RPX and 21.4 MB of
  `.text` have not been loaded on a console.
- **Whether `CCvarQuery` refused any ConVar link silently.**
  `AreConVarsLinkable`'s `ConMsg` lines did not appear. Spew routing for
  `ConMsg` this early was not checked independently.
- **Any engine, client or server code path.** The link proves resolution and
  the A/B proves the port's path is undisturbed. `Host_Init` (task 9's run
  half) is the first thing that will execute any of it.

### 9.14 Task 9, the run half (2026-10-02): `Host_Init` returns, `host_initialized == true`

The word `engine` in `hl2u_map.txt` now starts Valve's engine the way the
launcher does. `Sys_InitGame` → `Host_Init(false)` returns with
`host_initialized == true` under Cemu. Every `TRACEINIT` step on the
listen-server path is logged as entered and returned. Without the word,
`main()` runs the port's own path as before. The census is unchanged and the
picture is unchanged (A/B below).

Tasks 3, 4 and 8 ran for the first time as part of this run:

- `Sys_InitMemory`'s `__WIIU__` branch gives `host_parms.memsize` = 256,791 KiB
  (the ~255 MiB §9.4 task 3 predicted).
- `Memory_Init` gets its 48 MiB hunk on the first try. 49,152 KiB are
  committed and 0 are used at the end of `Host_Init`, because the hunk is
  for map loading.
- `NET_Init(false)` returns without `Sys_Exit` and prints nothing.

#### How it is reached

`engine_port/src/engine/engine_launcher.cpp` is new. Its group,
`CHL2UEngineGroup`, is the port's `CSourceAppSystemGroup` (launcher.cpp). It is
parented to the base group (cvar, filesystem, which is
`CSteamApplication`'s pair). `main()` checks for the word right after
`BringUpFileSystem`. It then calls `HL2U_RunEngine` instead of `snd::Init`,
the BSP load, `BringUpMaterialSystem`, `BringUpVGui` and the frame loop.
The port's main group is not started on this path, so no system is
Connected twice.

- **Create** is launcher.cpp:668's list, in its order:
  - `VCvarQuery001` first ("must be first");
  - input, materials, the three datacache interfaces, studiorender,
    vphysics, vguimatsurface, vgui2;
  - `VENGINE_LAUNCHER_API_VERSION004` last;
  - then `SetShaderAPI("shaderapiwiiu")`.

  `video_services`, sourcevr, the queued loader and p4lib are left out.
- **Connect** runs on all systems, then **PreInit**, then **Init** on all.
  `PreInit` calls `AllowThreading(false, -1)`, the port's one platform
  decision, then builds `StartupInfo_t` and calls `SetStartupInfo`:
  - base = the executable directory;
  - mod = `<sd>/wiiu/hl2u`, absolute, the directory `gameinfo.txt` is in;
  - game = `hl2`;
  - parent = this group.
- **Main** is `CEngineAPI::Run`. From there everything is Valve's code:
  `RunListenServer` → `ModInit` → `videomode->CreateGameWindow` →
  `CModAppSystemGroup` (`ClientDLL_Load`, `ServerDLL_Load`, the merged
  shared-app-system list) → `eng->Load` → `Sys_InitGame` → `Host_Init` →
  `CEngineAPI::MainLoop`.

**Why one group holding the engine, not a child of the main group.**
`CEngineAPI::Connect`'s `Shader_Connect` calls
`materials->SetAdapter(0, MATERIAL_INIT_ALLOCATE_FULLSCREEN_TEXTURE)`.
`CMaterialSystem::Init` then passes those flags to `TextureManager()->Init`,
and that is what allocates `_rt_FullScreen`. So the engine has to be
Connected before the material system is Init'd. That is the group protocol's
connect-all-then-init-all order, and only one list gives it. With this
order, the 1920×1080 `_rt_FullScreen` is created. §9.9 noted it was missing
on the port's path.

**Why the engine is a system in the group, not an object `main()` calls.**
The client and server DLLs are Init'd with `CModAppSystemGroup`'s factory.
That factory finds engine interfaces (`VEngineClient013`, …) only through
`FindSystem`'s parent walk, which calls each system's `QueryInterface`.
`CEngineAPI::QueryInterface` is the system that answers "all engine
interfaces".

**Logging.**

- `engine/traceinit.h` gives `__WIIU__` the `_XBOX` macro shape:
  `TraceInitFinish` runs after each init function.
- `traceinit.cpp` `OSReport`s `HL2U: TRACEINIT enter …` and `… return …`.
  It goes straight to the system log, so the trail survives a broken spew
  path.
- `TraceInitFinish` calls a weak port hook, `HL2U_OnTraceInitReturn`. On
  `Host_Init`'s return the hook logs `host_initialized`, `memsize`, the
  hunk, and a memory checkpoint.
- `Sys_InitGame` replaces the spew function with `Sys_SpewFunc`, whose output
  is `ICvar`'s console display funcs. So the launcher installs an
  `IConsoleDisplayFunc` that writes to WHBLog. That is Valve's own mechanism;
  the dedicated server's text console is one.
- stdout/stderr get a devoptab that writes to `OSReport`.

**`enginepark`.** This word also parks the engine inside `Sys_InitGame` once
`Host_Init` has returned, instead of going on to `MainLoop`/`Host_Frame`.

#### The failures, in the order they were met

Each run is on Cemu C, map line `d1_trainstation_01 engine` (confirmed from
the log's `hl2u_map.txt =` line).

1. **`CModAppSystemGroup::Create`: "Unable to create system
   SceneFileCache002".**
   - Both game DLLs list `scenefilecache` in their shared app systems.
     `scenefilecache/SceneFileCache.cpp` was compiled by no target.
   - Now `nilusr_scenefilecache` is linked as a localised module object
     (`hl2u_add_game_module`, exports nothing). A plain archive link collided
     on `IsBufferBinaryVCD`, which `choreoscene.cpp` also defines; a DLL
     does not export it.
   - Its `Init` reads `scenes/scenes.image` (in `hl2_pak.vpk`). That file is
     the PC's, little-endian, so the header check would `Error()`. An
     `// HL2U:` swap in `SceneFileCache.cpp` reverses exactly the fields
     `CSceneImage::CreateSceneImageFile` `BigLong()`s for the console image.
     The data blobs stay as they are: they are LZMA, and `lzma_header_t` goes
     through `LittleLong`.
2. **`InitMaterialSystem`: `Sys_Error` "Shader 'Wireframe' for material
   'debug/debugwireframe' not found".**
   - `CMaterial::InitializeShader` substitutes `Wireframe_DX9` for an
     unknown shader. On a `LINUX` build it `Error()`s when that one is
     missing too.
   - The port registered no wireframe shader.
   - New `shaderwiiu/wiiu_wireframe.cpp`: `Wireframe_DX9` plus the
     `Wireframe` fallback. It sets Valve's three flags (`NO_DEBUG_OVERRIDE`,
     `NOFOG`, `WIREFRAME` → line poly mode) and draws with the vertex-colour
     program.
   - The engine's debug materials on shaders the port lacks now log
     "uses unknown shader" and degrade to it. Those shaders are
     `DepthWrite`, `WriteZ`, `ShadowBuild`, `DebugLuxels`,
     `BufferClearObeyStencil`, `FillRate`, `DebugNormalMap`,
     `DebugDrawEnvmapMask`, `DebugDepth`, `EyeGlint` and `Shadow`. That is
     what PC does.
3. **`SV_InitGameDLL`: `Host_Error: IDLLFunctions::DLLInit returned false`.
   The client's `Init` failed too.** Temporary per-`return false` logging
   put both at `INTERFACEVERSION_UPLOADGAMESTATS`.
   - `engine/sv_uploadgamestats.cpp` was on the engine's exclusion list:
     "htons used without <arpa/inet.h>".
   - wut declares `htons` only there, and POSIX names it there. An
     `// HL2U:` include fixes it, and the file is back in `nilusr_engine`.
   - No other target compiles it. The link has 0 multiple definitions, and
     `g_UploadGameStats` is defined once in the ELF.
4. **Server `DLLInit`: `FindVar("sv_cheats")` returned NULL.**
   - The cvar system held 2294 commands. `sv_cheats` and `host_thread_mode`
     had `IsRegistered() == 0`, yet a non-NULL `m_pNext`.
   - Walking the static chain from `sv_cheats` reached 245 unregistered
     ConVars and then `cl_language` at `0x10d1a498`, the first registered
     one.
   - **Root cause:** two ConVars weakened by `hl2u_weaken_symbols`.
     `cl_language` is in `vgui_surfacelib/linuxfont.cpp` and
     `mat_debugalttab` in `materialsystem/cmaterialsystem.cpp`; the engine
     defines both too. Weakening picks one symbol, but both static
     constructors still run on that one object.
   - `objdump -dr linuxfont.o` shows its `_GLOBAL__sub_I_` passing the
     `cl_language` relocation to `ConVar::ConVar`.
   - The second `ConCommandBase::CreateBase` relinked the object into the
     static list. Every ConVar constructed after it was left off the head
     that `ConVar_Register` walks.
   - **Fix:** both files declare the ConVar `extern` on `__WIIU__`, because
     the engine is linked in every configuration since §9.13. Both names
     are out of the weaken lists.
   - After the fix: **2652 commands** (+358), and `sv_cheats` and
     `host_thread_mode` are found.
   - §9.13's "the four are the same definition on both sides" was right
     about the values. It was wrong that weakening a ConVar is harmless.
     Only constructor-free names (functions, constant-initialised pointers)
     can be weakened. `COM_GetModDirectory` and `g_pSourceVR` remain.
   - **This changes the default path too.** About 358 of the engine's
     ConVars now register at boot there as well. The log gains "Convar
     developer has multiple help strings" and loses "ConVarRef gameui_xbox
     doesn't point to an existing ConVar".
5. **Server `DLLInit` did not return.** Progress markers put it in
   `ParseParticleEffects`. Every `.pcf` before that had failed with "Unable
   to read particle definition … UtlBuffer is the wrong type!". The PC's
   binary DMX was read unswapped. `CParticleSystemMgr::ReadParticleConfigFile`
   already has the right answer behind `IsX360()`:
   `ActivateByteSwapping(true)` for a PC file on a big-endian host. An
   `// HL2U:` branch takes it on `__WIIU__`. All particle files now load.
6. **`ClientDLL_Init` → `gHUD.Init`: `Sys_Error` "Invalid file id for
   …/resource/closecaption_english.dat".**
   - The PC caption file is little-endian. X360 converts it to a
     `.360.dat` on disk (`UpdateOrCreateCaptionFile`).
   - `hud_closecaption.cpp` now swaps in memory instead, with the datadescs
     `SwapClosecaptionFile` uses: the header and directory on load, and each
     UCS-2 block as its async read completes.
   - The host-order `ucs2` then goes through the port's existing
     `V_UCS2ToUnicode` `__DEVKITPPC__` branch.

After the sixth fix, `Host_Init` returns.

#### The run

`main()`'s first line to `Host_Init` returning takes 4.2 s. There are 37
`TRACEINIT` steps, each logged as entered and returned:

```
Steam3Client().Activate()  COM_InitFilesystem( m_StartupInfo.m_pInitialMod )   [SetStartupInfo]
MapReslistGenerator_Init()  DevShotGenerator_Init()                            [CEngineAPI::ModInit]
Sys_Init()  Sys_InitMemory()                                                   [Sys_InitGame]
Host_Init( s_bIsDedicated ):
  Memory_Init  Con_Init  Cbuf_Init  Cmd_Init  g_pCVar->Init  V_Init  COM_Init
  saverestore->Init  Filter_Init  Key_Init  NET_Init  g_GameEventManager.Init
  sv.Init  g_Log.Init  HLTV_Init  CL_Init  InitMaterialSystem  modelloader->Init
  StaticPropMgr()->Init  InitStudioRender  EngineVGui()->Init  TextMessageInit
  ClientDLL_Init  SCR_Init  R_Init  Decal_Init  S_Init (VOX_Init,
  audiosourcecache->Init)
HL2U: engine: Host_Init returned, host_initialized=true
HL2U: engine: host_parms.memsize=256791 KiB, hunk used 0 KiB of 49152 KiB committed
Sys_InitAuthentication()
```

Those are all 27 of `Host_Init`'s non-dedicated `TRACEINIT`s. The other six
of §9.3's 33 are the dedicated `else` branch (5) and `ReplaySystem_Init`
(not compiled).

Memory (largest free block) at each checkpoint:

| checkpoint | MiB |
|---|---:|
| before the engine group | 966 |
| before `CEngineAPI::Run` (all systems Init'd, mode set) | 889–891 |
| after `Host_Init` | 686–688 |

So the engine's start costs about 280 MiB before any map. On the port's path,
`d1_trainstation_01` loaded leaves 703 MiB.

#### What is real and what is a placeholder

- **Engine audio is Valve's null device.** `S_Init` returns with nothing
  audible. `snd_win.cpp`'s `__WIIU__` branch is commit 05a390e. The port's
  AX mixer (`snd::`) is not started on this path.
- **Unknown-shader materials draw as wireframe**: the eleven listed in
  failure 2.
- **The engine writes to the card on this path, by design.** `steam_appid.txt`
  goes to the cwd; `cfg/touch.cfg` and `videoconfig_linux.cfg` go to the mod
  directory. `modelsounds.cache` is deleted for a rebuild. All of these
  happened on Cemu C's card and were undone after the runs. They will happen
  on every `engine` run.

#### What happens after `Host_Init` (the next blocker)

Without `enginepark`, `MainLoop` runs.

- The first frame logs "map load failed: background01 not found or
  invalid". That is the engine's own `modelloader` reading the BSP, which
  the port's `bsp_swap.cpp` has always swapped and the engine's loader does
  not.
- Then "Platform Error: module version ('serverbrowser.dll …') invalid".
- The last line is "m_face->glyph->bitmap.width is 0 for ch:32 DejaVu Sans".
- No line follows for over 40 s. Cemu's title stays "loading…" and the
  window is dark grey.

This is task 10. Whether the frame loop is stuck or running without
presenting has not been determined.

#### A/B, default path (no `engine` word)

`base.rpx` is HEAD 7aca320, built in the same scratch tree with the same
latte assembler. `final.rpx` is this change. The map line is
`d1_trainstation_01 freeze`. One run each, captured 12 s after the first
frame report.

- **Census.** `mdl:`/`world:`/`anim:` are 181 lines on each side. They are
  identical apart from the timing counters ("… ms total", "last decode: N
  bone(s)").
- **Other log lines.** The two ConVar lines named under failure 4 differ.
- **Screenshot.** 108 pixels differ below the title bar, all inside the FPS
  digits (51) or the animated citizens' box (57).
- **Audit.** `tools/interface_audit.py`: 172/172 PASS. The two new strings
  are `SceneFileCache002` and `ServerUploadGameStats001`.
- **Link.** 0 undefined references, 0 multiple definitions.
- **Size.** `hl2u.rpx` is 20,697,829 → 20,717,451 bytes.

#### Not verified

- **The `engine` path on real hardware.**
- **Scene playback.** Binary VCDs inside `scenes.image` are parsed by the
  choreo reader in host order. This was not checked; it may need the
  particle treatment.
- **Caption display.** The block swap ran; no caption was shown.
- **The `cc_findsound` debug command**, which reads caption blocks itself,
  unswapped.
- **Teardown** of the engine path (`Host_Shutdown`, `CModAppSystemGroup`'s
  unload). It was never reached; runs were killed or parked.
- **`NET_Init`'s socket.** It returned without `Sys_Exit`. Which address and
  port it bound was not logged.
- **Whether the ~358 newly registered ConVars change any default-path
  behaviour** beyond the two log lines above.

### 9.15 Task 10, first part (2026-10-05): the engine loads `d1_trainstation_01` and spawns the player

With `d1_trainstation_01 engine` in `hl2u_map.txt`, Valve's engine now loads
the map through its own loader, starts the listen server, connects the local
client and reaches the player's spawn. No frame of the map has been drawn
yet.

**How far it gets.**

- Under Cemu's recompiler it stops at the player's spawn with a NULL
  dereference in `CBasePlayer::SetupVPhysicsShadow`.
- Under `Cemu.exe --force-interpreter` the same image passes that point: the
  player's standing and crouching physics shadows are both created. It was not
  run further (the interpreter needs about 100 s to get there).
- So the stop under the recompiler is an emulator fault, not located yet. See
  "The open fault" below.

The map is named the PC way: `main()` hands the first word of `hl2u_map.txt`
to the launcher, which appends `+map <name>` to the command line.
`stuffcmds` (run from `valve.rc`) turns it into a console command.

#### What runs now, in order

Each line was read from a run's log (Cemu C; temporary stage logging, since
removed):

1. `Host_Init` returns (§9.14). The first `Host_Frame`s run and present.
2. `map d1_trainstation_01`:
   - `CModelLoader::Map_IsValid`, `CRC_MapFile`;
   - `CollisionBSPData_Load`: every lump, the vphysics world collide
     (`VCollideLoad`, 165 solids) and three displacements;
   - `Mod_LoadVertices` … `Mod_LoadSubmodels`;
   - `SV_SpawnServer -- Finished`.
3. `serverGameDLL->LevelInit`, `SV_ActivateServer`, `SV_CreateBaseline`.
4. The local client connects over loopback: signon states 1 to 5.
   - `svc_ServerInfo` and the 20 `svc_CreateStringTable` messages arrive
     (modelprecache 420 entries, soundprecache 2535, Scenes 1160).
   - The client loads the world model, then runs `LevelInitPreEntity` and
     its precache.
5. `CGameClient::ActivatePlayer` → `ClientActive` → `CHL2_Player::Spawn` →
   `InitVCollision`.

#### The faults, in the order they were met

1. **Frames ran (300 a second) and none reached the screen.**
   - `IShaderDevice::Present` in the GX2 backend was empty. The port's own
     loop presents from `main()`; the engine presents through
     `materials->SwapBuffers()`.
   - `Present` now calls `WHBGfxFinishRender` then `WHBGfxBeginRender`.
     Only the engine path calls it.
2. **"map load failed: … not found or invalid".**
   - The engine read the PC's little-endian BSP unswapped. Valve's
     big-endian console loaded offline-converted `.360.bsp` files instead.
   - The swap is now at the engine's own load points
     (`engine/modelloader.cpp`, `// HL2U:`):
     - the header in `CMapLoadHelper::Init`, `Map_IsValid`, the two map checksum
       readers in `checksum_engine.cpp` and the map list;
     - every lump at the end of the `CMapLoadHelper` constructor;
     - every game lump in `Mod_LoadGameLump`.
   - The lump datadescs are bsplib's. The image's only copy is
     `src/world/bsp_swap.cpp`, applied through `world::SwapBspLump`, the way
     datacache already calls `world::SwapAnimBlock`.
   - Done in the engine from bsplib's own code: the occlusion lump,
     `LUMP_PHYSDISP`, the game lump directory, and the detail prop game lumps
     (their four datadescs are transcribed from bsplib.cpp:412-444).
   - A map is swapped only when its header reads byte-reversed.
   - `LUMP_PHYSCOLLIDE` gets its headers swapped. `cmodel_bsp.cpp` then
     passes `swap = true` to `VCollideLoad` for the IVP data, as
     docs/PHYSICS.md describes.
3. **The model cache's `.phy`.** `datacache/mdlcache.cpp` now runs
   `StudioByteSwap::ByteswapPHY` before `VCollideLoad`, as the physics smoke
   test did by hand. It ran without a failure message. No prop's collision
   was checked.
4. **Cemu died in `CollisionBSPData_LoadDispInfo`, on the second
   displacement.**
   - `nilusr_public_disp` was built without `ENGINE_DLL`. Upstream those
     four files are engine sources.
   - `dispcoll_common.h` changes `CDispCollTree`'s layout on that define.
     The archive's trees were therefore a different size from the ones
     `cmodel_bsp.cpp` indexes: tree 0 built, tree 1 pointed into the middle
     of the array.
   - Fixed with the define in CMake.
5. **Out of memory while the client loaded the citizens: 688 MiB free fell
   to 0.**
   - Every static mesh in the GX2 backend took 4096 vertices × 128 bytes
     plus 16384 indices (544 KiB) up front. studiorender makes one static
     mesh per strip group per LOD.
   - A static mesh now allocates at its first lock, at exactly the size
     asked for. A lock of zero succeeds.
   - On the port's own path this frees 63 MiB after the map load: 702 →
     765 MiB.
6. **"Netchannel: unknown net message (25)".**
   - `bf_write::WriteBits` and `bf_read::ReadBits` have native-dword fast
     paths gated on `IsPC()`, with the comment "X360TBD: … they'll get
     swapped". `IsPC()` is true here.
   - The first large reliable block was the signon data, 423 bytes. Its
     varint length was overwritten: the dump showed byte 16 as `0x61` where
     the writer had put zeros.
   - Both paths are now off under `VALVE_BIG_ENDIAN`.
7. **"NET_BufferToBufferDecompress: Snappy decompression failed".**
   - snappy keys its byte order on `WORDS_BIGENDIAN`, which nothing
     defined.
   - It is now defined under `VALVE_BIG_ENDIAN`.
8. **`Host_Error: CL_RegisterResources: host_state.worldmodel … ==NULL`.**
   - `CPrecacheUserData` is `unsigned char flags : 2`. Only the low two bits
     of that byte are networked.
   - GCC on a big-endian target packs bitfields from the top bit; MSVC, the
     360's included, packs from the bottom. `RES_PRELOAD` was never sent, so
     the client did not load the world model.
   - Unnamed padding now puts `flags` in the low bits on big-endian GCC.
   - Other networked bitfield structs were not audited.

The engine also runs on its own 8 MiB stack now (`OSSwitchFiberEx`, same
thread).

- The RPX's main thread has 64 KiB: `stackSize 0x10000` in the RPX's
  FileInfo section.
- No overflow was caught. It was added while chasing the fault below and
  kept because Source assumes 1 to 8 MiB.

#### The open fault (next blocker)

`CHL2_Player::InitVCollision` asks vphysics for two boxes. The second one
(the crouch hull) comes back NULL, and `SetupVPhysicsShadow` dereferences
the object made from it: `IP 0x027f7180`, `r3 = 0`, player.cpp:8039.

Measured with temporary logging in
`CPhysicsCollision::ConvertConvexToCollideParams`:

- The function's `for ( i < convexCount )` loop is skipped although
  `convexCount` is 1.
- GCC keeps the `convexCount` comparison in `cr0`, saves it with
  `mfcr r31` and restores it with `mtcrf 128,r31` after the builder's
  constructor.
- The saved value reads `0x4…` (GT) in the calls that work and `0x8…` (LT)
  in the calls that fail, with `convexCount` = 1 in both.
- It does not reproduce in isolation. Eight calls of `BBoxToCollide` right
  after `Host_Init` all succeed, and hand-written copies of the
  instruction sequence pass 200,000 times.
- **Under `--force-interpreter` the same image returns a valid crouch
  box.**

So it is a recompiler fault, of the family of the `realloc` one in §9.12.
The instruction sequence that triggers it has not been isolated.

#### Memory on the engine path

Largest free block (MiB), with temporary probes during the load. These
runs predate the real render targets, which take another 16 MiB before
`Host_Init` returns (688 → 672) and are 53 MiB at 1080p.

| point | MiB free |
|---|---:|
| after `Host_Init` | 688 |
| world model loaded (`GetModelForName(maps/d1_trainstation_01.bsp)`) | 687 |
| `SV_SpawnServer -- Finished` (server precache: models, their meshes and textures) | 480 before fault 5's fix |
| client precache, near the end of signon | about 500 with the fix |

The hunk high-water mark, datacache use and texture totals with the map
loaded have not been read yet.

#### Default path A/B (no `engine` word)

Base is 76c3b08; both images were built in the same scratch tree. The map
line is `d1_trainstation_01 freeze`.

- **Census:** 181 lines on each side, identical apart from the timing
  counters.
- **Screenshot:** 206 pixels differ, all in the FPS digits or on the
  animated citizens.
- **Memory:** `mem [after map load]` is 702 → 765 MiB (fault 5's fix). No
  other line differs.
- The two commits that landed after 76c3b08 (the Sprite shader) were not
  part of the tested image.

#### Not verified

- Anything past the player's spawn: the client's first rendered frame of
  the map, entity counts, `gl_rsurf` drawing.
- Real hardware.
- Displacement collision and prop `.phy` collision at run time: they load;
  nothing has collided with them.
- Scene (`.vcd`) playback and captions, as in §9.14.
- What the engine's own `Present` does to frame pacing. `WHBGfxFinishRender`
  waits for the flip; before the map loads the engine reported 300 frames a
  second without it.

### 9.16 Task 10, second part (2026-10-06): the engine runs the map's frames; the world is not on screen yet

With `d1_trainstation_01 engine` and Cemu's interpreter, the engine now goes
past the player's spawn and keeps running `Host_Frame` with the client
active. The map's intro plays: the black opening, the fades, the VALVE
card and the scrolling credits are on screen. **World geometry is not.**
The backend drops it, for two reasons that are both in `shaderapiwiiu` and
neither fixed here (see "Why the world is not drawn").

Under either recompiler mode the engine path still dies before the first
map frame (§9.15's fault, and the two below). Everything in this section
was run with `Cemu.exe --force-interpreter`.

#### What was fixed

1. **No frame for eight minutes after `ClientActive`.**
   - A temporary watchdog thread sampled the engine thread's back chain. It
     sat in `CVoxelHash::EnumerateElementsInBox`, called from
     `SV_TriggerMoved` for the spawning player.
   - `Voxel_t` is a union of a packed word and three bitfields, and the code
     does arithmetic on the word: `( uiVoxel >> SPHASH_LEVEL_SKIP ) &
     0xFFCFF9FF`, `vmax.uiVoxel - vmin.uiVoxel`. That needs `x` in the low
     bits.
   - Valve's two big-endian targets get that from pragmas
     (`bitfield_order( push, lsb_to_msb )`, `reverse_bitfields on`). GCC for
     PowerPC has neither and puts the first field in the high bits, so the
     voxel range was garbage and the loop ran over it.
   - `spatialpartition.cpp` declares the three fields in reverse on
     `__WIIU__`.
2. **Cemu crashed seven frames into the map.** `stfs f0,0(r5)` with `r5` = 0
   in `RenderParticle_ColorSizeAngle` (`CMeshBuilder::Position3f`).
   - With more than one core the engine switches the material system to
     `MATERIAL_QUEUED_THREADED` once a map is active.
   - A queued mesh takes its vertex layout from
     `IShaderAPI::ComputeVertexDescription`, which is an empty stub in
     `shaderapiwiiu_stubs.h`. The mesh builder's pointers stayed null.
   - The queue would also be played back on a pool thread, and the GX2
     context belongs to the main one.
   - The launcher now appends `+mat_queue_mode 0`. This is a setting, not a
     fix: queued rendering stays unavailable until the backend implements
     it.
   - **Since then (2026-12-10):** `ComputeVertexDescription` is implemented
     (shaderapiwiiu.cpp), the MatQueue thread runs on GX2's core (1), and the
     backend tracks device ownership. `mat_queue_mode 2` is available as an
     opt-in (map-file word `qms`); 0 stays the default. RENDERER.md §13.

#### What runs, as seen in one 330 s interpreter run

Read from temporary per-frame logging (since removed) and nine screenshots:

- First frame with the client active (signon state 6): 47 s after launch.
- About 3000 frames in the next 283 s. Cemu's counter read 7 to 27 a
  second.
- One 37 s stall at the 20th frame: `CAI_NetworkManager::BuildNetworkGraph`.
  The server rebuilds the AI node graph, so the map's `.ain` was not
  accepted. Not investigated; a byte-order problem is the likely cause.
- `sv.num_edicts` is 1001 from the first frame on.
- The view origin is (-14576, -14208, -1234) and then (-14576, -13880,
  -1212) for the first 140 s, which is the intro's camera, then
  (-5519, -1857, 81) and constant. That last position was not checked
  against the map's `info_player_start`.
- On screen, in order: black; a pale yellow field with the VALVE card; a
  dark blue-grey gradient with credit names scrolling and four crosshair
  dots; white. It was still white when the run ended.

#### Why the world is not drawn

Two things in `shaderapiwiiu`, both measured in the log or read in the
source. Neither is touched by this commit.

1. **The dynamic index buffer cannot be locked at its full size twice in a
   frame.**
   - `gl_rsurf` asks `GetMaxIndicesToRender()`, locks that many indices and
     unlocks with the count it wrote. The backend answers with the whole
     per-frame capacity, 49152.
   - The dynamic mesh is a bump allocator that refuses a lock which does
     not fit what is left. So every such lock after the first is refused.
   - A clean run logged `index lock of 49152 rejected ... geometry dropped`
     1725 times in 235 s.
   - Direct3D discards the buffer and hands out a new one in that case.
     Here that means a second buffer, because the GPU reads the first one
     later.
2. **`GetDynamicMesh` ignores its vertex and index overrides.**
   - `gl_rsurf` draws the world as
     `GetDynamicMesh( false, g_WorldStaticMeshes[sortID] )`: the static
     mesh's vertices with dynamic indices.
   - `CShaderAPIWiiU::GetDynamicMesh` returns the one dynamic mesh whatever
     it is passed, so those indices would address the dynamic vertices.

Other things the log shows, not followed up:

- Shaders the map asks for that had no port at the tested commit:
  `introscreenspaceeffect`, `engine_post`, `screenspace_general`,
  `MotionBlur`, `Downsample`, `BlurFilterX/Y`, `floattoscreen`,
  `floatcombine`, `Occlusion`, `ParticleSphere`. 9aff927 landed after the
  tested image and ports some of them.
- `CSceneEntity::LoadScene: Unable to load binary scene` 3560 times in
  235 s, nearly all for two citizen idle expressions.
- The white screen at the end may be the intro's fade waiting on a scene
  that never loads. Not checked.
- `EmitSound: volume out of bounds` with values up to 65504.

#### Cemu's CPU modes

The hypothesis that the recompiler faults come from thread scheduling was
tested and is wrong: the single-core recompiler fails too.

| mode | runs | result |
|---|---:|---|
| interpreter | 7 | all pass the spawn. The 3 with this section's fixes reach the map and run until killed |
| single-core recompiler (`cpuMode = 1`) | 3 | 1 crash at the spawn (§9.15), 2 hangs after the detail-sprite load in the client's `LevelInitPreEntity` |
| multi-core recompiler (`cpuMode = 3`, the default) | 6 | 4 crashes at the spawn, 1 of the same hang, 1 silent exit of Cemu during the client's precache |

- The `LevelInitPreEntity` hang has not occurred in any interpreter run.
- That "hang" is not a hang. It is an access violation in Cemu's JIT code
  with no Cemu crash log: Windows records it (Application log, Event 1000,
  c0000005, faulting module unknown) and the process then sits not
  responding. Cemu 2.5 does the same, so it is not a 2.6 regression.
- The last multi-core run used this section's fixes, so they do not change
  the recompiler result.
- How to select a mode is in docs/TESTING.md §4, "Cemu's CPU modes". It
  needs a title folder and a numeric `cpuMode`.

#### Memory with the map loaded

Largest free block in MiB, from temporary probes at 2f2e863 plus this
section's fixes, 1280x720 back buffer. "Total" is what can be taken in
8 MiB pieces.

| point | largest | total |
|---|---:|---:|
| before the engine group (`before CEngineAPI::Run`) | 883 | 880 |
| after `Host_Init` | 714 | 712 |
| world model loaded | 700 | 696 |
| `SV_SpawnServer -- Finished` | 620 | 616 |
| client signon 1 | 514 | 512 |
| client signon 4 | 484 | 480 |
| client signon 5, `ActivatePlayer` | 480 | 480 |
| 3rd frame with the map active | 479 | 472 |
| 31st frame | 477 | 472 |

- So the map costs about 237 MiB from `Host_Init` to the running game, and
  472 MiB is free with it running.
- Hunk: `Hunk_Size()` is 7849 KiB from the end of the load on.
- Not read: datacache use against its limit, the material system's texture
  total, per-render-target sizes. R16-R measured the well-known render
  targets at 24.3 MiB.

#### Default path A/B (no `engine` word)

Base is 20cb176; both images were built in the same scratch tree. The map
line is `d1_trainstation_01 freeze`.

- **Log:** 1302 `OSConsole` lines on each side. 15 differ, all timing
  counters, pointer values or the image's name.
- **Screenshot:** 1417 pixels differ: 1251 in Cemu's title bar and FPS
  box, 166 on the two animated citizens.
- 9aff927 (more shaders) landed after the tested image and is not part of
  it.

#### Not verified

- Any world, prop or model pixel drawn by the engine's own renderer.
- Input, sound, saving.
- Whether the intro finishes and hands control to the player.
- Real hardware, and either recompiler mode.
- Whether any other bitfield union in the engine relies on the reversed
  layout. Only `Voxel_t` and `CPrecacheUserData` (§9.15) were found, both
  by their symptoms.


### 9.17 Task 10, third part (2026-10-07): scenes play, the node graph loads, the train car is on screen

With `d1_trainstation_01 engine` under Cemu's interpreter the engine now runs
the intro for 420 s without a fault. The G-Man's scene plays to its third
line, the map's `.ain` is accepted, and the train car is drawn: models as
flat single-colour silhouettes, brush geometry black, detail sprites
textured. Nothing about the picture is fixed here; this section is the four
byte-order faults behind scenes and the node graph.

#### What was fixed

1. **No LZMA block was recognised.** `LZMA_ID` is the bytes `L`,`Z`,`M`,`A`
   compared as a native int, with the big-endian value under `_X360` only.
   - `CSceneFileCache` handed every compiled scene to the loader still
     compressed.
   - `lzmaDecoder.h` now takes the big-endian value on `__WIIU__` too. This
     also applies to the other callers of `CLZMA::IsCompressed` (model
     data, game lumps, pack-file preload, wave data).
2. **The compiled scene itself is little-endian.**
   - `CChoreoScene::RestoreFromBinaryBuffer` turns on the buffer's byte
     swapping on `__WIIU__`. Every read in it and in the event, actor,
     channel and curve restores goes through `CUtlBuffer`'s typed getters.
   - `IsBufferBinaryVCD` compares the tag through `LittleLong`. Without
     that the client gave each compiled scene to the text parser:
     `unexpected token bvcd`.
3. **The `.ain` was rejected and the graph rebuilt** (the 37 s stall of
   §9.16).
   - Valve's big-endian console read a separate `<map>.360.ain`; the
     loader never swaps. Unswapped, version 37 read as 0x25000000.
   - `CAI_NetworkManager::LoadNetworkGraph` turns on byte swapping for the
     buffer on `__WIIU__`, and reads `m_flVOffset` as `NUM_HULLS` typed
     floats instead of one raw block.
4. **Cemu crashed in `CIKContext::AddDependencies` when the G-Man's first
   gesture started** (`HG_headback`, 8.2 s into `gman_intro.vcd`).
   `ikrule.chain` was 0x4638.
   - `world::SwapAnimBlock` swaps the bone animation in an anim block and
     nothing else. Valve's `ByteswapANIFile` also swaps the IK rules an
     animdesc keeps there (`animblockikruleindex`) and their error keys.
   - `mdlcache.cpp` gains `HL2U_SwapAnimBlockIKRules`, called right after
     `SwapAnimBlock`. It follows Valve's `ByteswapIKRules` field for field
     and checks every offset against the block.
   - It belongs in `src/world/ani_swap.cpp` next to the rest of the block
     swap. It is in `mdlcache.cpp` because that file was not this task's to
     edit.
   - Local hierarchy data, which Valve's swapper handles in the same place,
     is not swapped. A model that has any is reported with a `Warning`;
     none appeared in this run.

#### What the run shows

One 420 s interpreter run at 43de7fd plus these fixes, temporary logging
since removed, 16 screenshots:

- `Unable to load binary scene`: 0 (3560 before). `unexpected token`: 0.
- Nine different scenes loaded. `scenes/npc/Gman/gman_intro.vcd`: 15550
  bytes, 39 events, one actor, 60.2 s.
- Its events start on time: `lookat !player` at 0.45 s, `speak
  Trainride.gman_riseshine` at 0.59 s, `firetrigger 1` at 4.7 s, `gesture
  HG_headback` at 8.2 s, `speak Trainride.gman_02` at 8.4 s, `speak
  Trainride.gman_03` at 35.3 s.
- `scenes/Breencast/welcome.vcd` loads later (65 events, 42 s).
- `.ain`: version 37, map version 5253 matching the map's, 152 nodes.
  `BuildNetworkGraph` is not called.
- No `dynamic ... buffer: page N of slice S allocated` line and no rejected
  lock: the world's draws fit the first page of each slice.
- On screen: the blurred intro composite with the chapter title
  (`#HL2_Chapter1_Title`, so the title string is not localised), then the
  train car from about 175 s to the end, with the credits over it. The view
  does not change in those 245 s.

#### What is wrong with the picture (not diagnosed)

- Studio models (seats, rails, racks) are one flat colour, no texture and
  no shading.
- Brush geometry is black.
- Detail sprites (grass) are textured and lit.
- The G-Man and the citizens are not visible in any screenshot.

#### Default path A/B (no `engine` word)

Base is 43de7fd; both images were built in the same scratch tree. The map
line is `d1_trainstation_01 freeze`.

- **Log:** 1302 `OSConsole` lines on each side. The differences are timing
  counters, pointer values and the image's name.
- **Screenshot:** 1486 pixels differ: 1086 in Cemu's title bar and FPS box,
  400 on the two animated citizens.
- 8b2073b (the `-fno-gcse -fno-cse-follow-jumps` build flags) landed after
  the tested images. This commit sits on it untested.

#### Not verified

- Either recompiler mode with these fixes.
- That any sound is heard for the `speak` events, or that the G-Man's face
  and gestures animate: he is not on screen.
- Whether the train moves and the level goes on after the intro.
- NPC navigation on the loaded graph.
- IK itself: the rules now read sane values; nothing checked a foot
  against the ground.

### 9.18 Task 10, fourth part (2026-10-07): leaf areas and flags, the mod's name, and a bitfield audit

Two fixes, one non-fault, an audit and a plan. Runs are on the default
multi-core recompiler now (8b2073b's build flags): the engine path reaches
the train car at 60 frames a second, 3 runs of 3 at c31e116 and after.

#### Leaf `area` and `flags` were read from the wrong bits (both paths)

`dleaf_t` and `dleaf_version_0_t` pack `short area:9; short flags:7`.

- In the file `area` is the low nine bits. The lump swap turns the word
  into a native short; Valve's big-endian target then reads it under
  `#pragma bitfield_order( lsb_to_msb )`.
- GCC has no such pragma and gives the first field the high bits. So
  `area` read the word's top nine bits and `flags` its low seven.
- `bspfile.h` declares the two fields in reverse on `__WIIU__`.

Measured offline on `d1_trainstation_01.bsp` (5353 version-0 leaves),
decoding the lump both ways:

| | correct | as read before |
|---|---:|---:|
| distinct areas | 11 (0 to 10) | 2 |
| leaves whose area was right | 5353 | 2070 |
| leaves with `LEAF_FLAGS_SKY` | 3145 | 660 |

- Both paths read these fields: the port's `bsp_load.cpp` and the engine's
  `Mod_LoadLeafs` and collision model.
- On the engine path the world outside the train's windows is drawn after
  the fix and was not before. One run each; nothing else changed between
  the two images except the mod name below.
- On the default path nothing measurable changed at the `freeze` camera:
  see the A/B. The model-sun rule reads `LEAF_FLAGS_SKY`, so model lighting
  can differ elsewhere in the map; the census at this camera did not.

#### The mod is `hl2`, not `hl2u`

The engine names things after the last directory of the game path, and the
card keeps the game's files in `wiiu/hl2u`.

- `EngineVGui` loads `resource/<mod>_<language>.txt`. With `hl2u` the file
  was not found (`CLocalizedStringTable::AddFile() failed to load file
  "resource/hl2u_english.txt"`) and the chapter title drew as
  `#HL2_Chapter1_Title`. The file is UTF-16LE and loads correctly once it
  is found; byte order was not the problem.
- The same string names `<mod>_config.cfg` and the save path id.
- `GetModDirFromPath` (`sys_dll2.cpp`) answers `hl2` for `hl2u` on
  `__WIIU__`. The title now reads POINT INSERTION.
- The default path is not affected: it adds `hl2_%language%.txt` itself
  (`gameui_host.cpp`).

#### "Can't use cheat cvar ... in multiplayer" is not a fault

- The game is single player: `maxplayers set to 1` is in the log.
- The refusals (22 in the last run) all come while the configs and the command line run,
  before the map starts. `Host_IsSinglePlayerGame` then has no server to
  ask and falls back to `cl.m_nMaxClients == 1`, which is 0 until the
  client connects. The PC does the same.
- So a cheat cvar on the command line needs to be set after the map has
  started, as on the PC.

#### Bitfield audit

Shapes looked for: layout pragmas kept for Valve's consoles, unions of a
word and bitfields, bitfields in file formats, and bitfields that are
hashed or used in arithmetic. Found by grep over `public`, `engine`,
`common`, `datacache` and the game's shared code.

| type | where | verdict |
|---|---|---|
| `Voxel_t` | `engine/spatialpartition.cpp` | reversed, §9.16 |
| `CPrecacheUserData` | `engine/precache.h` | padded, §9.15 |
| `dleaf_t`, `dleaf_version_0_t` | `public/bspfile.h` | reversed, this section |
| `Quaternion48/64`, `Vector48`, `Vector32`, `Normal32` | `public/mathlib/compressed_vector.h` | fine as loaded: `ani_swap.cpp` rewrites the two quaternion types by value into the native layout. The others are not converted and were not seen in use |
| `BGR565_t` | `public/bitmap/imageformat.h` | needs reversal, **not fixed**: red and blue swap in the software DXT decode and the 565 conversions (`bitmap/colorconversion.cpp`). GX2 takes DXT natively, so it is off the first level's path |
| `legacysurfaceheader_t` | `common/studiobyteswap.cpp` | old-format `.phy` only; `max_deviation:8 / byte_size:24` would need reversal. Not on the path, not fixed |
| `CDispCollTri::index_t` | `public/dispcoll_common.h` | fine: built in memory, never read from a file |
| `vcollide_t` | `public/vcollide.h` | fine: memory only |
| `CUtlHandle` serial bits | `public/tier1/utlhandletable.h` | fine: memory only |
| `PackedEntity` tick bits | `engine/packed_entity.h` | fine: memory only |
| `CAudioSourceCachedInfo` | `public/engine/audio/snd_audio_source.h` | fine for a cache this machine writes; a PC-built `sound.cache` would not read back |
| `CSteamID`, `CGameID` | `public/steam/steamclientpublic.h` | has its own `VALVE_BIG_ENDIAN` layout |
| `msurface2_t`, `cleaf_t` | `engine/gl_model_private.h`, `engine/cmodel_private.h` | fine: memory only, filled field by field |

Networked data goes through `bf_write`/`bf_read` bit by bit, not through
struct bitfields; `CPrecacheUserData` was the one struct sent whole.

#### The intro's cameras, checked against the map

From the map's entity lump:

- (-14576, -13880, -1212) is `point_viewcontrol` `viewcontrol_left_eye`,
  and (-14576, -14208, -1300) is the `info_player_start` in the intro's
  box, 66 units below the first view origin §9.16 logged.
- (-5519, -1857, 81), where the view sits afterwards, is not an
  `info_player_start`. It is where the train car is. Whether the train
  ever leaves is not known: the view is unchanged from about 105 s to the
  end of a 330 s run.

#### Controller input on the engine path: state and plan

State, from the code and the log (nothing was pressed):

- The port's `CInputSystemWiiU` is the engine group's
  `InputSystemVersion001`. It reads VPAD and KPAD, queues
  `IE_ButtonPressed/Released` with Xbox-style `KEY_XBUTTON_*` codes and
  reports the sticks as `JOYSTICK_AXIS( 0, ... )`.
- The client's `CInput` initialises its joystick code (`Advanced Joystick
  settings initialized`).
- `ConVarRef joy_xcontroller_found doesn't point to an existing ConVar`:
  Valve's input system defines that cvar and the port's does not. Without
  it `in_joystick.cpp` never executes `360controller.cfg`, so no button is
  bound to anything.
- Whether `joystick` is on was not checked.

Plan, in order:

1. Define `joy_xcontroller_found` (value 1) in `inputsystem_wiiu.cpp` and
   make sure `joystick` is 1.
2. Check `cfg/360controller.cfg` is on the card and is executed; log the
   bindings it makes.
3. Press a button and follow it: `PollInputState` event, the engine's
   `Key_Event`, the bound command, `CInput::CreateMove`.
4. Sticks: `CInput::JoyStickMove` reads `GetAnalogValue`; check axis map,
   range and dead zone against what the port reports.
5. Then walk: needs the intro to release the player first.

#### Default path A/B (no `engine` word)

Base is c31e116, a full clean build with 8b2073b's flags; the new image is
the same tree plus the two fixes. The map line is
`d1_trainstation_01 freeze`.

- **Log:** 1302 `OSConsole` lines on each side. The differences are timing
  counters, pointer values and the image's name. The port's log has no
  line that depends on a leaf's area or flags.
- **Screenshot:** 1246 pixels differ: 1083 in Cemu's title bar and FPS box,
  163 on the two animated citizens.

#### Not verified

- Area-portal visibility itself. The areas now read correctly; no door was
  opened or closed.
- Model lighting on the default path away from the `freeze` camera.
- Saves and `hl2_config.cfg` under the corrected mod name.
- Anything about input beyond what the log says at start-up.

### 9.19 Task 10, fifth part (2026-10-07): the intro hands over, the pad is bound, the player walks

On the engine path the level now runs through its intro and leaves the
player standing in the stopped train with control, and a stick pushed
forward walks him down the car. The pad input in these runs was synthetic
(a temporary script inside `PollInputState`, since removed); no real
controller was used.

#### What the intro does (entity I/O and player state, logged temporarily)

Game time in seconds, one recompiler run:

- 11 to about 65: the player is frozen (`FL_FROZEN`) and the view entity is
  one `point_viewcontrol` after another (`viewcontrol_left_eye`,
  `_left_cheek`, `_mouth`, `_final`).
- After that: not frozen, view entity is the player, `MOVETYPE_WALK`. He
  stands on the `func_tracktrain`, which carries him from x = -8041 at 71 s
  to x = -5653 at 96 s and stops.
- 109 to 144: the citizens leave. `lcs_MoveToLuggagedrop1/2` start their
  scripted sequences, the luggage props spawn, `actbusy_passengers` takes
  the two citizens over.
- From 139: `lcs_tv_breencast` starts and loops (160, 228, ...).

So nothing is stuck in the intro. In §9.18's runs the view did not change
after the train stopped because nothing moved the player.

#### Why he could not move: a lane of the SSE emulation is not a float

`CreateMove` produced `forwardmove 449` and the server received it, but the
player's origin did not change.

- On the server the player never had a ground entity, not even on the
  world at the first tick, so every move was an air move.
- A hull trace straight down ended at the right height but returned the
  plane (-1, 0, 0), type 0. `CategorizePosition` rejects a ground plane
  whose normal has z below 0.7.
- `IntersectRayWithBoxBrush` (cmodel.cpp) carries the six face ids 0 to 5
  as integers in a `fltx4`, selects one with `MaskedAssign` and
  `RotateLeft` and reads it with `SubInt`. It always read 0.
- `common/sse2c.h`, the port's C stand-in for the SSE intrinsics, moved
  every lane as a C `float`. A small integer's bit pattern is a denormal;
  through a floating-point register, with the FPSCR's non-IEEE bit set, the
  store writes zero.
- `__m128` is now a union of `float m[4]` and `uint32_t u[4]`. Loads,
  stores, shuffles, unpacks, the logic operations, the compare results and
  `movemask` work on `u[]`. Arithmetic and ordered compares still read
  `m[]`.

After the fix, same test: ground entity `worldspawn`, then
`func_tracktrain`; the down trace's plane is (0, 0, 1); `WalkMove` runs at
150 units a second.

This header is in every module, so it is not only collision: other consumers
exist and may have been silently wrong on both paths. Anything that
keeps integers or small values in a `fltx4` was affected on both paths; no
other consumer was looked for.

#### The pad is bound

- `inputsystem_wiiu.cpp` defines `joy_xcontroller_found` (1, hidden).
  Valve's input system owns that cvar and the port's replaces it; the
  client looks it up by name and executes `360controller.cfg` when it is 1
  and `joystick` is on.
- The launcher appends `+joystick 1`: the cvar defaults to 0.
- Seen in the log: the client queues `exec 360controller.cfg`; a left
  stick held forward gives `CreateMove` `buttons 0x8` (`IN_FORWARD`) and
  `forwardmove 449`; a right stick held to one side turns the yaw from
  0.4 to 168 degrees.
- With the collision fix the player walks from x = -5519 to x = -5050 in
  about two seconds and stops against something; after the turn he walks
  back to x = -5654.

Not tested: the A button (the script pressed it; the log line that would
show `IN_JUMP` was not captured), triggers, the d-pad, a real GamePad.

On e98ceb7 (lit, textured train car) the same test walks him from
x = -5519 to x = -5050 again; the screenshots show the car before and the
far end of it after.

#### Default path A/B (no `engine` word)

Base is e98ceb7; both images were built in the same scratch tree, the new
one with `sse2c.h`, the input cvar and `+joystick 1`. The map line is
`d1_trainstation_01 freeze`.

- **Log:** 1302 `OSConsole` lines on each side. The differences are timing
  counters, pointer values, the image's name and the animation clock.
- **Screenshot:** 17 pixels differ inside the game's picture, all on the
  two animated citizens. (Cemu's title bar differs across its whole width:
  the window was focused in one capture and not in the other.)

#### Not verified

- A real controller. Every input here was injected after `ReadGamePad`.
- Buttons other than the sticks' directions.
- Leaving the train: the player stops at x = -5050 against something, which
  may be the car's end wall or door. The door and the platform were not
  reached.
- What else in the engine was reading zero from an integer lane before the
  `sse2c.h` fix.
- Saves and `hl2_config.cfg` (§9.18), and the remaining memory numbers of
  §9.16.

### 9.20 Task 10, sixth part (2026-10-08): buttons reach the bindings; a scripted pad; onto the platform

On the engine path a scripted pad now walks the player out of the train
car and along the platform, and the pad's buttons do what
`360controller.cfg` binds them to. Still no real controller: everything
here was played from a `padscript` file.

#### `padscript`

A word in `hl2u_map.txt` for the engine path, `padscript <file>`. The file
is a list of timed pad states; `inputsystem_wiiu.cpp` substitutes the
current one for what VPAD and KPAD reported, before anything is derived
from it. Format and rules are in docs/TESTING.md section 4.1.

#### Why no button did anything

Sticks moved the player in section 9.19 and buttons did not. Two separate
holes, both on the way from the input system to the bindings:

1. **`CGame::DispatchAllStoredGameMessages` was empty.**
   - On the PC that function (sys_mainwind.cpp) hands every button event
     the input system queued to `Key_Event`, and everything else to vgui's
     surface. sys_mainwind.cpp is not built here; sys_stubwind.cpp stands
     in, and its version did nothing.
   - The client reads stick values by polling, which is why they worked.
   - sys_stubwind.cpp now has the PC's loop, without the VCR recording and
     the window-message handlers.
2. **The input system could not name a button.**
   - `bind "JOY1" "+jump"` asks `IInputSystem::StringToButtonCode`. The
     port's returned code 0 for every name, and `ButtonCodeToString`
     returned NULL. So no bind in any config bound anything.
   - Valve's tables are in `nilusr/inputsystem/key_translation.cpp`. That
     file is now compiled into `hl2u_platform` and the port's four name
     functions call it, with the "xcontroller" spellings enabled.

Seen with temporary logging in `Key_Event` and `CInput::CreateMove`:

| pad | code | binding | `CUserCmd::buttons` |
|---|---|---|---|
| A | `A_BUTTON` | `+jump` | 0x2 `IN_JUMP` |
| B | `B_BUTTON` | `toggle_duck` | (a toggle; not seen in the one sampled command) |
| X | `X_BUTTON` | `+use` | 0x20 `IN_USE` |
| ZR | `R_TRIGGER` | `+attack` | 0x1 `IN_ATTACK` |
| L | `L_SHOULDER` | `+jump` | 0x2 |
| right stick click | `STICK2` | `+duck` | 0x4 `IN_DUCK` |
| START | `START` | `pause` | taken by vgui: the game menu opens |
| Y | `Y_BUTTON` | `togglescores` | none |
| left stick click | `STICK1` | `voicemenu 0 0` | none |

The bindings are whatever the card's `360controller.cfg` and `config.cfg`
say; some of them (`togglescores`, `voicemenu`) are not Half-Life 2's and
were not looked into.

#### Off the train

`pad_train.txt`, times from the client entering the game:

- 102 s: forward 1.1 s, from x = -5519 to x = -5346, level with the car's
  side door.
- 103.5 s: right stick 0.6 for 2.8 s turns the view 90 degrees.
- 107 s: forward. He leaves the car through the door and stops at the
  platform's edge, y = -1969.
- 110.5 s: turn back left, then forward for 10 s: along the platform from
  x = -5345 to x = -3880 at 150 units a second, where he stops against a
  wall. The floor height changes from 16 to -31 on the way.

That is 1465 units of the level walked. Nothing past the first stretch of
platform was reached: the gate, the scanner and everything after need a
longer script or a controller.

#### A fault in the method: stale objects in the scratch tree

The scratch tree is refreshed with `git archive | tar -x`, which gives
every file the commit's time stamp. A file restored that way after a
temporary edit is older than the object built from the edit, so make keeps
the object.

- The "clean" image of section 9.19 (`new5`) still contained that
  section's temporary logging in the game DLLs; its engine-path log has
  301 such lines. The committed sources were right, and the default-path
  A/B does not run that code.
- From this section on, restored files are touched before the build, and
  the image is checked for the temporary strings (none in this one).

#### Default path A/B (no `engine` word)

Base is 1c668ae; both images were built in the same scratch tree. The map
line is `d1_trainstation_01 freeze`.

- **Log:** 1299 `OSConsole` lines on each side. The differences are timing
  counters, pointer values, the image's name and the animation clock.
- **Screenshot:** 262 pixels differ in the game's picture: the FPS digits
  and the two animated citizens.
- The default path's menu was not driven. Its button names now come from
  Valve's tables instead of being empty; nothing there was checked.

#### Not verified

- A real GamePad or Pro Controller.
- The d-pad, ZL, R, BACK.
- Whether jump, use, duck and attack do anything in the world. Only the
  command bits were read.
- The level past x = -3880.

### 9.21 Task 10, seventh part (2026-10-08): the walk through `d1_trainstation_01`, as far as the turnstile

A scripted pad (section 9.20) walks the player from the train, through the
turnstile at the end of the first hall and into the break room beyond.

**Correction (same day).** This section first reported the turnstile as a
blocker: "he enters it and it does not turn". That was wrong. It turns; the
script had walked him into the wrong part of it. See "The turnstile" below.
The scripted walk stops here by decision: the level is being played by
hand from now on.

#### The route, from the map's entity lump

The level was walked blind at first and the first three attempts went the
wrong way (see below). The route was then read from the BSP's entity lump:
trigger and door positions, with brush entities placed by their model's
bounds. In order:

| stage | where (x, y) | what is there |
|---|---|---|
| train door | (-5346, -1900) | `train_door_2`, opened by its own triggers |
| platform | y = -2010, x from -5345 to -4040 | the trigger for `train_platform_scanner` is at (-5312, -1952) |
| chain-link area | (-4028, -1535) | `trigger_lcs_chainlink_onlyones`; a metrocop, luggage carts |
| turnstile | (-4086, -1452) | `func_physbox` `turnstyle_1` on a `phys_hinge` |
| break room | (-3980, -1388) to (-4827, -1216) | lockers, soda machine, the clock |
| customs queue | y = -920, x from -4800 to -4368 | `actbusy_customs_queue` |
| gate and Barney's door | (-4245, -411), (-4076, -493) | `razor_train_gate_2`, `barney_door_1` |
| Barney's room | (-3760, -517) to (-3520, -512) | `barney_lead_trigger_1`, `trigger_barney_bang_door` |
| exit | (-3104, -152) | `trigger_changelevel` |

There is no can in this map; that scene is in `d1_trainstation_02`.

#### What the run shows, stage by stage

One recompiler run, 60 frames a second except while new models first
draw (32 at the metrocop). Positions from temporary once-a-second logging.

- **Train door and platform: pass.** The door opens; the player walks
  1300 units along the platform. Trains, benches, the clock, litter and a
  pigeon are drawn.
- **Chain-link area: pass.** The metrocop and the citizen he shoves are
  drawn and lit; the `ss_VortSweep` sequences fire (the vortigaunt
  sweeping).
  The luggage carts block the direct line north at y = -1751; the way
  round is 240 units west.
- **Turnstile: pass**, when entered on its left side.
- **Break room: reached.** West past the clock to x = -4823, then back
  east along y = -1150 to x = -4236. Nothing there was looked at.

#### The turnstile

`turnstyle_1` is a `func_physbox` on a `phys_hinge` at (-4086, -1452); the
player turns it by walking into it. It is the first vphysics object the
player's hull has had to move on this path.

Measured with temporary logging of the object every 3 s, three runs:

| run | player's x on entering | result |
|---|---:|---|
| 1 | -4095 | stays at y = -1481 for 20 s |
| 2 | -4104 | stays at y = -1468; the turnstile spins the whole time |
| 3 and 4 | -4111, -4114 | through in under 2 s |

- The object exists and is sane: mass 35.1, motion enabled, moveable, not
  static, collisions on. It sleeps until touched.
- The hinge exists: `IPhysicsConstraint` created, with a reference and an
  attached object.
- It turns under the player in every run, the jammed ones included: yaw
  goes from 0 through several full turns, angular velocity up to 128
  degrees a second.
- So the jam is where he stood, not the physics. With the hinge at
  x = -4086 the passable side starts about 22 units to its left.
- Whether a player on the PC also jams at x = -4104 is not known. If not,
  the remaining suspect is how the arms push the player's hull; nothing
  measured here points at it.

Also seen in the same logging:

- The physics environment steps at 15 ms, and is not mid-simulation when
  the game frame runs.
- The luggage the citizens drop (`luggage_phys`, `luggage_phys2`, mass 10)
  appears, comes to rest and sleeps.
- `IPhysicsObject::GetShadowController()` on the player's physics object
  returns null. He collides with and turns the turnstile regardless; what
  that null means was not followed up.

#### Three wrong turns, for whoever scripts this next

- South of the platform's end at x = -4040 is a fenced pen, 215 units
  wide, closed by a chain-link panel at y = -2622. The panel is static;
  `+use` does nothing to it. A metrocop and a citizen stand beyond it.
- The platform ends in a wall at x = -3880.
- The script is `pad_train.txt` on Cemu C's card; a copy is in the scratch
  run directory. It is not in the repository.

#### Not verified

- Everything past the break room.
- That the turnstile behaves as on the PC (see above).
- Saves: no save or config file has been written to the card on this
  path in any run. Not investigated.
- The memory numbers still owed from section 9.16.

### 9.22 Saves on the engine path (2026-10-08): `save` and `load` work; this map has no autosave

No autosave had appeared on the card in any engine-path run. That is the
map, not a fault: `d1_trainstation_01.bsp` contains no `logic_autosave` or
`trigger_autosave` (the string "autosave" does not occur in the file). None is
written at the start of a game begun with `map` either; the first one
would be at the level change, which has not been reached.

#### `save` then `load`, one run

Temporary code in the server issued `save hl2utest` at game time 104.5 s
and `load hl2utest` at 110 s; a pad script walked the player in between.

| | player origin |
|---|---|
| at the save | (-5340, -1863, 16) |
| 5 s later, having walked | (-5050, -1871, 16) |
| after the load | (-5340, -1863, 16), and it stays there |

- The load takes about 9 s. The world is drawn again afterwards, at 60
  frames a second; game time continues from the saved value.
- No restore error is in the log.
- One thing differs: the turnstile's physics object (section 9.21) was
  asleep at yaw 0 before the save and is awake at yaw 54.6 after the load.
  Nothing had touched it. Not followed up; it suggests a physics object's
  angles do not all come back as saved.

#### Where saves land

In the mod's `save` directory on the card, the same place as on the PC:

```
sd:/wiiu/hl2u/save/hl2utest.sav              857,556 bytes
sd:/wiiu/hl2u/save/hl2utest.tga               54,018    the thumbnail
sd:/wiiu/hl2u/save/d1_trainstation_01.HL1    788,453    left over from the save
sd:/wiiu/hl2u/save/d1_trainstation_01.HL2     63,204
sd:/wiiu/hl2u/save/d1_trainstation_01.HL3          4
```

The mod-name change of section 9.18 did not move them: the directory comes
from the search path, not from the mod's name. No `hl2_config.cfg` or
`config.cfg` has been written; the test runs are killed, not quit.

#### The format is this machine's byte order

The file starts `56 41 53 4A`, "VASJ": the tag `JSAV` written as a native
big-endian int. A PC save starts "JSAV". So:

- a save written here loads here;
- the PC saves already on the card (`autosave.sav` and others, from
  February) will not load, and a save made here will not load on a PC;
- nothing in the save code was changed or needs to be for the console to
  save and load its own games.

#### Not verified

- A save across a level change (the `.HL1/.HL2/.HL3` transition files), and
  autosave itself.
- Loading from the menu, and the saved-game list with its thumbnail.
- What state besides the player's origin survives: NPCs, scenes in
  progress, the scripted sequences. Only the origin was compared.
- Loading a save in a fresh process. The load here was in the process that
  saved.

### 9.23 The swap came before the copy: a black intro and a train ride without a world (2026-10-09)

Two faults from a play test of the engine path had one cause, in the backend's
`Present`.

#### What was on screen

- **The intro.** Black from the start of the map until the white flash
  before the G-Man appears in the train car, about 57 s of game time. The
  sound ran.
- **The train ride.** From the moment `script_intro` deactivates (68 s,
  x = -8320) until the train stops (93 s), the picture was the last frame of
  the intro with a few live things over it: window glass, decals, glow
  sprites, the HUD. With motion blur on, each frame's blur read that stale
  picture back and smeared it further, which is the "world unloading" the
  player saw. The view was correct again the moment the train stopped.

#### Cause

The engine's order within a frame is `BeginFrame`, the draws,
`SwapBuffers`, `EndFrame`: `Shader_SwapBuffers` runs before
`materials->EndFrame`. The backend mapped these as:

| call | WHBGfx | GX2 |
|---|---|---|
| `Present` | `WHBGfxFinishRender`, `WHBGfxBeginRender` | `GX2SwapScanBuffers` |
| `EndFrame` | `WHBGfxFinishRenderTV` | `GX2CopyColorBufferToScanBuffer` |

So the copy of the TV colour buffer into the scan buffer was issued after
the swap. WHBGfx's own order is the copy, then the swap.

Under Cemu, with the two reversed, what a frame drew before its first
render-target change or surface copy did not reach the picture.

- A frame with one view and no copy loses its sky, world and opaque pass.
  The translucent pass and the HUD arrive.
- A frame of the opening sequence draws two views. The first, the camera
  view that goes into full-frame texture 0, is lost; the second arrives.
  The intro was black until its blends started to show the second view;
  which blend modes those are was not worked out.
- A frame with a monitor view first (`_rt_Camera`) loses nothing in the main
  view. `relay_train_reached_station` turns the Breen-cast camera on, which
  is why the picture came back exactly when the train stopped, and would be why the
  platform and the station looked right in sections 9.19 to 9.21.

Why Cemu drops exactly those draws was not looked into. The fault is the
same under `--force-interpreter`.

#### Fix

`CWiiUShaderAPI::Present` closes the TV pass (`CGX2Framebuffer::EndFrame`)
before `WHBGfxFinishRender`. The `EndFrame` that follows finds the frame
already closed and does nothing.

#### How it was found

What it was not, each from a run with the engine's own cvars set from a
timed command file (a temporary hook, not committed):

- visibility: `r_novis`, `r_portalsopenall`; the whole ride is in one area
  and its leaves carry the sky flag (host-side parse);
- occlusion: `r_occlusion 0`, and `r_occlusionspew` reports 2 to 30 of about
  100 tests occluded;
- shadows, post-processing, fog, the depth clear, the depth-stencil laid
  over the TV depth buffer's memory, Cemu's asynchronous shader compile.

What it was:

- The client collates about 100 opaque renderables a frame during the ride
  and the backend receives about 330 draws with correct matrices, buffers
  and state.
- Cutting a frame's draw list short showed that nothing before the
  translucent pass landed, whatever the raster state was forced to.
- The backend's log of one frame put `Present` before `EndFrame`.

#### Runs

Same scratch tree, 4b9510a with and without the change, default recompiler:

- before: intro black to 57 s; ride stale from 68 s to 93 s;
- after: the G-Man's face from the first frame of the map, the intro's
  scenes and blends, and the car and the yard through the whole ride.

#### Default path A/B (no `engine` word)

The default path never calls `Present`. Base is 4b9510a; the map line is
`d1_trainstation_01 freeze`.

- **Log:** 1299 `OSConsole` lines on each side; the only difference after
  normalising numbers is the image's name.
- **Screenshot:** 322 pixels differ in the game's picture, on the two
  animated citizens.

#### Not verified

- Real hardware. The order is now the documented one, so it should be
  right there too; nothing was run.
- The intro against a PC reference. Several stretches of two to six seconds
  are plain white, and blend mode 5 still lacks its HSV step (RENDERER.md
  section 5.8).
- The seats' colour differs from run to run (pink, orange, purple, red).
  Not looked into.

### 9.24 Inline animations: Quaternion48 and Quaternion64 by value in the `.mdl` swap (2026-10-12)

`StudioByteSwap`'s `ByteswapAnimData` (common/studiobyteswap.cpp) swapped the
two compressed quaternion types byte by byte: three shorts for
`Quaternion48`, one 64-bit word for `Quaternion64`. Both are bitfields, and
GCC for PowerPC allocates bitfields from the high bit (section 9.18). After
the plain swap `Quaternion48`'s `z` was read from the top fifteen bits of its
word - half its value - with `wneg` from `z`'s low bit, and every field of
`Quaternion64` was wrong.

- The `.ani` blocks have been repacked by value since `src/world/ani_swap.cpp`
  (WORLD.md section 9.10). That code only runs for blocks above 0.
- The animations a `.mdl` carries inline (block 0) and the zero-frame data
  went through Valve's swap. They now go through two field-wise writers in
  the same file, used when the source is being swapped.
- Nothing is converted twice: `mdlcache` hands blocks above 0 to
  `world::SwapAnimBlock` and never to `ByteswapANI`.

Counted on the host over the 2,201 stock models: 3,100 inline animations,
with 1,336 `Quaternion48` rotations in 243 models and 2,100 `Quaternion64`
rotations in 21 models. `Quaternion32`, `Vector32` and `Normal32` are not
animation formats and are not in these files.

What it looked like: a prop with a single-frame inline sequence stood
rotated. The host-side decode of `@idle` in `suitcase_passenger_physics`,
`pushbroom` and `blastwindow` puts the root 90.0 degrees from its bone-table
rotation; read the old way it comes out at 69.6. The same family is named
in the user's report (suitcases, `door01_left`, the helmets); those were
checked on the console by another task, not here.

#### Zero frames

The block after it, `/** ZERO FRAMES **/`, read `zeroframeindex`,
`zeroframecount` and the bone flags raw from the source file, so
byte-reversed. For the animation-only models that have zero frames (68
models, 7,199 animations, bone flags `0x00600300`) no reversed flag matched
and the block did nothing: the data stayed little-endian. The three fields
are read with `SrcNative` now, and the rotations written by value. The host
parse finds no zero-frame run that leaves its file.

Zero frames are what `CalcZeroframeData` shows while an animation block is
not loaded yet. Whether that happens on this port was not checked, and no
picture of it was taken.

#### Default path A/B (no `engine` word)

Base is 33002dc; the map line is `d1_trainstation_01 freeze`.

- **Log:** 1299 `OSConsole` lines on each side. Besides the image's name,
  three lines of the animation census differ: the model reported furthest
  from its bind pose was `blastwindow` at 53% with the root turned 68
  degrees, and is `pushbroom` at 54% with the root turned 90. 90 is what the
  host decode gives for both. (The census calls a root turned from its
  bone-table rotation "displaced"; it is how these props are authored.)
- **Screenshot:** 755 pixels differ in the game's picture, in the box that
  holds the two animated citizens.

#### Not verified

- The vortigaunt's sweep against a PC reference. Its animations are in
  `.ani` blocks, which this does not change; `vortigaunt_slave.mdl` has one
  inline animation with 8 `Quaternion48` rotations. Through the fence it
  walks and carries its broom before and after.
- Any model with inline `Quaternion64` data on screen (pigeon, seagull,
  headcrab, scanner props).
- Animations that are both inline and sectioned: one in the stock set.

### 9.25 The Breen-cast screens: a material's translucency comes from its snapshot (2026-10-13)

The jumbotron over the platform showed nothing: the housing was there and
the screens were not.

#### What was and was not happening

- The camera view was rendered. Each frame the backend got 12 to 14 draws on
  the 256x256 `_rt_Camera` target: Breen's face, eyes, clothes, the wall
  behind him. (Before section 9.23 that view was the frame's first and was
  lost; the screens were missing for a second reason as well.)
- The `func_monitor` brush (model `*34`, 26 faces, materials
  `dev/dev_combinemonitor_3` and `_b`) reached `C_BaseEntity::DrawBrushModel`
  and `R_DrawBrushModel`. The backend got no draw for it.

#### Cause

- `IShaderAPI::IsTranslucent( snapshot )` and `IsAlphaTested( snapshot )`
  were stubs that answered false. On DX9 they return the snapshot's
  alpha-blend and alpha-test enables, and `CMaterial::IsTranslucent` is
  mostly that answer. So the only translucent materials were those with the
  `$translucent` flag.
- The monitor materials are `UnlitTwoTexture` with `$additive`, and the port
  mapped `UnlitTwoTexture` onto its `UnlitGeneric` stand-in, which did not
  read `$additive` at all.
- vbsp marks an additive face `SURF_TRANS`, so the faces carry
  `SURFDRAW_TRANS`. `Mod_RecomputeTranslucency` clears the model's
  `MODELFLAG_TRANSLUCENT` every frame and sets it again from the materials.
  With no material translucent the model took `R_DrawBrushModel`'s opaque
  path, and that path skips `SURFDRAW_TRANS` faces. Nothing was drawn.

#### Fix

- The backend answers `IsTranslucent` and `IsAlphaTested` from the snapshot
  (two fields added to `ShadowState_t`).
- `UnlitTwoTexture` is a shader of its own (`wiiu_modulate.cpp`), with
  Valve's blend rules and modulation colour. It draws with the sprite
  program, texel times vertex colour times a constant, so a screen has its
  picture, its `$color` tint and its additive blend.

Seen after it: Breen's face on the jumbotron from the platform, 900 units
away, with a scripted pad looking up at it.

#### What is still missing

- `$texture2`, the scan lines. Sampling a second texture needs a Latte
  shader of its own and a registry row.
- Both texture transforms, fog, sRGB and the cloak pass of
  `UnlitTwoTexture`.
- `MonitorScreen` (`dev/dev_tvmonitor2a`) has no shader here and still falls
  to the wireframe. No monitor in this map uses it.
- `UnlitGeneric` with `$additive` is still opaque: the stand-in was left
  alone because it is being changed elsewhere.
- Breen's eyes are plain white on the screen, as every character's are.

#### Default path A/B (no `engine` word)

Base is 9bb07e8; the map line is `d1_trainstation_01 freeze`.

- **Log:** 1299 lines against 1301. The shader census names
  `UnlitTwoTextureWiiU` for `overlays/shorewave*`, which was counted under
  `TexturedWiiU`.
- **Screenshot:** 1562 pixels differ in the game's picture, all inside the
  box that holds the two animated citizens.

#### Not verified

- Every other material whose shader enables blending without the
  `$translucent` flag now sorts as translucent on the engine path, as on a
  PC. Nothing wrong was seen between the train and the fence by the
  vortigaunt; the rest of the level was not walked.
- The small monitors (`dev_tvmonitor1a`, the security camera) and the screen
  seen from close by.

### 9.26 The level change, console commands, the menu's double step (2026-10-13)

From the first full play-through of `d1_trainstation_01`. Four faults, one
of them fixed by section 9.24's change before it was traced here.

#### The level change killed the emulator: a zero-frame offset read byte-reversed

Reported as "Cemu hangs at the level change; Task Manager cannot close it".
The log of that run ends inside the load of `d1_trainstation_02`:

```
Loading game from //MOD/save/d1_trainstation_01.HL1...
```

That line is the last one Cemu had flushed, not the place. With
`developer 2` the same run gets through `CSaveRestore::LoadAdjacentEnts`
(55 entities transferred, the player last) and stops two lines later:

```
Transferring player (1)
Loading: models/crow.mdl
```

On the test instance the emulator process then disappears; Windows logs
Event 1000, exception `0xc0000005` in a module with no name (the
recompiler's code). Same guest fault as the user's hang, a different way of
dying.

- **Cause.** `ByteswapMDLFile`'s zero-frame block read
  `mstudioanimdesc_t::zeroframeindex` from the source file without swapping
  it, then wrote the swapped frames at `animdesc + that offset`. For
  `crow.mdl`'s first sequence the offset 1684 read as -1811546112. Whether a
  bone's frames were written at all depended on its flags, also read
  reversed: `BONE_HAS_SAVEFRAME_POS/ROT` (0x200000, 0x400000) land on
  `BONE_USED_BY_VERTEX_LOD3/LOD4` (0x2000, 0x4000). The animation-only
  models of section 9.24 have neither bit and nothing happened; `crow.mdl`
  is a complete model with inline zero frames - 14 of 15 sequences, and all
  22 bones carry both bits - so every one of its bones wrote several words
  some 2 GiB away from the buffer.
- **Why at the level change.** `d1_trainstation_01` has no birds.
  `crow.mdl` is first loaded by `d1_trainstation_02`, late-precached just
  after the transition. It was not a fault of the transition.
- **Fix.** Commit 9bb07e8 (section 9.24) reads the offset, the count and the
  bone flags with `SrcNative`. Nothing further was changed for this.
- **Evidence.** Same script, four runs (`cmdscript`: teleport into the
  `trigger_changelevel` on foot):

  | build | result |
  |---|---|
  | HEAD | `d1_trainstation_02` runs, 60 frames a second |
  | HEAD without the `studiobyteswap.cpp` change of 9bb07e8 | emulator dies at `Loading models/crow.mdl` |
  | 33002dc + the script hook | emulator dies at the same line |
  | HEAD, second run | as the first |

At HEAD, in one process: the map's own `trigger_changelevel`, then `save`,
then `map d1_trainstation_02` from the running map; and in a fresh process
`load` of that save. All four complete.

- The player crosses at (-3104, -150) in the old map and stands at
  (-4256, -150) in the new one: the two `info_landmark`s are at x = -3104
  and x = -4256, so the landmark arithmetic is right.
- `changelevel d1_trainstation_02` (no landmark, no transition save) and
  `changelevel2 d1_trainstation_02 trainstation_01_to_02` also complete.

Memory, from `hl2u_mem` (largest free block / total free, MiB):

| | largest | total |
|---|---|---|
| after `Host_Init` | 709 | 704 |
| `d1_trainstation_01`, 70 s in | 435 | 432 |
| after the level change | 363 | 368 |
| after `map d1_trainstation_02` on top of that | 363 | 368 |
| fresh process, `load` of the save made in `d1_trainstation_02` | 368 | 368 |

The second map costs about 70 MiB more than the first. Loading it again
costs nothing, and a fresh process that loads straight into it ends at the
same figure, so that is the map's size and not a leak across the change.

Not verified: the change after a real play-through (every run here
teleported to the trigger within two minutes), `d1_trainstation_02` beyond
its first room, and the user's own emulator instance.

#### Server commands from the console did nothing

`noclip`, `god`, `setpos`, `give` - no effect and no message, from the
console and from a script.

- **Cause.** `Cmd_ExecuteCommand` names the listen server's player as the
  command client only for a command flagged `FCVAR_GAMEDLL`. On a PC each
  DLL has its own tier1 and registers its commands with its own flag. Here
  the engine, the client and the server are one image with one tier1 and
  one `ConVar_Register` (the image has a single
  `ConCommandBase::s_pConCommandBases` and a single `s_nCVarFlag`), run
  once by whoever is first, so no command carries the flag. The command
  client stayed -1, `UTIL_GetCommandClient()` returned NULL and each
  command returned at its first line.
- **Fix.** `nilusr/engine/cmd.cpp`, under `__WIIU__`: any command from the
  console (`src_command`, not a dedicated server) sets the listen server's
  player as the command client.
- **Evidence.** `setpos` then `getpos`: before, the view stayed in the
  train car; after, `getpos` reports the scripted position and the screen
  shows it.
- **Not looked at.** The other uses of `FCVAR_GAMEDLL` / `FCVAR_CLIENTDLL`.

#### One press moved the menu two items

- **Cause.** Every button event reached vgui twice.
  `sys_mainwind.cpp`'s `CGame` attaches vgui's surface to its window with
  `bLetAppDriveInput = true`; the stub `CGame` this console builds
  (`sys_stubwind.cpp`) never did. So `CMatSystemSurface::RunFrame` handed
  each poll's events to vgui itself, and `DispatchAllStoredGameMessages` ->
  `Key_Event` (section 9.20) handed vgui the same events again.
- **Fix.** The stub's `CreateGameWindow` calls
  `g_pMatSystemSurface->AttachToWindow( NULL, true )`: the surface's own
  spelling of "the application drives input".
- **A second copy, in gameui.** `CGameMenu::OnKeyCodePressed` has the PC's
  Steam Controller navigation, which moves the selection on the Pressed.
  `vguimatsurface/Input.cpp` also turns every press into a Typed on this
  console, and `Menu::OnKeyCodeTyped` moves the selection on that. The
  Pressed block is skipped under `__WIIU__`; the Typed path is the one the
  menu's key repeat uses.
- **Evidence.** Pause menu, d-pad down three times and up once. Before:
  Resume Game, Load Game, Options, Load Game. After: Console, Resume Game,
  New Game, Resume Game. Six downs and A open Options, once.
- Key bindings were not doubled: `Key_Event` ran once per event, only vgui
  received the second copy. Not re-measured in the game.

#### No Achievements entry

`CBasePanel::RecursiveLoadGameMenu` skips the item whose command is
`OpenAchievementsDialog` under `__WIIU__`. The dialog is built on Steam's
stats interface, there is no Steam here, and opening it crashed. The crash
itself was not traced. `GameMenu.res` comes out of the VPKs, which now win
over loose files, so the entry is dropped in code. Checked on the pause
menu; the menu at start-up was not looked at.

#### The Options dialog, as far as a scripted pad reaches

Tabs present: Difficulty, Keyboard, Mouse, Audio, Video. With the tab strip
focused, d-pad left and right change tab and B closes. All five open and
draw; no crash, and the game runs on after the dialog closes.

- The Video tab's "HUD Aspect Ratio" box is empty.
- The Keyboard tab lists PC keys beside the pad's buttons.
- The Mouse tab was left in: it also holds "Enable the gamepad" and the
  stick sensitivity and invert settings.
- **Not tested:** anything inside a tab - changing a value, OK and Apply,
  "Advanced...", "Adjust brightness levels...", "Edit key", the drop-down
  lists.

#### The rotated props, checked on screen

Section 9.24's fix, looked at in the level: the suitcase a citizen holds in
the train car hangs from his hand by its handle; the suitcases stacked on
the luggage cart lie flat; the double door in the station corridor is
closed and flush; Barney's helmet (spawned with
`ent_fire gordon_cop_template ForceSpawn`) sits on his head, from the front
and from behind. Not seen: the luggage the citizens drop on the platform, a
door while it swings, and the faceplate in Barney's hand during his scene.
There are no pictures of these from before the fix.

#### Tools added

- `cmdscript <file>` in `hl2u_map.txt`: timed console commands
  (docs/TESTING.md section 4.1).
- `hl2u_mem [label]`: the `HL2U: mem [...]` line on demand.

### 9.27 Options: the pad could switch tabs and nothing else (2026-10-14)

"I can go to different menus in Options but I cannot select anything in them."

- **Cause.** The PC options dialog is a mouse-and-keyboard page: Tab walks the
  controls (only those the .res gives a `tabPosition`), the arrows change a
  slider or combo. None of that is reachable from the pad's codes. The d-pad
  events bubble up from the focused control to `PropertySheet::OnKeyCodePressed`
  (`Panel::OnKeyCodePressed` hands on what no nav key claimed), and the sheet
  turned every Left/Right into "next tab" wherever the focus was, while
  Up/Down went nowhere. Sliders have no tab position at all, so even Tab
  could not have reached them.
- **Fix** (`vgui2/vgui_controls/PropertySheet.cpp`, `__WIIU__` block):
  with the focus inside the active page, Up/Down move to the nearest control
  above/below on screen (buttons, check boxes, combos, sliders, lists), Left/Right
  go to the control as the arrow keys it already understands (a combo steps its
  item), A already activates a Button. The shoulders switch tabs from anywhere and
  land on the page's first control, X is Apply, Start is OK (the dialog's own
  buttons are outside the page), B already cancelled. A list takes the pad with
  a row selected. `OptionsSubKeyboard.cpp`: the typed half of A starts the
  binding capture, as Enter does.
- **Evidence** (padscript, screenshots): Audio - Game volume slider moved by
  Left/Right and Apply enabled; Sound quality High -> Medium -> Low -> Medium;
  Video - the combos take focus; Keyboard - a binding row selected with Down,
  A opens the capture box, Y binds `Y_BUTTON`, the nested Advanced dialog's
  check boxes toggle with A; X greyed Apply; B closes.
- **Not fixed.** Video's "HUD Aspect Ratio" combo is empty because the .res
  declares it and no code in `OptionsSubVideo.cpp` ever fills it (a control
  with no owner). Resolution and Aspect Ratio each list one usable entry here.
  Not tried: Difficulty radio buttons, Mouse page (same code path as Audio),
  OK/Start after a changed value, the Gamma dialog.

### 9.28 The font: DejaVu at 80% of the intended size (2026-10-14)

"The font has been bothering me this whole time. Nothing is aligned properly."

- **What the engine uses.** Valve's Linux font path (`linuxfont.cpp`): every
  scheme font (Tahoma, Verdana, Trebuchet, ...) resolves to
  `platform/resource/linux_fonts/dejavusans.ttf` (bold/oblique variants,
  Liberation Mono for Courier New), FreeType from the portlibs. That is
  Valve's own Linux behaviour, not a lookup failure; DejaVu is a Verdana-class
  face, so widths are close to what the layouts expect.
- **Cause.** `CreateFromMemory` grows the em until `ascent + descent` equals
  the requested height, taking the descent from the face's *bounding box*.
  DejaVu's bbox reaches -948/2048 em (stacked diacritics); its real descender is
  -0.24 em. Logged per font (`FT_Set_Pixel_Sizes` result against the request):
  requested 18 -> 12 px em, 13 -> 9, 27 -> 19, 48 -> 34, i.e. an em 20-30%
  below what a Windows font of that cell height has. Text was small against
  every widget (labels short of their boxes, descriptions fitting on one line
  where PC wraps them) and, at 8-9 px, hinted advances rounded to whole pixels
  (`e` 6, `t` 4, `r` 4, `n` 6 px) gave visibly uneven gaps ("CON SOLE").
  Glyph bitmaps, bearings (`bitmap_left` equals the ABC `a` everywhere logged),
  row pitch and the space glyph's empty bitmap were all correct.
- **Fix.** `__WIIU__`: use `size->metrics.descender`. The em for a requested 18
  px cell is now about 14 px; rounding error per glyph shrinks accordingly.
- **Evidence.** Before/after of the Options dialog and main menu: the menu
  entries sit on one baseline and left edge, the Difficulty descriptions wrap
  to two lines as on a PC, tab labels fill their tabs.
- **Not done.** Advances are still integers (hinting on, positions whole
  pixels, as on Windows); sub-pixel layout would touch every text path in
  `MatSystemSurface.cpp`. The HalfLife2 icon font and the logo are unaffected.
