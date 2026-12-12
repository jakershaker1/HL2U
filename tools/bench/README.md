# tools/bench - the benchmark tour and the perf log

Measures where the frame time goes, map by map, on Cemu or a real Wii U, and
A/B-tests the optimisation switches (table at the end). Only console numbers
mean anything; the results so far are in docs/HARDWARE_TEST.md 10-11.

| File | What |
|---|---|
| `bench_tour_p0.txt`, `bench_tour_p1.txt` | The tour: 15 retail maps, `hl2u_gpu_pipeline` 0 / 1 |
| `bench_short_p0.txt`, `bench_short_p1.txt` | Three maps (d1_trainstation_02, d1_canals_01, d2_coast_01), for a quick check |
| `make_tours.py` | Writes the four `.txt` files. Edit the map list and timings there |
| `perf_summary.py` | Reads a log, prints one row per map and the maps under 60 fps |
| `prof_tour_v0.txt`, `prof_tour_v1.txt` | The 8 maps under 60 fps with pipelining, `hl2u_vprof` 0 / 1 (main-thread CPU profile, and its A/B for the profiler's cost) |
| `prof2_tour.txt`, `vprof_dump.py` | Per map: profile stretches at `hl2u_vprof` 1, 2 and 0 with `hl2u_vprof_dump`; reads the dumps (see "The VPROF dump") |
| `htm_ab.txt`, `htm_ab.py` | `host_thread_mode` A/B (docs/RENDERER.md 17): per map of the prof2 set, stretches at 0, 1, 0, 1 with `hl2u_vprof 0`; `htm_ab.py <log>` prints per map and mode fps, cpu, wait, gpu, host split and the `htm` figures, then the 0>1 change |
| `vprof_summary.py` | Reads the `HL2U: vprof` lines of a log, prints per map the ms/frame by budget group, the largest scopes, and the job-thread figures |
| `fix_ab.txt` | The four main-thread fixes A/B on top of `htm` (docs/HARDWARE_TEST.md 10.3): d2_coast_01 and d3_breen_01, stretches with all off, all on, and all on but one; markers `fixab`; read with `htm_ab.py <log> --marker fixab` |
| `x360_ab.txt` | The Xbox 360 server settings A/B on top of `htm`: `sv_alternateticks`, `ai_strong_optimizations`, `ai_default_efficient` one at a time (set by the script only; their defaults in code are unchanged); markers `x360ab` |

## The perf log

Always compiled in, controlled by the ConVar `hl2u_perflog` (default 1).
While the client is in a map, every 2 s (`HL2U_PerfLog`,
`engine_port/src/engine/debug_overlay.cpp`):

```
HL2U: perf: d1_canals_01 pos 655 -6370 540 | fps 31.2 | frame avg 32.0 p95 34.1 max 40.2 | cpu avg 18.0 max 25.0 | wait avg 14.0 | gpu avg 13.5 max 15.2 | draws 812 prims 210k | host in/sv/cl/rend/snd/cldll/exec 0.1/5.0/0.3/20.1/0.4/2.0/0.0 | pipe 0 gw 0 df 0 | n 62
```

All times in milliseconds, over the frames of the last 2 s spent in the map
(`n` of them; a frame over 1 s - a load - is left out).

- **frame** - Present to Present: avg, 95th percentile, worst. `fps` is
  1000 / frame avg.
- **cpu** - from the end of the previous Present to the entry of this one:
  the engine's own work for the frame (simulation, rendering calls,
  vgui). The DRC mirror blit inside Present is in neither cpu nor wait.
- **wait** - time inside the swap: `WHBGfxFinishRender` (GX2DrawDone: the
  CPU waiting for the GPU to finish the frame) and `WHBGfxBeginRender` (the
  wait for the flip at vsync). With `hl2u_gpu_pipeline 1`: the flip wait at
  Present entry plus the wait for the previous frame's timestamp.
- **gpu** - GPU time from GPU timestamps: from the GPU starting the frame's
  first command to the end of the last draw before the swap. It includes any
  gaps where the GPU waited for the CPU to submit more commands, so with
  `hl2u_gpu_pipeline 0` it is a span, not pure busy time. `gpu n/a` means no
  usable timestamps came back (Cemu - see below - or `hl2u_perflog 0`).
