# Bringing up the real engine: the measured distance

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

---

## 3. Duplicate definitions

1801 distinct symbols are defined more than once on the probe's link line.
Where each duplicate comes from:

| first defined in | duplicated by | count |
|---|---|---:|
| `nilusr_game_client` | `nilusr_game_server` | 1789 |
| `nilusr_engine_bootstrap` | `nilusr_vgui2` | 34 |
| `nilusr_engine` | `nilusr_game_client` | 26 |
| `nilusr_game_client` | `nilusr_ivp` | 25 |
| `nilusr_engine` | `nilusr_game_server` | 16 |
| `nilusr_engine_bootstrap` | `nilusr_game_client` | 12 |
| `nilusr_engine` | `nilusr_soundsystem` | 12 |
| `nilusr_game_client` | `nilusr_gameui` | 8 |
| `nilusr_engine_bootstrap` | `nilusr_game_server` | 7 |
| `nilusr_game_client` | `nilusr_vgui2` | 7 |
| `nilusr_engine` | `nilusr_datacache` | 5 |
| `nilusr_game_client` | `nilusr_materialsystem` | 4 |
| (12 more pairs) | | 17 |

### 3.1 client vs server — 91% of the total, and not a bug

1789 of the 1964 reports are `game/shared` compiled twice: once with
`GAME_DLL`, once with `CLIENT_DLL`. Upstream those land in two separate `.so`
files with separate symbol tables, and never meet. Here they do.

Most of it is genuinely two different classes (`CBaseEntity` vs
`C_BaseEntity`), which the `#if`-heavy shared headers rename apart — those do
*not* collide. What does collide is everything the shared code defines the
same way in both builds: `sv_alternateticks`, `physcollision`, `developer`,
`sv_cheats`, `movevars_shared`'s globals, `saverestore.cpp` (137 symbols),
`bone_setup.cpp` (130), `gamemovement.cpp` (85), `util_shared.cpp` (65).

This is the structural fact the one-image model has to answer, and it is the
same fact `HL2U_WHOLE_ARCHIVE_LIBS` and the `_reg`-string audit already
answer for interfaces, one level up. There is no way around it that does not
involve either (a) accepting a listen-server-only build where one of the two
shared compilations is authoritative, or (b) per-object symbol renaming. (a) is
almost certainly right for a console port of a single-player game.

### 3.2 engine vs game DLLs — 61 symbols, all ConVars and globals

`sv_cheats` (`engine/sv_main.cpp` vs `game/shared/viewdebug.cpp` and
`game/server/client.cpp`), `developer` (`engine/host.cpp` vs
`game/shared/util_shared.cpp`), `mat_wireframe`, `mat_hdr_level`,
`r_decals`, `physcollision`, `modelinfo`, `modelrender`, `skill`,
`closecaption`, `g_pSourceVR`. Upstream each DLL declared its own copy of a
ConVar it shared by *name* through the cvar system. In one image, the
`InterfaceReg`/`ConVar_Register` duplicate-name path that the README already
documents for `mat_fullbright` fires for all of them — and the linker catches
the storage collision first.

### 3.3 The port's world module vs the real engine — 23 symbols

These do not appear in the probe's output, because the probe does not link
`hl2u`'s objects. They were found by intersecting the strong definitions in
`hl2u.dir/*.o` against the new archives:

| symbol(s) | port | vendored engine |
|---|---|---|
| `host_state`, `CCommonHostState::SetWorldModel` | `src/world/bsp_load.cpp` | `engine/host.cpp` (in `nilusr_engine_bootstrap` today) |
| `materialSortInfoArray` | `src/world/bsp_load.cpp` | `engine/matsys_interface.cpp` |
| `g_CurrentViewOrigin/Forward/Right/Up` | `src/world/sky_draw.cpp` | `engine/gl_draw.cpp` |
| `mat_loadtextures` | `src/world/sky_draw.cpp` | `engine/modelloader.cpp` |
| `dheader_t`/`lump_t` byteswap datamaps (6 symbols) | `src/world/bsp_swap.cpp` | `engine/modelloader.cpp` |
| `studiohdr_t::GetVirtualModel/FindModel/GetAnimBlock/GetAutoplayList`, `virtualgroup_t::GetStudioHdr` | `src/world/studio_glue.cpp` | `engine/ModelInfo.cpp`, `game/{client,server}/studio_shared.cpp`, **and** `datacache/mdlcache.cpp` |
| `vgui_nav_lock`, `vgui_nav_lock_default_button` | `src/engine/engine_vgui.cpp` | `engine/vgui_basepanel.cpp` |

The last row but one is the interesting one. `engine_port/CMakeLists.txt`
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

## 5. Recommended order of attack

Each step is chosen so that it can be finished and verified on its own, and so
that a later step's failure cannot be blamed on an earlier one. Numbers are the
symbols each step removes from the 436.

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
