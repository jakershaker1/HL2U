# Testing HL2U

How to build the port, run it, verify what currently works, and triage a crash
when it does not.

**Two paths share one image.** The *engine path* (the word `engine` in
`hl2u_map.txt`) runs Valve's real engine and is what the project is aimed at:
see [4.0 Running the engine path](#40-running-the-engine-path) and
[4.3 Cemu instances](#43-cemu-instances-for-parallel-testing). The *default
path* (no `engine` word) is the port's own renderer; section 5 below was written
for its earliest bring-up screen and is labelled as such.

If you are chasing a crash, jump to [Triaging a crash](#6-triaging-a-crash);
that workflow resolved every failure during bring-up.

---

## 1. Prerequisites

| Need | Why | Install |
|---|---|---|
| devkitPro + devkitPPC + wut | cross-compiler and Wii U libs | [devkitPro installer](https://devkitpro.org/wiki/Getting_Started) |
| `ppc-freetype` | vgui font rasterisation | `pacman -S ppc-freetype` |
| MSYS2 `gcc` | only for the host shader tool | `pacman -S --needed gcc` |
| Cemu **or** a Wii U with Aroma | somewhere to run it | see step 4 |

Run everything below from the **devkitPro MSYS2 shell**. CMake path translation
and `make` are only correct there; `tools/build_wiiu.ps1` exists to shell into
it from PowerShell.

---

## 2. Build

```sh
cd /c/Users/jscha/Documents/HL2U
cmake -S . -B build -G "Unix Makefiles" \
      -DCMAKE_TOOLCHAIN_FILE=tools/wiiu_toolchain.cmake \
      -DCMAKE_BUILD_TYPE=Release
cmake --build build -j8
```

Or just `./tools/build_wiiu.sh`.

**Expected:** no errors and the two final lines below. The "21 targets,
~1-2 min on 8 cores" this section used to give was measured before the real
engine was linked in (ENGINE_BRINGUP §9.13); no doc records a from-scratch time
since, and a changed compiler flag needs a full rebuild (docs/BUILD.md).

```
[100%] Built target hl2u
[100%] Built target hl2u_wuhb
```

Artifacts in `build/engine_port/`:

| File | Size | Use |
|---|---|---|
| `hl2u.rpx` | 21.1 MB (build listed 2026-10-13) | Cemu, or `sd:/wiiu/apps/hl2u/` |
| `hl2u.wuhb` | 21.1 MB (same) | Aroma / Wii U Menu bundle |
| `hl2u.elf` | 651 MB (same; with debug info) | symbols for debugging; not deployed |

### Build-level checks worth running

```sh
# Every interface version string must be registered exactly once. Two
# registrations of the same string means the winner depends on static
# initialiser order.
powerpc-eabi-nm -C build/engine_port/hl2u.elf | grep '_reg$' | sort

# Should be empty apart from weak symbols.
powerpc-eabi-nm -C -u build/engine_port/hl2u.elf
```

**36 registrations** was the count when this was written (before the engine
was linked; not re-counted since), and each version *string* must
appear exactly once. `python tools/interface_audit.py build/engine_port/hl2u.elf`
(section 9) is the check that matters; ENGINE_BRINGUP §9.13 and §9.8 record it
passing (170/170 and 172/172 at the points named there). Two registrations of one string means the winner depends
on static-initialiser order — that is a real bug, not a style issue.

(It was 26 until the port started supplying the engine interfaces gameui is
written against — see WORLD.md §8.7.1.)

Spot-checks worth knowing:

- `__g_CreateCCvarICvar_reg` missing → `nilusr_vstdlib` fell out of the
  whole-archive list, `g_pCVar` stays NULL, and the material system null-derefs
  during startup.
- `__g_CreateCShaderShadowWiiUIShaderShadow_reg` missing → `IMaterialSystem::Init`
  hard-fails; it requires `IShaderShadow` to resolve.
- `__g_CreateCInputSystemWiiUIInputSystem_reg` missing → vgui crashes every
  frame in `CMatSystemSurface::RunFrame`.
- `__g_CreateCGameUIIGameUI_reg` missing → `nilusr_gameui` fell out of the
  whole-archive list, so its static initialiser never ran; `StartGameUI` then
  finds nothing and the port boots to a bare world with no menu.

---

## 3. Prepare the SD card / Cemu mlc

`main.cpp` mounts the SD card and mounts its game dir at `wiiu/hl2u`, then
does a read/write round trip to prove the filesystem works. Create:

```
sd:/wiiu/hl2u/            <- must exist and be writable
sd:/wiiu/apps/hl2u/hl2u.rpx   (only for the .rpx deployment route)
```

With HL2 content on the card the directory also needs the port's
`gameinfo.txt` (`assets/gameinfo/gameinfo.txt`; README, "Assets are expected at
..."). `PreInit` builds every search path from it, so a card without one stops
at the filesystem group with "gameinfo.txt is missing". The port writes
`hl2u_fs_probe.txt` into the directory and reads it back.

> The text above is the minimum for the bring-up screens of section 5. For
> anything real, the card needs the full stock PC `hl2/` content plus
> `platform/` (README, "Assets are expected at ...") and the port's
> `gameinfo.txt`.

---

## 4. Run it

### 4.0 Running the engine path

1. Card contents as in section 3 and the README: stock PC `hl2/` content,
   `platform/` copied to `sd:/wiiu/hl2u/platform/`, and
   `assets/gameinfo/gameinfo.txt` as `sd:/wiiu/hl2u/gameinfo.txt`.
2. `sd:/wiiu/hl2u/hl2u_map.txt` holds one line, e.g.
   `d1_trainstation_01 engine` (section 4.1 for the words, and for which of
   them the engine path reads).
3. Run `hl2u.rpx` under Cemu (Option A below). Timing in the recorded runs:
   about 50 s to the first map frame under the interpreter (CPU-mode table
   below).
4. Read the log: the engine path prints `HL2U: engine: ...` lines from
   `src/engine/engine_launcher.cpp` (app system group, `SetStartupInfo`,
   `+map`, ConVar count, `engine group Run() -> N`), then the engine's own
   console output (routed to the log), then `HL2U: mem [...]` heap lines.
   `host_initialized == true` and the map load are in ENGINE_BRINGUP §9.14 and
   §9.15.

### Option A — Cemu

1. **Enable OSReport logging.** *Debug → Logging → OSReport*. Without it the
   log contains none of the port's own output and you are debugging blind —
   this cost several rounds during bring-up. Verify with:

   ```
   %APPDATA%\Cemu\settings.xml   ->   <logflag>  must not be 0
   ```

2. *File → Load* → `build/engine_port/hl2u.rpx`.

3. The log is written to **`%APPDATA%\Cemu\log.txt`** and survives crashes —
   Cemu appends a full crash report (host stack, PPC registers, PPC stack
   dump, thread list) to the same file.

> **Cemu truncates `log.txt` on every launch.** After a crash, copy it
> somewhere before relaunching, or the evidence is gone.

Cemu emulates GX2 well enough for this stage, but it is an emulator — a clean
Cemu run is evidence, not proof.

#### Cemu's CPU modes, and which one the engine path needs

The `engine` path (§4.1) only runs to the map under Cemu's **interpreter**.
Both recompiler modes fail before the first map frame, in emulator faults
that the interpreter does not have (docs/ENGINE_BRINGUP.md §9.15, §9.16).
The default path is not affected in any run so far.

| mode | how to select it | `d1_trainstation_01 engine`, Cemu 2.6 |
|---|---|---|
| interpreter | `Cemu.exe --force-interpreter -g hl2u.rpx` | 7 runs, all past the player's spawn; the 3 with the §9.16 fixes reach the map and keep running |
| single-core recompiler | game profile, `cpuMode = 1` | 3 runs: 1 crash at the spawn, 2 hangs in the client's level init |
| multi-core recompiler (the default) | game profile, `cpuMode = 3`, or no profile | 6 runs: 4 crashes at the spawn, 1 hang, 1 silent exit of Cemu |

The interpreter is slow but usable: about 50 s to the first map frame, then
7 to 27 frames a second.

`--force-interpreter` is a command-line switch and needs nothing else. The
two recompiler modes can only be chosen per title, and a bare `.rpx` has no
title. The recipe:

1. Give the image a title folder. Any title id that Cemu does not know
   works; this one was used:

   ```
   title/code/hl2u.rpx
   title/code/app.xml     <title_id type="hexBinary" length="8">0005000010F1E2D3</title_id>
   title/code/cos.xml
   title/meta/meta.xml    <title_id ...>0005000010F1E2D3</title_id>
   ```

2. Write the profile next to Cemu's own, named after the title id in lower
   case:

   ```
   <cemu>/portable/gameProfiles/0005000010f1e2d3.ini     (portable install)

   [CPU]
   cpuMode = 3
   ```

   The value must be the **number**: 0 interpreter, 1 single-core
   recompiler, 3 multi-core recompiler. Cemu's own profiles write names
   there; a name in a hand-written profile was not picked up.

3. Launch the title's `.rpx` (`-g title/code/hl2u.rpx`). Check the log,
   every run: `CPU-Mode: 1 (gameprofile)` means the profile was read. A
   bare `CPU-Mode: 3` is the default, and with `--force-interpreter` that
   line still says 3; the line to look for then is `Recompiler disabled.
   Command line --force-interpreter was passed`.

When a fault only happens under a recompiler mode, it is an emulator fault
until shown otherwise: rerun the same image with `--force-interpreter`
before reading any code. Two have been found this way, the `realloc` one
(ENGINE_BRINGUP §9.12, worked around in the port) and the saved-`cr0` one at
the player's spawn (§9.15; pinned and avoided, see below).

#### The recompiler's stale-`mfcr` fault, and `tools/cemu_cr_audit.py`

The saved-`cr0` fault is pinned (docs/CEMU_RECOMPILER_CR_BUG.md): Cemu's
recompiler loses a volatile CR field that is set in one basic block and read
with `mfcr` in a later one. The build avoids the shape GCC makes most often
with `-fno-gcse -fno-cse-follow-jumps` (root `CMakeLists.txt`). With those
options the `engine` path ran under the default multi-core recompiler past
the player's spawn and into the intro train car, 2 runs of 2 (170 s each,
60 frames a second, no Cemu fault in the Windows event log). The table above
was measured before them.

`tools/cemu_cr_audit.py` lists what is left:

```sh
python tools/cemu_cr_audit.py build/engine_port/hl2u.elf --map hl2u.map
```

- It needs `powerpc-eabi-objdump` on the path, or `--objdump <path>`, or an
  existing listing with `--disasm`. It takes about a minute on the full image.
- `--map` is a GNU ld map (`-Wl,-Map=hl2u.map` on the `hl2u` link; the build
  does not write one by default). With it, sites are split into code this
  build compiles and prebuilt libraries (anything under devkitPro), and the
  exit status is 1 only when a site is in code we compile. Without it any
  site gives 1.
- A `restore` site is an `mfcr rN` whose block does not set a volatile field
  that a later `mtcrf` from `rN` restores. A `read` site is an `mfcr` whose
  value is used as data in a block that sets no CR field (the usual source is
  a comparator: `if (a < b) return -1; return a > b;`).
- It over-reports. It does not check that every path after the `mfcr`
  rewrites the field or leaves the function, which Cemu also needs to go
  wrong.

Measured at 43de7fd, the same tree built without and with the two options:

| | without | with |
|---|---:|---:|
| `mfcr` in the image | 4,314 | 2,611 |
| sites in code this build compiles | 599 | 36 |
| sites in prebuilt libraries | 105 | 105 |
| text + data + bss | 37,591,156 | 37,723,116 (+0.35%) |

The 36 that remain are 11 `restore` sites and 25 `read` sites, in 16 objects;
no single GCC option tried removes the `read` shape. The 105 prebuilt ones
are in freetype (66), libstdc++'s exception and `dynamic_cast` support (14),
libm's `pow` and `powf` (10), newlib (`strtod` 4, `fread`, `setjmp`, `__d2b`, `__gethex`: 8),
libpng (4), zlib `inflate` (2) and brotli (1). None has been shown to
misbehave; they are where to look first if a recompiler-only fault appears in
text rendering, number parsing, `pow` or exception handling.

Default-path cost (`d1_trainstation_01 freeze`, 3 runs each, the first
119-frame report of each run): `world` 5.62, 5.40, 5.97 ms without and 5.59,
5.11, 5.46 ms with. That is within the run-to-run spread.

### Option B — Real hardware (Aroma)

1. Copy `hl2u.wuhb` to `sd:/wiiu/apps/`.
2. Launch **HL2U** from the Wii U Menu under Aroma.
3. Start the UDP log server on a PC on the same network **before** launching:

   ```sh
   /opt/devkitpro/tools/bin/udplogserver.exe
   ```

   `platform_wiiu.cpp` calls both `WHBLogCafeInit()` (OSReport — Cemu only)
   and `WHBLogUdpInit()` (port 4405). On hardware the UDP sink is the only way
   to see any output; OSReport goes nowhere without a debugger.

### 4.1 `hl2u_map.txt` — the only runtime switch there is

There is no usable command line on hardware: the Homebrew Launcher passes a path
and nothing else. So a one-line file on the card does the job instead —
**`sd:/wiiu/hl2u/hl2u_map.txt`** (under Cemu:
`%APPDATA%\Cemu\sdcard\wiiu\hl2u\hl2u_map.txt`).

**Which path reads which word.** The engine path (`engine` present) is entered
from `main()` before the default path's flag parsing, and acts on only these
words (found in `main.cpp`, `engine_launcher.cpp`, `appsystem_group.cpp` and
`inputsystem_wiiu.cpp`): the map name, `engine`, `enginepark`, `padscript`,
`cmdscript`, `qms`, `debug`, `gputest`/`nogputest` and `vguimessages`. Every other word below (`freeze`, `lookat`,
`nopvs`, `noskin`, the bone probes, `uitest`, ...) is read by the default path
only. (`freeze` is parsed at `main.cpp` line 2087, after the engine path has
already returned.) `enginepark` holds the engine inside `Sys_InitGame` once
`Host_Init` has returned, for inspecting that point.

The first token is a bare map name; the rest are flags, in any order:

```
background01 nopvs freeze
```

> **Write it without a BOM.** PowerShell's `Set-Content -Encoding utf8` (5.1)
> and most Windows editors prepend `EF BB BF`, and the failure is silent: the
> map name becomes three invisible bytes followed by the name, the open fails,
> and the port falls back to the smallest map on the card. The port skips a BOM
> now, but `[System.IO.File]::WriteAllText($p, $s, (New-Object
> System.Text.UTF8Encoding($false)))` is the reliable way to write it.

| Word | Effect |
|---|---|
| *(first token)* | Map to load at boot, without the `maps/` or `.bsp`. Omit the file entirely and the port loads the smallest map on the card |
| `nofrustum` | Frustum culling off. The reference half of the culling A/B in WORLD.md §7 |
| `nopvs` | PVS off. Separate from `nofrustum` on purpose — the 3D skybox makes "draw everything" a different picture from "draw the PVS" |
| `boneprobe <units>` | Displace bone table slot 0 by this many units in z. The only test that can see a broken per-vertex bone index, because the bind pose makes a wrong slot land in the right place anyway. Part of the model moving means slots are reaching the shader; the whole model moving means they are not (WORLD.md §9.10.5). Slot 0 is the one slot a broken relative constant read still resolves, so prefer `slotprobe` |
| `slotprobe <slot> <units>` | `boneprobe` on any slot, including slots past a batch's own bone table (the draw fills those with the instance matrix, so they are probeable too). Nothing moving means that slot is not reaching the shader — which is how WORLD.md §9.17's address-register limit shows itself. Two numbers, whitespace-separated |
| `forceslot <slot>` | Write this slot into all three bone index bytes of every vertex, so the whole scene reads one slot. `flatbones` is this pinned at 0. With `nopose` every slot holds the same matrix, so a working read of *any* slot must reproduce the `noskin` picture exactly: the citizen vanishing means that slot reads zero. This is the flag that found WORLD.md §9.17, one bit per run. It was once noted here as forcing static props through the skinned path too - it does not: a prop with one bone fails `bSkinBatch` whatever its vertices carry, and `d1_trainstation_01` draws the same 31 of 298 props and 38,235 triangles with the flag and without it (WORLD.md §9.17.5) |
| `noanim` | Freezes every idle at cycle 0, which is what every build before WORLD.md §9.15 produced. The reference half of the animation A/B: with it on, a frame should differ from the old behaviour only where a bone actually moves |
| `nopose` | Idle posing off - every skeleton stays in the bind pose. With posing off, boneToModel * poseToBone is the identity, so every bone slot the skinned draw uploads receives the instance matrix. A `nopose` frame with skinning ON must be pixel-identical to a `noskin` frame—that is the defining test |
| `dumppose` | Logs the decoded cycle-0 skeleton (model-space translation, local position, quaternion per bone) for the first posed model, for diffing against a host-side decode |
| `noskin` | Skinning off - skeletal models draw rigid, through the model matrix. The reference half of the bind-pose frame diff in WORLD.md §9.10.5: in the bind pose every skinning matrix is the identity, so on and off must be pixel-identical |
| `flatbones` | Write bone slot 0 into every vertex's three bone-index bytes, removing the bone indices from the test. If the frame is clean with this flag and torn without it, the fault is in the bone-index path (the bytes the vertices carry, their fetch, or the relative constant read they drive); the weights are exonerated because they are untouched. Takes effect when static meshes are built at load, not per frame |
| `flatweights` | Write weights 1,0 into every vertex, removing the weights from the test. If the frame is clean with this flag and torn without it, the fault is in the weight path; torn with this flag means the weights are not the cause. Takes effect when static meshes are built at load, not per frame |
| `dumpskin` | One line per skinned batch, for the first 24: slot count, first slot, maximum bone weights per vertex, the instance translation, and the worst deviation of any of that batch's slot matrices from the instance matrix. With `nopose` that deviation must be at the float precision of `poseToBone` (~2e-5) for every batch — it is what says the CPU handed all 53 slots the same matrix. Also turns on a load-time census, one line per skinned mesh, with the range of slot numbers its vertices actually index (WORLD.md §9.17) |
| `nosky3d` | The 3D skybox pass off. The reference half of the sky A/B in WORLD.md §9.8.2 - what it adds is scenery at the horizon, which is where miniature and world are hardest to tell apart by eye |
| `freeze` | Camera does not move, so two runs are comparable pixel for pixel |
| `uitest` | Runs a scripted GamePad sequence into the menu (WORLD.md §8.6.5) - currently one D-pad down then A, which should open gameui's chapter picker. Proves the whole input path with no controller bound |
| `lookat <substring>[,<dist>[,<aim>]]` | Park the camera in front of the first model whose path *or classname* contains the substring, and freeze it. `dist` scales the standoff (0.28 for a close-up) and `aim` picks the height to look at as a fraction of the model - 0.5 is the middle, 0.93 is a head. A third number turns the approach direction: characters need `-90` because their bind pose faces -y, not +x (WORLD.md §9.9.6). Packed with commas because the tokeniser splits on whitespace. A substring that matches nothing lists every model in the map. See WORLD.md §8.7.10 |
| `uitest` (audio) | The scripted sequence is also the audio test: arming a menu item plays `UI/buttonrollover.wav` and activating it plays `UI/buttonclick.wav`, so `snd:` reporting `started` above zero proves the device, the mixer, the WAV decoder and the vgui sound hook in one run (WORLD.md §9.11.4) |
| `padscript <file>` | **Engine path only.** Plays a scripted pad from a text file in the card's `wiiu/hl2u` directory (format below). The state replaces what the real pads reported, at the one place they are merged in `PollInputState`, so events, analog values, the stick-as-button codes and the client's bindings are the real path; only VPAD and KPAD themselves are left out. The log names each step as it starts (`HL2U: padscript: 102.00 s, step 10 of 29: ly=1`). |
| `cmdscript <file>` | **Engine path only.** Issues console commands at set times from a text file in the card's `wiiu/hl2u` directory (format below) - the way to reach a place in a level without walking there. Each goes into the engine's command buffer through `IVEngineClient::ClientCmd_Unrestricted`, as if typed at the console. The log names each as it is issued (`HL2U: cmdscript: 7.01 s, line 3 of 5: setpos -4236 -1154 64`). Can be combined with `padscript`. |
| `qms` | **Engine path only.** Leaves the queued material system on: `mat_queue_mode 2`, the frame's draws played back by the MatQueue thread (on core 1, beside the main thread). Without it the launcher forces `mat_queue_mode 0`. Either way `mat_queue_mode 0` / `2` switch at run time. Opt-in until verified on hardware; RENDERER.md §13 |
| `vguimessages` | Turns on vgui's own message trace. Loud, and the only practical way to find a message loop — it is what found the `vgui_nav_lock` hang |

The default path echoes each flag it recognised at startup, so a typo is
visible in the log rather than silently doing nothing.

**Writing the file from PowerShell.** Agents have written the map file wrongly
three times without an error (project notes, 2026-10-01): a file named after the
intended *content* appeared in the repo root while the real map file kept its old
flags, and the run tested the wrong thing. Write it with
`Set-Content -LiteralPath <file> -Value <line> -NoNewline -Encoding ascii`, read
it back, and confirm the map and flags from the run's own first log line
(`HL2U: engine: hl2u_map.txt = '...'`). PowerShell variables are
case-insensitive (`$p` and `$P` are one variable), which caused stray files in
the cwd twice during instance setup.

#### `padscript` files

One line per change of state: a time in seconds, then what the pad holds
from then until the next line.

```
# d1_trainstation_01: out of the train car
0      -
102    ly=1            # left stick forward
103.1  -
103.5  rx=0.6          # turn right
106.3  -
107    ly=1 a          # forward, A held
110    -
```

- Sticks: `lx ly rx ry`, -1 to 1, stick-style (`ly=1` is forward, `rx=1`
  turns right).
- Buttons, by the pad's own names: `a b x y l r zl zr start back ls rs up
  down left right`.
- `-` releases everything. `#` starts a comment. Times must not go
  backwards; at most 512 lines.
- Time zero is the first poll at which the engine says the local client is
  in the game, so a script does not depend on how long the map took to
  load. After that it is wall-clock time, so a run that drops frames walks
  a different distance.
- Map line: `d1_trainstation_01 engine padscript pad_train.txt`.
- At 0.6 deflection the right stick turns about 32 degrees a second; a
  full left stick walks 150 units a second.

#### `cmdscript` files

One line per command: a time in seconds, then the console command line,
issued once when the time is reached.

```
# d1_trainstation_01: fly to a spot, then change level
5      sv_cheats 1
6      noclip
7      setpos -4236 -1154 64
8      setang 0 90 0
20     changelevel d1_trainstation_02
```

- Time zero is the same as `padscript`'s: the first poll at which the local
  client is in the game. The clock then runs on, in wall time, through any
  later level change - a line timed after a `changelevel` is still counted
  from the first map. A line that comes due while a level is loading waits
  for the client to be in the game again.
- Cheat-protected commands (`noclip`, `setpos`, `god`, `ent_fire`, ...) need
  `sv_cheats 1` first, from the script itself: the engine refuses to set it
  before a map is active, so it cannot go in a config file.
- One command is issued per frame, in file order. `#` starts a comment, so
  a command cannot contain one. Times must not go backwards; at most 256
  lines of up to 199 characters.
- `@waitload` as the command (not sent to the engine): wait until the level
  change a preceding `map`/`changelevel` line started is complete - the client
  out of the game (or on a different level) and back in - then restart the
  clock at 0, so the following lines are timed from the new level whatever
  the load took; times may start again from 0 after it. Gives up after 60 s
  in the old level with a warning. Used by the benchmark tour
  (tools/bench/README.md).
- Map line: `d1_trainstation_01 engine cmdscript cmd_goto.txt`.
- Implemented beside `padscript` in `platform/wiiu/inputsystem_wiiu.cpp`
  (`RunCmdScript`, called from `PollInputState`).

#### Testing the GamePad touch screen in Cemu

Touch (the weapon panel on the GamePad, `hl2u_drc_touch`) is read from VPAD,
and Cemu delivers VPAD data, mouse touch included, only when emulated
controller 0 is a **Wii U GamePad**. With a Wii U Pro Controller in that slot
(KPAD input) VPAD reports nothing, so a click does nothing. Normal pad input
does not need the GamePad profile: the port reads both VPAD and KPAD, and a
Pro Controller profile drives movement and firing as before.

To test touch: Cemu, Options, Input settings, controller 0 type = Wii U
GamePad (any controller, or none), and the GamePad window open (Options, View,
"Separate GamePad view", or `open_pad` in settings.xml). In the game, click in the GamePad window: each touch-down logs
`HL2U: touch down raw X,Y -> DRC x,y` and then `HL2U: touch x,y -> use
<weapon>`, `-> no box`, or `dropped (menu or not in game)`. The window's
client area is 854x480, the DRC's pixels. Back up controller0.xml first and
restore it afterwards.
- `hl2u_mem [label]` is a console command of the port's
  (`src/engine/engine_launcher.cpp`): it logs
  `HL2U: mem [label] largest block N MiB, total in 8 MiB chunks N MiB`, the
  same line start-up prints. Put one before and one after a level change.
- The intro owns the view of `d1_trainstation_01` until about 68 s, so a
  `setpos` before that moves the player and shows nothing. `getpos` logs
  where the player is (eye height, 64 above the `setpos` z).
- `noclip` is a toggle, and a noclipping player does not fire triggers:
  turn it off before a `setpos` into a `trigger_changelevel`.
  `setpos -3104 -150 -60` is inside the one at the end of
  `d1_trainstation_01`.
- `ent_fire <name> <input>` reaches the map's own logic, for example
  `ent_fire gordon_cop_template ForceSpawn` to have Barney in the corridor
  at (-3985, -522) without playing up to him.


Two census lines print with the frame report and are the first thing to read
when input or sound is suspect, because each one separates a class of fault
that otherwise looks identical from the sofa (WORLD.md §9.11.5):

```
HL2U: input: 120 poll(s), 0 with no new sample (0%), 0 with a button held, 0 event(s) queued
HL2U: snd: device UP - 2 sound(s) resident, 0 active, 4 started, 0 dropped, 0 refused
```

`with a button held` at zero while buttons are being pressed is the one that
found WORLD.md §9.12.1: the port was reading only VPAD (the GamePad) while the
player's controller was a Pro Controller on KPAD. Both are read now, but the
same line still separates "the bits are not arriving" from everything
downstream of them. Under Cemu, check
`%APPDATA%\Cemu\controllerProfiles\controller0.xml` for `<type>`; any of
GamePad, Pro Controller, Classic Controller or Wii Remote should work.
`event(s) queued` at zero as well means nothing is bound at all - no code is
involved. A non-zero count with
no `input: press code N -> vgui focus '...'` line means the queue is not
reaching vgui. A focus of `(none)` means key focus, not input. `snd:` with
`started` at zero means nothing asked for a sound; `refused` counts the ones
that were asked for and could not be loaded.

The animation report has the same shape and one line of it is worth singling
out, because every other number in it is a **running maximum over the whole
run** and reads like a rate:

```
HL2U: anim:   clock 67.252, ...; pose changed on 348 decode(s), repeated on 9; fastest bone 32.286 units/frame
HL2U: anim:   last decode: 0 bone(s) moved over 0.01 units, fastest 0.0000 units
```

The second line is the decode that just ran. `fastest bone ... units/frame`
above it says only that some bone moved that far in some frame at some point -
which, in WORLD.md §9.18, was one jump at the moment the idle gave up and
snapped to the bind pose, on a skeleton that had then been motionless for a
hundred frames. **`last decode` at zero with the cycle advancing is the tell
that the animation has stopped**, and no other counter in the report
distinguishes it from an idle that is merely subtle.

---

### 4.2 Looking at the screen

The log is the wrong instrument for "is this the right picture", and
`wiiu::requestFrameDump()` reads zeroes under Cemu (host GPU memory). The crude
route works and needs nothing from the port: screenshot the Cemu window off the
desktop and look at the PNG. It found trigger volumes filling the sky in the
first frame ever captured, on a frame whose log line read like success
(WORLD.md section 9.16).

Two ways it lies, both with a cheap tell:

- **Stale captures.** `Graphics.CopyFromScreen` on a Vulkan window sometimes
  returns the previous composite - one diff of two captures three seconds apart
  came back with *zero* pixels different, including the FPS counter. It happens
  when capturing right after `ShowWindow`/`SetForegroundWindow`; let the window
  settle and do not touch it between captures.

  The FPS overlay was recommended here as the liveness control, on the reasoning
  that it "changes every frame by construction". **It does not.** Cemu holds the
  port at a locked 60 and the overlay then reads `FPS: 60.00` for capture after
  capture - four captures across two runs read 60.00, 60.00, 60.00, 60.50. So a
  *changed* overlay proves the capture is fresh, and an *identical* one proves
  nothing either way. For a scene that is meant to be still - `freeze`, `nopose`
  - there is no in-frame control at all, and the honest move is to take the
  positive control from a run that has motion in it (a posed citizen) and rely
  on the fact that each run relaunches Cemu, so a stale composite would have to
  survive a process restart.

- **The capture can be of the wrong window entirely.** `SetForegroundWindow` is
  refused when the calling process does not own the foreground, and it returns
  without complaint; `CopyFromScreen` then reads the screen rectangle where
  Cemu's client area *would* be and hands back whatever is actually on top. One
  run of this came back with a frame of an unrelated video player, which is only
  obvious because it looks nothing like a game. A capture of some *other* 3D
  window would not have been. So **check**: after fronting, compare
  `GetForegroundWindow()` against the handle, and if it does not match, retry
  with `AttachThreadInput` to the current foreground thread, which lifts the
  restriction. Do not capture until it matches.
- **Small things are invisible.** Magnify with nearest-neighbour before
  concluding anything - the `TRIGGER` text was three pixels tall in the full
  frame. For motion, amplify the motion: temporarily scaling the animation rate
  by 20 turned what looked like a pixel-identical capture into 30,000 changed
  pixels and settled in one run what three log counters had not. That capture
  at 1x was read as sub-pixel at the time; it was not — e07ba00 later measured
  normal-rate `idle_subtle` directly, no amplification, and got 5,100-5,700
  pixels changing over 3 s on the citizens (WORLD.md §9.16.3).

### 4.3 Cemu instances for parallel testing

One Cemu is a bottleneck when several people (or agents) test at once, so there
are four independent instances on this machine. Paths and layout were checked on
disk on 2026-10-14; the pitfalls marked *reported* come from the instance
set-up notes and were not re-measured here.

| Instance | Folder | Version | Data |
|---|---|---|---|
| A | `C:\Users\jscha\Desktop\Cemu_2.6\Cemu.exe` | 2.6 | `%APPDATA%\Cemu` (the user's own; log `%APPDATA%\Cemu\log.txt`) |
| B | `...\Desktop\Cemu_2.6_B\` | 2.6 portable | `portable\` beside the exe |
| C | `...\Desktop\Cemu_2.6_C\` | 2.6 portable | `portable\` |
| D | `...\Desktop\Cemu_2.5_D\` | 2.5 portable | `portable\` |

Portable mode means a `portable\` folder next to `Cemu.exe` holds all user data:
`portable\log.txt`, `portable\settings.xml`, `portable\shaderCache`,
`portable\sdcard\wiiu\hl2u\hl2u_map.txt` (each instance has its own map
file).

- **Sharing the content.** The instance cards share A's bulk content so each costs
  little disk (instance B: about 230 MB real, per the set-up notes). On disk now:
  `maps`, `materials`, `models`, `resource`, `scripts`, `sound` are directory
  junctions to A's folders, the large `*.vpk` files are NTFS hard links to A's,
  and `cfg`, `save`, `platform`, `gameinfo.txt`, `hl2u_map.txt` and the script
  files are real copies. A VPK that is replaced in A by delete-and-create
  leaves the others pointing at the old file.
- **Per-instance state.** Each has its own shader cache, which starts cold, so
  compare timings within one instance only. Instance D (2.5) exists to ask
  whether a fault is specific to 2.6 (the recompiler's defects were found in
  both: docs/CEMU_RECOMPILER_CR_BUG.md).
- **Kill by PID only.** All instances have the same window title and the same
  process name. Launch with `Start-Process -PassThru`, keep the PID, and
  screenshot and kill by that PID; never kill `Cemu` by name, which would take
  down someone else's run (including the user's).
- **Launch.** `Cemu.exe -g <path to hl2u.rpx>`, plus `--force-interpreter` when
  the interpreter is wanted (4, CPU modes). For the recompiler modes use the
  title-folder recipe in 4 so a game profile applies.
- ***Reported:*** Cemu rewrites `settings.xml` on `-g` launches, so a hand edit
  to an instance's settings (for example the OSReport log flag) can be
  overwritten; check `<logflag>` after launching and restore a known copy of the
  file if an A/B needs identical settings (ENGINE_BRINGUP §9.7 and §9.8
  compared `settings.xml` by MD5 before and after).
- ***Reported:*** `PrintWindow` blocks when the window it targets is hung, so a
  screenshot helper must not wait on it without a timeout; a hung or crashed
  Cemu is then recognised from the log and the process list instead.
- **Silent crashes.** Some Cemu deaths leave no crash report in `log.txt`. They
  show only in the Windows Application event log: Event 1000, exception
  `0xc0000005`, faulting module with no name, which is the recompiler's
  generated code (ENGINE_BRINGUP §9.16 and §9.26 record such cases).
- **Cemu truncates `log.txt` on every launch**: copy it before relaunching.
- **Disk.** A full build tree is about 20 GB (project notes, 2026-10-13, when C:
  filled up); keep one build tree and delete scratch binaries.

### 4.4 The A/B method: census plus screenshot

How a change that must not alter behaviour is checked (ENGINE_BRINGUP §9.6 and
§9.7 are the worked examples; the method below is what those sections did):

1. Build the two binaries from the same sources, differing only in the change.
2. Run each on the same map line (`background01 freeze` for the menu over a
   world and `d1_trainstation_01 freeze` for a larger scene) in separate
   instances or one after the other. Take two screenshots about 3 s apart and
   copy the log immediately.
3. **Census.** Compare the `HL2U:` lines up to the first frame report after
   removing timestamps, Cemu's per-binary identity lines, pointer values and
   decimals; counters that depend on timing (the `anim:` decode counts) are
   expected to differ. Compare memory at the `HL2U: mem` checkpoints and the
   frame report's totals.
4. **Screenshot.** Diff the two PNGs pixel for pixel. Differences confined to the
   animated citizens and the FPS digits are normal. A scene meant to be static
   is not proven live by identical pixels (4.2).
5. Use `--force-interpreter` to separate a code defect from a recompiler defect
   (4).

(`freeze` is a default-path word; the A/B examples in §9.6/§9.7 are default-path
runs.) `tools/framedump_to_png.py`, `tools/map_shader_census.py` and
`tools/vmt_shader_census.py` are host-side helpers for pictures and shader
censuses.

### 4.5 Tools that audit the image

- `python tools/interface_audit.py build/engine_port/hl2u.elf` : interface
  version strings registered twice (section 9).
- `python tools/cemu_cr_audit.py build/engine_port/hl2u.elf --map hl2u.map` :
  sites the Cemu recompiler can mis-run (4, "The recompiler's stale-`mfcr`
  fault").
- `python tools/gsh_dump.py <file.gsh>` : what an assembled shader contains
  (docs/BUILD.md).

## 5. What success looks like (default path, earliest bring-up screen)

> **Scope.** This section describes the bring-up screens the default path draws
> (clear colour, triangle, quad, vgui test panel; `main.cpp` still contains
> them) and the log of that stage. It was written at M1-M2 and was not
> re-walked in this documentation pass. For the engine path, success is: the
> `HL2U: engine:` lines of 4.0, `host_initialized == true`, the map loading,
> and the picture of the level (ENGINE_BRINGUP §9.15-§9.26 record what each
> stage looked like and the frame rate: 60 frames a second in §9.18, §9.21 and
> §9.26).

**On screen:** the TV shows a solid colour that **animates smoothly**. That is
the pass/fail signal, and it is a stronger one than it looks — the colour comes
from a `QAngle`/`VectorRotate` spin through the real compiled mathlib, so a
*changing* colour proves this whole chain works end to end:

```
VectorRotate (compiled mathlib on Espresso)
  -> IMatRenderContext::ClearColor4ub / ClearBuffers
    -> CWiiUShaderAPI::ClearBuffers
      -> CGX2Framebuffer::Clear + RestoreContextState
        -> GX2ClearColor on the TV colour buffer
          -> WHBGfxBeginRenderTV / FinishRenderTV -> scan buffer
```

A *static* colour would be a much weaker result — it would not prove mathlib.

**The GamePad (DRC) is not driven.** The GX2 backend owns only the TV render
pass; expect the GamePad to be black or stale.

**A spinning triangle over the clear colour.** As of milestone M1 the port
draws one hardcoded triangle: red at the top, green bottom-left, blue
bottom-right, rotating about the centre of the screen. It is drawn straight to
GX2, bypassing the material system, and it is the port's first real geometry.

The rotation is a second test riding along with the first. It comes from a
matrix uploaded to the vertex uniform registers every frame, so a triangle that
renders but sits still means constants are not reaching the GPU — the same
reasoning as the animated clear colour, one layer up.

Its colours are the interesting part. The vertices are packed byte-for-byte the
way `CVertexBuilder::Color4ub` packs them, which on this big-endian target
lands in memory as ARGB rather than the BGRA every PC build assumes, and the
positions are big-endian floats. So:

| What you see | What it means |
|---|---|
| Red / green / blue corners | Attribute endian swap and component select are both right |
| Right shape, wrong colours | The colour attribute's `mask` is wrong (`gx2_debugdraw.cpp`) |
| Nothing, or garbage geometry | Position endian swap, or the vertex buffer was not invalidated to the GPU |
| Nothing at all, and no shader log line | The build had no `latte-assembler`; see step 2 |
| Nothing, and `carries NO attribute metadata` in the log | The `.gsh` lost its `$ATTRIB_VARS`. Run `python tools/gsh_dump.py` on it — see [BUILD.md](BUILD.md#two-traps-in-the-assembler) |
| Correct triangle, but not spinning | The matrix is not reaching the uniform registers. Check for `falling back to the pass-through` in the log |
| Triangle gone entirely once a transform is involved | Constants written to the wrong offset. `GX2SetVertexUniformReg` counts in dwords, not `vec4` registers — see `UniformRegOffset()` |
| Spinning but stretched, skewed, or gone | The matrix convention is wrong — constants must hold the rows each output component is dotted against |
| Triangle fine, no quad, `mesh drawn with no material bound` | `IShaderAPI::Bind` never ran — the render context binds before drawing |
| Triangle fine, no quad, no complaint in the log | The material resolved to a shader with no passes; check the `debug material shader` line |

**A four-colour quad in the top-left.** That one goes through the material
system rather than straight to GX2: a material created in code, bound, built
with `CMeshBuilder`, and submitted one pass at a time. It is the M2 test, and
it exercises snapshots, shadow state, the matrix stacks and constant upload.

Its corners are red, green, blue and yellow. Look for
`HL2U: debug material shader = VertexColorWiiU` in the log — if it says
`Wireframe` or the material failed, the shader did not register, which almost
always means its object file was dropped from the `--whole-archive` list.

**A checkerboard quad on the right.** Orange and blue squares, repeating twice
across the quad, rotating with the triangle. Like the triangle it is drawn
straight to GX2, and its texture is generated in code, so it needs no mounted
content. It is the texture path's smoke test:

| What you see | What it means |
|---|---|
| Sharp orange/blue checks, two repeats | Surface layout, upload, sampler and the shader's TEX clause all agree |
| Blurred, streaked or noise-like | The surface tile mode does not match how the data was written (§7.1) |
| One enormous square, or a flat colour | UVs are not reaching the pixel shader — check the vertex shader's PARAM0 export |
| Right pattern, wrong colours | The texture's component map, not the vertex colour swizzle — these are separate paths |
| Only one repeat, edges smeared | The sampler is clamping instead of wrapping |

**A VGUI test panel: three overlapping coloured rectangles and a line of white
text**, upper left. This is `CHL2UTestPanel`, built in `main.cpp` — the port
constructs no menu, so without it VGUI has nothing to paint and an empty screen
would look exactly like a broken renderer.

| What you see | What it means |
|---|---|
| Rects and text | The whole UI path works: material, white texture, fonts, blending |
| Rects but no text, log says `scheme has 0 font(s)` | The scheme loaded but is **empty**. `SourceScheme.res` is a one-line `#base` include; if `platform/` is missing from the SD card the include silently resolves to nothing and the scheme comes back with no fonts, colours or borders |
| Rects but no text, log lists fonts | They parsed under names the panel does not ask for — the log prints each one |
| Rects and glyphs tinted by some unrelated image | A sampler was enabled with nothing bound, so the unit still held the previous draw's texture. The log says `sampler N enabled with no texture bound`; the usual cause is the standard textures never being allocated |
| A solid object renders as its own interior — more faces visible than geometrically possible | Either front-face winding, or the material is running a shader whose state you did not set. **Check the shader name first.** A VMT naming an unregistered shader still yields a material, `IsErrorMaterial()` still answers false, and the substitute is `shader_error` — so none of the intended render state applies |
| Rects flickering against each other | The dynamic mesh allocator is handing out memory the GPU still has in flight (docs/RENDERER.md section 6.5) |
| Nothing at all | Check `test panel created` in the log; if absent the panel was never constructed |

**Older note, still true of everything else.** Its materials
resolve to a real shader for the first time (`UnlitGeneric` falls back to
`TexturedWiiU`), so its draws reach the GPU. Two caveats, both expected:

- **Flicker or torn geometry should not happen.** Dynamic geometry is
  bump-allocated per draw and rotated across three frames (docs/RENDERER.md
  section 6.5). If UI does flicker, that allocator is the first suspect.
- **`geometry dropped` in the log** means a frame asked for more dynamic
  vertices or indices than one slice holds. The fix is to raise the per-frame
  capacity in `EnsureManagers`, not to make the allocator wrap.
- **No text until content is mounted.** `LoadSchemeFromFile` still fails, so
  there are no fonts or colours.

### Expected log, in order

```
HL2U: WiiU platform layer initialized (ProcUI + GX2 via WHBGfx).
HL2U: Nilusr vendor tree detected by CMake.
HL2U: tier0 spew online, cpu=... cores=...
HL2U: command line: ...
HL2U: tier0 allocator returned 0x... (size 4100)
HL2U: tier1 KeyValues parsed, platform=wiiu 1280x720
HL2U: tier1 CUtlVector count=8 last=49
HL2U: SD card mounted at /vol/external01
HL2U: filesystem search path -> /vol/external01/wiiu/hl2u
HL2U: filesystem round-trip ok, 22 bytes: "hl2u filesystem online"
HL2U: GX2TextureManager initialized (4096 slots)
HL2U: GX2ShaderManager initialized (1024 slots)
HL2U: materialsystem connected on shaderapiwiiu (GX2 backend)
HL2U: GX2Framebuffer initialized (1920x1080 format=0x0000001a)
HL2U: GX2 device up at 1280x720
HL2U: program loaded (2 attributes, ...-byte fetch shader)
HL2U: bring-up triangle ready (48-byte vertex buffer)
HL2U: FindMaterial -> ___error (error material: yes)
HL2U: vgui interfaces connected
HL2U: vgui up, root panel 1920x1080
HL2U: LoadSchemeFromFile(resource/SourceScheme.res) -> FAILED (content not mounted?)
```

Then silence — the render loop logs nothing per frame by design.

Each line is load-bearing:

| Line | Proves |
|---|---|
| `tier0 allocator returned` | Valve's allocator works on Espresso |
| `tier1 KeyValues parsed` | the parser every VMT/config depends on |
| `filesystem round-trip ok` | `CreateInterface` static registry + real SD I/O |
| `GX2TextureManager initialized` | backend managers exist *before* the material system needs them |
| `materialsystem connected` | all six shader interfaces resolved, including `IShaderShadow` |
| `GX2 device up` | `SetMode` ran; framebuffer bound to WHBGfx's TV buffers |
| `vgui interfaces connected` | tier3 connect + `CVGui::Connect` populated vgui2's internal globals |
| `vgui up, root panel` | `ISurface::Init` succeeded and the panel tree is alive |

**A `%` in a log message used to eat the rest of the line.** Worth knowing
because the symptom looks like a truncated write rather than a formatting
problem: the message stops dead at the `%`, the newline is lost, and the *next*
message is concatenated onto it.

tier0 has already run `vsnprintf` by the time a message reaches the port's spew
handler, so the string holds literal text — but `WHBLogPrintf` formats it into
its own buffer and hands that buffer to `OSReport` as a *format string*, where a
surviving `%` is reinterpreted. `HL2USpewOutput` now doubles every `%` before
handing the message over, so all of Source's own spew is safe too.

This went unnoticed until the world material census printed the first
percentage in the port's history — nothing else in `main.cpp` or the backend
had ever logged a literal `%`.

**Known-benign messages:**

- `LoadSchemeFromFile(...) -> FAILED` — expected; `SourceScheme.res` lives in
  HL2 content that is not mounted. Reported rather than treated as fatal.
- `Vgui is losing input messages! Call brian!` — fires once. The stub input
  system starts its poll counter at 1, so the first frame looks like a skipped
  poll to `CMatSystemSurface::RunFrame`. Harmless; the tidy fix is
  `SetAppDrivesInput(true)` since we drive the pump ourselves.

**Resolved (was a "known cosmetic mismatch"):** the log lines above show the
1080p/720p disagreement of the early days. Since 2f2e863 the back buffer is
1280x720 on every console and everything sizes itself from it
(`HL2U_RENDER_HEIGHT`, docs/RENDERER.md §3.5), so a current log's
`GX2Framebuffer initialized` line is not expected to read 1920x1080.

---

## 6. Triaging a crash

This is the workflow that actually resolved every crash during bring-up. Cemu's
crash report gives you a PPC instruction pointer, and **the port's code is
linked at a fixed address**, so it symbolises directly.

`.text` starts at `0x02000000`; `.rodata`/`.data` at `0x10000000`. Any `IP`/`LR`
in the `0x02xxxxxx` range is our code.

**1. Get the fault address** from `log.txt`:

```
IP 0x020991e0 LR 0x020991cc Thread 0x0e000700
r0 =... r3 =00000000 ...
```

**2. Symbolise it** (this resolves inlining, which matters — the useful frame is
often several levels up):

```sh
powerpc-eabi-addr2line -f -C -i -e build/engine_port/hl2u.elf 0x020991e0
```

**3. Read the actual instruction.** This is what distinguishes "null pointer"
from "valid pointer, garbage vtable" — a distinction that was wrong twice
before it was checked:

```sh
powerpc-eabi-objdump -d --start-address=0x02099180 --stop-address=0x02099200 \
    build/engine_port/hl2u.elf
```

**4. Enable Cemu's PPC stack trace** (the other Debug → Logging options). It
prints a symbolised call chain, which is usually enough on its own:

```
hl2u._ZN15CMaterialSystem19UncacheAllMaterialsEv+0x148
hl2u._ZN15CMaterialSystem15ReloadMaterialsEPKc+0x5e8
hl2u.main+0x664
```

### Reading the registers

| Sign | Means |
|---|---|
| `IP = 0x00000000` | jumped through a null function pointer — usually a virtual call on an object whose vtable slot is 0 |
| `r3 = 0` at a `lwz rN,0(r3)` | null `this` on a virtual call (`r3` is the first argument / `this` on PPC EABI) |
| `0xdeadbeef` anywhere | **use-after-free on a texture or material** — `~CTexture()` deliberately stomps its own vtable pointer to this value to catch exactly that |
| `ReturnAddr 00000000` repeated in the stack walk | the stack is not walkable; trust `IP`/`LR` instead |
| `LR = __do_global_ctors_aux` | crash in a **global constructor**, before `main()` — see the ordering section below |
| null deref inside `CCvar::RegisterConCommand` | two ConVars share a name and `s_pCVarQuery` was never installed — the cvar system was not `Connect()`ed. Upstream, duplicate names across DLLs are normal and get linked as child/parent; in one image they collide for real |

### When analysis stops converging

If two successive fixes only move the fault a few instructions, stop patching
dereferences and **make the code report its state instead**. During bring-up a
single dump of the texture dictionary (count, index, key, pointer, and the
vtable word read as raw data rather than called) identified in one run what
three rounds of reasoning had got wrong.

---

## 7. Failure modes and what they mean

| Symptom | Cause |
|---|---|
| `failed to mount SD card` | no SD inserted, or Cemu has no mlc path |
| `filesystem write open FAILED` | `sd:/wiiu/hl2u/` missing or read-only |
| `IMaterialSystem::Init FAILED` | an interface did not resolve — check the `_reg` list from step 2. Historically `IShaderShadow` |
| `IMaterialSystem::SetMode FAILED` | `WHBGfxInit()` did not run before the material system, or the TV buffers are missing |
| `IVGui::Connect FAILED` | tier3 not connected first — `CVGui::Connect` requires `g_pFullFileSystem` and `g_pVGuiLocalize` |
| Crash in `CVGui::PanelCreated` | `CVGui::Connect()` was never called, so vgui2's *internal* `g_pSurface` is null. It is separate from tier3's `g_pVGuiSurface` and nothing else sets it |
| Crash in `CMatSystemSurface::RunFrame` | `g_pInputSystem` is null. `vguimatsurface` dereferences it unconditionally every frame; see `platform/wiiu/inputsystem_wiiu.cpp` |
| `VGUI interfaces missing` | `nilusr_vgui2`/`nilusr_vguimatsurface` dropped from the whole-archive list |
| `FATAL - pure virtual function called` | a generated stub base is out of sync with the vendored headers — regenerate: `python tools/gen_shaderapi_stubs/gen_shaderapi_stubs.py` |
| Crash with **no output at all**, `LR = __do_global_ctors_aux` | a global constructor allocated before tier0's allocator existed — see below |
| Black screen, logs otherwise clean | the TV render pass is not paired — check `CGX2Framebuffer::Begin/EndFrame` |
| 60 s stall at boot, then `Thread failed to initialize` | a lost wakeup in Cemu's `OSFastMutex`/`OSFastCond`. Fixed. If it comes back, something is waiting on a pthread condition variable again. See below |

### Global constructor ordering (a real trap on this toolchain)

devkitPPC emits global constructors into `.ctors`, and there is no
`__libc_init_array` in the image — only crtstuff's `__do_global_ctors_aux`,
which walks `.ctors` **backward**. wut.ld lays the section out as:

```
KEEP (*(SORT_BY_INIT_PRIORITY(.init_array.*) SORT_BY_INIT_PRIORITY(.ctors.*)))
KEEP (*(.init_array EXCLUDE_FILE (...) .ctors))
```

Prioritised constructors are placed **first**. That is correct for
`.init_array` (walked forward) and exactly backwards for `.ctors`. The effect:
`__attribute__((init_priority))` — which Source uses as `CONSTRUCT_EARLY` on
its memory allocator — makes a constructor run **last** instead of first.

Measured before the fix: the allocator ran **92nd of 93**, while an ordinary
file-scope `CUtlVector` in vgui ran **15th** and crashed calling
`g_pMemAlloc->Alloc()` through a still-null vtable pointer.

`platform.h` therefore defines `CONSTRUCT_EARLY` as **empty** under
`__DEVKITPPC__`. Plain `.ctors` are concatenated in link order, and
`nilusr_tier0` is last on hl2u's link line, so its constructors sit at the
highest addresses and run first under the backward walk. Verified: the
allocator now constructs **4th of 93**.

**This depends on `nilusr_tier0` staying last in `target_link_libraries(hl2u ...)`.**

To audit the order, dump `__CTOR_LIST__`..`__CTOR_END__` from the ELF and
symbolise each pointer, remembering the list executes in **reverse** memory
order. Note there are two `__CTOR_LIST__` symbols — use the lower (local) one,
which is the `0xffffffff` sentinel.

### Static initialisation order between singletons

Separate from the above: several Source singletons are file-scope statics whose
constructors call *other* singletons. Global construction order across static
libraries is link-order dependent, so this is unsafe in general. Where it bit,
the accessor was converted to construct-on-first-use:

- `KeyValuesSystem()` — vgui's `CSystem` constructor does
  `new KeyValues("registry")`, which routes through
  `KeyValues::operator new` -> `AllocKeyValuesMemory()`. Consumer ran 58th,
  provider 66th.
- `FontManager()` — allocated in its constructor before the allocator existed.

If a new crash lands in `__do_global_ctors_aux`, this is the pattern: find the
provider and make it a function-local static.

### The 60 s start-up stall (`Thread failed to initialize`)

Before the fix, some Cemu launches froze for exactly 60 s inside the
filesystem's `Init`. That is `InitAsync` starting the `IOJob` pool. The log
then showed `Thread failed to initialize` and the launch carried on. This used
to be written off as "a Cemu flake, relaunch". It was not random. It was a
lost wakeup, and a few launches hung permanently instead of stalling.

**Mechanism.** `CThread::Start` (`public/tier0/threadtools.inl`) creates the
thread. It then waits up to 60 s on a stack `CThreadEvent` that the new
thread `Set()`s once `Init()` has run. On POSIX, tier0 builds that event from
a pthread mutex and condition variable. devkitPPC's pthreads sit on wut's
`__syscall_*` layer, so they become `OSFastMutex` and `OSFastCond`
(`libwut.a:wut_thread.o`).

Cemu's implementation (`coreinit_Synchronization.cpp`, the same in v2.6 and
on main) has a race between those two:

- `OSFastCond_Wait` releases the mutex while holding only the scheduler
  lock. It sets `owner = nullptr` and wakes whoever is *already* queued on
  the mutex.
- A contended `OSFastMutex_Lock` fails its owner CAS under a separate
  fast-mutex spinlock. Only after that does it take the scheduler lock and
  queue itself, and then it sleeps without checking the owner again.

If the release lands in that gap, the locker sleeps on a mutex nobody holds.
It stays asleep until someone unlocks that mutex again.

In `CThread::Start` the creator holds the event mutex from
`pthread_mutex_lock` until it enters `pthread_cond_timedwait`, a window of a
few µs. The new thread reaches `Set()` about 8 µs after it starts running. When
the two overlap, the new thread sleeps in `pthread_mutex_lock` and the
creator sleeps in the cond wait. Nothing wakes either one until the 60 s
timeout. The creator then re-locks, gives up and unlocks, which finally
wakes the child.

A timeout on an infinite wait cannot recover this way. Those waits hang for
good: 2 of 30 launches on the pre-fix image hung, in font loading and in BSP
loading. That they are this same race is inferred, not traced.

**Caught in the act** (temporary `OSGetTime` instrumentation, 2026-09-28):

```
HL2U-DBG: ThreadProc 'IOJob0' Set() of createComplete took 60000015us (core 0)
HL2U-DBG: Start 'IOJob0' ok=0 waiterCore=1 ... wait=60000021us | entry=+27us(core 0) beforeSet=+35us
```

The thread ran 27 µs after `pthread_create` and was in `Set()` at 35 µs.
`Set()`, which is lock, signal and unlock, took the full 60 s.

**Fix.** On `__WIIU__`, `CThreadEvent` is now backed by coreinit's native
`OSEvent` (`OSInitEvent`/`OSSignalEvent`/`OSResetEvent`/
`OSWaitEventWithTimeout`). That is the Win32-style event the `_WIN32` path
already uses, and Cemu does its whole check-and-sleep under the scheduler
lock. See the `HL2U:` comments in `tier0/threadtools.cpp` and `threadtools.h`.

tier0's events were the only condition-variable users in the port's own
code, and `pthread_cond_timedwait` is no longer linked. Fast mutexes on their
own are safe, because lock and unlock both take the same spinlock.

**One exposure remains**, and it is understood. libsupc++'s `guard.o`
(`__cxa_guard_acquire`/`__cxa_guard_release`, the code behind thread-safe
function-local statics) still waits with `pthread_cond_wait`, so it can still
reach `OSFastCond_Wait`. It only waits when two threads race to run the same
static's first initialisation. Under Cemu, that race could deadlock both
threads for good. No such hang has been seen. The fix, if one is ever
needed, is platform-layer `__cxa_guard_*` definitions that do not use a
condition variable.

**Measured** on the same Cemu with `background01 freeze`. Both images were
built from 21666a2, one without the fix and one with it, and the launches
alternated between them:

| Image | Launches | 60 s stalls | Permanent hangs |
|---|---|---|---|
| pre-fix | 30 | 10 | 2 |
| fixed | 30 | 0 | 0 |

A 30-launch run of the pre-fix image alone, partly during a build, stalled
0 times. The rate depends on host timing, so count many launches before
calling a change stall-neutral.

An in-process stress test did 50 000 create-thread / wait / `Set()`
handshakes per variant per launch, with a 200 ms timeout, over 3 launches:

| Variant | Handshakes | Lost wakeups |
|---|---|---|
| verbatim copy of the old pthread event | 150 000 | 464 |
| `OSEvent`-backed `CThreadEvent` | 150 000 | 0 |

Every lost wakeup had `Set()` blocked for the full timeout.

**If it comes back:** run `nm hl2u.elf | grep pthread_cond`. Today it should
show only `pthread_cond_wait` and `pthread_cond_broadcast`, both pulled in by
`guard.o`. Anything that adds another pthread or `std::condition_variable`
wait brings the race back under Cemu. Real hardware runs Nintendo's own coreinit, which
this was never tested on.

---

## 8. Shader toolchain (independent of the port)

The GPU has no runtime compiler, so shaders are assembled offline.

```sh
sh tools/latte-assembler/build.sh          # once
tools/bin/latte-assembler.exe assemble --align \
    --vsh shader.vsh --psh shader.psh out.gsh
```

Self-check against wut's sample shader, which ships next to a reference
`.gsh`. The installed `wut` package does **not** include its samples, so clone
the repo for this:

```sh
git clone --depth 1 https://github.com/devkitPro/wut.git /tmp/wut
S=/tmp/wut/samples/cmake/content

tools/bin/latte-assembler.exe assemble --align \
    --vsh $S/pos_col_shader.vsh --psh $S/pos_col_shader.psh /tmp/out.gsh
```

The generated Latte microcode should be byte-identical to
`$S/pos_col_shader.gsh`. The files differ in total size only because the
reference zero-pads each program block out to 256 bytes — compare the
`VertexShaderProgram` / `PixelShaderProgram` block payloads, not the whole
file. See `tools/latte-assembler/README.md` for the verification that was
already done.

---

## 9. Regression checks before committing

```sh
# stub header still matches the vendored interfaces
python tools/gen_shaderapi_stubs/gen_shaderapi_stubs.py --check

# clean build from scratch
rm -rf build && cmake -S . -B build -G "Unix Makefiles" \
    -DCMAKE_TOOLCHAIN_FILE=tools/wiiu_toolchain.cmake -DCMAKE_BUILD_TYPE=Release
cmake --build build -j8

# no duplicate interface registrations, no undefined symbols
powerpc-eabi-nm -C build/engine_port/hl2u.elf | grep '_reg$' | sort
powerpc-eabi-nm -C -u build/engine_port/hl2u.elf
```

### The game modules' symbol boundary

Applies to any tree that builds the game modules (see docs/ENGINE_BRINGUP.md
§3.5, §2.5 and §2.6). `hl2u` links the localised module objects in every
configuration since §9.13, and the `build_full` paths below are from the
`-DHL2U_FULL_ENGINE=ON` tree, which now only adds the link probe and the
soundsystem. `game/client` and `game/server` are two different
programs that share source text, and the only thing keeping their 1789
identically spelled symbols apart is that each archive is partially linked
and then localised against an exports file. `nilusr_datacache`,
`nilusr_studiorender` and `nilusr_vphysics` (§2.6) are localised the exact
same way, against their own exports files. Nothing about any of this is
visible in a successful build: if the localisation silently stops working —
an objcopy flag that no longer means what it did, an exports file that ends
up with no parsable names in it (binutils ignores `--keep-global-symbols`
outright when the list is empty), a target that gets linked as an archive
again — the build still succeeds and the collisions come back as whichever
definition the linker happened to see first.

So check the boundary directly. For each of `nilusr_game_client`,
`nilusr_game_server`, `nilusr_datacache`, `nilusr_studiorender` and
`nilusr_vphysics`:

```sh
powerpc-eabi-nm --extern-only --defined-only build_full/engine_port/<name>_module.o \
    | awk '$2 ~ /^[TDBR]$/'
```

**It must print nothing that `engine_port/linkprobe/<name>_exports.txt` does
not list.** All five exports files are empty of real names today, so all
five commands must print nothing at all.

One more module object, `nilusr_datacache_hl2u_module.o`, is the one hl2u
links (in every configuration since docs/ENGINE_BRINGUP.md §9.8; build it in
`build/` too). It is `nilusr_datacache` localised against
`nilusr_datacache_hl2u_exports.txt`, which lists five names on purpose - the
`studiohdr_t`/`virtualgroup_t` methods nothing else in hl2u defines until
`nilusr_engine` is linked. The same command must print exactly those five
and nothing else.

The `awk` filter is not optional, and dropping it produces a check that
fails on every single run regardless of whether the boundary holds:
measured directly, `nilusr_game_client_module.o` alone prints 8057 defined
externals with no filter (4465 `W` + 3592 `V`, zero `T`/`D`/`B`/`R`), and
`nilusr_datacache_module.o` prints 175 (102 `W` + 73 `V`) the same way.
These are weak/COMDAT symbols — template instantiations, RTTI, vtables for
classes with no out-of-line key function — and `objcopy
--keep-global-symbols` does not touch them (docs/ENGINE_BRINGUP.md §2.6:
localising them anyway is exactly what broke cross-module COMDAT folding
the first time this was tried, so as of §2.6 it deliberately does not).
Each module gets its own copy of each one, the same way it would as a
separate DLL on PC, and route A's spike already measured the client
archive's own count of these (~8019, in docs/ENGINE_BRINGUP.md §3.5) and
called them un-exportable in that dynamic-module design too. A weak/COMDAT
symbol showing up in the unfiltered listing is expected and is not a
boundary leak; the type column (`nm`'s second field: `T`/`D`/`B`/`R` are
strong and externally binding, `W`/`V` are weak and yield to a strong
definition elsewhere without ever causing a link error) is what actually
distinguishes a real export from routine vague linkage, and the pass
criterion above is stated in exactly those terms.

A **strong** name appearing here is not necessarily a bug, but it is always
a change of boundary: add it to the exports file with a comment saying which
module needs it and why nothing else can provide it, or find the shared
`public/` source that should have been compiled once instead — that is what
every export measured so far has turned out to be.

### Interface version-string collisions

See docs/ENGINE_BRINGUP.md §3.4. `EXPOSE_SINGLE_INTERFACE_GLOBALVAR` and
`EXPOSE_INTERFACE` each create a file-local static `InterfaceReg` whose
constructor registers a `(version string, factory)` pair on one process-wide
list (there is only one `tier1/interface.cpp` in this image, so only one
`InterfaceReg::s_pInterfaceRegs` — see README.md's porting notes). If two
translation units register the *same* version string, `CreateInterface`
silently returns whichever constructor ran first, decided by static-init
order rather than by which module actually asked. This is the one failure in
this section that a passing build cannot rule out: the `InterfaceReg`
objects are file-local statics, so there are no duplicate *symbols*, and the
`powerpc-eabi-nm ... | grep '_reg$'` check two commands up the file — which
lists registration symbols — does not catch it either, because those symbol
names are unique per translation unit even when the *string arguments* they
register collide. The build links, the binary runs, and an interface
silently resolves to the wrong implementation.

```sh
python tools/interface_audit.py build/engine_port/hl2u.elf
python tools/interface_audit.py build_full/engine_port/hl2u.elf  # if it exists
```

**A pass prints `interface_audit: PASS` and exits 0.** A failure prints
`interface_audit: FAIL` and, for each colliding version string, both
registrants — the file (or archive member) and the enclosing function or
section — and exits 1.

On a `-DHL2U_FULL_ENGINE=ON` tree, also check the archives that get
`--whole-archive`d onto `hl2u`'s link line before they are actually linked,
since a whole-archived library contributes every member regardless of
whether anything references it by symbol:

```sh
python tools/interface_audit.py build_full/engine_port/lib{hl2u_platform,nilusr_soundemitter,nilusr_filesystem,nilusr_materialsystem,nilusr_shaderapiwiiu,nilusr_shaderwiiu,nilusr_vstdlib,nilusr_vgui2,nilusr_vguimatsurface,nilusr_gameui,nilusr_engine}.a
```

This does not by itself prove `hl2u.elf` is clean: a version string can
collide between one of these archives and an object that is not itself
whole-archived (the port's own `src/engine/*.o`, or `nilusr_engine_bootstrap`
— see docs/ENGINE_BRINGUP.md §3.4's table), and such a collision will not
show up until that combination is actually on `hl2u`'s link line. Running the
tool against `hl2u.elf` once that link line exists is what closes the gap;
until then, list the specific objects on both sides of a suspected collision
(as docs/ENGINE_BRINGUP.md §3.4 does) as extra arguments.

Also check `nilusr_game_client`/`nilusr_game_server` directly once
`hl2u_linkprobe` (or anything else) links them. They are not on the
`--whole-archive` list above — §2.6/§3.5 turned each into a partial-linked,
localised `_module.o` instead of a raw archive — but that only hides their
symbols from the *linker*, not their string registrations from each other:

```sh
python tools/interface_audit.py build_full/engine_port/nilusr_game_client_module.o \
                                 build_full/engine_port/nilusr_game_server_module.o
```

docs/ENGINE_BRINGUP.md §3.6 worked this exact case: `game/shared` files
compiled once per module (`GAME_DLL`/`CLIENT_DLL`), or a client file and a
server file that happen to share a version string by design, register the
same string twice with no module boundary to separate them, the same way
§3.1's 1789 *symbols* did before B2 — except `InterfaceReg`'s registration
list has no B2, because it is a runtime list operation, not a link-time
symbol, and localising a module's symbols does nothing to what its static
constructors push onto the one shared `s_pInterfaceRegs`. The fix that
landed for `GameMovement001` (`hl_gamemovement.cpp`) and `IEffects001`
(`EffectsServer.cpp`/`EffectsClient.cpp`) suffixes the registered string
per module — `"_client"`/`"_server"`, gated the same way the rest of
`game/shared` already gates on `CLIENT_DLL` — rather than touching
`EXPOSE_SINGLE_INTERFACE_GLOBALVAR` itself, which stays plain for every
interface a real module boundary looks up by its canonical name. The next
collision of this exact shape gets the same four-line treatment at its own
registration site; see §3.6 for the options that were rejected and why.

**`ServerGameTags001` used to be a standing exception here; it no longer
is.** `game/server/gameinterface.h` called `EXPOSE_SINGLE_INTERFACE` at file
scope in a *header* rather than in `gameinterface.cpp`, so every one of the
eight `game/server` translation units that includes it compiled its own
copy — real, verified two independent ways in §3.6 (the linked EXEC scan and
the unlinked-archive REL scan agreed on all eight object files), and already
true per-DLL on PC, not something the single-image build introduced. A
`FAIL` that is always `FAIL` for a known reason has no teeth — it trains
whoever runs this check to skim past the output, which is how the next real
collision gets missed — so it was fixed rather than left standing: the
`EXPOSE_SINGLE_INTERFACE(...)` line moved to `gameinterface.cpp`, next to
`CServerGameTags::GetTaggedConVarList`, leaving the class declaration (which
nothing outside those two files ever referenced) in the header. Both example
commands above — `hl2u_linkprobe.elf` and the two `_module.o` files together
— now print `interface_audit: PASS`. If either fails again, that is a new
collision, not this one recurring; see docs/ENGINE_BRINGUP.md §3.6 for the
full before/after and why the fix was safe to make (nothing else in the
vendored tree names `CServerGameTags`, and the engine's own lookup —
`engine/sys_dll.cpp:1201` — only ever used the abstract interface and the
version string, never the concrete class).