- **draws / prims** - GX2 draw calls and primitives per frame (gx2_stats.h).
- **host** - host_speeds' segment split, averaged: input, server, client,
  render, sound, client DLL, command execution. The engine times these
  segments every frame whatever `host_speeds` is set to (engine/host.cpp,
  `CFrameTimer`); a `// HL2U:` hook in `CFrameTimer::MarkFrame` sums them, at
  the cost of seven adds. NOTE: `rend` is the engine's render segment, which
  contains the swap - so with `hl2u_gpu_pipeline 0` it includes `wait`.
- **pipe** - `hl2u_gpu_pipeline` at the end of the window; **gw** - write-guard
  stalls (a CPU write that had to wait for the frame still on the GPU);
  **df** - frees the pipeline deferred. Both are 0 with pipe 0.
- **gx** - `| gx sh <n> snap <n> reg <n> ufm <n> tex <n> vb <n>`, per frame
  (averaged over the window): shader stages set (`GX2SetFetchShader` /
  `SetVertexShader` / `SetPixelShader` calls), snapshot applies, state
  registers issued by them (out of 7 each), uniform-register uploads
  (`GX2Set*UniformReg` calls), texture+sampler binds, and
  `GX2SetAttribBuffer` calls from meshes. With `hl2u_state_filter 1` (the
  default) a register, shader or vertex buffer equal to the last one issued is
  skipped; `hl2u_state_filter 0` issues them all, as before - an A/B of CPU
  time for the console (docs/RENDERER.md section 14). `perf_summary.py`
  prints the per-map averages as a `gx per frame:` line.
- `| gclk <stated>/<measured> MHz` is appended when the timestamp rate could
  be measured (see "GPU clock" below).
- `| qms main <ms> wait <ms> rt busy <ms> (<main frames>/<queued frames>)`
  is appended with `mat_queue_mode 2` only (docs/RENDERER.md §13). Then
  Present runs on the MatQueue thread, so **frame**, **cpu** and **wait**
  above are that thread's; `main` is the main thread's frame (EndFrame to
  EndFrame), `wait` the part of it spent waiting for the previous queue to
  finish playing back, `rt busy` the MatQueue thread's time per queued frame
  (playback including Present and its swap). Then `core <n> dinv <n> cg <n>`:
  the main (engine) thread's core at the end of the window (2 with
  `core2main`), GPU invalidates it deferred from a core other than GX2's, and
  GX2 core-guard violations in the window (must be 0; docs/RENDERER.md 13).
- `| htm <threaded>/<frames> wait <ms> inl <n> offm <n>` when any host frame of
  the window ran the server as a job (`host_thread_mode`, docs/RENDERER.md 17)
  or the off-main-thread watch caught something: host frames that ran the
  server frame as a job / all host frames; the main thread's wait for the job
  at the join, per threaded frame; jobs no worker had started by the join
  (run inline by the main thread: no overlap); and calls of main-thread-only
  material/model entry points from another thread (`HL2U: offmain:` lines).
  With it `host sv` is the server's time on the worker, not in `cpu`.
- `| c2m eng core <n> fwd <x>/f <y> ms/f sl <n>` with `core2main` only
  (docs/RENDERER.md 16): the engine thread's core, GX2/ProcUI calls forwarded
  to the core-1 servant per frame (1 in play: the ProcUI pump), the engine
  thread's time inside those forwards per frame, and forwards that had to
  sleep instead of spinning. The Cemu console truncates long lines; the SD log (`hl2u_log.txt`) has
  them whole.

Also, at most once a second, for a frame over 50 ms in a map:

```
HL2U: perf spike: frame 5123 72.4 ms | cpu 61.0 | wait 10.9 | gpu 9.8 | pipe 0
```

printed two frames late (when its GPU time has been read back).

The overlay's compact mode (`hl2u_debug_overlay 1`) shows the same split as
one line: `cpu 18.0  wait 14.0  gpu 13.5 ms  pipe 0`.

`hl2u_perflog 0` turns all of it off, including the two GPU timestamp
packets per frame - the GX2 call sequence is then exactly the old one.

## The VPROF log (`hl2u_vprof`)

