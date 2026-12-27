#!/usr/bin/env bash
# One-command build for HL2U from a fresh clone.
# Run from the devkitPro MSYS2 shell (Windows) or any Linux shell with DEVKITPRO set.
#
# Usage:
#   ./tools/build_wiiu.sh                  # Cemu build (build/)
#   ./tools/build_wiiu.sh --hw             # Real Wii U hardware release (build_hw/)
#   ./tools/build_wiiu.sh --both           # Both Cemu and hardware builds
#   ./tools/build_wiiu.sh --hw --package   # Build hardware release + package dist/HL2U-<version>-wiiu.zip
#   ./tools/build_wiiu.sh --both --package # Build both + package release zip
#   ./tools/build_wiiu.sh --game ep2       # Episode Two (build_ep2/, build_hw_ep2/); ep1 likewise
#
# A hardware build also makes the installable package, dist/HL2U-<version>-wup.zip,
# if the Wii U common key is available (docs/BUILD.md, "Installable package").
set -euo pipefail

if [ -z "${DEVKITPRO:-}" ]; then
    echo "DEVKITPRO is not set. Run this from the devkitPro MSYS2 shell (or use tools/build_wiiu.ps1)." >&2
    exit 1
fi

REPO_ROOT=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO_ROOT"

MODE="cemu"
GAME="hl2"
PACKAGE=0
JOBS=$(nproc 2>/dev/null || echo 4)
EXTRA_CMAKE_ARGS=()

while [ $# -gt 0 ]; do
    case "$1" in
        --hw|--hardware)
            MODE="hw"
            shift
            ;;
        --cemu)
            MODE="cemu"
            shift
            ;;
        --both|--all)
            MODE="both"
            shift
            ;;
        --package)
            PACKAGE=1
            shift
            ;;
        --game)
            GAME="$2"
            shift 2
            ;;
        -j|--jobs)
            JOBS="$2"
            shift 2
            ;;
        -j*)
            JOBS="${1#-j}"
            shift
            ;;
        -h|--help)
            sed -n '2,14p' "$0" | sed 's/^# \?//'
            exit 0
            ;;
        *)
            EXTRA_CMAKE_ARGS+=("$1")
            shift
            ;;
    esac
done

# Each game is its own image, so each has its own build directories.
case "$GAME" in
    hl2)     SUFFIX="" ;;
    ep1|ep2) SUFFIX="_$GAME" ;;
    *)       echo "--game must be hl2, ep1 or ep2, not '$GAME'" >&2; exit 1 ;;
esac
if [ "$GAME" != "hl2" ] && [ "$PACKAGE" -eq 1 ]; then
    echo "--package only knows the hl2 image so far" >&2
    exit 1
fi

# 1. Build the host-side Latte GPU shader assembler automatically if absent.
if [ ! -x "$REPO_ROOT/tools/bin/latte-assembler" ] && [ ! -x "$REPO_ROOT/tools/bin/latte-assembler.exe" ]; then
    echo "==> Building host tool: latte-assembler"
    sh "$REPO_ROOT/tools/latte-assembler/build.sh"
fi

# Prefer a working Python 3 interpreter (avoiding WindowsApps store stubs in MSYS2).
PYTHON_ARG=()
PYTHON=python3
if ! python3 -c "import sys" >/dev/null 2>&1; then
    for cand in python \
                /c/Users/*/AppData/Local/Programs/Python/Python3*/python.exe \
                /c/Python3*/python.exe; do
        if "$cand" -c "import sys" >/dev/null 2>&1; then
            PYTHON_ARG=("-DPython3_EXECUTABLE=$cand")
            PYTHON="$cand"
            break
        fi
    done
fi

build_tree() {
    local dir="$1"
    local hw_flag="$2"
    echo "==> Configuring $dir (HL2U_HW_RELEASE=$hw_flag)"
    cmake -S "$REPO_ROOT" -B "$REPO_ROOT/$dir" -G "Unix Makefiles" \
          -DCMAKE_TOOLCHAIN_FILE="$DEVKITPRO/cmake/WiiU.cmake" \
          -DCMAKE_BUILD_TYPE=Release \
          -DWIIU_BUILD=ON \
          "-DHL2U_HW_RELEASE=$hw_flag" \
          "-DHL2U_GAME=$GAME" \
          "${PYTHON_ARG[@]}" \
          "${EXTRA_CMAKE_ARGS[@]}"
    echo "==> Building $dir (-j$JOBS)"
    cmake --build "$REPO_ROOT/$dir" -j "$JOBS"
}

if [ "$MODE" = "cemu" ] || [ "$MODE" = "both" ]; then
    build_tree "build$SUFFIX" "OFF"
fi

if [ "$MODE" = "hw" ] || [ "$MODE" = "both" ]; then
    build_tree "build_hw$SUFFIX" "ON"
    if [ "$GAME" = "hl2" ]; then
        "$PYTHON" "$REPO_ROOT/tools/package_wup.py" --if-key
    fi
fi

if [ "$PACKAGE" -eq 1 ]; then
    sh "$REPO_ROOT/tools/package_release.sh"
fi
