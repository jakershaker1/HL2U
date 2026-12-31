# HL2U v1.3: Experimental Portal Support

HL2U brings **Half-Life 2** to the **Nintendo Wii U** (Aroma homebrew environment) running Valve's own Source engine code (server, client, studiorender, vphysics/IVP, VGUI2/GameUI, and audio) over a custom **GX2 graphics backend**, **Latte GPU shader suite**, and **AX audio driver**.

> **Important:** The game's maps, models, textures and sounds are not included. You must supply your own legitimately owned PC Steam copy of Half-Life 2 switched to Steam's **`steam_legacy`** (pre-20th Anniversary) branch.

**New in v1.3**
- **portal:U, an experimental port of Portal.** It is a separate app with its own download, icon and saves. It is slower than Half-Life 2 and can freeze the console: read [portal:U](#portalu-experimental) before you install it.
- Glowing parts of materials (`$selfillum`), such as lights and screens, now glow in Half-Life 2 too.
- A workaround for a known Wii U processor fault in code that several threads share, and more detail in the report HL2U writes when the console freezes.
- The source code can also build Half-Life 2: Episode One and Episode Two. They are still in development, so this release has no download for them.

---

## portal:U (experimental)

| Download | What it is |
|---|---|
| `portalU-v1.3-wiiu.zip` | portal:U for Aroma. **Use this one** |
| `portalU-v1.3-wup.zip` | The same game as an installable title. It needs signature patches, and nobody has tried installing it on a console yet |
| `HL2U-v1.3-wiiu.zip`, `HL2U-v1.3-wup.zip` | Half-Life 2, as before |

**Before you start**
- **It can freeze the whole console**, sometimes within a few minutes of starting. The picture stops and no button works. Hold the power button to switch the Wii U off. The cause is not known yet, so save often.
- **It is slow:** about 20 to 35 fps on a real Wii U, lowest with portals in view.
- The whole game has not been played through on a console. Every map loads and runs in the Cemu emulator.
- Some surfaces look flatter than on PC, because their shaders are not ported.

**Installing**
1. Extract `portalU-v1.3-wiiu.zip` to the root of the SD card. The app should end up at `sd:/wiiu/apps/portalu.wuhb`.
2. In Steam, right-click **Portal** -> **Manage** -> **Browse local files**.
3. Copy the `portal`, `hl2` and `platform` folders, unmodified, into `sd:/wiiu/portalu/`. Use the `hl2` folder from Portal, not the one from Half-Life 2.
4. Open **portal:U** from the Wii U Menu.

portal:U and HL2U don't share any files, so you can have both. For the installable title, follow [the steps for HL2U](#installing-as-a-wii-u-title-optional) with `portalU-v1.3-wup.zip`, the folders above and **portalU** in the installer.

**Controls** are HL2U's: **ZR** fires the blue portal and **ZL** the orange one, **A** jumps, **X** picks things up and presses buttons.

**On the GamePad** you see through both portals: blue on the left, orange on the right. **Options -> Wii U -> GamePad portal resolution (%)** makes those views less sharp, which can save some graphics time.

The rest of these notes is about Half-Life 2.

---

## 1. Installation

**You need**
- A Wii U running [Aroma](https://aroma.foryour.cafe/).
- A **FAT32** SD card with at least **4 GB free**.
- Half-Life 2 on Steam, on a PC.

**Steps**
1. **Download** `HL2U-v1.3-wiiu.zip` from this release's *Assets*. (Not the "Source code" downloads: those don't contain the app.)
2. **Extract** it to the root of the SD card, merging with the `wiiu` folder that is already there. The app should end up at `sd:/wiiu/apps/hl2u.wuhb`.
3. **Switch Half-Life 2 to the older version in Steam.** Right-click **Half-Life 2** -> **Properties** -> **Betas**, choose **`steam_legacy`**, and wait for the download to finish. The current default version is not supported.
4. **Open the game's folder.** Right-click **Half-Life 2** -> **Manage** -> **Browse local files**.
5. **Copy the `hl2` and `platform` folders**, unmodified, into `sd:/wiiu/hl2u/`. The card should now look like this:
   ```text
   sd:/wiiu/apps/hl2u.wuhb
   sd:/wiiu/hl2u/hl2/          (hl2_*.vpk, maps/, cfg/, scripts/, ...)
   sd:/wiiu/hl2u/platform/     (platform_misc*.vpk, resource/, ...)
   ```
6. **Put the SD card in the Wii U**, start Aroma, and open **Half-Life 2 (HL2U)** from the Wii U Menu.

If something is missing, HL2U shows what to copy on the TV and GamePad. You don't need to edit any game files: settings, saves and caches go in `sd:/wiiu/hl2u/user/`.

**Updating:** replace `sd:/wiiu/apps/hl2u.wuhb` with the new version. Your saves and settings are kept.

### Installing as a Wii U title (optional)
Most players should use the steps above. `HL2U-v1.3-wup.zip` holds the same game as a title that installs to the console. It plays no differently, and it needs **signature patches**, because the package isn't signed by Nintendo.

> **Signature patches turn off the console's signature check for every title while Aroma runs.** Only install packages you trust. If you remove the patches later, the installed HL2U stops starting; `hl2u.wuhb` doesn't need them.

1. Put `01_sigpatches.rpx` from [SigpatchesModuleWiiU](https://github.com/marco-calautti/SigpatchesModuleWiiU/releases) in `sd:/wiiu/environments/aroma/modules/setup/`, then **restart the console**.
2. Extract `HL2U-v1.3-wup.zip` to the root of the SD card.
3. Put the `hl2` and `platform` folders in `sd:/wiiu/hl2u/`, as in steps 3 to 5 above. The game reads them from the SD card, so the card stays in the console.
4. Open **WUP Installer GX2** and install **HL2U** to **NAND**.
5. Start **Half-Life 2 (HL2U)** from the Wii U Menu. Aroma must be running each time.

You don't need `hl2u.wuhb` as well; both use the same saves and settings. After installing you can delete `sd:/install/HL2U`.

### Running in Cemu
If `cemu/hl2u.rpx` is included in the release archive (built with Cemu JIT workarounds enabled), place your `hl2/` and `platform/` folders under `%APPDATA%\Cemu\sdcard\wiiu\hl2u\` and load `cemu/hl2u.rpx` in Cemu 2.6+. *(Note: the hardware-optimized `hl2u.wuhb` omits Cemu PPC JIT workarounds and requires real hardware or `Cemu.exe --force-interpreter`.)*

---

## 2. Controls

### Wii U GamePad, Pro Controller & Classic Controller
| Input | Action |
|---|---|
| **Left Stick** | Move / Strafe (Navigate menus) |
| **Right Stick** | Look / Aim |
| **Turning the GamePad** | Gyro aim, on top of the right stick. Off by default: turn on **GamePad gyro aim** in **Options -> Gamepad** |
| **ZR** | Primary Attack (`+attack`) |
| **ZL** | Secondary Attack (`+attack2`) |
| **A** | Jump (`+jump`) / Confirm in menus |
| **B** | Reload (`+reload`) / Back in menus |
| **X** | Use / Interact (`+use`) |
| **Y** | Flashlight (`impulse 100`) |
| **L** | Sprint (`+speed`) |
| **R** | Gravity Gun Quick-Swap (`phys_swap`) |
| **Left Stick Click (L3)** | Toggle Crouch (`toggle_duck`) |
| **Right Stick Click (R3)** | Suit Zoom (`+zoom`) |
| **D-Pad Up / Right / Down / Left** | Weapon Categories 1–4 (`slot1`–`slot4`) |
| **GamePad Touch Screen** | Tap menu items and buttons, drag lists and sliders; in the game, tap any weapon you hold on the GamePad's weapon panel |
| **`+` (Plus / Start)** | Pause / Main Menu |
| **`-` (Minus / Select)** | Squad Follow / Stay (`impulse 50`) |
| **HOME** | Wii U HOME Menu (pauses audio cleanly; supports Close Software) |

In-game hints and menus name these buttons (for example `[X] TO USE MOUNTED GUN`). While a USB keyboard is plugged in, in-game hints show its keys instead.

### USB Keyboard & Mouse
Plug any standard USB keyboard and/or USB mouse directly into the Wii U's USB ports:
- Full WASD + Mouse look/aim, weapon number keys, mouse wheel weapon cycling, VGUI menu cursor & focus, quick save (`F6`) / quick load (`F9`), and developer console (`` ` ``).

---

## 3. Menus and the Wii U Options Tab

HL2U starts with menus made for a controller and the GamePad's screen, using the layouts, art and text that are already in your Half-Life 2 files. Everything in them works with the buttons and by touch. To use the classic PC menus instead, set **Options -> Wii U -> Menus** to classic; to come back, tick **Gamepad menus** in the classic Options' **Wii U** tab. Both take effect at once and are remembered.

Open **Options -> Wii U** from the main or pause menu to configure console-specific features live:
- **Debug overlay** (`Off` / `Compact` / `Full` FPS, CPU/GPU timing, and MEM2 stats)
- **Flashlight beam**, **Dynamic shadows**, **Detail props (grass)**, **Particles**, **Bloom / post-process**, **Dynamic lights**, **Decals**, **3D skybox**
- **GamePad gyro aim** and **Invert gyro up/down** in the classic menus' tab; the gamepad menus have them, with the gyro sensitivity, under **Options -> Gamepad**
- **GamePad weapon panel** (toggle between the interactive weapon selector on the GamePad screen and TV mirroring)

---

## 4. What Works

- A Half-Life 2 icon on the Wii U Menu and a splash screen on the TV and GamePad at launch.
- A GamePad weapon panel showing every weapon you hold, and the loading screen on both screens.
- Controller and touch menus with chapter pictures, save thumbnails and button remapping, plus the classic PC menus as a setting.
- Full campaign boot-to-credits engine path (`d1_trainstation_01` through `d3_breen_01`), New Game chapter selection, level transitions, autosaves, quicksaves, and manual save/load.
- Custom GX2 backend at 1280×720 internal resolution (hardware-scaled to the console's TV output mode) with CPU/GPU frame pipelining (`hl2u_gpu_pipeline 1`).
- Latte GPU shaders for `LightmappedGeneric` (`$detail`, `$bumpmap` base fallback, `$envmap`), `WorldVertexTransition`, `VertexLitGeneric` (rigid + 3-bone weighted skinning, normal maps, `$envmap`, `$halflambert`), `Water_DX90` (planar reflection/refraction & cheap water), full `Refract_DX90` (blur, magnifying lenses, cubemap envmap, model/sprite refraction), `Eyes` / `EyeRefract` / `Teeth`, projected flashlight cookies, blob/projected shadows, decals, sprites, particles, and 2D/3D skyboxes.
- AX stereo audio + MP3 music + voice-over lip-sync/choreography (`scenes.image`).
- Clean Aroma `ProcUI` lifecycle (HOME overlay pause/resume and clean return to Wii U Menu saving `config.cfg` and in-flight saves) and built-in crash/hang diagnostics (`sd:/wiiu/hl2u/hl2u_crash.txt`).

---

## 5. Known Limitations

- **Heavy outdoor map frame rates:** Indoor and mid-sized maps run at ~60 fps on real Wii U hardware; heavy CPU-bound outdoor/combat maps (such as `d2_coast_01`, `d1_eli_01`, `d3_breen_01`) run in the ~40–57 fps range on Espresso's main thread. Optional multi-core host threading (`htm` in `sd:/wiiu/hl2u/hl2u_map.txt`) is available for experimentation.
- **Synchronous audio mixing by default:** `snd_mix_async` defaults to `0` (~0.6–0.9 ms/frame on the main thread) because running the async mixer thread on real hardware can trigger a CafeOS core-1 interrupt hang during extended sessions.
- **Rare console freeze:** the whole console can occasionally freeze during play and need its power cycled. One was seen in Ravenholm (`d1_town_01`) while testing v1.2 with gyro aim on; the cause is not known, and it did not come back in short scripted tests with gyro aim on or off. Save often.
- **VSync forced on:** `mat_vsync 0` freezes real Wii U hardware and is intentionally locked to VSync ON.
- **Minor visual differences vs. PC DX9:** Unported niche shaders (`Cloud`, `GooInGlass`, `Camo`, `predator`) draw as wireframe fallbacks; sprite lamp halos use trace visibility rather than hardware occlusion queries (so halos step rather than smoothly fade); render-to-texture shadows default to blob shadows (`r_shadowrendertotexture 0`) for performance.
