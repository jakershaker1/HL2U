#!/bin/sh
# Build a ready-to-copy SD-card image of the port for a real Wii U (Aroma).
#
#   sh tools/stage_hardware.sh [MAP]        (MAP defaults to "menu": boot to the main
#                                            menu; a map name boots that map)
#
# Output: $STAGE (default C:\Users\jscha\hl2u_sd_stage), mirroring the SD root:
#   wiiu/apps/hl2u.wuhb
#   wiiu/hl2u/...   (hl2/ content, platform/, gameinfo.txt, hl2u_map.txt)
#
# Files are hard-linked (same volume) or copied; nothing is moved and the Steam
# folder is only ever read. Copy the CONTENTS of the stage folder to the SD root.
set -eu

REPO=$(cd "$(dirname "$0")/.." && pwd)
STEAM=${STEAM:-"/c/Program Files (x86)/Steam/steamapps/common/Half-Life 2"}
STAGE=${STAGE:-/c/Users/jscha/hl2u_sd_stage}
CEMU_SD=${CEMU_SD:-"$APPDATA/Cemu/sdcard/wiiu/hl2u"}
MAP=${1:-menu}
WUHB="$REPO/build/engine_port/hl2u.wuhb"

[ -f "$WUHB" ] || { echo "missing $WUHB (build first)"; exit 1; }
[ -d "$STEAM/hl2/maps" ] || { echo "Steam HL2 not found at $STEAM"; exit 1; }
[ -d "$STEAM/platform" ] || { echo "no platform/ in $STEAM"; exit 1; }

DEST="$STAGE/wiiu/hl2u"
rm -rf "$STAGE"
mkdir -p "$STAGE/wiiu/apps" "$DEST"

# link-or-copy SRC DST   (hard link, falling back to copy; never a move)
lc() { ln "$1" "$2" 2>/dev/null || cp -p "$1" "$2"; }

# copy a directory tree with lc
lctree() {
    (cd "$1" && find . -type f) | while IFS= read -r f; do
        mkdir -p "$(dirname "$2/$f")"
        lc "$1/$f" "$2/$f"
    done
}

echo "== launcher"
lc "$WUHB" "$STAGE/wiiu/apps/hl2u.wuhb"

echo "== hl2/ content (minus bin, media, DownloadLists, save, caches, tmp)"
for f in "$STEAM"/hl2/*; do
    n=$(basename "$f")
    case "$n" in
        bin|media|DownloadLists|save|*.tmp|*.cache|gamestate.txt|gameinfo.txt) continue ;;
    esac
    if [ -d "$f" ]; then lctree "$f" "$DEST/$n"; else lc "$f" "$DEST/$n"; fi
done

echo "== platform/"
lctree "$STEAM/platform" "$DEST/platform"

echo "== port files"
cp "$REPO/assets/gameinfo/gameinfo.txt" "$DEST/gameinfo.txt"
# The Wii U options tab's layout (engine_port/nilusr/gameui/OptionsSubWiiU.cpp).
mkdir -p "$DEST/resource"
cp "$REPO/assets/resource/OptionsSubWiiU.res" "$DEST/resource/OptionsSubWiiU.res"
mkdir -p "$DEST/save"
# Sound caches the port itself wrote (Cemu card); the engine rebuilds them if absent.
if [ -d "$CEMU_SD" ]; then
    for c in hl2_sound_misc.vpk.sound.cache hl2_sound_vo_english.vpk.sound.cache; do
        [ -f "$CEMU_SD/$c" ] && lc "$CEMU_SD/$c" "$DEST/$c"
    done
fi
# No BOM, LF, one line.
if [ "$MAP" = menu ]; then
    # A bare "engine" (no map word) boots Valve's start-up path to the main
    # menu (engine_port/src/main.cpp, the HL2U_RunEngine call).
    printf 'engine\n' > "$DEST/hl2u_map.txt"
else
    printf '%s engine\n' "$MAP" > "$DEST/hl2u_map.txt"
fi
# Every chapter selectable in New Game, for testing. valve.rc runs autoexec.cfg
# after config.cfg; sv_unlockedchapters is archived, so the card's config.cfg
# keeps it after the first exit. A new file, never one linked from Steam.
rm -f "$DEST/cfg/autoexec.cfg"
printf 'sv_unlockedchapters 15\n' > "$DEST/cfg/autoexec.cfg"

echo "== done"
SZ=$(du -sh --count-links "$STAGE" | cut -f1)
echo "stage: $STAGE   total: $SZ   map: $(cat "$DEST/hl2u_map.txt")"