Where the main thread's CPU time goes, by the engine's own VPROF budget
scopes. Off by default (`hl2u_vprof 0`); with `hl2u_vprof 1` (and
`hl2u_perflog 1`) four or five lines follow each perf line:

```
HL2U: vprof: d2_coast_01 n 62 | frame 32.10 scoped 27.40 unscoped 4.70 | groups excl: World Rendering 5.20 Client_Animation 3.10 ...
HL2U: vprof nodes1: d2_coast_01 (incl/excl ms, calls per frame): CViewRender::Render 20.10/0.40 x1.0 ...
HL2U: vprof nodes2: d2_coast_01 (incl/excl ms, calls per frame): ...
HL2U: vprof jobs: d2_coast_01 | pp main work 1.20 join wait 0.80 | worker busy core0 1.10 (6.0 jobs) core2 1.30 (7.0 jobs) core1 0.00 | scopes 900 overflow 0 | C_BaseAnimating::ThreadedBoneSetup 1.00+0.70 x1.0 items 12.0 ...
```

All figures are ms per frame (or counts per frame) over the window's `n`
frames, main thread only.

- **frame** - wall time per frame on the main thread; **scoped** - the part
  spent inside any VPROF budget scope; **unscoped** - the rest (code with no
  budget scope above it, e.g. the swap and parts of the host frame).
- **groups excl** - per budget group (`VPROF_BUDGETGROUP_*` in
  public/tier0/vprof.h, or the string a scope names), the scopes' exclusive
  time: a scope's time minus the time of scopes nested in it, as VPROF's
  budget panel counts it. Largest first; the first 18 on this line, the
  rest on an `HL2U: vprof groups2: <map> | ...` line; under 0.01 ms left out.
- **nodes1/nodes2** - the 24 scopes with the most inclusive time:
  `name incl/excl xcalls`. Names are the engine's, cut to their last 44
  characters.
- **jobs** - `pp main work` / `join wait`: inside `ParallelProcess`
  (public/vstdlib/jobthread.h, `CParallelProcessor::Run`), the main thread's
  own share of the items and its wait for the workers at the join (the
  `Abort()` loop blocks while a worker runs its job); per description after
  the last `|` as `work+wait xcalls items`. A call with one job or none runs
  serially on the main thread and counts as work with no wait. `worker busy`:
  time the job threads (vstdlib/jobthread.cpp; on cores 2 and 0) spent
  running jobs, by core, and jobs run. `scopes` - scope entries per frame;
  `overflow` - scopes refused because the stack (96 deep) was full.

How it works: Wii U builds do not define `VPROF_ENABLED` (no CVProfile, no
budget panels). `public/tier0/vprof.h` ("// HL2U:") instead turns the scopes
a retail PC build keeps (`VPROF_BUDGET`, `VPROF_BUDGET_FLAGS`, detail-0
`VPROF_`; detail 1-4 stay compiled out) into calls to
`engine_port/platform/wiiu/vprof_lite_wiiu.cpp`: a zeroed static site record
per scope and a stack for exclusive times, timed with `OSGetSystemTime`.
Scopes entered on other threads are ignored. Off, each scope costs one load
and one branch and nothing is recorded; no GX2 call changes either way. On,
the cost is two clock reads and a few stores per scope entry - compare fps of
`prof_tour_v1` against `prof_tour_v0` for the figure on the console.

Read a log with `python tools/bench/vprof_summary.py hl2u_log.txt` (the SD
log: the lines are long).

### The VPROF dump (`hl2u_vprof_dump`, `hl2u_vprof 2`)

For a long steady stretch, site by site: `hl2u_vprof_reset` starts sums of
every figure above (they run beside the 2 s windows), `hl2u_vprof_dump <tag>`
logs them, every site that was entered, one line each:

