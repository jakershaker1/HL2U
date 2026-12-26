#!/bin/sh
# Package a ready-to-release HL2U Beta archive under dist/.
#
# Usage:
#   sh tools/package_release.sh [--version <tag>]
#
# Output:
#   dist/HL2U-<version>/            (SD-card-root folder structure + documentation/licenses)
#   dist/HL2U-<version>-wiiu.zip    (ready for GitHub Releases)
set -eu

REPO=$(cd "$(dirname "$0")/.." && pwd)
VERSION=${HL2U_VERSION:-beta}

while [ $# -gt 0 ]; do
    case "$1" in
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

HW_WUHB="$REPO/build_hw/engine_port/hl2u.wuhb"
CEMU_WUHB="$REPO/build/engine_port/hl2u.wuhb"
CEMU_RPX="$REPO/build/engine_port/hl2u.rpx"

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
OUT_NAME="HL2U-${VERSION}"
STAGE_DIR="$REPO/dist/$OUT_NAME"
ZIP_PATH="$REPO/dist/${OUT_NAME}-wiiu.zip"

rm -rf "$STAGE_DIR" "$ZIP_PATH"
mkdir -p "$STAGE_DIR/wiiu/apps" "$STAGE_DIR/wiiu/hl2u"

cp "$PRIMARY_WUHB" "$STAGE_DIR/wiiu/apps/hl2u.wuhb"

if [ -f "$CEMU_RPX" ]; then
    mkdir -p "$STAGE_DIR/cemu"
    cp "$CEMU_RPX" "$STAGE_DIR/cemu/hl2u.rpx"
fi

for doc in README.md RELEASE_NOTES.md LICENSE thirdpartylegalnotices.txt; do
    if [ -f "$REPO/$doc" ]; then
        cp "$REPO/$doc" "$STAGE_DIR/$doc"
    fi
done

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
