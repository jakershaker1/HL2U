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

# HL2U: keep GCC from holding a compare result across a call.
#
# Cemu's PPC recompiler (2.5 and 2.6) loses a volatile CR field that is set in
# one basic block and read by `mfcr` in a later one: the `mfcr` returns stale
# bits. GCC emits exactly that when global CSE lets one compare feed a branch
# before a call and another after it (`mfcr rN` ... `bl` ... `mtcrf 128,rN`).
# The engine's CPhysicsCollision::ConvertConvexToCollideParams skipped its
# loop that way and the player spawn crashed. These two options stop GCC
# forming the shape: 599 sites in the code this build compiles became 36
# (tools/cemu_cr_audit.py), for 0.35% more loaded image. The interpreter and
# real hardware do not need them. docs/CEMU_RECOMPILER_CR_BUG.md has the
# defect and the probes; docs/TESTING.md section 4 has the audit.
#
# Here, before add_subdirectory, so that every target is compiled with them:
# the vendored engine, both game modules, IVP, and the port's own sources.
if(WIIU_BUILD)
    add_compile_options(-fno-gcse -fno-cse-follow-jumps)
endif()

# HL2U: keep GCC from planting PowerPC trap instructions.
#
# Cemu 2.6 hangs on any `tw`/`twi` instruction, conditional or not (see
# docs/AUDIO.md, "Faults found" section 1). GCC emits them where it can prove
# undefined behaviour on one path: -fisolate-erroneous-paths-dereference turns
# a path that dereferences a null pointer into a bare `trap`, and the divide
# the same analysis flags (INT_MIN / -1 in vgui::ListViewPanel::ScrollToItem)
# became `tweqi r31,-1`. The image built at 4b9510a had 1600 `trap` and 3
# conditional traps, almost all in code this build compiles. With
# -fno-isolate-erroneous-paths-dereference ListViewPanel.cpp goes from 1 trap
# to 0; the -attribute twin is the same hazard for nonnull/returns_nonnull
# paths and is turned off with it. Real hardware does not need either, and
# the generated code only loses the trap on a path that is undefined anyway.
if(WIIU_BUILD)
    add_compile_options(-fno-isolate-erroneous-paths-dereference
                        -fno-isolate-erroneous-paths-attribute)
endif()

add_subdirectory(engine_port)