```
HL2U: vdump: d2_coast_01_v1 map d2_coast_01 frames 650 secs 24.0 | frame 36.9 scoped 36.8 unscoped 0.1 | detail 0 | scopes 1300 overflow 0 | sites 210
HL2U: vsite: d2_coast_01_v1 2.9100 6.9900 3.00 d0 World Rendering|DrawWorld
HL2U: vpp: d2_coast_01_v1 work 0.32 join 0.03 calls 0.50 items 2.90 | C_BaseAnimating::ThreadedBoneSetup
HL2U: vworkers: d2_coast_01_v1 core0 1.35 (3.50 jobs) core1 0.00 (0.00 jobs) core2 0.81 (3.40 jobs)
HL2U: vthread: d2_coast_01_v1 main core 1 cpu 30.1 ms/f (81.0% of wall)
HL2U: vthread: d2_coast_01_v1 snd mixer core 0 cpu 1.2 ms/f (3.3% of wall) busy 1.1 ms/f count 0.6/f | SndMix
HL2U: vdump end: d2_coast_01_v1
```

`vsite`: exclusive and inclusive ms per frame, calls per frame, `d0` (budget
or detail-0 scope) / `d1` (detail-1), then `group|name`. `vthread`: the CPU
time the OS charged each thread over the stretch (`OSThread::coreTimeConsumedNs`)
per main-thread frame, and as a share of the wall time; for the main thread
the rest of the wall time is time it was blocked (GPU/vsync waits, locks) or
preempted by another thread on its core; `busy` is the thread's own timing of
its work (jobs, mixer paints). Threads appear once they have run a job or a
paint with the profiler on. On the console's firmware `coreTimeConsumedNs`
reads 0 for every thread, so only the `busy` figures are usable there.

`hl2u_vprof 2` also records the engine's detail-1 scopes (`VPROF()`, about
470 sites; compiled in on Wii U, one load and a branch each while off). A
detail-1 scope in the "Unaccounted" group counts to its first parent's group,
as `CVProfNode` does. They cost more (more scopes per frame); use them for
breakdowns inside a site, and `hl2u_vprof 1` for the main figures.

`prof2_tour.txt` (from `make_tours.py`): per map, 12 s after the load, three
24 s stretches over yaws 0/90/180/270 - `hl2u_vprof 1` (dump `<map>_v1`),
`2` (`<map>_v2`), `0` (no dump; `HL2U: prof2 begin/end <map>_v0` markers
around it, for the fps with the profiler off). Read it with
`python tools/bench/vprof_dump.py hl2u_log.txt [--top 25] [--families] [--tag d2_coast_01]`.

### GPU clock

