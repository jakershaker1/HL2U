# WiiU cross-toolchain CMake file
#
# Uses the real devkitPro toolchain: devkitPPC (powerpc-eabi-gcc) + wut
# (the open-source Wii U homebrew library), installed via:
#   pacman -S wut wut-tools wiiu-cmake cmake
#
# Requires the DEVKITPRO env var (set by devkitPro's installer/profile,
# e.g. /opt/devkitpro inside the devkitPro MSYS2 shell).
if(NOT DEFINED ENV{DEVKITPRO})
	message(FATAL_ERROR
		"DEVKITPRO is not set. Run this from the 'devkitPro MSYS2' shell, "
		"or install devkitPro (https://devkitpro.org/wiki/Getting_Started).")
endif()

include($ENV{DEVKITPRO}/cmake/WiiU.cmake)
