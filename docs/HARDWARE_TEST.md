# First run on a real Wii U

No run on real hardware is recorded yet; this is the first. Everything below
was verified under Cemu only. See [TESTING.md](TESTING.md) for background.

## 1. Stage the card image (on the PC)

```sh
sh tools/stage_hardware.sh                 # map defaults to d1_trainstation_02
sh tools/stage_hardware.sh d1_trainstation_01   # or name another map
```

This builds `C:\Users\jscha\hl2u_sd_stage\` (about 2.2 GB), mirroring the SD
root. It reads the unmodified Steam HL2 folder (never changes it) and the
`.wuhb` in `build/engine_port/`. The only hand-made files are the port's
`gameinfo.txt` (from `assets/gameinfo/`) and `hl2u_map.txt`; the script writes
both.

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
   before launching (see section 6).

## 4. What to expect

- The load is slow. Under Cemu's interpreter it took about 50 s to the first
  map frame; real hardware is untested, so allow **one to several minutes** with
  a black or static screen. Do not power off for the first 5 minutes.
- The engine path boots into the map named in `hl2u_map.txt` (the word
  `engine` selects Valve's start-up). The game mounts a lot of VPK data from
  the card, so SD speed matters.
- On first run the engine writes to the card: `steam_appid.txt`,
  `cfg/touch.cfg`, `videoconfig_linux.cfg`, `modelsounds.cache`, saves. That is
  expected.

## 5. Changing maps

Edit `sd:/wiiu/hl2u/hl2u_map.txt` (one line, no BOM, LF), e.g.:

```
d1_trainstation_02 engine
```

Maps are the names in `sd:/wiiu/hl2u/maps/` without `.bsp`. Keep the word
`engine`. Start of the game, `d1_trainstation_01`, has a long intro. To
re-stage, run the script with the map name as its argument, or edit the file
on the card directly.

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

There is **no log file on the SD card** today. If the console is not on the
network, a crash leaves no record except what you saw on screen. Write down
anything shown on the TV or GamePad, and photograph it.

## 8. Known risks

- Memory: the port is tuned against Cemu's memory limits; MEM1/MEM2 behaviour
  on the real console is unmeasured. Watch for out-of-memory on larger maps.
- Cemu-only workarounds in [BUILD.md](BUILD.md) (`-fno-gcse` and friends, the
  `realloc` wrap) should be harmless on hardware, but are unproven there.
- Real VPAD/KPAD input and the touch panel have not been run on hardware.
