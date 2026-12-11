# colorbars: a fixed calibration pattern on the Wii U's TV output, for
# calibrating the HDMI capture card. Standalone: shares nothing with the
# HL2U build (its own build folder, tools/colorbars_wiiu/build).
#
#   /c/devkitPro/msys2/usr/bin/bash.exe -lc 'cd <repo>/tools/colorbars_wiiu &&
#       mkdir -p build && cd build &&
#       cmake .. -DCMAKE_TOOLCHAIN_FILE=$DEVKITPRO/cmake/WiiU.cmake &&
#       cmake --build .'
#
# -> build/colorbars.rpx and build/colorbars.wuhb. The pattern layout is
# defined in gen_pattern.py, which writes pattern_ops.h (compiled in here)
# and pattern.json (read by tools/capture_calibrate.py); both are committed.
cmake_minimum_required(VERSION 3.13)

# Same reason as the root CMakeLists.txt: devkitPPC writes C:/ paths in its
# dependency files and the MSYS2 make cannot read them.
set(CMAKE_DEPENDS_USE_COMPILER FALSE)

project(colorbars C)

if(NOT WIIU)
    message(FATAL_ERROR "colorbars: configure with -DCMAKE_TOOLCHAIN_FILE=$DEVKITPRO/cmake/WiiU.cmake")
endif()

add_executable(colorbars src/main.c src/pattern_draw.c)
target_compile_options(colorbars PRIVATE -O2 -Wall -Wextra -Wno-unused-parameter)

wut_create_rpx(colorbars)
wut_create_wuhb(colorbars
    NAME "HL2U colour bars"
    SHORTNAME "colorbars"
    AUTHOR "HL2U project"
)
