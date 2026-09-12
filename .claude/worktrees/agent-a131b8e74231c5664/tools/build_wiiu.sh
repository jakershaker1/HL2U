#!/usr/bin/env bash
# Run from the devkitPro MSYS2 shell (needs $DEVKITPRO and the MSYS cmake/make).
set -e

if [ -z "$DEVKITPRO" ]; then
  echo "DEVKITPRO is not set. Run this from the devkitPro MSYS2 shell." >&2
  exit 1
fi

BUILD_DIR="build"

mkdir -p "$BUILD_DIR"
cd "$BUILD_DIR"
cmake .. -DCMAKE_TOOLCHAIN_FILE="$DEVKITPRO/cmake/WiiU.cmake" -DWIIU_BUILD=ON
cmake --build .
