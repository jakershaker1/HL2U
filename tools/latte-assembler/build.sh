#!/bin/sh
# Fetch and build latte-assembler as a HOST tool.
#
# Why this exists:
#   The Wii U GPU has no runtime shader compiler, so GX2 consumes shaders as
#   pre-compiled GFD (.gsh) files. latte-assembler is the tool that turns Latte
#   GPU assembly (.vsh/.psh) into a .gsh.
#
#   It used to ship in devkitPro's wut-tools package but no longer does - see
#   `pacman -Ql wut-tools`, which now lists only elf2rpl/readrpl/rplexportgen/
#   rplimportgen/udplogserver/wuhbtool. It was never in the `wut` repo either.
#   The upstream source is decaf-emu, which is what this script builds from.
#
# What it builds:
#   Only the `assemble` command (Latte assembly -> .gsh). decaf's `compile`
#   command additionally needs glslang and AMD's proprietary Shader Analyzer
#   executable, so it is left out; see main_assemble_only.cpp.
#
# Requirements: git, cmake, make, and a host C++17 compiler.
#   Inside devkitPro's MSYS2 that is:  pacman -S --needed gcc
#
# Usage:  sh tools/latte-assembler/build.sh
# Output: tools/bin/latte-assembler.exe

set -e

HERE=$(cd "$(dirname "$0")" && pwd)
REPO=$(cd "$HERE/../.." && pwd)
WORK="$REPO/build_tools"
DECAF="$WORK/decaf-emu"

mkdir -p "$WORK"

if [ ! -d "$DECAF/.git" ]; then
    echo "==> cloning decaf-emu"
    git clone --depth 1 --no-recurse-submodules \
        https://github.com/decaf-emu/decaf-emu.git "$DECAF"
fi

echo "==> fetching the submodules latte-assembler needs"
# Only these five - not the emulator's SDL/Qt/Vulkan/glslang dependencies.
( cd "$DECAF" && git submodule update --init --depth 1 \
    libraries/excmd libraries/fmt libraries/cpp-peglib libraries/cnl )

echo "==> configuring"
# Ensure a cross-compilation parent shell or CMake invocation does not leak
# target compiler flags or toolchain settings into this host tool build.
unset CC CXX CFLAGS CXXFLAGS LDFLAGS CMAKE_TOOLCHAIN_FILE
cmake -S "$HERE" -B "$WORK/build" -G "Unix Makefiles" \
      -DDECAF_DIR="$DECAF" -DCMAKE_BUILD_TYPE=Release

echo "==> building"
cmake --build "$WORK/build" -j "$(nproc 2>/dev/null || echo 4)"

mkdir -p "$REPO/tools/bin"
cp "$WORK/build/latte-assembler.exe" "$REPO/tools/bin/" 2>/dev/null \
    || cp "$WORK/build/latte-assembler" "$REPO/tools/bin/"

echo "==> installed to $REPO/tools/bin/"
"$REPO/tools/bin/latte-assembler.exe" 2>/dev/null | head -3 \
    || "$REPO/tools/bin/latte-assembler" | head -3
