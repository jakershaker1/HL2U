#!/bin/sh
# Package a ready-to-release HL2U archive under dist/.
#
# Usage:
#   sh tools/package_release.sh [--game portal] [--version <tag>]
#
# Output:
#   dist/HL2U-<version>/            (SD-card-root folder structure + documentation/licenses)
#   dist/HL2U-<version>-wiiu.zip    (ready for GitHub Releases)
#   (portalU-<version> with --game portal, from build_portal/)
set -eu

REPO=$(cd "$(dirname "$0")/.." && pwd)
VERSION=${HL2U_VERSION:-dev}
GAME=hl2

while [ $# -gt 0 ]; do
    case "$1" in
        --game)
            GAME="$2"
            shift 2
            ;;
        --version)
            VERSION="$2"
            shift 2
            ;;
        *)
            echo "Unknown option: $1" >&2
            exit 1
            ;;
    esac
done

case "$GAME" in
    hl2)
        NAME=HL2U; APP=hl2u; HW_DIR=build_hw; CEMU_DIR=build ;;
    portal)
        # CEMU_DIR: only packed if it has been built.
        NAME=portalU; APP=portalu; HW_DIR=build_portal; CEMU_DIR=build_portal_cemu ;;
    *)
        echo "Unknown game: $GAME (hl2 or portal)" >&2
        exit 1 ;;
esac

HW_WUHB="$REPO/$HW_DIR/engine_port/$APP.wuhb"
CEMU_WUHB="$REPO/$CEMU_DIR/engine_port/$APP.wuhb"
CEMU_RPX="$REPO/$CEMU_DIR/engine_port/$APP.rpx"

if [ -f "$HW_WUHB" ]; then
    PRIMARY_WUHB="$HW_WUHB"
    PRIMARY_KIND="hardware release (HL2U_HW_RELEASE=ON)"
elif [ -f "$CEMU_WUHB" ]; then
    PRIMARY_WUHB="$CEMU_WUHB"
    PRIMARY_KIND="Cemu/universal build (HL2U_CEMU_WORKAROUNDS=ON)"
else
    echo "error: neither $HW_WUHB nor $CEMU_WUHB exists; run ./tools/build_wiiu.sh --hw first." >&2
    exit 1
fi

GIT_SHA=$(git -C "$REPO" rev-parse --short=8 HEAD 2>/dev/null || echo "unknown")
OUT_NAME="$NAME-${VERSION}"
STAGE_DIR="$REPO/dist/$OUT_NAME"
ZIP_PATH="$REPO/dist/${OUT_NAME}-wiiu.zip"

rm -rf "$STAGE_DIR" "$ZIP_PATH"
mkdir -p "$STAGE_DIR/wiiu/apps" "$STAGE_DIR/wiiu/$APP"

cp "$PRIMARY_WUHB" "$STAGE_DIR/wiiu/apps/$APP.wuhb"

if [ -f "$CEMU_RPX" ]; then
    mkdir -p "$STAGE_DIR/cemu"
    cp "$CEMU_RPX" "$STAGE_DIR/cemu/$APP.rpx"
fi

for doc in README.md RELEASE_NOTES.md LICENSE thirdpartylegalnotices.txt; do
    if [ -f "$REPO/$doc" ]; then
        cp "$REPO/$doc" "$STAGE_DIR/$doc"
    fi
done

if [ "$GAME" = portal ]; then
cat > "$STAGE_DIR/wiiu/portalu/PUT_PORTAL_HL2_AND_PLATFORM_FOLDERS_HERE.txt" <<EOF
portal:U — Portal for Wii U (${VERSION}, build ${GIT_SHA}) — EXPERIMENTAL
============================================================

No Portal game assets are included in this release.

1. In Steam on your PC, right-click Portal -> Manage -> Browse local files.
2. Copy its "portal", "hl2" and "platform" folders, unmodified, into this
   directory so your SD card looks like:

     sd:/wiiu/apps/portalu.wuhb
     sd:/wiiu/portalu/portal/
     sd:/wiiu/portalu/hl2/          (Portal's own hl2 folder, not Half-Life 2's)
     sd:/wiiu/portalu/platform/

   (Saves, settings and caches go in sd:/wiiu/portalu/user/.)

3. Insert the SD card into a Wii U running Aroma and launch "portal:U" from the
   Wii U Menu.

It can freeze the whole console: see "Known Limitations" in RELEASE_NOTES.md.
EOF
else
cat > "$STAGE_DIR/wiiu/hl2u/PUT_HL2_AND_PLATFORM_FOLDERS_HERE.txt" <<EOF
HL2U — Half-Life 2 for Wii U (${VERSION}, build ${GIT_SHA})
============================================================

No Half-Life 2 game assets are included in this release.

1. In Steam on your PC, switch Half-Life 2 to the pre-anniversary branch:
     Right-click Half-Life 2 -> Properties -> Betas -> select "steam_legacy"
2. Open Half-Life 2's local files folder ("Half-Life 2/") and copy BOTH its
   "hl2" and "platform" folders directly into this directory so your SD card
   looks like:

     sd:/wiiu/apps/hl2u.wuhb
     sd:/wiiu/hl2u/hl2/          (contains hl2_*.vpk, maps/, cfg/, ...)
     sd:/wiiu/hl2u/platform/     (contains platform_misc*.vpk, resource/, ...)

   (You do NOT need to modify gameinfo.txt or any file inside hl2/ or platform/.
    HL2U keeps all Wii U configs, caches, and saves separate under
    sd:/wiiu/hl2u/user/.)

3. Insert the SD card into a Wii U running Aroma and launch "Half-Life 2 (HL2U)"
   from the Wii U Menu.
EOF
fi

# Build the .zip using Python's standard library (portable across MSYS2/Windows/Linux).
PY_BIN=""
for cand in python3 python \
            /c/Users/*/AppData/Local/Programs/Python/Python3*/python.exe \
            /c/Python3*/python.exe; do
    if "$cand" -c "import zipfile" >/dev/null 2>&1; then
        PY_BIN="$cand"
        break
    fi
done

if [ -z "$PY_BIN" ]; then
    echo "error: python3/python not found to create $ZIP_PATH" >&2
    exit 1
fi

"$PY_BIN" - "$STAGE_DIR" "$ZIP_PATH" <<'PY'
import os
import sys
import zipfile

stage_dir = sys.argv[1]
zip_path = sys.argv[2]

with zipfile.ZipFile(zip_path, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=6) as zf:
    for root, dirs, files in os.walk(stage_dir):
        dirs.sort()
        files.sort()
        for fname in files:
            full = os.path.join(root, fname)
            rel = os.path.relpath(full, stage_dir).replace("\\", "/")
            zf.write(full, rel)

print(f"packaged: {zip_path} ({os.path.getsize(zip_path) / (1024 * 1024):.2f} MiB)")
PY

echo "bundle : $PRIMARY_WUHB ($PRIMARY_KIND)"
echo "staged : $STAGE_DIR"
