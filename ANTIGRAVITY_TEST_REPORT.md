# HL2U test report for Antigravity: 75afaa8 → e09d983 (Cemu and real Wii U)

## Update: e09d983 — refract shader runs but no warp effect renders (all four refract elements missing); one console reset on launch

- Builds cleanly. The `.wuhb` is 21.2 MB. The `refract`, `refractskinned` and `refractweighted` Latte shaders assemble.
- **Cemu:** same two runs as before, the 24-bay `hl2u_testmap` tour with an in-session reload and the 5-view `d2_coast_01` tour.
  - 57–60 fps. No crashes, hangs, watchdog reports or error-shader fallbacks.
  - The reload keeps memory flat at about 433 MiB.
  - Every bay and every `d2_coast_01` view matches 9289cbf. The few larger differences are moving smoke and NPCs. Water and the Highway 17 sea are unchanged.
- **`bay_refract`: none of the refraction (warp) effects render, in Cemu or on hardware.** The bay has four refracting elements. On PC each one visibly warps the world behind it. Here each draws as nothing, or as a barely visible trace:
  - **Glass-brick brush** (`shadertest/glassbrick`, left): on PC, a large dark studded pane refracting the wall behind it. Here: absent, and the wall shows straight through. On c4f8d95 this was the big solid white quad.
  - **Heatwave sprite** (`sprites/heatwave`, env_sprite, centre): on PC, a large warp that bends the brick courses into a starburst pattern. Here: only a tiny faint smudge near the middle of the wall. On c4f8d95 these were the pale translucent rotating sheets.
  - **Fire heatwave particles** (`fire_medium_heatwave`, right): on PC, an orange warping column. Here: a barely visible faint yellow strip.
  - **Model refraction** (`tank_glass001` in the generator tube, `xencrystal_sheet`, `frostedglass_01a`, `com_shield001a`): on PC the tube glass renders with the warped green contents behind it. Here: an empty black frame. On c4f8d95 it was pale cyan.
  - **Earlier builds:** c4f8d95 drew these surfaces as solid or pale white, and 9289cbf skipped them entirely. e09d983 draws them (the bay's draw count went from 49 to 70) but they come out almost fully transparent.
  - The new code is running: the log shows `built-in shader 'refract' ready` and `'refractskinned' ready`, `program 'wiiu_refract_vs' ... resolved`, and `_rt_poweroftwofb` (1024×512) created.
  - Things to check:
    - The output alpha is `normal.a * modulation.a` with translucent blending; if that is near 0 the surface fades out. Stock Refract writes the perturbed, tinted framebuffer opaquely.
    - Whether `_rt_PowerOfTwoFB` actually holds the scene when it's sampled: an empty or black copy plus low alpha would look exactly like this.
    - Whether the normal-map perturbation (`$refractamount`, `$bumpframe`) reaches the shader, since PC's warp is large and obvious.
  - Cropped side-by-side of c4f8d95, e09d983 (Cemu and hardware) and PC: `tools/testmap/compare/refract_e09d983.png`.
- **Real Wii U (sent with wiiload):** it took three sends to get a working launch.
  - **Send 1:** wiiload reported done, but the game never started; no `hl2u_log.txt` was written. The console had just quit a play session about 30 s earlier, which may be related.
  - **Send 2: the whole console reset just after reaching the map.** It loaded `hl2u_testmap`, wrote `memlog 0`, drew frames 7–11 normally (`gpu: f11 194 draws ... retired=586`), loaded the `particlesphere` program, then the UDP log goes straight to the Aroma payload loader (`main@L0056: Hello!`). No crash-handler output, no watchdog HANG report, no Sys_Error. The SD `hl2u_log.txt` also ends at frame 11. The player was still at the spawn, far from the refract bay, so the cause isn't clear. It may be the random freeze in a harder form.
  - **Send 3: ran normally for about an hour.**
    - Memory crept from about 432 MiB malloc'd at load to about 456 MiB after about an hour. It swings about ±2.7 MiB every 10 s, but there's no runaway.
    - Expensive water, the two monitor screens, the unsupported-shader bay (wireframe outlines) and the FX bay look the same as on 9289cbf.
    - The remote console answered throughout.
  - I didn't repeat the in-session reload test on this build; 9289cbf passed it, and this commit doesn't touch that path.

## Update: 9289cbf — monitor fixed; refract panes now invisible; hardware memory halved and map reload fixed

- Builds cleanly. The `.wuhb` is 21.2 MB. Tested in Cemu and on the real Wii U.
- **Cemu:** same two runs as before, the 24-bay `hl2u_testmap` tour with an in-session reload and the 5-view `d2_coast_01` tour.
  - 57–60 fps. No crashes, hangs, watchdog reports or error-shader fallbacks.
  - The reload keeps memory flat at about 433 MiB.
  - Every bay except refract and monitors matches c4f8d95; the few larger differences are moving NPCs, FX and water. The `d2_coast_01` views match c4f8d95, and the sea still renders properly.
- **Fixed: `bay_monitors`.** The right-hand MonitorScreen now shows the live camera feed, matching PC, in Cemu and on hardware.
- **Half fixed: `bay_refract`.** The solid white quad and the pale sheets are gone, in Cemu and on hardware. But the Refract surfaces now draw nothing at all: you see straight through to the brick wall. PC shows a dark refracting pane. The small prop on the right draws as a bare black frame, where PC shows a solid monitor with a green screen.
- **`bay_unsup` differs between Cemu and hardware.**
  - **Hardware:** thin white wireframe outlines of the panels, so the `wiiu_wireframe.cpp` line-mode fix from c4f8d95 works on the console.
  - **Cemu:** still five solid white panels. Cemu apparently doesn't emulate line polygon mode here, so judge this bay on hardware.
  - **PC:** one orange panel, so the materials with unknown shaders still go through Wireframe_DX9 instead of whatever PC uses for them.
- **Real Wii U (sent with wiiload; boots into `hl2u_testmap`):**
  - **Static props load.** The `static prop lump version 6 is not supported` warning is gone.
  - **Memory is about half what it was.** About 432 MiB malloc'd after loading the test map, where d2b3719 had about 825 MiB with only about 85–94 MiB of MEM2 free. Hardware now matches Cemu.
  - **The in-session reload is fixed.** `map hl2u_testmap` sent over the remote console while already in the map completed with no out-of-memory error. Memory stayed flat at about 434 MiB afterwards.
  - **Expensive water** reflects and refracts on hardware, as in Cemu.
  - **The remote console answered every time this session.**
  - The only watchdog report is the usual 10 s report during map load (frames 5).
  - Short session; it says nothing new about the random freeze.

## Update: c4f8d95 — water fixed (including the Highway 17 sea); refract, monitor and unsupported-shader white quads unchanged

- Builds cleanly. The `.wuhb` is 21.2 MB. Cemu only so far; not yet run on the real Wii U.
- Same two runs as 6fd5c82: the 24-bay `hl2u_testmap` tour with an in-session `map hl2u_testmap` at 206 s, and the 5-view `d2_coast_01` tour.
  - 57–60 fps. No crashes, hangs, watchdog reports or error-shader fallbacks.
  - The reload still keeps memory flat: about 433 MiB malloc'd early in the run, about 436 MiB after the reload.
- **Fixed: expensive water.**
  - **The `d2_coast_01` sea is no longer black.** It's blue-grey with reflections of the shore and sky, as on PC.
  - **`bay_waterexp`** now shows reflection and refraction and is close to the PC shot.
  - **`bay_waterexp_under`** now shows the brick wall through the surface from below, as on PC.
  - The `_rt_waterreflection` and `_rt_waterrefraction` targets (1024×512 each) are created and used.
- **Unchanged from 6fd5c82:**
  - **`bay_refract`:** still a solid white quad plus pale sheets. The `Draw( false )` skip in `wiiu_refract.cpp` has no visible effect, so something else draws the white quad. PC shows dark refracting panes.
  - **`bay_monitors`:** the right-hand screen is still solid white. PC shows a camera view.
  - **`bay_unsup`:** still five solid white panels. The `wiiu_wireframe.cpp` change didn't affect them, so they're not drawn through Wireframe_DX9. They're most likely the error or fallback path for the unknown shaders named in the log (`Cloud`, `GooInGlass`, `Camo` and so on). PC shows one orange panel.
- The other `d2_coast_01` views differ from 6fd5c82 by 3–9% of pixels. That's moving NPCs and the now-visible water, not regressions.

## Update: e09f37b + 6fd5c82 — static props v6 fixed; reload OK in Cemu; water and sea still black

- Builds cleanly. The `.wuhb` is 21.2 MB. Cemu only so far; not yet run on the real Wii U.
- **`d2_coast_01` (same 5-view tour as 24e4faa/d2b3719):** 56–60 fps, no crashes, hangs or error-shader fallbacks. Matches d2b3719 at all five views; 0.2–3.3% of pixels differ, mostly subtitles and NPCs.
  - **The sea is still solid black.** The HDR cubemap byte-swap in `vtf.cpp` did not change it, so the black sea has another cause (water shader, its refraction/reflection render targets, or the env map it actually binds).
- **`hl2u_testmap` (full 24-bay tour, then `map hl2u_testmap` at 206 s, then 50 s more):** 60 fps throughout.
  - **Static props v6 is fixed.** The `static prop lump version 6 is not supported` warning is gone, and the props bay matches the PC shot prop for prop.
  - **The in-session reload worked in Cemu.** malloc used was about 437 MiB before the reload and about 437 MiB after it, so nothing accumulated across the map change. The out-of-memory error was on hardware, so this still needs a console run to confirm.
  - Note: Cemu reports about 435 MiB malloc'd on this map, while the real Wii U reported about 825 MiB for the same map on d2b3719. Worth knowing where the extra ~390 MiB on hardware goes.
  - Audio ran without problems for about 4 minutes on each map. That is shorter than needed to prove the tick-wrap fix, but nothing regressed.
- **Differences from the PC reference shots in `tools/testmap/pc_reference/`:**
  - **`bay_waterexp` (expensive water):** flat dark brown, no reflection or refraction. PC shows the reflected walls and the refracted floor. `bay_watercheap` matches PC.
  - **`bay_refract`:** a solid white quad plus pale translucent sheets. PC shows dark refracting panes with the wall visible through them.
  - **`bay_monitors`:** the right-hand screen is solid white. PC shows a camera view on both screens. The left-hand screen and the blue panels match.
  - **`bay_unsup`:** five solid white panels. PC shows one orange panel. The log names the unknown shaders (`Cloud`, `GooInGlass`, `Camo`, `BaseTimesLightmapWet`, `BaseTimesLightmapTimesDetail`, `BaseTimesMod2xEnvMap`, `predator`, `DecalBaseTimesLightmapAlphaBlendSelfIllum`). PC does not draw these as plain white quads.
  - **Sky:** plain grey, PC shows clouds. Minor.
  - Glass, props, faces (eyes and teeth), FX, decals, lights, flashlight and physics bays look like PC.

## Update: d2b3719 — threading/affinity change runs cleanly in Cemu

- Builds cleanly. The `.wuhb` is 21.2 MB.
- **Cemu, recompiler, `d2_coast_01`:** two runs, about 30 s and 150 s in-game, including two `setpos` jumps across the map.
  - Runs at 56–60 fps.
  - No crashes, hangs, watchdog reports, missing programs or error-shader fallbacks.
  - Memory is flat over the 150 s run: the memlog shows about 510 MiB malloc'd, varying by under 1 MiB.
  - The rendering matches 24e4faa at all five comparison views. Under 0.5% of pixels differ, and those differences are from moving NPCs, subtitles and Cemu's notifications.
- Cemu emulates the console's threading only loosely, so it can't show the speed effect of the new core affinity or catch races in the newly threaded bone setup and threaded renderables. That needs the real Wii U.

### d2b3719 on the real Wii U, with the new feature test map

There is now a feature test map in `tools/testmap/`; see its `README.md`. It has 16 bays covering every shader the port registers, including the specialty shaders: WorldVertexTransition, Water, Refract, ShatteredGlass, Eyes/EyeRefract/Teeth, SpriteCard, Cable, Sky and so on. It also has a bay of stock materials whose shaders the port doesn't implement.
- It's compiled with LDR and HDR lighting, and has 19 LDR plus 19 HDR built cubemaps.
- `camera_positions.txt` has 24 comparison cameras, `wiiu_cmdscript.txt` tours them on the console, and `pc_reference/` has the matching PC shots. Those shots were taken before the cubemaps were built.
- Install: `hl2u_testmap.bsp` → `wiiu/hl2u/maps/`, and `hl2u_map.txt` = `hl2u_testmap engine debug`.

Hardware results (build `09d0b65` = d2b3719 + this report):
- **It boots into `hl2u_testmap` and renders.** In the spawn view, sun shadows, grass detail props and the sky are correct, at about 30 fps there.
  - The load logs the expected errors: the 7 unknown shaders from bay S8, `MonitorScreen`, and the missing `WindowGlass` proxy on the cracked glass. PC also reports most of these.
  - A fresh boot into the map ran 5+ min with steady memory and no hang report.
- **Static props are dropped: `BSP: static prop lump version 6 is not supported (4 and 5 are)`.** That is followed by `game lump 'sprp' (version 6, 594 bytes) was not byte-swapped`.
  - The vbsp shipped with the current Steam HL2 (`bin\vbsp.exe`) writes static prop lump version 6. Every static prop in maps built with current tools is lost on the Wii U.
  - Version 6 is version 5 plus two shorts at the end of each prop (min and max DX level), so each prop record grows by 4 bytes. The loader and the byte-swapper both need it.
  - Stock HL2 maps use older versions, so they're unaffected.
- **Reloading the map in-session runs out of memory.** `map hl2u_testmap` sent over the remote console while already in `hl2u_testmap` died with `FATAL Sys_Error: Out of memory or address space. Texture quality setting may be too high.`
  - The first load of this map leaves about 825–833 MiB malloc'd and only about 85–94 MiB of MEM2 free. Highway 17 uses about 510 MiB.
  - The out-of-memory error came right after the static-prop step of the second load, so the first load's data isn't released before the second load allocates. A fresh boot into the map is fine.
  - Worth checking what stays resident across a map change: textures, models, the materials of the unknown-shader bay.
- **The remote console stopped accepting connections on one boot.** The log said `rcon: listening on TCP 4406 (private LAN peers only)` and the game kept logging memlog lines every 10 s, but TCP connects to 4406 timed out from the same PC that had used it on the previous boot. FTP on the same console worked.
  - Possibly related: with only about 89 MiB of MEM2 free, the socket layer may be out of buffers.
  - The log also shows `NET_OpenSocket: setsockopt SO_SNDBUF: Invalid argument` and `first recvfrom on socket 12 returned -1 (errno 22)` for the game's client socket on every boot. These look harmless.
- No random freeze in these test-map boots. They were short, so this says little about the freeze.

## Update: 24e4faa — Highway 17 mostly fixed in Cemu

- Builds cleanly. The `.wuhb` is 21.2 MB.
- **Cemu, recompiler, `d2_coast_01`:** runs at 57–60 fps. The log has no crashes, hangs, missing programs or error-shader fallbacks. I compared it with PC Steam HL2 at the same `setpos`/`setang` as in the b892725 section.
  - **Displacement blending is fixed.** Sand, grass and dirt now fade smoothly, as on PC. The hard seams and black blotches are gone.
  - **The overexposure is fixed.** Brightness and colour of the sand, grass and cliffs are close to PC.
  - **Static props are textured:** the crane, fences, crate, driftwood and pier. No white or black props in the views I checked.
  - **Still different from PC: the sea is black.** On PC it's grey-blue with sky reflections.
  - Lit and `mat_fullbright 1` differ in only 3.4% of pixels (more than 8 levels) at this spot. That's plausible for an open, sunlit beach, but worth one look at a shadowed area to confirm the lightmap is actually applied.
- **Real Wii U: game-only freeze about 1 minute in.**
  - The build booted into `d2_coast_01` and reached the game normally. The usual 10 s watchdog report during map load, with 5 frames, appears on every boot.
  - A TV screenshot of the spawn view worked.
  - I then sent `sv_cheats 1` and the same `setpos`/`setang` as above over the remote console, and a few seconds later asked for a second TV screenshot. The log stops at `screenshot: 'h24_blend' requested ... taken after this frame`. That frame never finished.
  - No watchdog HANG report, in either the UDP log or `hl2u_log.txt`. The memlog lines up to then are flat: about 507 MiB malloc'd, 410 MiB MEM2 free.
  - FTP and ping still work, so only the game stopped. The remote-console port no longer accepts connections.
  - The same `setpos` plus screenshot worked repeatedly on b892725, and the same spot renders fine in Cemu on 24e4faa.
  - **It did not reproduce.** After a restart and resend of the same build, I repeated the exact sequence (cheats, `setpos` to the spot, screenshot). Then I ran 3 fast cycles of teleporting between two spots with a TV screenshot about 3 s after each teleport. The game kept running every time.
  - So the teleport and the screenshot are not a reliable trigger. Most likely this was the random freeze again, in its game-only form (FTP alive), like the one after the bloom toggle on b892725.
- **Real Wii U: the Highway 17 fix is confirmed.** At the comparison spot the hardware matches Cemu and is close to PC: smooth displacement blending, no black blotches, normal brightness, textured props. The sea is still black, as in Cemu.

## Update: b892725 — the map-load crash is fixed in Cemu

- Builds cleanly at `-O2` (full rebuild; `.wuhb` back to 21.1 MB).
- **Cemu, recompiler:** `d1_canals_06` loads and runs at 60 fps, correctly lit. The log has no crashes, hangs, missing programs or error-shader fallbacks. The frame matches 69c60a6's from the same spawn view, apart from the overlay text, so the shader-cache and state-filtering changes render the same as before.
- **Real Wii U:** booted and played about 13 min across `d1_canals_06` and then Highway 17 (`d2_coast_01`, loaded through chapter select) with no random freeze before the event below.
- **HDR-only maps look overexposed.** On `d2_coast_01`, `mat_fullbright` is `"0"` and the level is lit, but it looks washed out: sand and cliffs nearly white-yellow, hard dark shadows, a flat grey sky and a black sea. Turning bloom off (`mat_disable_bloom 1`) made no visible difference, so bloom is not the cause. The likely cause is that the HDR-lump fallback from a69ce07 feeds HDR lightmaps (linear values meant to be scaled by HDR tone-mapping and exposure) into the LDR path unscaled. A scale on the HDR lightmap data when it stands in for missing LDR data, checked against a PC screenshot from the same spot, is the probable fix. Side note: all 70 LDR cubemaps packed in `d2_coast_01.bsp` report the same reflectivity (1.0, 1.0, 1.0), and all 70 HDR ones (0.2, 0.2, 0.2). That looks like unbuilt default cubemaps, unlike `d1_canals_06`, whose cubemaps vary. It may matter for the water and reflections.
- **Game-only freeze right after re-enabling bloom.** The game ran fine for about 20 s with `mat_disable_bloom 1`, then froze immediately after `mat_disable_bloom 0` was sent over the remote console.
  - The log stops right after the command. There is no watchdog HANG report in the UDP log or in the SD log (`hl2u_log.txt`).
  - Unlike the earlier freezes, the FTP plugin kept working, so only the game stopped this time, not the whole console. The remote-console port still accepted TCP connections, but the game never logged or ran them.
  - **It did not reproduce.** On a fresh boot into `d2_coast_01`, I switched bloom off and on 5 times over the remote console: 3 plain cycles, then the exact earlier sequence of off, two TV screenshots, on, twice. The game kept running every time. So the bloom switch is not a reliable trigger. This was most likely the random freeze again, in a game-only form, with FTP surviving this time.
- **Displacement terrain doesn't blend, and has black blotches (`d2_coast_01`, compared with PC Steam HL2).** I took shots on the Wii U and on PC HL2 from the same position (`setpos -7688.74 -8163.99 960.03; setang 24.08 27.70 0`), lit and with `mat_fullbright 1`.
  - **On PC,** the sand/grass/dirt displacements fade smoothly into each other.
  - **On the Wii U,** there are hard straight-edged seams between textures and dark, almost black patches across the sand and grass.
  - **Fullbright doesn't change it.** The seams and blotches stay with `mat_fullbright 1`: only 0.7% of pixels change by more than 8 levels between the lit and fullbright Wii U shots. `r_shadows 0` doesn't change it either. So it is not the lightmap, the HDR fallback or shadows. The fault is in the blend input of the WorldVertexTransition path.
  - **The material under the crosshair** is `nature/blendsandgrass008a`: WorldVertexTransition, `$basetexture nature/sandfloor009a`, `$basetexture2 nature/dirtfloor006a`, `$detail overlays/macro01a`, `$detailscale .1`.
  - **Where to look.** `shaders/latte/worldvertextransition.psh` lerps base→base2 by the vertex alpha (`R2.w`). Per-vertex blend alpha that reaches the shader as only 0 or 1 would give hard seams. So would alpha taken from the wrong stream or component on displacement meshes, or alpha that is never filled for displacements. Check how the displacement vertex alpha is written into `VERTEX_COLOR` and fetched (format, endian swap, component order).
  - **The black blotches** look like dark texel areas being multiplied in, rather than lighting. Candidates: the alpha byte landing in a colour channel, or the missing `$detail` macro texture (not supported, per `wiiu_worldvertextransition.cpp`) being replaced by something dark.
- **Other differences from PC in the same view:**
  - Many static props (the crane base, fences, pillars, driftwood) render **solid white**; on PC they're textured.
  - A wooden crate renders **black**.
  - The sea is **black**; on PC it's grey-blue with reflections. This may tie into the default cubemaps noted above.
  - The white props were there from the start of the boot, before any remote-console commands.

## Update: 7dd50f7 — the `-O3` build dies loading `d1_canals_06` (blocker)

- **Builds cleanly** (full rebuild, `-O3 -fno-math-errno -fomit-frame-pointer`, with the Cemu workarounds `-fno-gcse -fno-cse-follow-jumps` still applied). The `.wuhb` grows from 21.1 to 22.2 MB.
- **Cemu, recompiler: crashes during map load, 2 runs out of 2, identically.** Cemu itself dies with an access violation (`0xc0000005` at `Cemu.exe+0x28b1d6`). The guest main thread is in `memcpy`, called from `StudioByteSwap::ByteswapMDLFile` → `WriteObjects<mstudioseqdesc_t>` (`studiobyteswap.cpp:116`, sequence block at `:1770`). The last game output is a model's texture loads during `d1_canals_06` precache. The game never reaches its first frame.
- **Cemu, `--force-interpreter` (with `nowatchdog`): not an emulator bug.** It stops at exactly the same output line and then produces nothing for more than 9 minutes. So this is a guest code bug that the new flags expose, not a Cemu recompiler bug.
- **Analysis:**
  - The `memcpy` at that call site has a fixed length of 212 (`sizeof(mstudioseqdesc_t)`), so the copy itself is fine. Cemu's recompiler register dump is not reliable here.
  - The sequence loop's count is loaded once from `pHdr->numlocalseq` (`lwz r9,188(r20)` at `0x034f7ee4`). If that is read before the header has been swapped to big-endian, a count of 1 becomes 16 million, and the loop writes far past the model buffer. That would fault under the recompiler and run near-forever under the interpreter, matching both runs.
  - **Likely cause:** `-O3` reordering or hoisting the header read across the header swap, or other undefined behaviour in Valve's `SET_INDEX_POINTERS_FIXUP` / `ITERATE_BLOCK` macros that `-O2` happened to compile safely.
  - **Not the shader-API changes:** this crash is in model byte-swapping, which they do not touch.
- **Suggested fix:** drop `-O3` back to `-O2`, or exclude `common/studiobyteswap.cpp` from `-O3`, and keep the shader-cache and state-filtering changes. Then check the rest of the engine for other `-O3`-only breakage before shipping it. `-O3` also adds 11 new `-Wstringop-overflow` warnings, two of them `memset` overflows in `ivp_multidimensional_interp.hxx:131`.
- **Not tested on hardware**, because it cannot load a map in Cemu.

## Update: 343b036 — the random freeze is not fixed, and it stops the whole console

- 343b036 builds and runs in Cemu. On the real Wii U it **froze twice in three sessions** on `d1_canals_06`: once about 20 s in, and once about 5.5 min in while just walking. The third session played normally and quit cleanly. 69c60a6's clean 33 min run was luck, not a fix.
- **It is a whole-console freeze, not a game deadlock.** After the second freeze the console still answered ping (IOSU), but the FTP plugin, which runs on the PPC beside the game and normally keeps working when the game's main thread hangs, stopped responding. The game's watchdog (its own thread on core 0, priority 1) never printed a HANG report. Neither did the SD-card log `hl2u_log.txt`, which ends on the same line as the UDP log. Every PPC thread stopped at once. Only a power-button reboot recovers.
- **Shader loads and first draws are ruled out.** The test build logged a line before each shader program load and around the first draw with each program. The freeze came several seconds after the last new program (`wiiu_vertexlit_vs` static 0 / dynamic 2, first drawn on `models/humans/male/group02/ted_facemap`) loaded and drew successfully. No new program was loading or drawing at the freeze. The shaders are assembled at build time, and there is no shader cache that persists between boots.
- **It matches the old `mat_vsync 0` freeze:** random timing, no report from any thread, and the console only answering ping. Something at the GPU or system level is taking the whole PPC down. Two likely kinds of cause:
  - A GPU write outside its buffer, into OS memory: a render-target copy, a clear or blit, or a command buffer overrun.
  - A GPU or display wait that never returns while the OS holds a lock, such as the TV and GamePad swaps or render-target copies.

  Memory is never low at the freeze (about 300 MB free).
- **Suggested isolation runs** (each needs about 30 min of play, because the freeze is random):
  1. Skip the GamePad (`_rt_hl2u_drc`) render and swap, TV only.
  2. Disable the per-frame `CopyRenderTargetToTexture` (`_rt_fullframefb`) copy.
  3. Turn on the GPU per-draw checks (currently "per-draw checks off").

## Update: 69c60a6 — no freeze in a long hardware session

- **Cemu:** `d1_canals_06` runs at 60 fps, correctly lit, with no error-shader fallbacks and no hangs.
- **Real Wii U:** about 33 min of in-game time starting on `d1_canals_06`, including one level transition, with **no freeze or crash**. It ended with a clean HOME quit. a69ce07 froze twice in about 25 min, so this is promising, but the freeze was random, so it needs more hours of play before it can be called fixed. Memory stayed steady at about 277–310 MB free.
- **`videoconfig_wiiu.cfg` after the run:** `DXLevel_V1 "90"`, `ScreenWidth/Height 1280/720`, `ScreenMSAA "0"`, `ShadowDepthTexture "0"`. All correct.

## Update: a69ce07 — fullbright fixed on hardware

- Builds cleanly and runs on the real Wii U. It boots straight into `d2_coast_01` (an HDR-only map) with vsync on.
- **Lighting is correct on the TV.** The remote console reads `mat_fullbright` = `"0"` live on `d2_coast_01`, so the HDR-lump fallback and the `mat_fullbright` reset work.
- No crash or freeze in normal play. Taking a screenshot with the Aroma screenshot plugin did not freeze the game. Remote-console commands work and do not freeze it either.
- **Random whole-game freeze (open, intermittent).** a69ce07 froze twice in about 25 min of play: once about 30 s into `d2_coast_01`, and once about 2 min after loading `d1_canals_06`.
  - Both freezes looked the same. The log stops dead, the watchdog prints no HANG report even through its emergency log path, and there is no crash dump. So every game thread stops, not just the main thread. The remote console port still accepts TCP connections at the network-stack level, but commands never run.
  - The last thing logged before the canals freeze was the first build of the flashlight shaders (`lmflashlight*`, `vlflashlight*`), but the flashlight was not on.
  - It does not reproduce on demand. 88cc57b played the same way on `d1_canals_06` ran about 7 min with no freeze and quit cleanly through HOME, and an earlier a69ce07 session ran 15 min without freezing. The signature matches the old `mat_vsync 0` whole-console freeze, but vsync is forced on now. Please look for anything that can stall the GPU or the whole process without returning (GX2 waits, render-target copies, the new water and refract paths).

## Update: 88cc57b — the fullbright world is not a shader bug

88cc57b builds and runs (Cemu and the real Wii U), but **the world still looks fullbright on hardware**. The shader revert did not fix it, because the shaders were not the cause.

**What is actually happening:**
- On the console, `mat_fullbright` is `"1"` live, read over the remote console. Setting `mat_fullbright 0` immediately gives correct lighting on hardware (d1_trainstation_01, same view, screenshots taken before and after).
- No config file sets it. The engine sets it itself: with `developer 1` the log shows `Level unlit, setting 'mat_fullbright 1'` (`gl_rmisc.cpp:256`) while loading `d2_coast_01`. **ee0481d does exactly the same**, so this is not a regression from d06ad35.
- `d2_coast_01.bsp` (VBSP v20) has **no LDR lighting**: `LUMP_LIGHTING` (8) and `LUMP_WORLDLIGHTS` (15) are length 0, and only `LUMP_LIGHTING_HDR` (53, 1.67 MB) and `LUMP_WORLDLIGHTS_HDR` (54) hold data.
- The Wii U shader API reports `GetHDREnabled() == false` (`shaderapiwiiu_stubs.h:433`). So `Mod_LoadWorldlights` (`modelloader.cpp:4897`) and the lighting load read the empty LDR lumps, `numworldlights` becomes 0, and the engine sets `mat_fullbright 1`.
- **Nothing ever sets it back to 0.** Every map loaded after an HDR-only map is fullbright for the rest of the session, including properly lit LDR maps. That is why `d1_trainstation_01` was fullbright after starting on `d2_coast_01`.

**15 of the 81 maps on the card are HDR-only:** d1_eli_01, d1_town_05, d2_coast_01, 03, 04, 05, 07, 09, 11, d2_prison_01, 02, 03, 05, 06, 07. 64 are LDR-only and 2 have both.

**Suggested fix (two parts):**
1. When a map's LDR lighting or worldlights lumps are empty and the HDR ones are not, load the HDR lumps, as the `IsX360()` branch at `modelloader.cpp:1296` already does. Do the same for the leaf ambient lighting and the detail-prop lighting game lump. HDR lightmaps use the same `ColorRGBExp32` format but are on a different (linear) scale, so check the brightness against PC.
2. Clear the sticky value: on a level that is lit, put `mat_fullbright` back to 0 (or to the user's value) instead of leaving the last unlit map's 1.

Part 2 alone fixes every LDR map after an HDR-only map. Part 1 is needed for the 15 HDR-only maps themselves to be lit.

**Also in 88cc57b:** the first sound stats line after a load showed `mixer 20746 us/frame` (the load itself, not the underflow). Later lines were normal (about 1.5 ms). The underflow fix from the d06ad35 section is still needed.

## Update: d06ad35 results

**Cemu:** builds clean. Boots `d2_coast_01` at 55–60 fps with no errors. Vsync was forced on (`HL2U: vsync enabled (GX2SetSwapInterval(1))`) even though the saved config said `mat_vsync "0"`. The corrupt `DXLevel_V1 "16843008"` was rewritten as `"90"`.

**Real Wii U:** the console's config started with `mat_vsync "0"` and `DXLevel_V1 "16843008"`, the two settings that broke ee0481d.
- Played about 17 min: d2_coast_01, then a change to a bigger map. **No freeze**, no crash, no GPU timeout. The run ended normally by quitting through HOME (clean `procui: quit (OS exit)`).
- Vsync forced on: confirmed. The log shows `GX2SetSwapInterval(1)` with `mat_vsync "0"` saved.
- DXLevel repair: confirmed. After the run, the config holds `"DXLevel_V1" "90"`, `ScreenWidth`/`ScreenHeight` `1280`/`720` and `ShadowDepthTexture "0"`. `mat_vsync "0"` is still in the file, but it has no effect now.
- Water: `_rt_waterreflection`/`_rt_waterrefraction` (1024×512) were created and `water_r1_m0_t0_a0` loaded on hardware. Not yet checked by eye.
- Memory: MEM2 free went from 420 MB at load down to 231 MB after about 17 min and one map change, and the largest free block fell to about 93–97 MB. Client-side physics objects rose from 352 to about 500 during play on d2_coast_01. Worth watching, but nothing ran out.

**Still broken: the sound mixer timer underflow (old request 4).** One of the 11 stats lines in this run still printed `mixer 1669093116 us/frame`. The guard added in `PaintEnd()` can't catch it. The cause:
- `OSGetSystemTick()` returns `OSTick`, which is **`int32_t`** (wut `coreinit/time.h:17`).
- It is stored in `uint64_t m_paintBeginTick` and compared with a `uint64_t now`.
- When the 32-bit tick crosses from positive to negative during a paint (about every 138 s), `now` is sign-extended to `0xFFFFFFFF8…`. That makes `now > m_paintBeginTick` true and adds a delta of about 2^64.

**Fix:** use `OSGetSystemTime()` (64-bit `OSTime`) for both reads. Or keep the ticks as 32-bit and use `(uint32_t)(now - begin)`. This only affects the stats line, not the audio.

## Summary

- **ee0481d (current main)** builds cleanly (`ee0481d9`, 98 shaders) and passes every Cemu test. It runs well on the real Wii U **with vsync on**: about 21 min of play across d2_coast_01–05 and d1_trainstation_01–05, with 19 loads and level transitions and no freeze.
- **With vsync off, the real Wii U freezes completely**, 3 times out of 3, within 20 s to 3 min. This is the one blocking issue. Cemu does not reproduce it.
- It is **not a memory leak**: there was 420 MB free right before a freeze, and level transitions free the previous map correctly.

## Open requests (priority order)

| # | Priority | Request |
|---|---|---|
| 1 | **Blocking — fixed in d06ad35** | On `__WIIU__`, force `GX2SetSwapInterval(1)` and hide or disable the VSync option in Video → Advanced. Vsync off freezes the console (section 1). |
| 2 | Investigate | If vsync off is wanted later, find out what swap interval 0 does to the swap/flip sequence on hardware: `GX2CopyColorBufferToScanBuffer` (TV and DRC) → `GX2SwapScanBuffers` → `GX2Flush` → `GX2DrawDone`, then `WHBGfxBeginRender`'s `GX2GetSwapStatus` / `GX2WaitForVsync` loop. Test only on the console; Cemu runs vsync off without trouble. |
| 3 | Before release — fixed in d06ad35 | First boot writes `"DXLevel_V1" "16843008"` (0x01010100, looks like uninitialised or misread memory) to `videoconfig_wiiu.cfg`, on both Cemu and hardware. The next boot loads it into `mat_dxlevel` (`matsys_interface.cpp:480`), so check `g_pMaterialSystemConfig->dxSupportLevel`. The old linux config had `"90"`. First boot also writes `ScreenWidth`/`ScreenHeight` `"0"`; that is corrected to 1280×720 after the first `mat_savechanges`. |
| 4 | Minor (still open in d06ad35, see Update) | One hardware sound stats line reported `mixer 1669093566 us/frame`, which looks like a timer underflow in the stats in `snd_dev_wiiu.cpp`. |
| 5 | Minor — ShadowDepthTexture fixed in d06ad35 | The first-boot defaults changed `ShadowDepthTexture` 0→1 and `mat_antialias` 1→0 compared with the old linux config. Neither has a visible effect now (`flashlightdepthtexture` is forced to 0), but they should be deliberate. |
| 6 | To check | Build with `HL2U_CEMU_WORKAROUNDS=OFF` and run it on hardware, to confirm the workarounds are only needed for Cemu. All builds tested here used the default (ON). |

---

## 1. Real Wii U results (ee0481d)

**Setup:** Aroma, the build sent with Wiiload, the UDP log captured on the PC, the SD log fetched over FTP. Map line `d2_coast_01 engine debug` (run 1 started on `d1_trainstation_02`).

| Run | mat_vsync | What was played | Result |
|---|---|---|---|
| 1 | 1 at boot, then set to 0 in Video → Advanced | trainstation_02, then d2_coast_01 into the buggy | **Whole-console freeze** about 3 min after vsync was turned off |
| 2 | 0 (saved from run 1) | d2_coast_01, save loads, autosave reloads in d2_coast_03 | **Whole-console freeze** after a few minutes |
| 3 | 0 (saved) | d2_coast_01 | **Whole-console freeze** about 20 s after the map loaded |
| 4 | 1 (set over FTP) | d2_coast_01 → 03 → 04 → 05, autosave reloads, trainstation_01–05 | **No freeze** in about 21 min, with 19 loads and transitions |

**How each freeze looked:**
- The UDP log stops in the middle of normal activity. The last lines are ordinary: shader loads, sound stats, GamePad touch input.
- There is no crash-handler dump and no watchdog report, even though the watchdog runs on its own thread with a 10 s threshold.
- There is no `did not retire` line from `gx2_gpudebug`. The periodic `gpu: 90 frames … none hung` checks passed before each freeze.
- The SD-card copy of the log ends earlier than the UDP log, because the last lines were never flushed.
- FTP stops answering until the console is rebooted.

Because the watchdog thread goes quiet too, the whole system stops, not just the game's main thread. That points at the GPU or display path locking up the system, not an ordinary game crash.

**Memory ruled out.** A temporary log line, `HL2U: memlog` (every 10 s: MEM2 free, malloc used, physics objects per vphysics environment), was added for runs 3 and 4:
- Run 3 had **420 MB of MEM2 free** 10–20 s before the freeze, with flat physics object counts.
- In run 4, the jump after the d2_coast_01 → d2_coast_03 transition (malloc used +168 MB, physics objects 483/403 → 1088/715) **matches a fresh d2_coast_03 load in Cemu exactly** (1088/715, 684 MB). d2_coast_03 is a bigger map; the previous map was freed.
- During play, malloc use drifts up by about 0.1–0.5 MB per 10 s and drops back on loads. That is normal.
- After several transitions, the largest free block fell from about 186 MB to about 105 MB while the arena grew to 813 MB. Memory is fragmenting across transitions. It isn't the cause of these freezes, but it's worth watching in long sessions.
- The console has about 110 MB less free MEM2 than Cemu at the same point: 424 MB against 534 MB on d2_coast_01.

**Vsync settings work on hardware:** vsync started on even with the old `videoconfig_linux.cfg` on the card. The menu change was saved to `videoconfig_wiiu.cfg` and survived reboots.

**Known log noise (not new, not a fault):** the watchdog's `HANG - no main-thread heartbeat` line during map loads (it doesn't get its heartbeat while loading); `Material … proxy "Sine" unable to initialize`; Breen `failed to start sequence "sitpose"`; `ShatteredGlass` unknown shader on d1_canals_01.

## 2. Cemu results per commit

**Method:**
- Cemu 2.6 (Vulkan), engine path.
- A `cmdscript` drives fixed views (setang, flashlight, weapon fire, changelevel).
- Screenshots are taken 1.5 s after each scripted line, using `PrintWindow`.
- Pixel diff over a sampled grid against the previous build.
- Logs are searched for errors, GPU timeouts, watchdog reports and full shader/texture slot pools.

| Commit | Result |
|---|---|
| 75afaa8 (dirty-mask constants, mesh flushes, batched VTF uploads, platform paths) | Views identical to the baseline, 0 errors. Code review found 8 defects (below), all fixed in 548accf |
| 548accf (review fixes) | Views identical to 75afaa8, 0 errors |
| 9f0eee2 (VSync option, constant-time slot tables, platform fixes) | Views identical (at most 6 of 44,080 sampled pixels differ), level change fine, 0 errors. Vsync started off on existing installs, and the vsync-off path skipped `WHBGfxBeginRender` (section 3) |
| ee0481d (`WHBGfxBeginRender` always called, `videoconfig_wiiu.cfg`) | Views match 9f0eee2 (differences limited to subtitles, overlay text and animated fire). Vsync on at boot with the old config present; the setting saves and persists across boots; vsync-off firing test clean. 0 new errors |

**75afaa8 review defects, all fixed in 548accf:**
1. The batched VTF upload fields were never initialised.
2. `TexImageFromVTF` never called `BeginBatchUpload`/`EndBatchUpload`.
3. The fog setters didn't set `m_bFogDirty`.
4. `m_bMatrixDirty` was never initialised.
5. The mesh modify counters were never initialised.
6. The white vertex-colour fill was removed (restored in 548accf).
7. Hardware constants were not invalidated after `Clear`/`ClearRect`.
8. `dist/` build output was committed.

Gating fog behind its dirty flag was checked and is safe: none of the compiled shaders write pixel c0, vertex c16 or vertex c27+.

## 3. History: the 9f0eee2 vsync issue (fixed in ee0481d)

- **Problem 1:** `videoconfig_linux.cfg` from earlier builds held `"mat_vsync" "0"` and overrode the new default, so existing installs booted with vsync off. ee0481d fixes this by moving Wii U settings to `videoconfig_wiiu.cfg`.
- **Problem 2:** with vsync off, `Present()` skipped `WHBGfxBeginRender()`, which is the CPU's only wait for the GPU. ee0481d calls it unconditionally.

Even with both fixes in, vsync off still freezes the real console (section 1). The remaining problem is in swap interval 0 itself, not the missing wait.

## 4. Not yet verified on hardware

- **Lock striping in `atomic64_wiiu.cpp` and the TLS generation counters in `tls_wiiu.cpp`:** no problems across about 21 min of vsync-on play, but not stress-tested.
- **SD log `fsync` changes:** no visible stutter was reported, but frame times on hardware weren't measured from the log.
- **Frame rate on hardware:** read it from the debug overlay on the TV; the UDP log doesn't record it.

## 5. Suggested next hardware test (after request 1)

1. Boot the new build on the same SD card. Its `videoconfig_wiiu.cfg` currently holds `mat_vsync "1"`. Also check that a card with `mat_vsync "0"` saved still runs with swap interval 1.
2. Check that the VSync option is hidden or has no effect in Video → Advanced.
3. Repeat the run 1–3 routes (d2_coast_01 into the buggy, save reloads, d2_coast_03) for at least 10 minutes.
4. Send the UDP log for each run.
