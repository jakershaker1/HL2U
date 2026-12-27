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

option(HL2U_CEMU_WORKAROUNDS
       "Enable GCC codegen workarounds (-fno-gcse, etc.) for Cemu JIT bugs; set OFF for real Wii U hardware"
       ON)

# HL2U: the real-hardware image (docs/BUILD.md "Hardware build profile").
# One switch for everything that only exists for Cemu or for debugging and
# costs time on the console: the Cemu codegen workarounds below are dropped
# (HL2U_CEMU_WORKAROUNDS forced OFF for this configure) and the GPU debug
# kit's per-draw hooks and self-test code are compiled out
# (HL2U_GPU_DEBUG=0, gx2_gpudebug.h). Meant for a second build directory,
# build_hw. Such an image cannot be checked on Cemu's recompiler (it is the
# code the workarounds exist for); use Cemu's interpreter or the console.
option(HL2U_HW_RELEASE
       "Real Wii U hardware image: HL2U_CEMU_WORKAROUNDS=OFF and HL2U_GPU_DEBUG=0"
       OFF)
if(HL2U_HW_RELEASE)
    set(HL2U_CEMU_WORKAROUNDS OFF CACHE BOOL "Forced OFF by HL2U_HW_RELEASE" FORCE)
    add_definitions(-DHL2U_GPU_DEBUG=0)
    add_definitions(-DHL2U_HW_RELEASE=1)
    message(STATUS "HL2U: hardware release profile (no Cemu workarounds, HL2U_GPU_DEBUG=0)")
endif()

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
if(WIIU_BUILD AND HL2U_CEMU_WORKAROUNDS)
    add_compile_options(-fno-gcse -fno-cse-follow-jumps)
endif()

# HL2U: Espresso erratum: a stwcx. needs a dcbst of the same address right
# before it, and GCC's atomic builtins do not emit one (52 sites in the image
# at d00d18ef, HL2U_Crumb and the USB input poll among them, both run every
# frame). The assembler reads this macro file ahead of every compiled file and
# adds it. For real hardware; harmless in Cemu. tools/check_stwcx.py checks
# the linked image. docs/HARDWARE_TEST.md section 8.
if(WIIU_BUILD)
    add_compile_options("$<$<COMPILE_LANGUAGE:C,CXX>:-Wa,${CMAKE_CURRENT_SOURCE_DIR}/engine_port/platform/wiiu/espresso_stwcx.s>")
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
if(WIIU_BUILD AND HL2U_CEMU_WORKAROUNDS)
    add_compile_options(-fno-isolate-erroneous-paths-dereference
                        -fno-isolate-erroneous-paths-attribute)
endif()

# HL2U: compile without strict aliasing, as upstream does.
#
# nillerusr's waf build passes -fno-strict-aliasing to every GCC/Clang target
# (scripts/waifulib/compiler_optimizations.py, the 'gcc' row of the common
# flags), and Valve's own PC builds were MSVC, which never assumes it. IVP and
# Havana pun types everywhere: hk_Rigid_Body_Core::_get_spin() and
# _get_linear_velocity() (ivp/havana/havok/hk_physics/physics.h:115-119)
# return IVP_Core's IVP_U_Float_Point speeds as hk_Vector3&, hk_Matrix3 hands
# out its rows as hk_Vector3 (hk_math/matrix3.inl:51-56), and IVP's own
# vector classes cast between each other (ivu_linear.hxx). With -O2's
# default -fstrict-aliasing GCC may reorder a load through one type past a
# store through the other (which site miscompiles was not isolated). Every
# prop_ragdoll (the d1_trainstation_03 mattresses, the dead citizen) then
# spun at 2000-3600 deg/s and wandered hundreds of units, its ball-socket
# joints pulled up to 17 units apart; with this flag the same ragdolls lie
# where the map puts them, the mattresses' joints within 0.21 units.
# -Wstrict-aliasing=2 over nilusr_ivp + nilusr_vphysics alone warns at about
# 50 distinct header lines, included hundreds of times, and tier0/mathlib
# (threadtools.h, vmatrix.h, vector4d.h) pun the same way, so this applies to
# every target, like upstream.
if(WIIU_BUILD)
    add_compile_options(-fno-strict-aliasing -fno-math-errno -fomit-frame-pointer)
    string(REGEX REPLACE "-O3" "-O2" CMAKE_C_FLAGS_RELEASE "${CMAKE_C_FLAGS_RELEASE}")
    string(REGEX REPLACE "-O3" "-O2" CMAKE_CXX_FLAGS_RELEASE "${CMAKE_CXX_FLAGS_RELEASE}")
    set(CMAKE_C_FLAGS_RELEASE "${CMAKE_C_FLAGS_RELEASE}" CACHE STRING "" FORCE)
    set(CMAKE_CXX_FLAGS_RELEASE "${CMAKE_CXX_FLAGS_RELEASE}" CACHE STRING "" FORCE)
endif()

add_subdirectory(engine_port)
