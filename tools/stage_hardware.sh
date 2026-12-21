#!/bin/sh
# Build a ready-to-copy SD-card image of the port for a real Wii U (Aroma).
#
#   sh tools/stage_hardware.sh [--flat] [MAP]
#     MAP defaults to "menu" (boot straight to the Half-Life 2 main menu;
#     passing a map name writes sd:/wiiu/hl2u/hl2u_map.txt to boot that map).
#
# By default this stages the unmodified Steam drop-in layout:
#   wiiu/apps/hl2u.wuhb
#   wiiu/hl2u/hl2/...
#   wiiu/hl2u/platform/...
# Pass --flat to stage the older flat layout (hl2/ contents directly in wiiu/hl2u/).
#
# Files are hard-linked (same volume) or copied; nothing is moved and the Steam
# folder is only ever read. Copy the CONTENTS of the stage folder to the SD root.
set -eu

REPO=$(cd "$(dirname "$0")/.." && pwd)
STEAM=${STEAM:-"/c/Program Files (x86)/Steam/steamapps/common/Half-Life 2"}
STAGE=${STAGE:-"${HOME:-/tmp}/hl2u_sd_stage"}
CEMU_SD=${CEMU_SD:-"${APPDATA:-}/Cemu/sdcard/wiiu/hl2u"}

LAYOUT="dropin"
MAP="menu"
while [ $# -gt 0 ]; do
    case "$1" in
        --flat)
            LAYOUT="flat"
            shift
            ;;
        --dropin)
            LAYOUT="dropin"
            shift
            ;;
        *)
            MAP="$1"
            shift
            ;;
    esac
done

if [ -z "${WUHB:-}" ]; then
    if [ -f "$REPO/build_hw/engine_port/hl2u.wuhb" ]; then
        WUHB="$REPO/build_hw/engine_port/hl2u.wuhb"
    else
        WUHB="$REPO/build/engine_port/hl2u.wuhb"
    fi
fi

[ -f "$WUHB" ] || { echo "missing $WUHB (run ./tools/build_wiiu.sh --hw first)"; exit 1; }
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

echo "== launcher ($WUHB)"
lc "$WUHB" "$STAGE/wiiu/apps/hl2u.wuhb"

if [ "$LAYOUT" = "dropin" ]; then
    echo "== hl2/ (unmodified Steam drop-in layout)"
    lctree "$STEAM/hl2" "$DEST/hl2"
    echo "== platform/"
    lctree "$STEAM/platform" "$DEST/platform"
else
    echo "== hl2/ content -> flat layout (minus bin, media, DownloadLists, save, caches, tmp)"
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
    mkdir -p "$DEST/resource" "$DEST/save" "$DEST/cfg"
    cp "$REPO/assets/resource/OptionsSubWiiU.res" "$DEST/resource/OptionsSubWiiU.res"
    if [ -n "$CEMU_SD" ] && [ -d "$CEMU_SD" ]; then
        for c in hl2_sound_misc.vpk.sound.cache hl2_sound_vo_english.vpk.sound.cache; do
            [ -f "$CEMU_SD/$c" ] && lc "$CEMU_SD/$c" "$DEST/$c"
        done
    fi
fi

# Only write hl2u_map.txt when an explicit boot map was requested; with no
# hl2u_map.txt HL2U boots directly into the Half-Life 2 main menu.
if [ "$MAP" != "menu" ]; then
    printf '%s engine\n' "$MAP" > "$DEST/hl2u_map.txt"
fi

echo "== done"
SZ=$(du -sh --count-links "$STAGE" | cut -f1)
echo "stage: $STAGE   layout: $LAYOUT   total: $SZ   boot: $MAP"
