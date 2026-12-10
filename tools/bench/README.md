# tools/bench - the benchmark tour and the perf log

Measures where the frame time goes, map by map, on Cemu or a real Wii U, and
A/B-tests the CPU/GPU pipelining switch (`hl2u_gpu_pipeline`, docs/RENDERER.md
"CPU/GPU pipelining").

| File | What |
|---|---|
| `bench_tour_p0.txt`, `bench_tour_p1.txt` | The tour: 15 retail maps, `hl2u_gpu_pipeline` 0 / 1 |
| `bench_short_p0.txt`, `bench_short_p1.txt` | Three maps (d1_trainstation_02, d1_canals_01, d2_coast_01), for a quick check |
| `make_tours.py` | Writes the four `.txt` files. Edit the map list and timings there |
| `perf_summary.py` | Reads a log, prints one row per map and the maps under 60 fps |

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
  (playback including Present and its swap). The Cemu console truncates long
  lines; the SD log (`hl2u_log.txt`) has them whole.

Also, at most once a second, for a frame over 50 ms in a map:

```
HL2U: perf spike: frame 5123 72.4 ms | cpu 61.0 | wait 10.9 | gpu 9.8 | pipe 0
```

printed two frames late (when its GPU time has been read back).

The overlay's compact mode (`hl2u_debug_overlay 1`) shows the same split as
one line: `cpu 18.0  wait 14.0  gpu 13.5 ms  pipe 0`.

`hl2u_perflog 0` turns all of it off, including the two GPU timestamp
packets per frame - the GX2 call sequence is then exactly the old one.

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

and deploy `build_hw/engine_port/hl2u.rpx`. That image is not for Cemu's
recompiler.

## Running the tour

### Real Wii U

1. Build (`docs/BUILD.md`) and copy `build/engine_port/hl2u.wuhb` (or `.rpx`)
   as usual (docs/HARDWARE_TEST.md).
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
run). Cemu does not implement the GPU timestamps meaningfully (see the commit
report), so expect `gpu n/a`; and Cemu's frame times say nothing about the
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
