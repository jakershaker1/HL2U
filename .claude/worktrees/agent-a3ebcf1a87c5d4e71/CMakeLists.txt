cmake_minimum_required(VERSION 3.10)

# Use CMake's own dependency scanner rather than the compiler's -MD output.
#
# devkitPPC's compilers are native Windows binaries but the build runs from
# the MSYS2 shell, so the two disagree about path style: sources come
# through as /c/Users/..., while the compiler writes its dependency lists
# as C:/Users/... . CMake reads those as relative (no leading slash) and
# prepends the subdirectory, producing "engine_port/C:/Users/...". make
# then treats the drive-letter colon as a target separator and every
# incremental build dies with "multiple target patterns", forcing a full
# rebuild. Must be set before project().
set(CMAKE_DEPENDS_USE_COMPILER FALSE)

project(HL2U)

add_subdirectory(engine_port)
