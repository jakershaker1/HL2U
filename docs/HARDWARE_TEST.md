# Running HL2U on a real Wii U

How to put a build on the console, drive and watch it from the PC, and
measure it. The console (Aroma) is the main test target now: the engine path
runs the whole bench tour on it, and the remote debug kit (section 9) and a
USB capture card on the TV output (9.5-9.6) mean nobody has to touch it. See
[TESTING.md](TESTING.md) for Cemu.

## 1. Stage the card image (on the PC)

```sh
sh tools/stage_hardware.sh                      # boots to the main menu (Steam drop-in layout)
sh tools/stage_hardware.sh d1_trainstation_02   # or boots that map
sh tools/stage_hardware.sh --flat               # legacy flat layout
```

This builds `$STAGE` (about 2.2 GB; defaults to `$HOME/hl2u_sd_stage`, override
with `STAGE=...`), mirroring the SD root. It reads the Steam HL2 folder
(`STEAM`; never changes it) and prefers `build_hw/engine_port/hl2u.wuhb`
(falling back to `build/engine_port/hl2u.wuhb`), copying `hl2/` and `platform/`
into `wiiu/hl2u/hl2/` and `wiiu/hl2u/platform/` (or flat with `--flat`). At
first boot HL2U automatically creates `sd:/wiiu/hl2u/user/` with its own
`gameinfo.txt`, `resource/OptionsSubWiiU.res`, `cfg/`, `save/`, and `sound/`
caches so the Steam folders stay untouched.

## 2. Copy to the SD card

1. Use an SD card with at least 4 GB free, FAT32 or exFAT (FAT32 is fine; the
   largest file is about 134 MB).
2. Copy the **contents** of the stage folder onto the card root, so you get
   `sd:/wiiu/apps/hl2u.wuhb` and `sd:/wiiu/hl2u/...`. Merge with the existing
   `wiiu` folder; do not replace it.
3. Expect the copy to take a while; verify the card finishes ejecting cleanly.

## 3. Launch

1. Boot the console into Aroma and open the Aroma home menu.
2. Choose **HL2U** (the `.wuhb`) from the homebrew list.
3. Optional but recommended: start `udplogserver` on a PC on the same network
   before launching (see section 7).

## 4. What to expect

- Level loads show Valve's "LOADING..." dialog with a moving bar (RENDERER.md
  §15); HOME works during a load. The game mounts a lot of VPK data from the
  card, so SD speed matters.
- With no `hl2u_map.txt` (or `hl2u_map.txt` containing `engine`), HL2U boots
  Valve's engine straight to the Half-Life 2 main menu; with a map name first
  (`d1_trainstation_02`) it boots that map.
- On first run in Steam drop-in mode the engine writes only inside
  `sd:/wiiu/hl2u/user/` (`cfg/config.cfg`, `videoconfig_wiiu.cfg`,
  `modelsounds.cache`, `*.sound.cache`, saves) plus `sd:/wiiu/hl2u/steam_appid.txt`.

## 5. Changing maps

Edit `sd:/wiiu/hl2u/hl2u_map.txt` (one line, no BOM, LF), e.g.:

```
d1_trainstation_02 engine
```

Maps are the names in `sd:/wiiu/hl2u/maps/` without `.bsp`. Keep the word
`engine`. Start of the game, `d1_trainstation_01`, has a long intro. To
re-stage, run the script with the map name as its argument, or edit the file
on the card directly.

## 5a. Debug overlay (read numbers off the TV)

Add the word `debug` to `hl2u_map.txt` (`d1_trainstation_02 engine debug`) and
a small text block appears in the TV's top-right corner once a map is running,
refreshed four times a second. It is also the ConVar `hl2u_debug_overlay`
(0 off, 1 compact, 2 full), so the console or the Options tab can change it.
The GamePad is not drawn on. Off costs one integer compare.

| Line | Meaning |
|------|---------|
| `60.1 fps  16.6 ms avg  19.3 ms worst` | frame rate, mean and worst frame over the last second |
| `draws 78  prims 8070` | GX2 draw calls and primitives per frame (full: also `tex` and `rt`, live texture and render-target MB the backend holds) |
| `MEM2 free 452/1002 MB  big 452` | the block malloc grows into: free, total, largest free block |
| `<map>  x y z` | map and camera position |
| `build 70823aa5` | commit the image was built from (stamped at build time, `engine_port/gitrev.cmake`) |

Mode 2 adds: the engine's own CPU split (`host_speeds 2`: input, server, client,
render, sound, cl_dll, exec in ms), `malloc used/free/arena`, MEM1 and the
foreground bucket, the overlay's own cost, and every watched ConVar that is off
its default (`set:`).

`MEM2 free` is not the coreinit base heap: wut hands that heap to malloc as one
block, so `MEMGetTotalFreeSizeForExpHeap` on it reads 0 forever. The overlay
reads the block's remaining headroom plus newlib's free chunks instead
(`wiiu::getMemoryStats`, `platform_wiiu.cpp`). MEM1 and the foreground bucket
read 0 free under Cemu; the engine has no memory statistics of its own on this
platform (`g_pMemAlloc->GlobalMemoryStatus` returns nothing off the Xbox 360).

Cost, measured under Cemu by timing `CEngineVGui::Paint` with the overlay off
and on, alternating every ten seconds on d1_trainstation_02: compact adds about
0.17 ms per frame, full about 0.41 ms (most of that is vgui drawing the text;
the overlay's own code averages 0.03 ms, with a 0.5 ms refresh frame four times
a second). Cemu's CPU is not the console's, so treat these as a floor and
read the `overlay` figure in mode 2 on the console.

## 6. Checklist (note result and rough fps for each)

1. Boots from Aroma without a black-screen hang; time to first frame.
2. No crash or return to the Wii U menu during load.
3. Main menu or map appears on the TV; image is correct (720p scaled), not
   scrambled or tinted.
4. Sky, world textures and lighting look like the Cemu run.
5. Pro Controller / GamePad sticks: move and look both work, sane sensitivity.
6. GamePad buttons: jump, use, fire, crouch, sprint, weapon switch.
7. GamePad screen shows the weapon panel; tap it to select a weapon; touch
   response and mapping are correct.
8. Sound effects play, with no stutter or crackle.
9. Music and voice-over play (the train station announcements and Breen).
10. Train ride intro (if you start at `d1_trainstation_01`): the train ride
    plays through to the station.
11. Flashlight (F key equivalent): cone, brightness and sprint battery.
12. Subtitles/captions appear when enabled and are readable.
13. Frame rate feels: smooth, or what range? Does it drop in outdoor areas?
14. Models: NPCs animate (citizens, Combine), no stretched or invisible meshes.
15. Play 10 minutes: any crash, freeze, memory error, or save/load failure?

## 7. Getting logs back

OSReport is invisible on hardware without a debugger. The port also sends its
log over UDP broadcast on port 4405 (`WHBLogUdpInit`, in
`engine_port/platform/wiiu/platform_wiiu.cpp`). On a PC on the same LAN, before
launching:

```sh
/opt/devkitpro/tools/bin/udplogserver.exe
```

