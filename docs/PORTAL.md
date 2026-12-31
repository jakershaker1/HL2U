# Portal

Portal (2007) on the same engine and port layer as Half-Life 2. It is a build
option, not a second copy of the engine: `HL2U_GAME=portal` picks the client and
server modules, the SD card folder and the title metadata, and everything else
is shared source. The default, `HL2U_GAME=hl2`, is the Half-Life 2 build.

## State, 2026-12-31

Played on a Wii U and tested under Cemu 2.6. On the console it runs at about 20 to
35 fps, and it sometimes freezes the whole console; the cause is not known
([HARDWARE_TEST.md](HARDWARE_TEST.md), section 8). The table is from Cemu.

| | |
|---|---|
| Main menu (GamepadUI, Portal's logo and background map) | draws |
| All 26 maps | load and reach their first frames, no crash |
| Portals: views, recursion, coloured rims, static in an unpaired portal | draw |
| Walking through a portal | works (testchmb_a_00) |
| Portal gun, both colours | works (testchmb_a_08) |
| Save and load with portals open | works (testchmb_a_08) |
| Speed | 60 fps in most spots; 41 to 53 with portals in view, CPU-bound |

Not checked: playing a chamber through with a controller, objects and energy
pellets through portals, turrets, the GLaDOS fight, credits, sound by ear, a
side-by-side with the PC game, and the installable (WUP) package on a console. Cemu's speed says
little about the console's; each visible portal draws the scene again.

## Build

As docs/BUILD.md, with one more option and a build directory of its own:

```bash
cmake -S . -B build_portal -DCMAKE_TOOLCHAIN_FILE=$DEVKITPRO/cmake/WiiU.cmake \
      -DWIIU_BUILD=ON -DHL2U_GAME=portal
cmake --build build_portal --target hl2u -j8
```

The target is still called `hl2u`; its output is `portalu.elf` and
`portalu.rpx` in `build_portal/engine_port/`. `tools/package_release.sh` and
`tools/package_wup.py` pack a hardware build from there with `--game portal`;
`tools/stage_hardware.sh` only knows Half-Life 2. GitHub Actions builds and packs
Portal for hardware on every push (job `portal`), and a `v*` tag releases it with
Half-Life 2. On the Wii U Menu the title is "portal:U".

## SD card

Copy `portal`, `hl2` and `platform` from Steam's Portal folder, unmodified:

```
sd:/wiiu/portalu/portal
sd:/wiiu/portalu/hl2          Portal's own hl2 folder, not Half-Life 2's
sd:/wiiu/portalu/platform
```

or the whole folder as `sd:/wiiu/portalu/Portal/`. The game writes only to
`sd:/wiiu/portalu/user/portal` (saves, config, generated gameinfo.txt), so it
shares nothing with a Half-Life 2 install in `sd:/wiiu/hl2u`. The last folder has
to be called `portal`: the engine compares the mod directory's name with it.

`sd:/wiiu/portalu/hl2u_map.txt` works as in docs/TESTING.md
(`testchmb_a_00 engine`).

## What Portal needed

**Game modules.** `tools/vpc_sources.py --game portal` reads
`client_portal.vpc` and `server_portal.vpc`. Valve's sources compiled unchanged.

**Portal surfaces.** `wiiu_portalrefract.cpp`, `wiiu_portal.cpp` and
`wiiu_setz.cpp` in `materialsystem/shaderwiiu`, programs from
`tools/gen_portal_programs.py`. Portals are drawn in Valve's default stencil
mode: `PortalRefract` stage 1 cuts the hole into the stencil buffer, the view is
drawn inside it with a clip plane at the exit portal, and stage 2 draws the rim.
`Portal` is used for the depth doubler, past `r_portal_stencil_depth`. Texture
mode (`r_portal_use_stencils 0`) has not been tried.

**`$selfillum`.** 130 Portal world and model materials mark glowing areas in the
base texture's alpha: indicator lights, buttons, monitors, chamber signs. The
port ignored it. `tools/gen_selfillum_programs.py` derives the variants from the
existing programs. Half-Life 2 materials that ask for it now glow too.

**Scrolling goo.** `nature/hazard_liquid` scrolls `$basetexturetransform`. World
materials honour that matrix only together with `$selfillum`.

## Known gaps

- Model materials: `$phong` (80 materials), `$lightwarptexture` (41).
- World materials: `$ssbump` (42) and `$bumpmap`; they are lit by the plain
  lightmap.
- `decals/decalporthole001b` uses `DecalBaseTimesLightmapAlphaBlendSelfIllum`,
  which the port does not have.

## GamePad: what the two portals see

In game the GamePad's screen is split: the blue portal's view on the left, the
orange portal's on the right. Each is drawn as the portal looks on a wall, the oval
with its burning rim, and through it a camera sitting in the portal looks straight
out. A portal with no partner shows its view too, not the static it has in the
world. A half whose portal is not placed is a closed portal. Menus and
loading still mirror the TV.

- `CPortalRender::HL2U_DrawGamePadViews` (PortalRender.cpp) picks the portals (a
  linked one first, then the nearest) and draws each into its own 427x480 target,
  hole into the stencil buffer, scene, then the rim, with the game's own materials;
  `PaintDRCPortals` (src/engine/drc_panel.cpp) puts the two side by side.
- Portals inside these views show their closed surface, and water is the cheap kind.
- The server sends what is around every open portal (`HL2U_GamePadShowsPortals`,
  portal_player.cpp), so a view stays right when the player is far away.
- Options > Wii U > "GamePad portal resolution (%)" (`hl2u_drcportals_scale`, 25 to
  100, default 100) draws each view into that part of its target and stretches it
  to the half screen. The gamepad menus have it; the classic menus do not.
- `hl2u_drcportals 0` turns it off (the GamePad mirrors the TV). By default one of
  the two views is redrawn each frame, in turn; `hl2u_drcportals_both 1` redraws
  both. In Cemu on testchmb_a_02 the CPU frame time was 8.3 ms off, about 11 ms
  by default and about 13 ms with both.
