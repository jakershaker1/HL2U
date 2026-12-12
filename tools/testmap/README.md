# hl2u_testmap: shader and feature comparison map

A small test map for comparing HL2U against PC Steam Half-Life 2, bay by bay.
It uses only stock HL2 materials and models, so it runs on an unmodified HL2 install.
Each bay shows one shader family. Every bay has a fixed camera and a text label that
appears when you enter it.

| File | What it is |
|---|---|
| `gen_testmap.py` | Generator. **Edit this file, not the .vmf.** It writes the .vmf and all three camera files from one table. |
| `hl2u_testmap.vmf` | Map source (generated) |
| `hl2u_testmap.bsp` | Compiled map with **both LDR and HDR lighting** (vrad `-ldr`, then `-hdr`; level flags 3) and **built cubemaps** (19 LDR + 19 HDR, made on PC HL2). |
| `hl2u_testmap_nocubemaps.bsp` | The same compile before cubemaps were added (vbsp's sky placeholders only) |
| `compile.bat` | Rebuilds the .bsp with the tools in the HL2 install's `bin` folder |
| `logs/` | vbsp, vvis, vrad LDR and vrad HDR output, plus the tools' own `compile.log` |
| `camera_positions.txt` | One `setpos …; setang …` line per camera, with what to look for |
| `pc_tour.cfg` | PC tour: F8 steps through the cameras, or `hl2u_auto0` runs them all unattended |
| `wiiu_cmdscript.txt` | The same tour in the port's `cmdscript` format |
| `pc_reference/` | PC HL2 screenshots of every camera (960x540, HDR on, cubemaps **not** built) |
| `compare/` | Side-by-side crops kept from HL2U-vs-PC comparisons |

## Layout

The map is an outdoor hall running west to east, at y = -256..256. The player starts at
the west end. Sixteen bays, each 512 x 1008 units, open off the hall: N1-N8 on the north
side (y > 0) and S1-S8 on the south side (y < 0), numbered west to east. Bays with a roof
are lit by their own lights. The others are lit by the sun (light_environment, pitch -60).
A separate sealed room holds the 3D skybox (sky_camera, scale 16).

In every bay, "left" and "right" in this file mean as seen from that bay's camera.

## Shader / feature coverage

The shader names below are the ones the port registers in
`engine_port/nilusr/materialsystem/shaderwiiu/wiiu_*.cpp`, with their
`DEFINE_FALLBACK_SHADER` aliases. Below that is every shader name found in the first
line of all 5,193 stock VMTs (79 distinct shader names) in `hl2_misc`, `hl2_textures` and `hl2_pak`.

### Shaders the port implements

| Shader (stock name → port class) | Material(s) used | Bay | Camera (`setpos …; setang …`) |
|---|---|---|---|
| LightmappedGeneric → LightmappedGenericWiiU: plain | `tile/tilefloor001a` | N1 | `setpos -1792 280 96; setang 12 90 0` |
| … `$bumpmap` | `metal/metalstair002a` | N1 | same |
| … `$envmap` (env_cubemap) | `metal/citadel_metalwall076a` | N1 | same |
| … `$bumpmap` + `$envmap` (+ `$normalmapalphaenvmapmask`) | `metal/citadel_metalwall072a` | N1 | same |
| … `$detail` | `brick/brickwall001a`, `concrete/concretewall008a` (walls) | N1, everywhere | same |
| … `$detail` + `$bumpmap` | `concrete/concretefloor001a` | N1 floor, hall | same |
| … `$selfillum` | `building_template/building_template029o`, `lights/fluorescentcool001a` (also a vrad texlight) | N1, S5 ceiling | same |
| … `$alphatest` | `metal/metalfence007a`, `metal/metalgrate001a` (ladder) | N2, S7 | `setpos -1280 280 96; setang 12 90 0` |
| … `$translucent` | `glass/glasswindow001b` | N2, N7 | same |
| … `$translucent` + `$envmapmask` | `glass/combineglass001a`, `glass/glasswindowbreak070a` | N2, N7 | same |
| … displacement (LMG on a disp) | `nature/dirtfloor001a` | N3 | `setpos -768 280 128; setang 20 90 0` |
| … decals and overlays (LMG) | `overlays/puddle001a`, `overlays/redrunner001a`, `decals/decalgraffiti001a`, `decals/decalgraffiti003a` | S4 | `setpos -256 -280 96; setang 14 270 0` |
| LightmappedTwoTexture → WorldVertexTransitionWiiU | `glass/glasswindow018a_cracked` | N2 | `setpos -1280 280 96; setang 12 90 0` |
| LightmappedReflective → Water_DX90 | `glass/reflectiveglass001` (flat, reflects a crate) | N2 | same |
| WindowImposter → WindowImposter_DX90 | `dev/dev_windowportal` | N2 | same |
| WorldVertexTransition → WorldVertexTransitionWiiU, `$detail` | `nature/blenddirtgrass008a` (painted alpha, grass detail props) | N3 | `setpos -768 280 128; setang 20 90 0` |
| … `$bumpmap` + envmap | `concrete/blendconcretegravel001a` | N3 | same |
| … plain | `nature/blendcliffgrass001a` | N3 | same |
| WorldTwoTextureBlend → WorldVertexTransitionWiiU | `shadertest/worldtwotextureblend` | N3 back wall | same |
| Water → Water_DX9_HDR, expensive (`$forceexpensive`, reflect + refract) | `nature/water_canals_water2` | N4 | `setpos -256 280 48; setang 18 90 0` |
| … underwater fog volume, `$bottommaterial` | `nature/water_canals_waterbeneath2` | N4 | `setpos -256 586 -210; setang -5 90 0` |
| Water, cheap (`$forcecheap`) | `nature/water_canals_cheap001` | N5 | `setpos 256 280 48; setang 18 90 0` |
| Refract → Refract_DX90, world brush | `shadertest/glassbrick` | N6 | `setpos 768 280 96; setang 12 90 0` |
| … model (`$model 1`) | `models/props_c17/frostedglass_01a` (door02_double), `com_shield001a` (combine_barricade_short01a), `tank_glass001` (generatortube), `xencrystal_sheet` (crystalholder_crystal) | N6 | same |
| … sprite / particle refraction | `sprites/heatwave` (env_sprite); `fire_medium_heatwave`, `water_splash_02_continuous` particles | N6 | same |
| ShatteredGlass → ShatteredGlassWiiU | `glass/glasswindowbreak070b` (crack material of 070a). The centre pane is cracked at map start by a `Shatter` input. | N7 | `setpos 1280 280 64; setang 4 90 0` |
| UnlitTwoTexture → UnlitTwoTextureWiiU, render target | `dev/dev_combinemonitor_1` (`_rt_Camera` from a point_camera in the hall, via func_monitor) | N8 | `setpos 1792 280 64; setang 4 90 0` |
| … no camera | `effects/combinedisplay001a`, `overlays/shorewave001a` (overlay) | N8, S4 | same |
| UnlitGeneric → TexturedWiiU | `lights/white001` | N8 | same |
| VertexLitGeneric → VertexLitGenericWiiU, prop_static with vrad per-vertex lighting | furniturestove001a, display_cooler01a (`$translucent` glass), combine_intmonitor001 | S1 | `setpos -1792 -280 80; setang 10 270 0` |
| … `$selfillum` + `$envmap` | `models/items/car_battery01` | S1 | same |
| … `$phong` | antlion (`antlionhigh_sheet`); Alyx (`alyx_sheet`, `alyx_faceandhair`) | S1, S2 | same / `setpos -1280 -472 0; setang 0 270 0` |
| Eyes → Eyes_dx9 | citizen male_07 and Alyx `eyeball_l/r` | S2 | `setpos -1170 -472 2; setang 0 270 0` |
| Eyeball → VertexLitGenericWiiU | `pupil_l/r` | S2 | same |
| EyeRefract | `models/vortigaunt/vort_eye`, `uplefteyeball` … | S2 | `setpos -1395 -465 -22; setang 0 270 0` |
| EyeGlint → EyeGlint_dx9 | eye glint pass on every Eyes material | S2 | close-ups |
| Teeth → Teeth_DX9 | `models/humans/male/mouth`, Alyx `fmouth` | S2 | close-ups |
| Sprite → Sprite_DX9 | `sprites/glow01` (rendermode 9 glow, rendermode 5 additive) | S3 | `setpos -768 -280 48; setang -4 270 0` |
| Spritecard | `fire_small_01` (two systems: fire, smoke, embers), plus the N6 particles | S3, N6 | same |
| ParticleSphere → ParticleSphere_DX9 | `particle/smokestack` (env_smokestack) | S3 | same |
| DecalModulate → ModulateWiiU | `decals/blood1` (infodecal) | S4 | `setpos -256 -1000 56; setang 0 270 0` |
| DecalBaseTimesLightmapAlphaBlendSelfIllum | `decals/decalporthole001b` (infodecal) | S4 | same |
| Cable → Cable_DX9 | `cable/cable`, `cable/rope`, `cable/chain`, `cable/cable_lit` (move_rope + keyframe_rope) | S4 | `setpos -256 -280 96; setang 14 270 0` |
| Sky → UnlitGeneric | `skybox/sky_day01_01*` (+ `_hdr` set) and the 3D skybox | hall | `setpos 0 0 0; setang -28 0 0`, `setpos 0 0 0; setang -70 135 0` |
| Shadow / ShadowBuild_DX9 | render-to-texture prop shadows (shadow_control) | hall, S1 | `setpos -1950 0 40; setang 6 0 0` |
| Flashlight passes (`wiiu_flashlight.inl`: lmflashlight, lmflashlightwvt, vlflashlight) | player flashlight (the tour turns it on) + env_projectedtexture | S6 | `setpos 768 -280 40; setang 6 270 0` |
| WriteZ, DepthWrite, Occlusion, BufferClearObeyStencil, Engine_Post, floatcombine/floattoscreen, Downsample, BlurFilterX/Y, screenspace_general, MotionBlur | Engine-internal shaders: depth prepass, shadow depth, HDR tonemap/bloom. No map surface is needed. Compare any camera with `mat_hdr_level 2` and then `0`. | all | — |
| Wireframe, DebugDepth, DebugLuxels, DebugNormalMap, DebugDrawEnvmapMask, Fillrate, VertexColorWiiU, World3DWiiU, ModulateWiiU (non-decal) | Debug and console-variable shaders (`mat_wireframe`, `mat_luxels`, `mat_fillrate`, …). Not map content. | — | — |

### Stock shaders the port does NOT register (S8: `setpos 1792 -280 64; setang 6 270 0`)

These shaders appear in stock HL2 VMTs, but `shaderwiiu` has neither an implementation
nor a fallback for them. Bay S8 shows some of them so you can check that the port does
not crash on an unknown shader and how it falls back. **Most of them do not draw on PC
either.** The PC console reports these as "unknown shader": BaseTimesMod2xEnvMap, Camo,
BaseTimesLightmapWet, BaseTimesLightmapTimesDetail. In the PC reference shot only the
GooInGlass panel is visible.

| Shader | Material | Where | PC HL2 |
|---|---|---|---|
| MonitorScreen | `dev/dev_tvmonitor2a` (camera screen, right) | **N8** | draws (desaturated camera view) |
| BaseTimesMod2xEnvMap | `dev/dev_camo` | S8 | unknown shader, invisible |
| Cloud | `shadertest/cloud` | S8 | invisible |
| GooInGlass | `shadertest/gooinglass` | S8 | draws |
| Camo | `shadertest/camo` | S8 | unknown shader, invisible |
| BaseTimesLightmapWet | `shadertest/basetimeslightmapwet` | S8 | unknown shader, invisible |
| BaseTimesLightmapTimesDetail | `shadertest/basetimeslightmaptimes2detail` | S8 | unknown shader, invisible |
| Predator | `sprites/predator` (env_sprite) | S8 | invisible |

**Not placed, and why:**
- `$blendmodulatetexture`: no stock HL2 WorldVertexTransition material uses it (it came
  with Episode Two and Portal).
- VortWarp: no stock HL2 VMT uses it.
- These are engine, debug or VR materials that are never applied to a map surface:
  Subrect, Sample4x4(_blend), vr_distort_*, ShowDestAlpha, ShowZ, DebugTextureView,
  YUV, HSV, VertexNormals, DebugLightingOnly, Bloom, HDRSelectRange,
  floatcombine_autoexpose, Warp, FilmGrain, FilmDust, ColorCorrection, WriteStencil,
  InternalFrameSync, VolumetricFog, SkyFog, TranslucentLightmap (editor),
  Example_Model, DebugModifyVertex, VertexTextureTest, Rift_DX6,
  VertexLitGeneric_DX6.
- IntroScreenSpaceEffect: only the d1_trainstation intro uses it.

### Lighting and gameplay features

| Feature | Where |
|---|---|
| light_environment (sun with lightmap shadows), shadow_control (RTT), env_fog_controller, env_tonemap_controller | hall (`hall_sun`) |
| sky_camera 3D skybox (scale 16, own fog) + 2D sky | `sky`, `sky_up` |
| env_cubemap in every bay and 3 in the hall (19, built) | everywhere |
| light, light_spot, light_dynamic, a light with style 10 (flicker), texlight | S5 `lights` |
| env_projectedtexture + player flashlight in a dark room | S6 `flash` |
| detail props (grass via `%detailtype`) on WVT displacements | N3 `wvt` |
| Painted-alpha displacements (power 3) with hills | N3 |
| func_breakable_surf (one intact, one cracked at spawn), func_breakable | N7 `glass` |
| point_camera + func_monitor | N8 `monitors` |
| prop_physics stack (asleep), breakables (watermelon, bottles), prop_ragdoll, func_door (`ent_fire door1 open`), ladder (`tools/toolsinvisibleladder`), func_illusionary, func_brush | S7 `physics` |
| NPCs: npc_citizen, npc_alyx, npc_vortigaunt (`ai_disable 1` to freeze them) | S2 `faces*` |
| info_overlay, infodecal, move_rope/keyframe_rope | S4 `decals*` |
| trigger_multiple + game_text bay labels | every bay (6 s after entering) |

## Compiling

The anniversary-update HL2 install ships vbsp, vvis and vrad in `Half-Life 2\bin`:

```
python gen_testmap.py          # only if you changed the generator
compile.bat                    # or: compile.bat "D:\SteamLibrary\steamapps\common\Half-Life 2"
```

`compile.bat` runs `vbsp`, `vvis` (full), then `vrad -ldr` and `vrad -hdr`, both with
`-StaticPropLighting -StaticPropPolys`. The two vrad passes leave both lightmap sets in
the bsp, which the port needs because it has had bugs with HDR-only maps. The current
build has no leak and no errors. vbsp's "cached version doesn't exist" and "GameData"
lines are harmless.

**Cubemaps.** The shipped `hl2u_testmap.bsp` has real cubemaps, built on PC HL2
(2026-11-16). There are 19 of each set, all 32x32:

- LDR `materials/maps/hl2u_testmap/c<x>_<y>_<z>.vtf`: DXT1, 4,968 bytes each.
- HDR `….hdr.vtf`: RGBA16161616, 76,536 bytes each.

The vbsp placeholders they replaced were 28,753 and 76,528 bytes.
`compile.bat` produces a bsp with only the placeholders again (like
`hl2u_testmap_nocubemaps.bsp`), so cubemaps must be rebuilt after every recompile.

How they were made, and a pitfall: in the current Steam HL2, `buildcubemaps` renders
every sample and writes loose files to `hl2\materials\maps\hl2u_testmap\`. It then
deletes those files, and the bsp in `hl2\maps\` ends up with the **old placeholder
cubemaps**. Only `cubemapdefault.vtf` changes. So copying that bsp back does not work. What
worked:

1. Run `buildcubemaps` once at `mat_hdr_level 2` and once at `mat_hdr_level 0`, with
   `mat_specular 0`.
2. Copy the loose `.vtf` and `.hdr.vtf` files out while they exist (they live for under a
   second).
3. Pack them into the bsp with
   `bspzip -addorupdatelist <in.bsp> <list> <out.bsp>`, with `VPROJECT` set to the `hl2`
   folder.

The pack list holds pairs of lines: the internal path, then the file on disk.

The console message "env_cubemap used on world geometry without rebuilding map ...
overlays/puddle001a" still appears. It comes from vbsp, which does not patch overlay
materials, and is unrelated to whether the cubemaps were built.

## Installing and running

**PC:** copy `hl2u_testmap.bsp` to `...\Half-Life 2\hl2\maps\`. Copy `pc_tour.cfg` to
`hl2\cfg\` if you want the tour. In the console: `map hl2u_testmap`; once loaded,
`exec pc_tour`, then press F8 to step through the cameras (or type `hl2u_auto0`). The
first load prints "Node Graph out of Date. Rebuilding..." and writes
`maps\graphs\hl2u_testmap.ain`; this is harmless because the map has no AI nodes.

**Wii U:** copy `hl2u_testmap.bsp` to the SD card at `wiiu/hl2u/maps/` and
`wiiu_cmdscript.txt` to `wiiu/hl2u/`. Then put this in `wiiu/hl2u/hl2u_map.txt` (write
it without a BOM):

```
hl2u_testmap engine cmdscript wiiu_cmdscript.txt
```

The script switches on `sv_cheats 1`, `noclip` and `ai_disable 1`, then visits one camera
every 8 s. It prints `echo bay_<name>` 3 s after each `setpos`, so screenshots can be
keyed off those lines. The flashlight is toggled around the `flash` camera (the player
picks up the item_suit at spawn). The script ends with `echo bay_tour_done` at about 200 s.

## Known PC console messages (expected)

- `glasswindow018a_cracked: proxy "WindowGlass" not found` is stock content against the
  2013 client. The material still draws.
- `shadertest/glassbrick: proxy "AnimatedTexture" unable to initialize` is a stock
  material bug, because it animates `$bumpmap`, which it does not have. The refraction
  still draws.
- The "unknown shader" lines for the S8 materials (see above).

## Verified (2026-11-16)

- The bsp compiled with vbsp, full vvis, vrad -ldr and vrad -hdr (level flags 3).
- It loads and runs in PC HL2 (Steam, `-windowed -novid`). All 24 cameras were visited
  in one session with no crash. That run used a copy of the map with an extra
  auto-exec trigger and identical geometry; it produced the `pc_reference/` shots.
- Pitfall found and fixed: putting the ShatteredGlass material (`glasswindowbreak070b`)
  directly on a func_breakable_surf face makes PC HL2 exit silently the moment the pane
  is drawn. Stock maps put `glasswindowbreak070a` on the face and let `$crackmaterial`
  switch to 070b. The generator does that now.
- Cubemaps: the final bsp's pakfile holds 19 LDR and 19 HDR built cubemaps, each
  byte-identical to the file the engine rendered. Nothing else in the pakfile changed,
  and the zip passes its integrity test. The final bsp loads and runs on PC at both
  `mat_hdr_level 2` and `mat_hdr_level 0`.
  `pc_reference/` was shot before the cubemaps existed.
- On HL2U the tour has been run on Cemu and the console (builds d2b3719 and e09d983);
  the bay-by-bay differences found there (refract warp effects nearly invisible,
  unregistered shaders falling back to wireframe) are tracked in docs/RENDERER.md §10.
  Compare each element of a bay with the PC shot, zoomed in, not the whole frame.
