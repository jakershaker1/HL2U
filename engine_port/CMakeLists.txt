cmake_minimum_required(VERSION 3.10)
project(engine_port)

option(WIIU_BUILD "Enable WiiU-specific build settings" OFF)
option(HL2U_USE_VENDORED_NILUSR "Use vendored Nilusr tree from engine_port/nilusr" ON)

set(HL2U_VENDORED_NILUSR_DIR "${CMAKE_CURRENT_SOURCE_DIR}/nilusr")

set(ENGINE_PORT_SOURCES
        src/main.cpp
        platform/wiiu/platform_wiiu.cpp
        platform/wiiu/dlfcn_wiiu.cpp
)

add_executable(hl2u ${ENGINE_PORT_SOURCES})
target_include_directories(hl2u PUBLIC include)

if(HL2U_USE_VENDORED_NILUSR)
    if(EXISTS "${HL2U_VENDORED_NILUSR_DIR}/README.md")
        # Start wiring the port target to Nilusr headers and build-time discovery.
        target_compile_definitions(hl2u PRIVATE HL2U_HAS_NILUSR_VENDOR=1)
        target_include_directories(hl2u PUBLIC "${HL2U_VENDORED_NILUSR_DIR}/public")

        add_custom_target(hl2u_nilusr_vendor_check ALL
            COMMAND ${CMAKE_COMMAND} -E echo "Using vendored Nilusr from ${HL2U_VENDORED_NILUSR_DIR}"
        )
        add_dependencies(hl2u hl2u_nilusr_vendor_check)

        # Build settings shared by every vendored-Nilusr target.
        #
        # Defines mirror nilusr's own wscript for its Linux build. LINUX/
        # _LINUX here mostly gates portable GCC-builtin code (__sync_*
        # atomics, etc), not real glibc-only APIs — confirmed by the
        # wscript's Android branch (Bionic libc, not glibc) setting the
        # same LINUX=1/_LINUX=1. We don't have real Linux underneath
        # (newlib/wut), but this is the umbrella this codebase actually
        # keys "POSIX + GCC builtins available" off.
        #
        # -std=c++11 -fpermissive likewise matches upstream's wscript.
        # This is 2013-era Source; devkitPPC's GCC 16 defaults to C++20,
        # where reversed operator== candidates make CUtlSymbol's
        # comparisons ambiguous and two-phase lookup rejects tier0's
        # atomics templates.
        add_library(nilusr_build_settings INTERFACE)
        target_compile_definitions(nilusr_build_settings INTERFACE
            LINUX=1
            _LINUX=1
            POSIX=1
            _POSIX=1
            PLATFORM_POSIX=1
            GNUC
            NO_HOOK_MALLOC
            NO_MEMOVERRIDE_NEW_DELETE
        )
        target_compile_options(nilusr_build_settings INTERFACE
            $<$<COMPILE_LANGUAGE:CXX>:-std=c++11>
            $<$<COMPILE_LANGUAGE:CXX>:-fpermissive>
        )

        # First real slice of the engine build: mathlib (Vector/VMatrix/etc),
        # the most self-contained, least OS-coupled library in the tree.
        # Excludes the alternate x86 SIMD backend files (sse.cpp, 3dnow.cpp,
        # powsse.cpp, randsse.cpp, ssenoise.cpp, simdvectormatrix.cpp) —
        # ssemath.h itself routes through common/sse2c.h, a portable scalar
        # stand-in for the handful of SSE intrinsics it needs on PowerPC.
        set(HL2U_NILUSR_MATHLIB_SOURCES
            nilusr/mathlib/color_conversion.cpp
            nilusr/mathlib/halton.cpp
            nilusr/mathlib/lightdesc.cpp
            nilusr/mathlib/mathlib_base.cpp
            nilusr/mathlib/sseconst.cpp
            nilusr/mathlib/sparse_convolution_noise.cpp
            nilusr/mathlib/anorms.cpp
            nilusr/mathlib/bumpvects.cpp
            nilusr/mathlib/IceKey.cpp
            nilusr/mathlib/imagequant.cpp
            # polyhedron.cpp pulls in tier1/utlvector.h -> vstdlib/random.h
            # -> tier1/interface.h, which needs real dlopen()-based module
            # loading (CreateInterface). Real tier1 support, not a mathlib
            # concern — revisit once tier1 gets its own WiiU port pass.
            # nilusr/mathlib/polyhedron.cpp
            nilusr/mathlib/quantize.cpp
            nilusr/mathlib/spherical.cpp
            nilusr/mathlib/vector.cpp
            nilusr/mathlib/vmatrix.cpp
            nilusr/mathlib/almostequal.cpp
        )
        add_library(nilusr_mathlib STATIC ${HL2U_NILUSR_MATHLIB_SOURCES})
        target_include_directories(nilusr_mathlib PUBLIC
            "${HL2U_VENDORED_NILUSR_DIR}/public"
            "${HL2U_VENDORED_NILUSR_DIR}/public/tier0"
            "${HL2U_VENDORED_NILUSR_DIR}/public/mathlib"
            "${HL2U_VENDORED_NILUSR_DIR}/common"
        )
        target_link_libraries(nilusr_mathlib PUBLIC nilusr_build_settings)

        # Second slice: tier0 — platform layer, spew/assert, allocator,
        # command line, and threading. devkitPPC's libpthread.a is an
        # empty stub, but the real pthread implementation (create, join,
        # mutex, cond, TLS) ships in libsysbase.a and is linked by
        # default, so tier0's POSIX threading paths work as-is.
        set(HL2U_NILUSR_TIER0_SOURCES
            nilusr/tier0/commandline.cpp
            nilusr/tier0/cpu.cpp
            nilusr/tier0/cpu_posix.cpp
            nilusr/tier0/dbg.cpp
            nilusr/tier0/mem.cpp
            nilusr/tier0/mem_helpers.cpp
            nilusr/tier0/memstd.cpp
            nilusr/tier0/minidump.cpp
            nilusr/tier0/platform_posix.cpp
            nilusr/tier0/threadtools.cpp
            nilusr/tier0/tier0_strtools.cpp
        )
        add_library(nilusr_tier0 STATIC ${HL2U_NILUSR_TIER0_SOURCES})
        target_include_directories(nilusr_tier0 PUBLIC
            "${HL2U_VENDORED_NILUSR_DIR}/public"
            "${HL2U_VENDORED_NILUSR_DIR}/public/tier0"
            "${HL2U_VENDORED_NILUSR_DIR}/common"
        )
        # tier0's own sources include private headers (tier0_strtools.h,
        # pch_tier0.h) by bare name; upstream's wscript puts '.' on the
        # include path for the same reason.
        target_include_directories(nilusr_tier0 PRIVATE
            "${HL2U_VENDORED_NILUSR_DIR}/tier0"
        )
        target_link_libraries(nilusr_tier0 PUBLIC nilusr_build_settings)
        # tier0/dbg.cpp logs the build flags it was compiled with; upstream
        # injects these from waf (see tier0/wscript), so supply the CMake
        # equivalent.
        target_compile_definitions(nilusr_tier0 PRIVATE
            "WAF_CFLAGS=\"${CMAKE_CXX_FLAGS}\""
            "WAF_LDFLAGS=\"${CMAKE_EXE_LINKER_FLAGS}\""
        )

        # Third slice: tier1 — the utility layer (UtlVector/UtlBuffer,
        # KeyValues, strings, convars, interface registry). Source loads
        # modules dynamically via dlopen; Wii U is one static RPX, so
        # platform/wiiu/compat/dlfcn.h stands in. Source list mirrors
        # upstream tier1/wscript minus its win32-only entries.
        set(HL2U_NILUSR_TIER1_SOURCES
            nilusr/tier1/bitbuf.cpp
            nilusr/tier1/byteswap.cpp
            nilusr/tier1/characterset.cpp
            nilusr/tier1/checksum_crc.cpp
            nilusr/tier1/checksum_md5.cpp
            nilusr/tier1/checksum_sha1.cpp
            nilusr/tier1/commandbuffer.cpp
            nilusr/tier1/convar.cpp
            nilusr/tier1/datamanager.cpp
            nilusr/tier1/diff.cpp
            nilusr/tier1/generichash.cpp
            nilusr/tier1/ilocalize.cpp
            nilusr/tier1/interface.cpp
            nilusr/tier1/KeyValues.cpp
            nilusr/tier1/keyvaluesjson.cpp
            nilusr/tier1/kvpacker.cpp
            nilusr/tier1/lzmaDecoder.cpp
            nilusr/tier1/lzss.cpp
            nilusr/tier1/mempool.cpp
            nilusr/tier1/memstack.cpp
            nilusr/tier1/NetAdr.cpp
            nilusr/tier1/newbitbuf.cpp
            nilusr/tier1/rangecheckedvar.cpp
            nilusr/tier1/reliabletimer.cpp
            nilusr/tier1/snappy-sinksource.cpp
            nilusr/tier1/snappy-stubs-internal.cpp
            nilusr/tier1/snappy.cpp
            nilusr/tier1/sparsematrix.cpp
            nilusr/tier1/splitstring.cpp
            nilusr/tier1/stringpool.cpp
            nilusr/tier1/strtools.cpp
            nilusr/tier1/strtools_unicode.cpp
            nilusr/tier1/tier1.cpp
            nilusr/tier1/tokenreader.cpp
            nilusr/tier1/uniqueid.cpp
            nilusr/tier1/utlbinaryblock.cpp
            nilusr/tier1/utlbuffer.cpp
            nilusr/tier1/utlbufferutil.cpp
            nilusr/tier1/utlstring.cpp
            nilusr/tier1/utlsymbol.cpp
            nilusr/tier1/qsort_s.cpp
            nilusr/utils/lzma/C/LzmaDec.c
        )
        add_library(nilusr_tier1 STATIC ${HL2U_NILUSR_TIER1_SOURCES})
        target_include_directories(nilusr_tier1 PUBLIC
            "${HL2U_VENDORED_NILUSR_DIR}"
            "${HL2U_VENDORED_NILUSR_DIR}/public"
            "${HL2U_VENDORED_NILUSR_DIR}/public/tier0"
            "${HL2U_VENDORED_NILUSR_DIR}/public/tier1"
            "${HL2U_VENDORED_NILUSR_DIR}/common"
            "${CMAKE_CURRENT_SOURCE_DIR}/platform/wiiu/compat"
        )
        target_compile_definitions(nilusr_tier1 PUBLIC TIER1_STATIC_LIB=1)
        target_link_libraries(nilusr_tier1 PUBLIC nilusr_tier0 nilusr_build_settings)

        # Fourth slice: vstdlib — KeyValuesSystem (the symbol table backing
        # every KeyValues document), the ConVar/ConCommand registry, and
        # RNG. Source list mirrors upstream vstdlib/wscript minus its
        # win32-only entries; memoverride.cpp is excluded since the Wii U
        # build does not hook global new/delete (NO_MEMOVERRIDE_NEW_DELETE).
        set(HL2U_NILUSR_VSTDLIB_SOURCES
            nilusr/vstdlib/cvar.cpp
            nilusr/vstdlib/KeyValuesSystem.cpp
            nilusr/vstdlib/random.cpp
            nilusr/vstdlib/vcover.cpp
        )
        add_library(nilusr_vstdlib STATIC ${HL2U_NILUSR_VSTDLIB_SOURCES})
        target_include_directories(nilusr_vstdlib PUBLIC
            "${HL2U_VENDORED_NILUSR_DIR}/public/vstdlib"
        )
        target_include_directories(nilusr_vstdlib PRIVATE
            "${HL2U_VENDORED_NILUSR_DIR}/vstdlib"
        )
        target_link_libraries(nilusr_vstdlib PUBLIC nilusr_tier1 nilusr_build_settings)

        # tier1 and vstdlib are mutually dependent: tier1's KeyValues calls
        # vstdlib's KeyValuesSystem() for its symbol table, while vstdlib is
        # built on tier1's containers. Declaring the cycle makes CMake repeat
        # both on the link line so ld's single left-to-right pass resolves.
        target_link_libraries(nilusr_tier1 PUBLIC nilusr_vstdlib)

        # Fifth slice: tier2 — utilities layered on tier1 that the
        # filesystem and rendering code expect (fileutils, riff/sound
        # parsing, mesh/render helpers, the tier2 interface bootstrap).
        # Source list mirrors upstream tier2/wscript.
        set(HL2U_NILUSR_TIER2_SOURCES
            nilusr/tier2/beamsegdraw.cpp
            nilusr/tier2/defaultfilesystem.cpp
            nilusr/tier2/dmconnect.cpp
            nilusr/tier2/fileutils.cpp
            nilusr/tier2/keybindings.cpp
            nilusr/public/map_utils.cpp
            nilusr/public/materialsystem/MaterialSystemUtil.cpp
            nilusr/tier2/camerautils.cpp
            nilusr/tier2/meshutils.cpp
            nilusr/tier2/p4helpers.cpp
            nilusr/tier2/renderutils.cpp
            nilusr/tier2/riff.cpp
            nilusr/tier2/soundutils.cpp
            nilusr/tier2/tier2.cpp
            nilusr/tier2/util_init.cpp
            nilusr/tier2/utlstreambuffer.cpp
            nilusr/tier2/vconfig.cpp
            nilusr/tier2/keyvaluesmacros.cpp
        )
        add_library(nilusr_tier2 STATIC ${HL2U_NILUSR_TIER2_SOURCES})
        target_include_directories(nilusr_tier2 PUBLIC
            "${HL2U_VENDORED_NILUSR_DIR}/public/tier2"
        )
        target_link_libraries(nilusr_tier2 PUBLIC
            nilusr_tier1 nilusr_mathlib nilusr_build_settings)

        target_link_libraries(nilusr_mathlib PUBLIC nilusr_tier0)
        target_link_libraries(hl2u PRIVATE
            nilusr_tier2 nilusr_mathlib nilusr_vstdlib nilusr_tier1 nilusr_tier0)
    else()
        message(WARNING "HL2U_USE_VENDORED_NILUSR is ON but engine_port/nilusr is missing")
    endif()
endif()

if(WIIU_BUILD OR CAFEOS)
    wut_create_rpx(hl2u)
    wut_create_wuhb(hl2u
        NAME "HL2U"
        SHORTNAME "HL2U"
        AUTHOR "HL2U project"
    )
endif()