The timestamps come from `GX2SampleTopGPUCycle` / `GX2SampleBottomGPUCycle`
(in libgx2, not declared by wut's headers; declared in `gx2_frame.cpp` with
decaf-emu's signatures). The counter's rate is taken from
`GX2GetGPUSystemClock()` (logged once: `HL2U: perf: frame timing on ...
GX2GetGPUSystemClock() = N Hz`). That is an assumption: nothing in wut's
headers documents the unit. So the rate is also **measured**: over each 2 s
window the top-of-frame counter values are compared with `OSGetSystemTime()`
(whose rate, `OSTimerClockSpeed` = bus clock / 4, is known), and if the two
disagree by more than 10% - or the stated rate is 0 - the measured one is
used and `HL2U: perf: GPU counter rate: stated X Hz, measured Y Hz - using
measured` is logged. On hardware, check the first `gclk` field against the
second.

The counter values are also checked for byte order (native, dword-swapped,
byte-swapped; logged once as `HL2U: perf: GPU timestamps read back ...`).
A pair that is not positive and under half a second counts as missing. The
CPU never waits for a timestamp: it reads samples two frames old, after the
frame has retired in either mode.

### Hardware builds

Measure the console with the hardware profile, not the Cemu image: a second
build directory configured with `-DHL2U_HW_RELEASE=ON` (no Cemu codegen
workarounds, `HL2U_GPU_DEBUG=0`; docs/BUILD.md "Hardware build profile"):

```bash
mkdir -p build_hw && cd build_hw
cmake .. -DCMAKE_TOOLCHAIN_FILE=$DEVKITPRO/cmake/WiiU.cmake -DWIIU_BUILD=ON -DHL2U_HW_RELEASE=ON
cmake --build . -j8
```

and deploy `build_hw/engine_port/hl2u.wuhb`. That image is not for Cemu's
recompiler.

## Running the tour

### Real Wii U

1. Build the hardware profile (`build_hw`, below) and send
   `build_hw/engine_port/hl2u.wuhb` (`tools/hw_run.sh --file ...`,
   docs/HARDWARE_TEST.md 9.1).
2. Copy `tools/bench/bench_tour_p0.txt` and `tools/bench/bench_tour_p1.txt`
   to `sd:/wiiu/hl2u/`.
3. Set `sd:/wiiu/hl2u/hl2u_map.txt` to **one line, no BOM**:
   ```
   d1_trainstation_02 engine cmdscript bench_tour_p0.txt
   ```
   (the first word is the tour's first map; the script loads the rest).
4. Run it with the UDP log captured (docs/HARDWARE_TEST.md). The tour takes
   about 15 x (39 s + load time). It ends with the log line
   `HL2U: cmdscript: ... echo HL2U: bench tour finished`.
5. Change the map line to `bench_tour_p1.txt` and run again.
6. `python tools/bench/perf_summary.py <log-p0> <log-p1>` (or both runs in
   one log - rows are split by the `pipe` field).

### Cemu

Same files, in `%APPDATA%\Cemu\sdcard\wiiu\hl2u\`; the log is
`%APPDATA%\Cemu\log.txt` (truncated at every launch - copy it before the next
run). Cemu does not implement the GPU timestamps meaningfully, so expect `gpu n/a`; and Cemu's frame times say nothing about the
console's.

### What the tour does at each map

`make_tours.py` is the reference. Per map: wait until the map is in the game
(the cmdscript `@waitload` line restarts the script clock once the level
is loaded), `sv_cheats 1`, `god` (so combat does not end the run; AI stays
on, so the CPU load is the real one), `hl2u_perflog 1`, `hl2u_gpu_pipeline
<0|1>`, 15 s untouched at the spawn point, then `setang 0 <yaw> 0` for yaw 0,
45, ... 315, three seconds each, then `map <next>`.

`perf_summary.py` drops the first two perf lines after each map change (the
post-load hitch; `--skip-first N` changes it) and lists the maps whose
frame-weighted average is under `--target-fps` (default 59).

## Optimisation switches

Each is on by default (unless noted) and has an off value for a hardware A/B
in one session (put the command in the tour script before the map's stops).
Results: docs/HARDWARE_TEST.md 10.


| ConVar | Off | What it moves | Doc |
|---|---|---|---|
| `snd_mix_async` | 0 | the mixer's paint from `_Host_RunFrame_Sound` to a thread on `hl2u_snd_mix_core` (default 0) | docs/AUDIO.md |
| `hl2u_mesh_primlist_batch` | 0 | one material draw per `Draw( CPrimList* )` (displacements) instead of one per list | docs/RENDERER.md |
| `hl2u_overlay_static` | 0 | overlay vertices from static meshes instead of rebuilt per draw | docs/RENDERER.md |
| `hl2u_gx2_coreguard` | 0 | (diagnostic, default 1) every command-writing GX2 call checks its core; 0 saves ~50 cycles per GX2 call | docs/RENDERER.md |
| `hl2u_coast_noreflect` | 0 | no water reflection view on d2_coast_* (visible; approved for the coast only) | docs/RENDERER.md |
| `hl2u_gpu_pipeline` | 0 | CPU/GPU overlap: the GPU draws frame N while the CPU builds N+1 | docs/RENDERER.md 12 |
| `hl2u_state_filter` | 0 | skip state registers, shaders and vertex buffers equal to the last issued | docs/RENDERER.md 14 |
| `host_thread_mode` | (default 0; map word `htm` sets 1) | the server frame as a job on the core-2 worker | docs/RENDERER.md 17 |
| `hl2u_pp_onejob` | 0 | a two-item `ParallelProcess` queues one job for a worker | docs/RENDERER.md 18 |
| `hl2u_vismark_restore` | 0 | `Map_VisMark` restores the previous cache entry's marks instead of re-marking (`2` checks each restore) | docs/RENDERER.md 18 |
| `hl2u_dynmesh_fill_once` | 0 | a dynamic-mesh lock fills white only into vertices not already white | docs/RENDERER.md 18 |
| `hl2u_decal_static` | 0 | settled world-decal buckets drawn from one static mesh | docs/RENDERER.md 18 |

The `core2main` and `qms` map words (docs/RENDERER.md 16, 13) are layouts,
not switches: they are chosen at launch.