The SD card also gets the log: `sd:/wiiu/hl2u/hl2u_log.txt` (the previous
run's is `hl2u_log_prev.txt`), pushed to the card every few lines and at once
for breadcrumb, watchdog and crash lines. In `HL2U_HW_RELEASE` builds,
continuous `hl2u_log.txt` writing is opt-in (add `sdlog`, `rcon`, or `debug` to
`hl2u_map.txt`), while any crash or watchdog hang always writes
`sd:/wiiu/hl2u/hl2u_crash.txt`. To drive and watch a running game from the PC,
see section 9.

## 8. Hardware facts and open problems

Things the console does that Cemu does not show:

- **The default thread must never change cores.** The app's default thread
  (core 1, the engine's main thread) calling `OSSetThreadAffinity` on itself
  froze the whole console 3 times out of 3; a thread the app created does not
  move at all (it stays on its creation core). Decide a thread's core when it
  is created. `wiiu::moveCurrentThreadToCore` and tier0's `ThreadSetAffinity`
  refuse the default thread (RENDERER.md §13 "withdrawn", §16).
- **`mat_vsync 0` freezes the console** within seconds to minutes (3 of 3
  runs; whole-console, no watchdog report). Vsync is forced on
  (`SyncVSyncState`); keep it on in every test.
- **An uncaught C++ exception froze the whole console**: `std::terminate`
  -> `abort()` halts everything. The debug kit now catches `std::terminate`
  (crash report, emergency exit). The d2_prison_06 load freezes of 2026-12-10
  (§10.1) were this: a `.phy` header bitfield read wrong on big-endian GCC
  gave `VCollideLoad` a garbage size and `new[]` threw `bad_alloc` (fixed in
  1183beb7).
- **Whole-console freezes in game: core 1 stops taking interrupts**
  (2026-12-12 hang hunt; cause not yet fixed). A turn soak
  (`tools/bench/make_turnsoak.py`, a `setang` every 1.5 s) reproduces it in
  16 s to 12 min on d2_coast_08. The watchdog's raw hang dump (`HL2U: hd:`
  lines over their own UDP socket, debugkit_wiiu.cpp) shows, in five hangs:
  - the GPU idle (submitted == retired timestamps);
  - the main thread RUNNING, its saved context at an unrelated spot each time
    (`PackEntities_NetworkBackDoor`, a VPK `strlen`, a kernel call in the
    SD log's `fflush`, a GX2 trampoline, `HL2U_ConFlushDeferred`);
  - **no thread on core 1 waking at all** for the 18 s of dumps: not
    `{SYS AX IST}` (about 900 wakes/s normally - the audio stops too), not
    the core-1 alarm, heartbeat, IPC or `TCLInterrupt` threads;
  - no port-owned interrupts-off region open on core 1 (the wrapped
    `OSUninterruptibleSpinLock_*` / `OSDisableInterrupts` record, depth 0).

  So core 1 dies inside OS or driver interrupt-level code within about 1 ms
  of wherever the main thread happened to be. That is the same family as the
  other core-1 freezes in this list (`mat_vsync 0`, the default thread
  changing cores). Everything else then degrades: anything that needs core 1
  or a card request issued from it hangs (the watchdog's report, rcon, FTP a
  minute later); ping still answers; Cemu never shows it.

  Ruled out: the SD log (a `nosdlog` run hung too), `htm`, the four §10.3
  fixes, the GPU pipeline's flip-wait timeout (never logged), and the GPU
  pipeline itself: with `hl2u_gpu_pipeline 0` the same soak hung 17 s into
  the turns (about 40 s in game), with the same signature (every core-1
  thread's wake count frozen, interrupts-off depth 0).

  Bisect start: build ee0481d (2026-11-07, 93 commits before the hang hunt)
  ran the same kind of turn soak on d2_coast_08 for 40 minutes with no hang
  (1440 turns, vsync on). Its cmdscript holds only 256 lines, so each line
  every 10 s issued six `setang` turns 45 frames apart instead of one turn
  every 1.5 s. HEAD hangs on this soak within 16 s to 12 min, so the freeze
  is a regression inside ee0481d..HEAD. Not in ee0481d: the threaded mixer
  (`snd_mix_async`, a7e6d4f0), `hl2u_gpu_pipeline`, the GX2 core guard and
  core-move work, `htm`, the perf log and GPU timestamps, and the watchdog's
  core-1 snapshot. The pipeline, `htm` and the SD log are already ruled out.

  Mixer A/B: HEAD with `snd_mix_async 0` (Valve's synchronous mixing on the
  main thread; everything else default, pipeline on, `htm` off) ran the full
  hs_p0-style soak, 20 minutes on d2_coast_08 then 20 on d3_c17_01, 1600 turns,
  with no hang (59.9 and 58.5 fps; snd 0.7-1.1 ms per frame on the main
  thread against 0.1-0.2 ms with the thread). With the mixer thread on, the
  same soak hung six times out of six. The threaded mixer (a7e6d4f0, its own
  thread on core 0, `hl2u_snd_mix_core`) is the trigger. How it stops core 1's
  interrupts is not yet known: in steady state the Wii U device makes no AX
  calls from that thread (it writes the rings and DCFlushRange's them; AX
  voices are only touched in Init, Pause/UnPause and FreeAll), so the next
  A/B was the same soak with the thread on core 2 (`hl2u_snd_mix_core 2`,
  thread re-created there by toggling `snd_mix_async`): it hung after 1077 s
  on d2_coast_08 with the same signature (AX IST wakes frozen at 757171,
  interrupts-off depth 0 on core 1). The thread's core does not matter;
  having the mixer on its own thread does.
  **Fix:** `snd_mix_async` now defaults to 0 (mixing on the main thread,
  0.6-0.9 ms per frame). Why the mixer thread kills core 1 is still open.
- **The turn soak repeated on 2026-12-24** (d1d5d446 plus the VPK read-cache and
  button-prompt port, hardware release build, `snd_mix_async 0`): 20 minutes on
  d2_coast_08 then 20 on d3_c17_01, 1600 turns, no hang (59.9 and 58.4 fps
  average).
- **The core-1 freeze is still there with `snd_mix_async 0`** (Portal,
  testchmb_a_01, build d00d18ef, 2026-12-27). A scripted soak (portals opening
  on the map's own timer, a `setpos`/`setang` every 3 s from 135 s) froze three
  runs out of three:

  | Run | SD log | GamePad portal views | Froze |
  |-----|--------|----------------------|-------|
  | 1 | on | on from 75 s | 339 s, dump |
  | 2 | off | on from 75 s | about 97 s, dump |
  | 3 | off | off | about 6 s, no dump |

  Both dumps have the signature above (every core-1 thread's wake count
  frozen, GPU idle, interrupts-off depth 0), the main thread once in the SD
  log's `fflush` and once while rendering. Run 3 sent nothing; ping answered,
  FTP did not. So the mixer thread is not the only trigger, and neither the SD
  log nor the GamePad views are needed. Cause still open.
- **It is not only core 1: a fourth run killed core 2** (build c133a451, with
  the `stwcx.` fix below, SD log off, GamePad views still off, 2026-12-27). It
  froze about 120 frames into the map, before the soak's first move. In the
  dump all 16 core-2 threads have frozen wake counts, core 1's keep
  counting (AX IST, alarms, heartbeat), the GPU is idle and the
  interrupts-off depth is 0. The main thread is only a victim: it waits in
  `CAsyncWavDataCache::GetDataPointer` -> `AsyncRelease` for a job's mutex
  held by an engine thread on core 2, whose file read had just been handed to
  Aroma's `ContentRedirection IO Thread 2` (state running, also on core 2). So
  look for something that can stop any core, not for a core-1 interrupt
  source. One dump: the file read may be a coincidence.
  **A/B with file calls on core 0:** the word `fscore0` in `hl2u_map.txt` runs every
  file call on one core-0 thread (`platform/wiiu/fs_core_wiiu.cpp`), so that
  neither the plugin nor the file system IPC works for the game on cores 1 and
  2. The perf line then ends in `fs0 <calls> off <n> max <ms>` (`off` must be 0)
  and the hang dump has a `fscore0:` line. In Cemu, load, level change, save,
  load and quit work with it; start to in game took 23.5 s against 15.0 s
  without (one run each, the `fscore0` run first). Off by default.
  Result (build b35b2a94, SD log off, views on from 75 s, 2026-12-27): froze
  after about 91 s in the map, 46,270 file calls, none off core 0. No dump, as
  in run 3; ping answered. So game file calls on cores 1 and 2 are not needed
  for the freeze. Which core died is unknown: the watchdog runs on core 0, so
  no dump could mean core 0, and file calls on core 0 are not cleared.
- **Portal soaks without a freeze: diagnostics off** (same build and
  soak, `nosdlog nowatchdog nocrashhandler`, `hl2u_perflog 0`, 2026-12-27): the
  full 600 s, after five freezes out of five within 339 s. So the watchdog
  thread, the crash handler's exception callbacks, or the perf log with its
  GPU timestamps (all on by default, release builds too) is the likely trigger.
  A repeat was clean for 600 s too. With only the perf log (and its GPU
  timestamps) back on: clean for 600 s, 29.2 fps average, and the
  same session then stood still without a freeze (about 50 min in all). With the
  watchdog back on as well (`nosdlog nocrashhandler`): clean for 600 s, 29.5 fps
  average. Each of these two is one run.
- **Late freeze with the crash handler off:** that watchdog session was left
  standing still and froze about 2 hours after it started (frame 222,506, core 1,
  GPU idle, interrupts-off depth 0). So the crash handler is not needed for the
  freeze, and a clean 600 s only shows that it became rarer. Either diagnostic may
  still make it more frequent: the five freezes with both on came within 339 s.
- **Crash handler on, watchdog off** (`nosdlog nowatchdog`, 2026-12-28): log
  silent after 228 s in the map, ping answers, FTP dead. No dump (no watchdog).
  So with the crash handler on it froze in 6 runs of 6, all within 339 s; with it
  off, 4 runs of 600 s were clean and one of those sessions froze after 2 hours.
  The handler seems to make the freeze much more frequent, without the watchdog;
  why, and the underlying cause, are not known.
- **Everything on, clean** (build 36300969, `nosdlog`, watchdog and crash handler
  on, 2026-12-28): 600 s, 29.3 fps, and the exception callback was not entered
  once. So a run with the handler on can be clean too (now 6 freezes in 7), and
  the build differs from the ones that froze. What the callback did in a run that
  froze is still unknown: 36300969 is the first build that records it
  (`hd: exc` lines).
- **Same build and setup, froze after 849 s** (2026-12-28). Core 1, GPU idle,
  interrupts-off depth 0, and `exc: handler entered 0 times`: our exception
  callback is not what stops the core.
- **The core-1 freezes land on a log line.** With the dump addresses matched
  against the exact CI images: the late freeze was inside `HL2U_PerfLog`
  (`V_snprintf`), the 849 s one in the text formatter with the 2 s perf line due,
  the second soak in the VGUI paint right before it with the perf line due, and
  the first soak a few ms after an SD log write. The perf line due never
  reached the PC. WHBLog's first sink was `OSReport`, which goes into the system
  kernel, before the UDP one. That makes `OSReport` the suspect, **not proven**.
  The core-2 freeze and the runs without a dump are not explained by this yet.
- **`OSReport` is off in hardware release builds** since then (nothing shows it on
  a retail console); the word `cafelog` in `hl2u_map.txt` turns it back on. Crumbs
  `LgC0`/`LgC1` (OSReport) and `LgU0`/`LgU1` (UDP `sendto`) in the hang dump tell
  which sink a line was in. `hl2u_logstress N` writes N lines per frame in a map.
  Test: `hl2u_logstress 10` for five minutes with and without `cafelog`.
  **Result: `OSReport` cleared** (build 941ce0b7, `nosdlog cafelog`, watchdog and
  crash handler on, 2026-12-28): 62,250 stress lines in 280 s through `OSReport`
  and UDP, no freeze. The stress lines are shorter than a perf line.
- **Next: the perf log itself.** `hl2u_perflog_ms 0` makes the whole
  `HL2U_PerfLog` run every frame instead of every 2 s, and the crumbs
  `PLg0`..`PLg3` show how far it got.
  **Result: clean** (build e844a54e, watchdog, crash handler and `cafelog` on,
  2026-12-28): 7,873 perf lines in 280 s, no freeze; the 941ce0b7 session before
  it also ran 42 minutes more without one. So neither log volume nor the perf
  code run often is enough. The builds from 36300969 on froze once in about
  80 minutes with the crash handler on; the earlier ones 6 times in 6, within
  339 s.
- **Old build, only the perf log off: clean** (b35b2a94, `nosdlog`, watchdog and
  crash handler on, `hl2u_perflog 0`, 2026-12-28): 600 s. One run. The ConVar
  also gates two GPU timestamps per frame (`GX2SampleTopGPUCycle` /
  `GX2SampleBottomGPUCycle`, `gx2_frame.cpp` `IssueSample`), which neither
  stress test sped up. Next: the same build with the perf log on as a control,
  then a copy with one instruction patched so that only the timestamps are off
  (their buffer's `memalign` fails and `FrameBegin` skips them).
  **The control was clean too** (perf log on, 600 s, 29.2 fps), so that A/B says
  nothing about the perf log or the timestamps.
- **Confounder: first start after power-on.** Rebuilt from the test order: all six
  freezes within 339 s were the first start of the game after the console was
  switched on. First starts: 6 quick freezes in 9 (clean: one with the
  diagnostics off, and builds 36300969 and 941ce0b7). Later starts in the same
  power-on: 7 runs, none froze within 600 s (two froze later, after 849 s and
  about 2 h). Every earlier A/B here mixed the two, the crash-handler one
  included. **From now on, compare first starts only.** Next: b35b2a94 with
  everything on, straight after a power-off.
  **Result: clean** (600 s, 29.4 fps), so a first start is not a dependable
  trigger either (6 in 10).
- **Where this stands (2026-12-28, end of day): cause unknown, not reproducible on
  demand.** All six quick freezes were on 2026-12-27; since then one in about
  2.5 hours of soaks (849 s), and b35b2a94, which froze twice then, was clean
  three times. PC traffic to the console and the start-up logs do not differ
  between frozen and clean runs. Cleared: `OSReport`, log volume, the perf text.
  Not cleared: the GPU timestamps, the crash handler (its A/B was confounded).
  Keep the watchdog on: the next freeze's dump now has crumbs for the log sinks
  and the perf log, and the exception-callback record.
- **Espresso erratum: `stwcx.` needs a `dcbst` right before it.** coreinit's
  `OS*Atomic` functions do that; GCC's `__sync_*`/`__atomic_*` builtins do not,
  and the image at d00d18ef had 52 bare ones (`HL2U_Crumb` and the USB input
  poll run every frame). `engine_port/platform/wiiu/espresso_stwcx.s` makes the
  assembler add it to everything we compile, and `tools/check_stwcx.py <elf>`
  checks the linked image. It does not cure the freeze: the first run with it
  (the fourth run above) froze too.
- **SD load times and the VPK read cache.** With 32 lines of 128 KB and no
  per-line MD5 (`vpklib/packedstore.h`) instead of 4 x 1 MB, against the
  2026-12-14 build, two runs each (the second level change of that build only
  once): engine start to in game on d1_canals_01 101 s -> 68 s; level change
  to d1_canals_02 26 s -> 12 s.
- **Memory.** About 430 MiB is malloc'd on `hl2u_testmap` on both the console
  and Cemu, and an in-session map reload keeps it flat. Over long sessions
  with several level changes MEM2 fragments (the largest free block fell from
  about 186 MB to about 93-105 MB); nothing has run out yet, but watch the
  `HL2U: memlog` line in long runs.
- **Screen dimming and auto power-off** would turn the TV dark after about
  3.5 minutes and power the console off in a remote-driven run (no pad
  input). They are held off only on test runs: `hl2u_map.txt` with a
  `cmdscript`, a `padscript` or the word `nodim` (`wiiu::holdPowerForTestRun`,
  src/main.cpp); the exit restores what was turned off. Normal play keeps the
  user's settings.
- The Cemu workarounds in [BUILD.md](BUILD.md) (`-fno-gcse` and friends, the
  `realloc` wrap) run on hardware without known harm.

## 9. Remote debug kit (a PC session drives the console)

Everything here runs from a shell on the PC; nobody has to touch the console
once HL2U is running. Console side: `engine_port/platform/wiiu/debugkit_wiiu.cpp`
(remote console, watchdog, crash handler), `screenshot_wiiu.cpp` and
`engine_port/src/engine/remote_debug.cpp` (the console commands). PC side:
`tools/hw_*.py`, `tools/hw_run.sh`. The console's address comes from
`HL2U_WIIU` (default 192.168.1.26), the
FTP login from `HL2U_FTP_USER` (`user:password`, default `anonymous:`) and the
UDP log file from `HL2U_UDPLOG` (default `build/hw_kit/wiiu_udp.log`).
udplogserver must be running, writing to that file, for `hw_run.sh` to show the
log.

| Tool | What it does |
|------|--------------|
| `sh tools/hw_run.sh [--map "d1_trainstation_02 engine"] [--tail S] [--until RE]` | Sends `build/engine_port/hl2u.wuhb` and follows the UDP log (builds nothing) |
| `sh tools/hw_run.sh --restore-map` | Puts back the map line `--map` saved the first time |
| `python tools/hw_cmd.py "sv_cheats 1" "noclip" [--wait S] [--until RE]` | Runs console commands, prints what the game logs |
| `python tools/hw_cmd.py "!status"` | Heartbeat age, frame count, watchdog state, GPU timestamps |
| `python tools/hw_shot.py [name] [--tv\|--drc] [--out DIR]` | TV and GamePad screenshots, streamed back mid-game, saved as .tga + .png |
| `python tools/hw_shot.py name --ftp` | The game is not running: fetch `sd:/wiiu/hl2u/screenshots/name_*.tga` |
| `python tools/hw_symbolize.py hl2u_log.txt [--elf ...]` | Hang/crash report addresses -> function, file:line |

### 9.1 Getting a build onto the console (`hw_run.sh`)

It picks the first way in that works:

1. **rcon** - HL2U is already running (TCP 4406 answers). The bundle goes to
   `sd:/wiiu/hl2u/hl2u_next.wuhb` over the remote console (`!put`), the map
   line to `sd:/wiiu/hl2u/hl2u_map.txt` the same way, then `!launch` leaves
   through Aroma's RPX loader (`RL_LaunchHomebrew`) into the new bundle.
   `sd:/wiiu/apps/hl2u.wuhb`, the copy the HOME menu starts, is not changed:
   the next launch from the menu runs the old build.
2. **wiiload** - the console is at the menu (FTP answers) and
   `wiiload.wps` is in Aroma's plugins. devkitPro's `wiiload` sends the
   bundle; the plugin stores it as `sd:/wiiu/apps/wiiload1.tmp` (its own
   temporary file) and starts it. Arguments are not passed to the app (the
   plugin launches with the path only), so the map comes from
   `hl2u_map.txt`: use `--map`, which writes it over FTP first. **Never test
   port 4299 with a bare connect** (netcat, a socket probe): the plugin's
   receive loop spins forever on a peer that closes without sending, and it
   then accepts nothing until it is restarted by a reboot.
3. **ftp** - the console is at the menu without Wiiload: the bundle
   replaces `sd:/wiiu/apps/hl2u.wuhb` and someone has to start HL2U from the
   menu. After that, every later run can go through (1).

FTP (ftpiiu) only answers while the game is not running; the remote console
only while it is.

### 9.2 Remote console (TCP 4406)

Lines sent to the port are console commands, appended to the engine's
command buffer on the main thread (as if typed at the console); lines that
arrive before the engine is up wait in a queue. Every log line goes back to
every connected client, so a command's output arrives where it was sent.
Peers outside 10/8, 172.16/12, 192.168/16, 169.254/16 and 127/8 are refused.
The kit's own lines start with `!`: `!ping`, `!status`, `!shot`,
`!put <bytes> <path>` (files under `wiiu/hl2u/` only), `!launch <path>`,
`!quit` (the normal exit to the Wii U menu). In `HL2U_HW_RELEASE` builds the
remote console defaults to off (enable with `rcon` in `hl2u_map.txt` or
`hl2u_rcon 1`); in debug/Cemu builds it defaults to on (disable with `norcon`
in `hl2u_map.txt`, or `hl2u_rcon 0`).

### 9.3 Screenshots

`hl2u_screenshot [name] [tv|drc|both] [nosave] [nostream]` (or `!shot`)
copies the TV and/or GamePad colour buffer after the frame (GX2CopySurface to
a linear copy, GX2DrawDone, cache invalidate), writes
`sd:/wiiu/hl2u/screenshots/<name>_tv.tga` / `_drc.tga` and streams them to
the remote-console clients. Under Cemu the readback is impossible (render
targets never reach emulated memory); the console says so in the log and
`hw_shot.py` prints the reason.

### 9.4 Watchdog and crash handler

The main thread's heartbeat is every engine frame and every loading-screen
update. No heartbeat for `hl2u_watchdog` seconds (default 10):
`HL2U: watchdog: HANG` with the main thread's registers, its back chain (each
frame's saved LR, with `OSGetSymbolName`), the last 24 log lines and the GPU's
submitted/retired timestamps; a heartbeat afterwards logs `recovered` (a long
level load can do this - the watchdog also logs the longest gap it has seen).
Still none at `hl2u_watchdog_exit` seconds (default 30, 0 = never) *and*
the main thread has made no progress in that time (its wake count and CPU
time, or else its stack, are unchanged): the normal exit sequence runs from a
thread on core 1 with the main thread suspended. A main thread that is busy
only logs `no heartbeat for N ms, but the main thread is still getting
somewhere`. During level loads the loading dialog is drawn, and the
heartbeat given, at least every `hl2u_loading_refresh_ms` (200) at each
progress update and load step (docs/RENDERER.md section 15); the gaps left
are single long steps (the world's physics collision), so a HANG report
during a load means one step that long.

The registers come from a snapshot thread on core 1 (the main thread's core),
not from `OSSuspendThread` on core 0: suspending a thread that is running on
another core only posts a request, which the main thread (cancel state
nonzero) never honours, so a watchdog that did that would block forever in
its first report on hardware (Cemu suspends at once). DSI/ISI/program exceptions log the same report under
`HL2U: crash:` and take the same way out, and so does `std::terminate` (an
uncaught C++ exception, which otherwise aborts and halts the whole console). Turn them off with `nowatchdog` /
`nocrashhandler` in `hl2u_map.txt`. Test them with `hl2u_debug_hang
<seconds>|forever` and `hl2u_debug_crash [dsi|isi|program]`.

Limits: if the GPU itself is hung the exit skips every GPU wait, but the OS
may still be unable to take the foreground back, and then only a power-cycle
helps. Under Cemu there are no exception callbacks (a crash becomes a hang the
watchdog reports) and no system menu (the exit ends the process after 5 s).

`tools/hw_symbolize.py` resolves the report with the build's `.elf`; it
corrects for an image loaded away from its link address using the report's
`HL2U: dbg: anchor` line. Use the `.elf` of the build that ran.

### 9.5 TV capture card (`tools/capture_tv.py`)

The console's HDMI out goes into a USB capture card on the PC (UGREEN 25773,
a DirectShow device). `tools/capture_tv.py` saves its frames as PNGs at a
fixed interval and prints each frame's mean brightness and its difference
from the previous frame, so a frozen or flat screen shows up in the text
output without opening the images. It needs OpenCV; keep it out of the system
Python:

```
python -m venv <scratch>/venv
<scratch>/venv/Scripts/pip install opencv-python
<scratch>/venv/Scripts/python tools/capture_tv.py --list
<scratch>/venv/Scripts/python tools/capture_tv.py --device 1 --every 0.5 --seconds 90 --out <dir>
```

`--list` probes DirectShow indices 0-5; on the dev PC the card is index 1
(2560x1440, a real picture) and indices 0 and 2 are virtual cameras that give
black frames. `HL2U_CAPTURE_DEVICE` sets the default index. One frame
(`--seconds 0`) is enough to see what a frozen console shows.

`tools/tv_viewer.py` is a live window on the same card (1080p60) with L/R
audio meters from the card's audio input (needs `sounddevice` and `numpy`
too). It survives the card being unplugged and replugged; keys `q` quit, `s`
save a PNG, `r` reopen the card, `c` calibration on/off. 60 fps needs
Windows' "allow multiple apps to use camera" off for the card, so only one
program can open it: the viewer then writes its newest frame about every
0.5 s to `%TEMP%\hl2u_tv_latest.png` (+ `.txt`), and `capture_tv.py` reads
that file when it cannot open the card itself.

**Colour path (2026-12-11).** The card always sends YUY2 4:2:2: it ignores an
MJPG request (MJPG and YUY2 measurements were identical), and OpenCV's own
YUY2 -> BGR conversion uses the BT.601 matrix, which shifts saturated colours
(console green 0,255,0 arrived as 23,255,12) and clips them. So
`capture_tv.py`, `tv_viewer.py` and `capture_calibrate.py` now read frames
through `tools/capture_io.py`: Media Foundation with `CAP_PROP_CONVERT_RGB 0`
gives the raw YUY2 bytes, which are decoded as BT.709 limited range
(16-235/16-240; that decode alone measured mean dE76 1.23, max 4.24 against
the console's colours, against 3.60/16.3 for BT.601). The decode keeps floats
until one final clip, and runs in 4 row bands on threads: about 6 ms per
1080p frame, so the viewer keeps up with 60 fps. MSMF hardware transforms
are switched off (`OPENCV_VIDEOIO_MSMF_ENABLE_HW_TRANSFORMS=0`, set by
`capture_io`), otherwise opening the card takes about 30 s instead of 1.5 s.
`--dshow` returns to OpenCV's DirectShow BGR. If `tools/capture_calibration.json`
exists (section 9.6), it is applied too, before the clip; `--no-calib` turns
that off (`c` toggles it in the viewer, whose status bar shows the path, the
card's fps and the window's). The viewer's shared-frame header now names the
path (`raw709`, `raw709+cal`, `dshow`).

The capture is how a frozen console is diagnosed: at a whole-console freeze
the card has shown the last game frame, a black frame (mean 0), or, hours
later, the dimmed Wii U Menu; never an error screen. It is also how the
loading-screen fix (docs/RENDERER.md section 15) was found: before it, the TV
held a flat dark colour (RGB about 23,27,30) for a whole load. To check a
load: capture it (`--every 0.5`) and expect the "LOADING..." dialog over the
menu background with the bar advancing.

### 9.6 Capture card calibration (`tools/colorbars_wiiu`, `tools/capture_calibrate.py`)

A tiny standalone Wii U app shows a fixed 1920x1080 test pattern on the TV
(colour bars at 75%/100%, 17 grey steps, a 0-255 ramp 7 px per value,
primaries/secondaries at 100/75/50/25%, near-black 0-20 and near-white
235-255 steps, a 1-px white border on the edge pixels, corner L markers and
numbered 8-px rulers along each edge, 1-px checker/line/red-blue-column
patches, and a "CAL V1" label). The layout is defined once, in
`tools/colorbars_wiiu/gen_pattern.py`, which writes `pattern_ops.h` (compiled
into the app) and `pattern.json` (read by the PC tool); both are committed.
The app paints the pattern on the CPU into a linear R8G8B8A8 surface once,
and every frame `GX2CopySurface`s it into WHB's TV colour buffer (same size
and format, no filtering, no sRGB), which WHB copies to the scan buffer.
It shares nothing with the HL2U build.

Build (devkitPro MSYS2 shell; its own build folder):

```
/c/devkitPro/msys2/usr/bin/bash.exe -lc 'cd <repo>/tools/colorbars_wiiu && mkdir -p build && cd build &&
    cmake .. -DCMAKE_TOOLCHAIN_FILE=$DEVKITPRO/cmake/WiiU.cmake && cmake --build .'
```

-> `tools/colorbars_wiiu/build/colorbars.wuhb` (and `.rpx`). Set the console's
TV resolution to 1080p first: at 720p/480p the app logs a warning and the
pattern is clipped, not scaled.

Launch (the console at the menu or running anything; `hw_run.sh --file` sends
any bundle):

```
sh tools/hw_run.sh --via wiiload --file tools/colorbars_wiiu/build/colorbars.wuhb --tail 20 --until 'colorbars: readback'
```

The UDP log should show `colorbars: TV scan mode 7 (1080p); TV colour/scan
buffer 1920x1080 format 0x1a ...` and `colorbars: readback: colour buffer
matches the pattern exactly` (the colour buffer copied back and compared with
the source). It stays up until HOME -> close, or until the next wiiload
launch (both are a ProcUI exit). Do not use `--via rcon` (that is HL2U's
remote console and would put the bundle in HL2U's folder).

The app also switches off the console's auto power-down and screen dimming
(`IMDisableAPD`, `IMDisableDim`, logged as `colorbars: auto power-down ...`)
and switches back on only what it switched off when it exits: the first run
sat for hours untouched and the Wii U powered itself off.

Calibrate (the same venv as 9.5; the card is opened through `capture_io`,
device 1, 1920x1080, 60 fps, raw YUY2 decoded as BT.709 into unclipped floats,
calibration not applied; `--dshow` measures OpenCV's DirectShow BGR instead.
If `tv_viewer.py` holds the card, its shared frame is used, at most 8 frames,
uint8; that is refused if the viewer shares calibrated frames: run it with
`--no-calib` or close it):

```
<venv>/python tools/capture_calibrate.py measure --frames 60     # -> build/capture_measurement.json (+ _avg.png)
<venv>/python tools/capture_calibrate.py fit                     # -> tools/capture_calibration.json
<venv>/python tools/capture_calibrate.py report                  # -> build/capture_report/report.txt, swatches.png
<venv>/python tools/capture_calibrate.py apply in.png out.png [--geometry]
<venv>/python tools/capture_calibrate.py selftest                # no hardware
```

`measure` reports the geometry first (scale, offset, pattern pixels cropped
per edge, whether each 1-px edge line is visible), then samples the inner 60%
of every patch. `fit` reports black/white levels and whether the capture is
limited (16-235) or full range (or full range crushed by a wrong expansion),
fits a 256-entry monotonic tone curve per channel from the grey steps and the
ramp, then a 3x3 matrix (fitted per output channel, ignoring channels at the
capture's min/max, which may be clipped), and lists dE76/RGB errors before and
after. Other scripts use `capture_calibrate.correct(frame_bgr, calib)` with
`calib = capture_calibrate.load_calib()` (exact, slow; it takes the float
decode too), or simply `capture_io.open_capture(1).read()`, which gives
calibrated uint8 frames at video rate.

What the calibration is: on top of the BT.709 decode, a monotonic tone curve
per channel (tabulated over captured codes -64..320, so values outside
0..255 are corrected rather than clipped) and a 3x3 matrix, applied before
the single clip. At video rate `capture_io` folds it into the decode's matrix
when the tone curves are within 0.5 code of straight lines (no extra cost);
otherwise it uses a 16-bit lookup table and a second transform (about 10 ms
instead of 6 per frame; ~50 fps in a no-signal test). It corrects levels,
gains, tone and colour crosstalk of large areas. It does not fix the card's
4:2:2 chroma: colour detail finer than 2 px (red/blue 1-px columns: 27%
contrast) stays smeared, and colour edges keep a 1-px fringe. Geometry is
not touched unless `--geometry` is asked for (the console run found the card
pixel-exact: scale 1.00001, offset 0, nothing cropped).

`selftest` renders the pattern as the app does (and, with `--c-raw`, checks
it against the app's C rasteriser built for the PC from
`colorbars_wiiu/src/test_pattern_draw.c`), applies synthetic card faults
(offset/overscan, gamma, a BT.709-decoded-as-BT.601 matrix, limited range,
noise, JPEG 4:2:0) and requires the geometry back within 0.3 px and every
unclipped patch within dE76 2 after correction. A fifth case encodes the
pattern to raw YUY2 (BT.709, 4:2:2, card gains and crosstalk, noise), decodes
it with `capture_io`, calibrates it, and checks that the video-rate path in
`Capture.read()` matches the exact correction (within 2 codes, mean 0.17).
2026-12-11: PASS, worst unclipped patch dE76 1.45 over the 4 synthetic
scenarios, 0.06 in the YUY2 one; C and Python renderers identical.

Live result (2026-12-11, console at 1080p, 60 frames, raw BT.709 path;
`tools/capture_calibration.json`): geometry pixel-exact (scale 1.00003,
offset -0.04 px, nothing cropped, all four edge lines seen); levels full
range, black 0.0, white 253.8; tone curves a straight line (gain 1.004,
within 0.53 code), so `capture_io` folds the calibration (FOLD_TOL is 1 code;
folding changed the patch dE76 by 0.02). All 80 patches: dE76 mean 1.24 / max
4.24 before, 0.57 / 2.30 after. The 36 saturated patches (a channel at 0 or
255): 2.49 / 4.24 -> 0.87 / 2.30; the 44 others: 0.21 / 0.52 -> 0.33 / 0.71.
What is left is not a per-channel curve or a 3x3: dark saturated colours
arrive about 4 codes low in their own channel (blue 0,0,64 as 0,1,60;
red 64,0,0 as 59,0,0) while greys are exact, a chroma nonlinearity in the
card. Rail censoring is off for raw measurements (nothing is clipped).
With calibration on, `Capture.read()` with `start_reader()` (what the viewer
uses) keeps 60.0 fps; read-then-decode on one thread managed 55.

Specks: single frames show short dark horizontal streaks inside the blue
(most), magenta and red bars, 30-150 pixels per frame, in different places
each frame. In the raw bytes they are wrong U (Cb) and some Y values where
Cb is near its top (blue: Cb 236). They are card/link errors, not the
console's picture: the 60-frame average has none above 20 codes (largest
17, in the blue bar), and patch means are unaffected. Single grabs can
show them.

## 10. 60 fps on the console: method and status

The goal is 60 fps on the console across the game, or measured proof that a
scene cannot get there. Cemu caps at 60 fps and does not model the console's
CPU, caches or threads, so only hardware numbers count.

**How to measure.** The hardware build profile (`build_hw`,
`-DHL2U_HW_RELEASE=ON`, docs/BUILD.md "Hardware build profile"). Vsync on.
Never time d1_trainstation_01. Capture the UDP log for every run and copy
`sd:/wiiu/hl2u/hl2u_log.txt` afterwards (long perf lines are whole there).
Check once per build that the perf line's `gclk <stated>/<measured>` pair
agrees and `gpu` does not read `n/a`. The tours and readers are in
tools/bench/README.md (`bench_tour_p*.txt` + `perf_summary.py`; `prof*` +
`vprof_dump.py`; `htm_ab.txt` / `fix_ab.txt` + `htm_ab.py`).

**What has been done, in order** (details in the sections named):

| Step | Result on the console |
|---|---|
| CPU/GPU pipelining, `hl2u_gpu_pipeline` (RENDERER.md §12) | **Default on.** 15-map tour without a hang; 7 of 15 maps went from 21-52 fps to ~60. Every map left under 60 is main-thread-CPU-bound (gpu 5-12 ms). |
| Backend per-draw work and the state filter (RENDERER.md §14) | In. `hl2u_state_filter 0` vs `1` showed no measurable CPU difference on the console. |
| Queued material system, `qms` (`mat_queue_mode 2`, RENDERER.md §13) | Works (no owner-check violation), **no gain**: the MatQueue thread shares core 1 with the main thread. Opt-in only. |
| Main thread moved off core 1 at run time, `coremove` (RENDERER.md §13) | **Withdrawn**: the default thread changing cores froze the console (section 8). |
| Engine on a thread created on core 2, `core2main` (RENDERER.md §16) | Works, **slower** on 5 of 6 slow maps: the engine thread alone on core 2 (1 MB L2) takes as long as the whole frame did on core 1. Opt-in only (map word). |
| Threaded mixer (AUDIO.md), primitive-list batching, static overlays, coast no-reflection (RENDERER.md §14) | In, defaults on; together 3-8 ms off the frame (§10.2). |
| Main-thread profile (`hl2u_vprof`, §10.1-10.2) | The frame is accounted to ~0.2 ms; ranked candidates below. |
| Threaded host, `htm` (`host_thread_mode 1`, RENDERER.md §17) | **Faster on all 7 maps measured** (main-thread CPU 1.7-3.6 ms lower). Opt-in (map word) until a long play session on hardware. |
| Four main-thread fixes on top of `htm` (§10.3, RENDERER.md §18) | Partial A/B before a console freeze: about 1-3 ms lower main-thread CPU; `hl2u_dynmesh_fill_once` is the one clearly measurable fix. |

Still open from the first plan: d2_coast_01 showed a distant city skyline
appear or go missing once in 13 Cemu runs (cause unknown, not seen on the
console so far). The remaining candidates are in section 11.

### 10.1 Main-thread CPU profile (`hl2u_vprof`, 2026-12-10)

`tools/bench/prof_tour_v1.txt` / `prof_tour_v0.txt` (the 8 maps under 60 fps
with pipelining; tools/bench/README.md "The VPROF log"), build_hw
6c0c366e..5d5f1eaf, `hl2u_gpu_pipeline 1`. Main thread ms/frame over the tour,
exclusive time by budget-group family (`vprof_summary.py`; d2_prison_06 from
the run without the backend scopes):

| map | frame | world | models | anim | view | fx | shadow | vgui | sound | server sim | net | client sim | shader C++ | GX2 backend | swap/vsync |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| d2_coast_01 | 32.0 | 7.2 | 3.5 | 0.8 | 3.0 | 1.5 | 0.6 | 1.6 | 1.7 | 5.0 | 1.7 | 1.3 | 1.6 | 1.0 | 0.7 |
| d3_breen_01 | 25.0 | 3.6 | 3.3 | 1.5 | 1.3 | 0.3 | 0.4 | 1.0 | 2.3 | 5.0 | 2.8 | 1.1 | 0.7 | 0.5 | 0.3 |
| d1_eli_01 | 24.3 | 3.6 | 1.5 | 0.4 | 2.5 | 1.3 | 0.3 | 1.5 | 2.0 | 3.2 | 2.0 | 1.3 | 1.3 | 0.8 | 1.9 |
| d3_c17_01 | 22.0 | 2.0 | 3.0 | 1.4 | 1.1 | 0.5 | 0.4 | 1.6 | 2.4 | 3.5 | 1.4 | 1.6 | 0.7 | 0.5 | 1.0 |
| d1_town_01 | 22.0 | 3.5 | 2.2 | 0.4 | 1.0 | 0.4 | 0.5 | 1.5 | 1.0 | 4.2 | 2.5 | 1.2 | 0.9 | 0.6 | 1.1 |
| d1_canals_11 | 19.9 | 2.7 | 1.3 | 0.4 | 1.1 | 0.3 | 0.7 | 1.5 | 1.4 | 2.6 | 1.7 | 0.8 | 0.9 | 0.6 | 3.2 |
| d3_c17_10b | 18.3 | 1.8 | 1.4 | 0.6 | 1.1 | 0.3 | 0.2 | 1.5 | 1.9 | 2.8 | 1.8 | 0.9 | 0.9 | 0.5 | 1.9 |
| d2_prison_06 | 18.6 | 1.3 | 1.1 | 0.9 | 0.9 | 0.1 | 0.0 | 2.0 | 1.1 | 3.1 | 2.0 | 0.7 | - | - | 2.9 |

(world = World/Displacement/Overlays/3D Skybox/Brush; models = Other_Model/
Static_Prop/Detail_Prop/Light_Cache; view = CViewRender::Render and the
renderable-list groups; server sim = Game/NPCs/Physics/Player/Server
Animation; net = Networking/ComputeClientPacks/CheckTransmit; plus about
0.6-0.9 ms "Unaccounted" and 0.7-0.9 ms of CEngine::Frame itself.) Job
threads: ParallelProcess costs the main thread 0.2-1.2 ms of its own share
and at most 0.17 ms of join wait; the workers on cores 0 and 2 are busy
0.04-1.6 ms per frame each - they are almost idle. Profiler cost: fps with
`hl2u_vprof 1` within 0.2-0.8 of `hl2u_vprof 0` on every map.

The fifth run (prof_tour_v1, build 5d5f1eaf) froze the console while
loading d2_prison_06 (vsync on): UDP log silent, no watchdog report, FTP
dead, ping answering. The same map loaded fine in the four runs before it.
Cause found later: an uncaught `bad_alloc` from a misread `.phy` header
(section 8; fixed in 1183beb7).

### 10.2 Site-level main-thread profile (`hl2u_vprof_dump`, 2026-12-11)

Build_hw e913e8c7 (HEAD 96fcad60 plus the dump code), default mode
(`hl2u_gpu_pipeline 1`, not core2main, `snd_mix_async 1`), vsync on.
`tools/bench/prof2_tour.txt`: per map, 12 s after the load, three 24 s
stretches at the spawn point over yaws 0/90/180/270 - `hl2u_vprof 1`
(budget scopes), `hl2u_vprof 2` (plus the ~470 detail-1 `VPROF()` scopes),
`hl2u_vprof 0` (fps without the profiler). Read with
`tools/bench/vprof_dump.py`. All figures are main-thread ms per frame.

**The run froze the console** on d3_c17_01, 11 s into its `hl2u_vprof 2`
stretch: `watchdog: HANG - no main-thread heartbeat for 10089 ms`, then
nothing (no register report, no exit at 30 s); rcon accepts the TCP connect
but answers nothing (`!ping`, `!quit`), FTP and UDP dead, ping answering, TV
frozen on the frame. Cause unknown (section 8); a later freeze on
d3_breen_01 without the profiler (§10.3) says the profiler is not required.
So d1_canals_11 and the d2_coast_08 control were **not measured**, and
d3_c17_01 has no `v0` stretch and only 11 s of `v2`.

#### Stretches (perf lines between the markers, frame-weighted)

| map | vprof | fps | frame | cpu | wait | gpu | host sv/rend |
|---|---|---|---|---|---|---|---|
| d2_coast_01 | 1 / 2 / 0 | 40.3 / 42.3 / 44.0 | 24.8 / 23.6 / 22.7 | 24.3 / 22.9 / 21.7 | 0.4 / 0.6 / 1.0 | 9.3 | 4.9 / 18.2 |
| d3_breen_01 | 1 / 2 / 0 | 43.3 / 38.2 / 28.7* | 23.1 / 26.2 / 34.8* | 22.7 / 25.9 / 34.6* | 0.2 | 8.3 | 8.3 / 13.2 |
| d1_eli_01 | 1 / 2 / 0 | 42.9 / 42.7 / 43.9 | 23.3 / 23.4 / 22.8 | 21.0 / 21.5 / 20.4 | 2.2 | 12.2 | 5.0 / 16.6 |
| d1_town_01 | 1 / 2 / 0 | 52.9 / 52.6 / 53.6 | 18.9 / 19.0 / 18.7 | 17.7 / 17.7 / 17.0 | 1.1 / 1.1 / 1.5 | 5.4 | 5.9 / 11.6 |
| d3_c17_01 | 1 / 2 | 52.2 / 43.7 | 19.1 / 22.9 | 18.4 / 22.5 | 0.6 | 5.8 | 4.7 / 12.4 |

\* breen_01's scripted scene changes over the 90 s (the `v0` stretch came
last and is the heaviest), so its `v0` is not an A/B. Profiler cost
(`v1` against `v0`): 0.3-0.6 ms on eli_01 and town_01, up to 2 ms on
coast_01 (where the scene also changes). The gpu is 5-12 ms everywhere: every
map here is main-thread-CPU-bound. Since 12-10 (§10.1) the frame fell 3-8 ms
on every map (the 12-10 tranche: threaded mixer, primlist batching, static
overlays, coast no-reflect).

Outside any scope ("unscoped"): 0.18-0.24 ms. `CEngine::Frame`'s own
exclusive time (0.6-0.9 ms at `vprof 1`) is the host frame's unscoped code;
at `vprof 2` it falls to 0.01 ms (spread over `_Host_RunFrame` 0.13-0.18,
`CDataCacheSection::EndFrameLocking` 0.13 at 570 calls/frame, `CL_Move` 0.2,
...). So **unaccounted time is about 0.2 ms**: the profile covers the frame.

#### Top sites (exclusive ms/frame, `hl2u_vprof 1`)

| site | group | coast_01 | breen_01 | eli_01 | town_01 | c17_01 |
|---|---|---|---|---|---|---|
| frame | | 24.27 | 22.96 | 23.41 | 18.79 | 19.60 |
| _Host_RunFrame_Server | Game | 1.02 | 2.11 | 1.33 | 1.15 | 0.81 |
| CEngineVGui::Paint | VGUI | 1.46 | 0.76 | 1.43 | 1.31 | 1.43 |
| DrawWorld | World Rendering | 1.40 | 0.72 | 0.93 | 1.37 | 1.83 |
| CMaterialSystem::SwapBuffers (flip wait) | Swap_Buffers | 0.55 | 0.41 | 2.29 | 1.40 | 0.78 |
| CViewRender::Render | CViewRender::Render | 1.90 | 0.58 | 1.55 | 0.59 | 0.63 |
| C_BaseAnimating::DrawModel | Other_Model_Rendering | 0.79 | 1.68 | 0.46 | 0.45 | 0.88 |
| C_BaseAnimating::SetupBones | Client_Animation | 0.66 | 1.53 | 0.32 | 0.23 | 1.20 |
| CBasePlayer::PhysicsSimulate | Player | 0.70 | 0.45 | 0.60 | 0.51 | 1.69 |
| CEngine::Frame | Unaccounted | 0.77 | 0.65 | 0.71 | 0.61 | 0.88 |
| CPhysicsHook::FrameUpdatePostEntityThink | Physics | 0.77 | 1.59 | 0.54 | 0.49 | 0.21 |
| Shader_DrawDispChain | Displacement_Rendering | 0.95 | 0 | 1.22 | 1.19 | 0 |
| CWiiUShaderAPI::RenderPass | GX2_Backend_Pass | 0.83 | 0.45 | 0.91 | 0.56 | 0.56 |
| Client SimulateEntities | Client Simulation | 0.56 | 0.46 | 0.70 | 0.53 | 0.99 |
| PackEntities_NetworkBackDoor | Networking | 0.61 | 0.84 | 0.60 | 0.72 | 0.39 |
| SendClientMessages | Networking | 0.24 | 0.77 | 0.67 | 1.06 | 0.40 |
| BuildWorldRenderLists | World Rendering | 0.84 | 0.87 | 0.84 | 0.25 | 0.25 |
| NPCs | NPCs | 0.33 | 0.70 | 0.45 | 0.91 | 0.34 |
| _Host_RunFrame_Sound | Sound | 0.44 | 0.41 | 0.52 | 0.33 | 0.81 |
| _Host_RunFrame_Input | Input | 0.48 | 0.49 | 0.42 | 0.45 | 0.47 |
| CGX2Mesh::Draw | Mesh_Draw_Shader | 0.03 | 0.61 | 0.07 | 0.75 | 0.70 |
| CStudioRender::R_StudioFlexVerts | Other_Model_Rendering | 0 | 1.17 | 0 | 0 | 0.86 |
| CStaticPropMgr::DrawStaticProps | Static_Prop_Rendering | 0.65 | 0.17 | 0.73 | 0.24 | 0.22 |
| NET_ProcessSocket | Networking | 0.25 | 0.35 | 0.32 | 0.33 | 0.30 |
| CViewRender::Draw3dSkyboxworld | 3D Skybox | 0.27 | 0.93 | 0.29 | 0 | 0 |
| SV_ComputeClientPacks (CheckTransmit + ComputeClientPacks) | | 0.41 | 0.87 | 0.39 | 0.48 | 0.27 |
| CRopeManager::DrawRenderCache | Ropes | 0.30 | 0 | 0.68 | 0.13 | 0.24 |
| DetailObjectSystem::RenderTranslucentDetailObjects | Detail_Prop_Rendering | 1.11 | 0 | 0 | 0.20 | 0 |
| CBaseAnimating::SetupBones | Server Animation | 0.42 | 0.48 | 0.03 | 0 | 0.26 |
| CPhysicsSystem::PhysicsSimulate | Physics | 1.05 | 0.02 | 0.02 | 0.02 | 0.01 |

Inclusive figures that matter for the candidates (`vprof 1`; x = calls/frame):

| | coast_01 | breen_01 | eli_01 | town_01 | c17_01 |
|---|---|---|---|---|---|
| _Host_RunFrame_Server (server ticks) | 4.81 x1.6 | 8.31 x1.5 | 5.03 x1.6 | 5.83 x1.2 | 4.79 x1.3 |
| of which SendClientMessages | 1.33 | 2.55 | 1.70 | 2.38 | 1.20 |
| CEngineVGui::Paint (HUD) | 1.93 | 0.85 | 1.90 | 1.80 | 1.98 |
| CViewRender::Render | 13.97 | 9.84 | 12.47 | 8.63 | 8.82 |
| _Host_RunFrame_Sound | 0.44 | 0.43 | 0.53 | 0.33 | 0.85 |
| HL2U S_Update g_SndMutex wait | 0.00 | 0.03 | 0.01 | 0.00 | 0.03 |

Below the big lumps (`vprof 2`, detail-1 scopes; c17_01 missing):

| detail site | coast_01 | breen_01 | eli_01 | town_01 |
|---|---|---|---|---|
| DecalsDraw (world decals, built per draw) | 1.26 x8 | 1.41 x8 | 0.91 x23 | 1.19 x2 |
| DispInfo_DrawDecals | 0.69 | - | 1.05 | 1.14 |
| Map_VisMark (2 calls: main view + 3D sky re-mark the PVS) | 1.03 | 0.86 | 0.49 | 0.00 |
| R_BuildWorldLists | 0.77 | 0.96 | 0.78 | 0.21 |
| ipanel()->PaintTraverse (HUD panels) excl / incl | 0.79 / 1.33 | 0.23 / 0.33 | 0.78 / 1.31 | 0.77 / 1.33 |
| CShaderSystem + CBaseShader::DrawElements incl (draws/f) | 1.84 (195) | 1.36 (135) | 2.00 (217) | 1.27 (147) |
| SV_Frame incl | 4.55 | 8.86 | 5.35 | 5.71 |
| SV_Physics (entity think/physics) incl | 2.98 | 6.11 | 3.10 | 2.93 |
| S_Update incl / SND_Spatialize incl | 0.44 / 0.14 | 0.50 / 0.42 | 0.56 / 0.27 | 0.34 / 0.13 |
| CNetChan::ProcessMessages (client reading the loopback) | 0.18 | 0.26 | 0.32 | 0.26 |

#### Other threads

- **Job workers** (two pools; threads on cores 0 and 2): busy 0.1-1.1 ms per
  frame together (coast 0.9, breen 1.1, eli 0.1, town 0.2, c17 0.8). They
  are idle more than 95% of the time.
- **ParallelProcess**: `C_BaseAnimating::ThreadedBoneSetup` leaves most of
  the work on the main thread - its own share is 1.30 ms (breen_01, 2.5
  items) and 1.18 ms (c17_01, 3.7 items), with 0.07-0.20 ms join wait: one
  or two heavy (flexed, many-bone) models per call, so the caller takes the
  big item and the workers get little.
- **Sound mixer**: mixing (`MIX_PaintChannels`) runs on the `snd_mix_async`
  thread on core 0, 0.15-0.84 ms per main frame (0.6-0.7 paints per frame).
  The main thread keeps `S_Update` (spatialisation, 0.3-0.8 ms) and waits
  0.00-0.03 ms for the mixer's lock.
- **MatQueue thread**: none in this mode (`mat_queue_mode 0`, pipelining on;
  it exists only with `qms`).
- `OSThread::coreTimeConsumedNs` read 0 for every thread on this firmware, so
  the dump's `cpu` figures are not usable; the `busy` figures (self-timed)
  are.

#### Ranked fix candidates

Savings in ms/frame of main-thread time, from the figures above. "Same
picture" = identical to the PC build frame for frame unless noted. Status as
of 2026-12-12: 1 done (opt-in), 3, 6 and part of 4 done (§10.3); 5, 7, 8, 9
open; what is left is ranked again in section 11.

1. **Server tick off the main thread: the engine's own `host_thread_mode`
   path** (engine/host.cpp: `_Host_RunFrame_Server_Async` as a thread-pool
   job, run concurrently with render + sound + `ClientDLL_Update`; the
   Xbox 360 shipped HL2 this way, default `1` there, `0` on Wii U). Moves
   `_Host_RunFrame_Server` (SV_Frame: entity think, physics, NPCs, player,
   `SendClientMessages` / pack entities / CheckTransmit) to an idle worker.
   At 60 fps that is ~1.1 ticks/frame: coast 3.3, breen 6.2, eli 3.5,
   town 5.4, c17 4.1 ms of per-frame server work; realistic saving 75% of it
   (worker on a slower-L2 core, locks): **coast 2.5, breen 4.6, eli 2.6,
   town 4.0, c17 3.1**. Picture: same content, but the client then runs one
   frame behind the server (the 360 behaviour; one extra frame of input
   latency). Risk **high**: PC-side code reached from the server thread that
   is not thread-safe on this port (MDL cache, vphysics, our allocator
   wrappers, the debug kit's logging); needs a test campaign. Effort
   medium-high.
   **Done 2026-12-11** (docs/RENDERER.md 17, word `htm`, default off): main-
   thread CPU 1.7-3.6 ms lower on the seven prof2 maps, fps coast_01 41.7 ->
   47.3, breen_01 40.6 -> 43.3, eli_01 44.1 -> 52.3, town_01 53.0 -> 54.8,
   c17_01 53.9 -> 59.2; less than the server's cost because the main
   thread's render segment grows 1.3-3.9 ms with the worker busy.
2. **Free: fewer server ticks per frame at 60 fps.** The server runs 1.2-1.6
   ticks per frame now (66 Hz ticks at 40-53 fps); at 60 fps it is 1.11.
   Per-tick server cost x the difference: **coast 1.5, breen 2.2, eli 1.5,
   town 0.4, c17 0.7** - it comes with any other saving (not a change).
3. **World decals from static meshes** (like `hl2u_overlay_static`):
   `DecalsDraw` + `DispInfo_DrawDecals` rebuild decal vertices every frame,
   1.4-2.3 ms. 60% realistic: **coast 1.2, breen 0.85, eli 1.2, town 1.4**
   (c17 not measured). Same picture. Risk low-medium (decals added at run
   time - bullet holes - must invalidate). Effort medium.
   **Done 2026-12-12** (§10.3): the root cause was the dynamic mesh's white
   fill of every locked vertex (`hl2u_dynmesh_fill_once`), plus settled
   decal buckets drawn from one static mesh (`hl2u_decal_static`).
4. **ThreadedBoneSetup / flex on the workers**: main-thread bone work
   1.2-1.3 ms plus `R_StudioFlexVerts` 0.9-1.2 ms on breen_01 and c17_01
   (Breen, Alyx faces), with the workers idle. Split the heavy model's
   bone/flex work or keep the caller off the biggest item: **breen 1.5, c17
   1.3, coast 0.3, eli 0.2, town 0.05**. Same picture. Risk medium (flex
   state and the MDL cache across threads; the 12-10 heap corruption came
   from this area, d9df86f2). Effort medium.
   **Partly done 2026-12-12** (§10.3): two-item `ParallelProcess` calls now
   give the second item to a worker (`hl2u_pp_onejob`). Flex on the workers
   is not done (bit-identical results need a serial pass first; 0.2-0.4 ms on
   breen_01 and c17_01 only); moving flex to the GPU is the bigger lever
   (section 11).
5. **HUD (vgui) cost**: `CEngineVGui::Paint` 1.8-2.0 ms (breen 0.85), of
   which `PaintTraverse` walks every HUD panel each frame; plus
   `CEngineVGui::Simulate` 0.2. Skipping unchanged panels / caching the HUD's
   draw lists: 50% realistic, **coast 0.95, breen 0.4, eli 0.95, town 0.9,
   c17 1.0**. Same picture if invalidation is right. Risk medium (vgui
   repaint semantics), effort medium-high.
6. **`Map_VisMark` twice a frame**: the main view and the 3D skybox (and
   water views) alternate view clusters, so the cached PVS list is re-marked
   on every call (~0.5 ms each on coast). Keeping the last two marks
   (per-view visframe) saves one: **coast 0.5, breen 0.43, eli 0.25, town 0,
   c17 ~0**. Same picture. Risk low, effort low-medium.
   **Done 2026-12-12** (§10.3, `hl2u_vismark_restore`).
7. **Coast detail sprites**: `RenderTranslucentDetailObjects` 1.1 ms on
   coast_01 (per-frame sort/build of the grass sprites) - a job on a worker
   or a cached sort when the view moves little: **coast 0.8**, others ~0.
   Same picture. Risk low, effort medium. Superseded by expanding the
   sprites in the vertex shader (section 11).
8. **Single-player networking** (only if 1 is not done): the local client
   already gets entities through `PackEntities_NetworkBackDoor` (0.4-0.8)
   but still pays CheckTransmit / ComputeClientPacks (0.7-1.7 incl),
   `NET_ProcessSocket` 0.3 (3 calls/frame) and the client's message parsing
   0.2-0.3. Running `PackEntities` over the workers (`sv_parallel_packentities`
   is on but the back-door path is serial) and skipping repeated socket polls:
   ~**0.3-0.5** per map. Same picture. Risk low-medium.
9. **Mesh draw path**: `CShaderSystem::DrawElements` + `CGX2Mesh::Draw` +
   `RenderPass` 1.3-2.0 ms for 135-217 draws (~9 us/draw). Fewer state
   applies / a leaner pass commit: maybe **0.3-0.5**, low confidence.
10. **Sound and logging are not the problem**: mixing is already off the main
   thread (above); the main thread's sound frame is 0.3-0.8 ms with no lock
   wait; the perf/vprof logging is once per 2 s. `hl2u_vprof 0` (the
   default) costs one load and a branch per scope. No debug overhead was
   found in the frame.

#### Sum check

Current main-thread CPU work per frame = profiler-off frame minus the flip
wait inside SwapBuffers (not CPU work; the GPU is at 5-12 ms): coast 22.2,
breen ~22.3 (from `v1` minus 0.4), eli 20.5, town 17.3, c17 ~17.9 (`v1`
minus 0.4).

| map | now | 2 (ticks) | 1 (thread) | 3 | 4 | 5 | 6 | 7 | after, with 1 | after, without 1 (+8, 0.3) |
|---|---|---|---|---|---|---|---|---|---|---|
| d2_coast_01 | 22.2 | -1.5 | -2.5 | -1.2 | -0.3 | -0.95 | -0.5 | -0.8 | **14.5** | **16.7** |
| d3_breen_01 | 22.3 | -2.2 | -4.6 | -0.85 | -1.5 | -0.4 | -0.43 | 0 | **12.3** | **16.6** |
| d1_eli_01 | 20.5 | -1.5 | -2.6 | -1.2 | -0.2 | -0.95 | -0.25 | 0 | **13.8** | **16.1** |
| d1_town_01 | 17.3 | -0.4 | -4.0 | -1.4 | -0.05 | -0.9 | 0 | 0 | **10.5** | **14.3** |
| d3_c17_01 | 17.9 | -0.7 | -3.1 | (n/m) | -1.3 | -1.0 | 0 | 0 | **11.8** | **14.6** |

- **With the threaded server (1)** all five measured maps land at 10.5-14.5
  ms, inside 16.7 with 2-6 ms of margin for frame-to-frame variance (p95
  runs 3-5 ms over the average). They could plausibly reach 60.
- **Without it**, town_01 and c17_01 plausibly reach 60 (14.3, 14.6);
  coast_01, breen_01 and eli_01 end at 16.1-16.7 - at the line on average,
  so with p95 3-5 ms above it they would still drop frames: about 0-0.4 ms
  over on average, 3-5 ms over at p95. What remains there is spread thin:
  server sim 3.3-6.2, world 3-4.5, models 1.5-3, view 1-2.5, HUD 1,
  networking 1.5-3 - no single site over 1.5 ms.
- No map has measured work that cannot be cut below 16.7 ms, so these data
  are **not** a proof that 60 fps is impossible; the server thread (1) is the
  deciding lever. Not measured: d1_canals_11 (§10.1: 19.9 ms on 12-10, 51 fps
  on 12-11) and the d2_coast_08 control (console froze first).

### 10.3 Main-thread fixes on top of `htm` (2026-12-12)

Four fixes from the §10.2 candidates. Each has its own switch (default on),
so the hardware A/B can turn them off one at a time:

| switch | candidate | what changes | commit |
|---|---|---|---|
| `hl2u_pp_onejob` | 4 | A `ParallelProcess` call with two items now queues one job, so the idle worker can take the second item. Valve's `CParallelProcessor::Run` ran both on the caller (public/vstdlib/jobthread.h). With `htm`, the server job is on worker 0's own queue and PP jobs go to the shared queue. The join cancels any job no worker started, so it never waits for the server job. d9df86f2's lock on `g_PreviousBoneSetups` is untouched. | 35703f14 |
| `hl2u_vismark_restore` | 6 | Each `Map_VisMark` now gets a unique visframe stamp. Switching back to the cache entry marked just before re-stamps only the leaves and nodes both entries share, and sets `r_visframecount` back to that entry's stamp, so the marked set is exactly that entry's (engine/mod_vis.cpp). `2` = check every restore against a full mark. | d99fb012 |
| `hl2u_dynmesh_fill_once` | 3 (root cause) | `CGX2Mesh::Lock` wrote opaque white into the colour of *every locked* vertex. The decal paths lock 8192 vertices of 128 bytes about 50 times a frame to draw about 10 decals, so most of `DecalsDraw` / `DispInfo_DrawDecals` was this fill. Each dynamic page now keeps watermarks: a lock fills only vertices not already white since the page was last refilled. Locked vertices are still white (gx2_mesh.cpp). | 61b98b7c |
| `hl2u_decal_static` | 3 | Buckets of world decals that have settled (no change for 30 frames) are drawn from one static mesh, in Valve's order and with Valve's state. Any change, fade, or state difference falls back to Valve's loop (engine/r_decal.cpp, like 68d0a490). `hl2u_decal_static_log 1` logs the counts. | e6294115 |

Not done:
- Flex on the workers. Bit-identical results need a serial pass to create the flexed vertices and then a parallel accumulation split by vertex. Estimated gain 0.2-0.4 ms, on breen_01 and c17_01 only.
- HUD redraw (candidate 5).

Cemu checks, all with `htm`:
- **15-map bench tour** (d1_trainstation_02 ... d3_breen_01) with `hl2u_vismark_restore 2` and every fix on. It ran to the end with no crash, hang or `offm`. 28 201 vismark checks, **0 mismatches**, about 2 restores a frame. The marks the two entries share are small, e.g. 0 leaves and 19-62 top nodes.
- **Decals on d2_coast_01** (fix2_decal.txt, fixes on):
  - Setup: bullets and `env_explosion` scorches on walls and displacements, then two Combine soldiers fighting for 35 s. That made about 45 world decals in 3 static buckets, rebuilt 1-3 times while decals were being added, and 0 builds once settled.
  - Save/load: the meshes rebuild after the load.
  - At every spot, captures with all four switches on were compared against `hl2u_decal_static 0` and against `hl2u_dynmesh_fill_once 0`, taken in the same paused frame. Result: identical within the capture noise (max 3-4 of 255, under 2% of pixels, no pixel over 8).
- **Picture against PC:** not compared. The fixes change no shader input, and the on/off captures match.

Hardware A/B (tools/bench/fix_ab.txt, `htm` on):
- Config digits: `_t0` = all off (htm only), `_t1` = all on, `_t2`-`_t5` = all on except one switch.
- Read with `python tools/bench/htm_ab.py <log> --marker fixab`.
- Then tools/bench/x360_ab.txt (marker `x360ab`) for `sv_alternateticks` / `ai_strong_optimizations` / `ai_default_efficient`. These are set from the cmdscript only; their defaults in code are unchanged.
- Note on `sv_alternateticks` with `htm`: `_Host_RunFrame` rounds `numticks` to an even end tick before the server job is queued (engine/host.cpp). So with `htm` the job runs an even number of ticks per frame (0, 2, ...), and `CServerGameDLL::GameFrame` simulates entities on the even tick only.

Status 2026-12-12 05:10. The fix_ab run started at 05:00 from the remote console (`!launch` of an FTP-uploaded copy of build_hw).

The console **froze** on d3_breen_01 about 2 minutes in, during `_t11` (all fixes on, `htm`, `hl2u_vprof 0`).
- The last perf line was normal: 58.7 fps, htm wait 0.01, offm 0.
- Then: `watchdog: HANG - no main-thread heartbeat for 10097 ms`.
- After that: no watchdog report, no 30 s emergency exit, no further log lines, the picture frozen, and FTP down. Ping still answered.
- This is the whole-console freeze family (§9.4 and the `mat_vsync 0` freezes), not a game hang the watchdog can recover from.
- Not yet known whether a fix, `htm`, or neither causes it.

What was measured before the freeze (UDP log, perf lines between the markers, first line dropped):

| map | stretch | fps | frame | cpu | p95 | rend |
|---|---|---|---|---|---|---|
| d2_coast_01 | t00 all off (24 s) | 44.8 | 22.3 | 21.0 | 24.9 | 19.1 |
| d2_coast_01 | t11 all on (24 s) | 49.7 | 20.1 | 17.6 | 23.1 | 17.4 |
| d2_coast_01 | t22 all but pp_onejob | 53.4 | 18.7 | 17.8 | 21.6 | 15.8 |
| d2_coast_01 | t33 all but vismark_restore | 54.5 | 18.4 | 17.5 | 21.8 | 15.6 |
| d2_coast_01 | t44 all but dynmesh_fill_once | 50.0 | 20.0 | 18.8 | 25.8 | 17.1 |
| d2_coast_01 | t55 all but decal_static | 57.2 | 17.5 | 16.6 | 20.6 | 14.9 |
| d2_coast_01 | t06 all off (12 s) | 49.0 | 20.4 | 19.0 | 25.9 | 17.6 |
| d2_coast_01 | t17 all on (12 s) | 52.6 | 19.0 | 18.1 | 21.5 | 16.1 |
| d3_breen_01 | t00 all off (24 s) | 51.3 | 19.5 | 17.7 | 23.5 | 14.7 |
| d3_breen_01 | t11 all on (24 s, froze near its end) | 56.7 | 17.6 | 15.1 | 19.6 | 13.4 |

Reading:
- All fixes on against all off: main-thread cpu is 0.9-3.4 ms lower on coast_01 (the two pairs) and 2.6 ms lower on breen_01. Breen's scripted scene changes over time, so its pair is not a clean A/B.
- `hl2u_dynmesh_fill_once` is the only fix whose removal shows clearly, at about +1.2 ms on coast_01.
- The other three are within the stretch-to-stretch noise of a single run.

#### Segmented runs after the power-cycle (11:09-11:30)

From here the tour ran as separate launches of one or two maps each, with the
same fix_ab stretches. The script per segment is generated by
`gen_seg.py` in the session scratch folder, from `make_tours.ab_tour`. Each
segment was started from the running game with `!launch` of an uploaded
build_hw.

Stretch notes:
- The 24 s stretches (#0 all off, #1 all on) turn through yaw 0/90/180/270.
- The 12 s stretches (#2-#7) only turn through yaw 0/180, and the 90/270 views
  are the heavier ones. So compare #0 with #1 and #6 with #7. Compare the
  "all but one" stretches #2-#5 with #7.
- The table gives cpu (ms, main thread up to Present) / fps.

| map | #0 off | #1 on | #2 -pp | #3 -vis | #4 -fill | #5 -decal | #6 off | #7 on |
|---|---|---|---|---|---|---|---|---|
| d1_eli_01 | 17.2 / 52.2 | 15.8 / 55.9 | 14.2 / 60 | 14.7 / 60 | 14.6 / 60 | 14.2 / 60 | 15.3 / 60 | 14.2 / 60 |
| d1_town_01 | 14.2 / 55.4 | 12.9 / 55.8 | 11.2 / 60 | 11.3 / 60 | 11.7 / 60 | 12.1 / 60 | 12.7 / 60 | 11.6 / 60 |
| d3_c17_01 | 16.7 / 50.9 | 10.6 / 59.9 | 10.4 / 60 | 10.2 / 60 | 10.9 / 60 | **20.8 / 47.0** | **20.4 / 47.5** | 11.5 / 60 |
| d1_canals_11 | 10.9 / 56.7 | 9.7 / 57.9 | 7.8 / 60 | 7.9 / 60 | 7.8 / 60 | 9.1 / 60 | 9.2 / 60 | 7.9 / 60 |

d2_coast_08 (segment fa3) alternated off/on in 10 s stretches at yaw 0/180:

| stretch | cpu / fps |
|---|---|
| off | 8.9 / 59.4 |
| on | 6.4 / 59.9 |
| off | 8.8 / 59.9 |
| on | 6.6 / 59.9 |

Reading:
- **Every map gets lower main-thread cpu with the fixes on.**
  - eli_01: -1.1 to -1.4 ms.
  - town_01: -1.1 to -1.3 ms.
  - canals_11: -1.2 to -1.3 ms.
  - coast_08: -2.3 ms.
  - c17_01: -6.1 / -8.9 ms.
- **c17_01's gain is `hl2u_decal_static`.** With only that switch off (#5) the
  map falls to 47 fps, the same as all off (#6). The street has many world
  decals, and Valve's per-frame decal rebuild costs about 9 ms of main-thread
  time there.
- The fill fix's own share shows on coast_01 (§ above, about 1.2 ms) and
  slightly on c17_01 (+0.6 ms off). The pp_onejob and vismark_restore shares
  are under 0.5 ms each everywhere, within noise.
- In the heavy yaw 90/270 views (24 s stretches), eli_01, town_01 and
  canals_11 still drop to 56-58 fps with the fixes on. Their frame there is
  17.3-17.9 ms against cpu 9.7-15.8 ms. The difference is the flip and GPU
  wait (wait 1-2 ms, gpu 6-12 ms), not main-thread work. Those views are not
  investigated further here.

**Second hang (11:30), d2_coast_08, stretch `_t04` = ALL FIXES OFF (htm
only)**, 60 s into the map:
- The last perf line was normal: 60 fps, cpu 7.9, htm wait 0.00, offm 0.
- Then `watchdog: HANG - no main-thread heartbeat for 10139 ms`, with no
  report after it and no emergency exit. The picture stayed frozen.
- This time the console's other threads lived on for a while:
  - the remote console still accepted a connection and logged it, but
    `!status` got no answer;
  - FTP answered for about a minute after the hang, then stopped answering;
  - ping kept answering.
- So the main-thread hang **is not caused by the four fixes**: it happened
  with all of them off. What is common to both hangs is `htm` (the server
  frame on worker 0, core 2).

**Third hang (11:48), segment fb3, d2_coast_08, stretch `_t06` = all
fixes off (htm only)**:
- The run was 89 s into the map, at the cmdscript's `setang 0 180 0`. The last frame came right after that line.
- Before it, six alternating 10 s stretches had all run at 59.2-59.9 fps:
  - fixes off: cpu 9.3 / 8.7 / 8.9 ms
  - fixes on: cpu 6.8 / 6.6 / 7.0 ms
  - So coast_08 saves 2.0-2.5 ms with the fixes on, the same as segment fa3.
- One frame of 83.8 ms appeared in the stretch before the hang.

The three hangs side by side:

| time | map | fixes | when |
|---|---|---|---|
| 05:08 | breen_01 | all on | about 4 s after a `setang 0 180 0` |
| 11:30 | coast_08 | all off | `_t04`, soon after its `setang 0 180 0` (65 s) |
| 11:48 | coast_08 | all off | `_t06`, at its `setang 0 180 0` |

All three were with `htm` on and `hl2u_vprof 0`. The same turn ran without a hang in earlier stretches of the same maps. So the turn is not a deterministic trigger, but it is the common moment (a big change in what is drawn and in the PVS).

#### Xbox 360 settings, `htm` OFF, all four fixes on (11:54-12:17)

Settings for every segment:
- The segments fix2_xa1-4 run with map line `<map> engine cmdscript ...` and
  `host_thread_mode 0`, so the server frame is on the main thread.
- The settings were set from the cmdscript only; their defaults in code are
  unchanged.
- Each map runs eight stretches: none, alternateticks, strong_opt,
  default_efficient, then the same four again (16 s, then 12 s).

Reading the tables:
- Values are main-thread cpu ms / fps, averaged over both rounds where they
  agree.
- `sv` is the host's server segment per frame (ms).

| map | none | sv_alternateticks 1 | ai_strong_optimizations 1 | ai_default_efficient 1 |
|---|---|---|---|---|
| d2_coast_01 | 31.3 / 31.8, sv 5.0 | 28.5 / 34.9, sv 3.9 | 30.7 / 32.4, sv 4.6 | 31.1 / 32.0, sv 4.8 |
| d1_eli_01 | 19.9 / 44.9, sv 4.8 | 18.6 / 46.8, sv 3.6 | 19.9 / 44.9, sv 4.9 | 19.9 / 45.0, sv 4.9 |
| d1_town_01 | 26.1 / 38.0, sv 7.7 | 24.5 / 40.1, sv 6.2 | 26.1 / 38.0, sv 7.5 | 26.3 / 37.8, sv 7.6 |

d3_breen_01's scripted scene changes from stretch to stretch, so its rounds
are not an A/B:

| round | none | alternateticks | strong_opt | default_efficient |
|---|---|---|---|---|
| 1 | 22.3, sv 8.1 | 20.6, sv 6.1 | 24.0, sv 8.3 | 35.9, sv 11.0 |
| 2 | 36.3, sv 10.6 | 38.2, sv 10.0 | 36.3, sv 10.4 | 39.3, sv 11.0 |

d3_c17_01 only got through one round before the hang below. Its scene also
drifted, so these are not an A/B either: none 26.5 / 37.4, alternateticks
20.8 / 46.1, strong_opt 17.0 / 57.3.

Results:
- **`sv_alternateticks 1`** cuts the server frame by 1.1-1.5 ms a frame and
  main-thread cpu by 1.3-2.8 ms (eli_01, town_01, coast_01).
  - This is how the setting works: with an even tick count each frame, entity
    simulation runs on every second tick at twice the frametime.
  - Behaviour: entities think and move at 33 Hz instead of 66 Hz. Visible
    smoothness then depends on client interpolation.
- **`ai_strong_optimizations 1` and `ai_default_efficient 1`**: no
  measurable change on these maps (within 0.6 ms).
- Behaviour:
  - In breen_01 the scripted scene played on through all stretches. Captures
    6 s into each stretch (hw/cap_x0) show the teleport and Breen/Eli scene
    advancing normally.
  - eli_01 and town_01's fixed views show no NPCs, so their AI settings had
    nothing visible to change.
  - No frame-by-frame smoothness check was possible from 2 frames/s captures.
- Absolute fps with `htm` off is lower than §10.2's htm-off figures on
  coast_01 (31.8 against 44) and town_01 (38 against 53.6). These stretches
  use other views (four yaws over 16 s; coast_01 at 492 draws against 176 in
  the htm runs at the same position) and the busier part of the scenes.
  Compare inside this table only.

**Fourth hang (12:16), `htm` OFF**, all fixes on, d3_c17_01:
- It happened in stretch `_t72` (`ai_strong_optimizations 1`), about 6 s
  after the cmdscript's `setang 0 180 0`.
- The perf lines just before were normal: about 57 fps, no `| htm` field.
- Then `watchdog: HANG - no main-thread heartbeat for 10027 ms`, with nothing
  after it. FTP went down within a minute.

So the main-thread hang happens:
- **with `htm` off as well as on**;
- **with the fixes on as well as off**.

What all four hangs share is a hardware run with `hl2u_vprof 0` and a
`setang` turn a few seconds before. In the earlier hardware sessions
(§10.1-10.2) the console froze with the profiler on, and before that with
`mat_vsync 0`.

The planned decal captures (fix2_dec.txt, c17_01, htm off) were not reached.

**Still to run:**
- the rest of fa3 (coast_08's last off/on pair, and breen_01 as a clean
  alternating pair);
- x360_ab (segments xa1-xa4);
- the level-transition / decal-capture script (fix2_trans.txt).

## 11. Remaining candidates (2026-12-12)

The next options after §10.3, ranked. They come from reading the engine's
own Xbox 360 / original Xbox code paths, a study of what can move to the
GPU, and public console-threading material (Valve's GDC 2007 talk on Source
multicore). Estimates are main-thread ms per frame on the console, derived
from the §10.2 profile; **none is measured yet**. "Same picture" = identical
to the PC build. Line numbers are as of this writing.

On Wii U `IsX360()` and `IsConsole()` are false and `_XBOX` is never
defined, so no 360 or Xbox branch is live by accident; each item below has
to be enabled on purpose.

| # | Candidate | Where | Est. ms | Picture |
|---|---|---|---|---|
| 1 | **Flex on the GPU via a second vertex stream.** The backend says `SupportsStreamOffset` false and has no flex mesh, so studiorender flexes faces in software, which also forces software skinning and a full mesh rebuild for every flexed face every frame. A flex stream as in the dx9 backend returns flexed faces (and their eyeballs) to GPU skinning. | `shaderapiwiiu_stubs.h:421` (`SupportsStreamOffset`), `:257` (`GetFlexMesh`), `gx2_mesh.h:175` (`SetFlexMesh` empty) | breen_01 0.9-1.3, c17_01 0.7-1.0 | Same |
| 2 | **Grass sprites expanded in the vertex shader** instead of four CPU-built vertices per sprite per frame (supersedes §10.2 candidate 7). | `game/client/detailobjectsystem.cpp:2131` `BuildOutSortedSprites` | coast_01 ~0.65 | Same |
| 3 | **Rope quads in the vertex shader.** | `game/client/c_rope.cpp` `CRopeManager::DrawRenderCache` | eli_01 0.4, coast_01 0.18 | Same |
| 4 | Particle quad helpers in the vertex shader. | particle render ops | eli_01 ~0.2 | Same |
| 5 | **The 360's prefetches, on PPC** (`__builtin_prefetch`, 32-byte lines): the vis-mark walk, BSP/trace walks. | `engine/mod_vis.cpp` `_X360` blocks (~243-290); `engine/cmodel.cpp:1456` `PREFETCH_ELEMENT`; `engine/gl_rsurf.cpp` (~4844) | mod_vis 0.1-0.2 (coast, breen); walks 0.05-0.2 | Same |
| 6 | **Paired-single bone math**: the `_X360` SIMD paths of bone setup run on a paired-single backend. Today `fltx4` on PPC is the scalar emulation in `sse2c.h`; a paired-single `fltx4` is the long-term version. | `public/bone_setup.cpp` (~439, ~1457-1530) | 0.1-0.3 | Same up to float rounding |
| 7 | Small 360-sweep items: HUD `Clip2D` fast path; `SetIdealPitch` traces only while pitch drift is active; spritecard instancing; dlight lightmap rebuild (firefights only); `r_occluderminarea 70` experiment (sign unknown). | `Clip2D.cpp` (73-79, 387-395); `prediction.cpp` (941, 1699); `builtin_particle_render_ops.cpp:35`; `gl_lightmap.cpp:630`; `engine/OcclusionSystem.cpp:46` | 0.02-0.08; 0.02-0.05; <=0.1; -; 0-0.2 | Same |
| 8 | **Lock contention under `htm`** (measure first): spatial-partition locks, trace-context pools against `g_CModelMutex`, the allocator/`realloc` wrapper's lock per call, `ExecuteParallel` batching; building the reflection/refraction view lists on a worker. Could be part of the 1.3-3.9 ms the render segment grows with `htm` (RENDERER.md §17). | `engine/spatialpartition.cpp`, `engine/cmodel.cpp`, platform allocator wrappers | unknown | Same |
| 9 | **Load-hit-store / float-int conversion.** On the in-order Espresso a float->int conversion goes through memory (`fctiwz` + `stfd` + `lwz`), and members used as loop counters (`bf_write::m_iCurBit`, `CUtlVector::m_Size`) and struct returns stall the same way. Paired-single `psq_l`/`psq_st` with GQR quantisation convert float<->u8/s16 without the round trip; `dcbt`/`dcbz` work at 32-byte lines. Microbenchmark the LHS cost on Espresso first. | hot loops found by `hl2u_vprof 2` | unknown | Same |
| 10 | **IVP in floats (experiment).** `IVP_NO_DOUBLE` is defined only for PSXII/GEKKO/_XBOX, so IVP uses doubles on Wii U; later Valve branches ran VPhysics in floats. | `ivp/ivp_utility/ivu_types.hxx:37` | unknown | Behaviour risk: physics may differ |
| 11 | `r_hwmorph` on top of 1. High effort, not bit-exact, never shipped by Valve. | studiorender | breen_01 +0.5 | Not bit-exact |

Not recommended: GX2 display lists (0.1-0.3 ms), instancing, GPU occlusion
culling, projected shadows, a skybox cubemap. The whole draw submit costs
1.3-2.0 ms a frame, GX2's own part about 4 us a draw.

Estimated main-thread CPU after the §10.3 fixes and items 1-4 (with `htm`):
coast_01 15.7, breen_01 17.0-17.5, eli_01 15.4, town_01 12.9, c17_01 12.0 ms.
breen_01 stays the hardest map.

Threading defaults, checked: `sv_parallel_packentities 1`,
`sv_parallel_sendsnapshot 0`, `studio_queue_mode 1`, `r_queued_ropes 1`,
`r_threaded_particles 1`, `net_queued_packet_thread 1`,
`cl_threaded_bone_setup 1`, `r_threaded_renderables 1`,
`cl_threaded_client_leaf_system 0`, `r_threaded_client_shadow_manager 0`.

**Fidelity notes (not speed).**

- **Glow occlusion queries.** The backend has no occlusion queries
  (`shaderapiwiiu_stubs.h:232-236`), so `CPixelVisibilitySystem` falls back
  to a trace (`game/client/c_pixel_visibility.cpp:567`): glows and lamp
  halos pop on and off where PC fades them. Implementing GX2 queries fixes
  this.
- **Blob shadows.** `r_shadowrendertotexture` is 0 (Valve's ConVar default;
  no `dxsupport.cfg` raises it on Wii U), so models cast blob shadows where a
  PC config uses render-to-texture shadows.
- **`RoundFloatToInt` is wrong on PPC** (`public/mathlib/mathlib.h:1189-1205`):
  `(int)(f + 0.5f)` rounds negative values toward zero (-1.7 gives -1) and
  halves differently from x86's round-to-nearest. `__builtin_lrintf` (or
  `fctiw`, as the 360 path does) is the fix; every caller is affected.

**Visual or behaviour cutbacks (options only, each needs the user's
approval).** The 360 build: water LOD (`game/client/viewrender.cpp`, the
`_X360` block near 2421), ragdoll timescale 0.9, lower flashlight depth
resolution, antlion impact effects off. The original Xbox build: corpses
always fade, `g_ragdoll_maxcount 4`, a 0.5 s NPC visibility cache
(`game/server/basecombatcharacter.cpp` ~328), halved explosions
(`fx_explosion.cpp`), `muzzleflash_light 0`, cheaper impacts and rotor wash,
no rain, `EF_NOSHADOW` on some NPCs, particle collision retest off.
