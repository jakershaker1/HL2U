cmake_minimum_required(VERSION 3.10)
project(engine_port)

option(WIIU_BUILD "Enable WiiU-specific build settings" OFF)
# Which game the image is. On PC that is the client.dll/server.dll pair in the
# mod's bin directory plus its gameinfo.txt; here the two modules are linked in,
# so each game is its own image in its own build directory.
#
#   hl2   server_hl2.vpc / client_hl2.vpc
#   ep1   server_episodic.vpc / client_episodic.vpc, mounts episodic/ + hl2/
#   ep2   the same two modules as ep1, mounts ep2/ + episodic/ + hl2/
#   portal  server_portal.vpc / client_portal.vpc, mounts portal/ + hl2/ (docs/PORTAL.md)
#
# Only the mounts (src/engine/appsystem_group.cpp), main.cpp's file check and
# the launcher's title differ between ep1 and ep2.
set(HL2U_GAME "hl2" CACHE STRING "Game to build: hl2, ep1, ep2 or portal")
set_property(CACHE HL2U_GAME PROPERTY STRINGS hl2 ep1 ep2 portal)
if(HL2U_GAME STREQUAL "hl2")
    set(HL2U_VPC_SUFFIX "")
    set(HL2U_GAME_TITLE "Half-Life 2 (HL2U)")
    set(HL2U_GAME_SHORTNAME "HL2U")
elseif(HL2U_GAME STREQUAL "ep1")
    set(HL2U_VPC_SUFFIX ":episodic")
    set(HL2U_GAME_TITLE "Half-Life 2 Ep 1")
    set(HL2U_GAME_SHORTNAME "Half-Life 2 Ep 1")
elseif(HL2U_GAME STREQUAL "ep2")
    set(HL2U_VPC_SUFFIX ":episodic")
    set(HL2U_GAME_TITLE "Half-Life 2 Ep 2")
    set(HL2U_GAME_SHORTNAME "Half-Life 2 Ep 2")
elseif(HL2U_GAME STREQUAL "portal")
    set(HL2U_VPC_SUFFIX ":portal")
    set(HL2U_GAME_TITLE "portal:U")
    set(HL2U_GAME_SHORTNAME "portal:U")
else()
    message(FATAL_ERROR "HL2U_GAME must be hl2, ep1, ep2 or portal, not '${HL2U_GAME}'")
endif()
option(HL2U_USE_VENDORED_NILUSR "Use vendored Nilusr tree from engine_port/nilusr" ON)

# Off by default. What it adds is the link probe, hl2u_linkprobe - an empty
# main() linked against everything, which exists to measure how far that image
# is from runnable, not to be run - and soundsystem, which only the probe's
# history needs.
#
# The real engine itself is NOT behind this option any more. datacache,
# studiorender and vphysics (with IVP) joined hl2u's own link line in every
# configuration in docs/ENGINE_BRINGUP.md section 9.8 (task 2b); the rest of
# the engine (nilusr_engine, nilusr_engine_bootstrap), the HL2 client and
# server DLLs (localised *_module.o objects) and the libraries they need
# joined it in section 9.13 (task 9's link). hl2u links the engine; nothing
# calls Host_Init yet.
option(HL2U_FULL_ENGINE
    "Build the link probe (and soundsystem) on top of the engine hl2u links" OFF)

set(HL2U_VENDORED_NILUSR_DIR "${CMAKE_CURRENT_SOURCE_DIR}/nilusr")

# The rest of what HL2U_GAME (above) decides: the SD card folder, the image's
# file name, and Portal's own defines and include directories.
if(HL2U_GAME STREQUAL "portal")
    set(HL2U_SD_DIR "wiiu/portalu")
    set(HL2U_OUTPUT_NAME "portalu")
    set(HL2U_GAME_DEFINES PORTAL=1 HL2_EPISODIC=1)
    set(HL2U_GAME_SERVER_INCLUDES
        "${HL2U_VENDORED_NILUSR_DIR}/game/shared/portal"
        "${HL2U_VENDORED_NILUSR_DIR}/game/server/hl2"
        "${HL2U_VENDORED_NILUSR_DIR}/game/server/episodic"
        "${HL2U_VENDORED_NILUSR_DIR}/game/shared/Multiplayer"
        "${HL2U_VENDORED_NILUSR_DIR}/game/shared/hl2"
        "${HL2U_VENDORED_NILUSR_DIR}/game/server/portal")
    set(HL2U_GAME_CLIENT_INCLUDES
        "${HL2U_VENDORED_NILUSR_DIR}/game/client/hl2"
        "${HL2U_VENDORED_NILUSR_DIR}/game/client/hl2/elements"
        "${HL2U_VENDORED_NILUSR_DIR}/game/client/portal"
        "${HL2U_VENDORED_NILUSR_DIR}/game/client/portal/vgui"
        "${HL2U_VENDORED_NILUSR_DIR}/game/shared/hl2"
        "${HL2U_VENDORED_NILUSR_DIR}/game/shared/Multiplayer"
        "${HL2U_VENDORED_NILUSR_DIR}/game/shared/portal")
    add_definitions(-DHL2U_GAME_PORTAL=1)
else()
    set(HL2U_SD_DIR "wiiu/hl2u")
    set(HL2U_OUTPUT_NAME "hl2u")
    set(HL2U_GAME_DEFINES "")
    set(HL2U_GAME_SERVER_INCLUDES "")
    set(HL2U_GAME_CLIENT_INCLUDES "")
endif()
add_definitions("-DHL2U_SD_DIR=\"${HL2U_SD_DIR}\"")
message(STATUS "HL2U: game ${HL2U_GAME}, SD card folder ${HL2U_SD_DIR}")

# platform/wiiu/*.cpp used to be listed here, compiled directly into hl2u.
# They are now the hl2u_platform static library, defined below next to the
# vendored targets, because hl2u is no longer the only target that needs them:
# hl2u_linkprobe's undefined list has always carried dlclose, dlsym,
# __sync_bool_compare_and_swap_8 and pthread_kill purely because the objects
# that define them were the executable's own and no archive held them
# (docs/ENGINE_BRINGUP.md section 2.3 counts this as "port objects outside any
# library"). One library, linked by both, removes that whole family.
#
# The move costs nothing at hl2u's end: the library is whole-archived, so the
# same objects reach the same link line, in nearly the same place - see the
# note in HL2U_WHOLE_ARCHIVE_LIBS. It lives inside the vendored-Nilusr block
# because every file in it includes tier0/tier1/tier2 headers and none of them
# could ever build without them.
set(ENGINE_PORT_SOURCES
        src/main.cpp
        # Sound. Source's own audio stack is the closed half of the engine, so
        # this is AX plus a software mixer - see src/audio/snd_wiiu.h.
        src/audio/snd_wiiu.cpp
)

add_executable(hl2u ${ENGINE_PORT_SOURCES})
target_include_directories(hl2u PUBLIC include)
if(HL2U_GAME STREQUAL "ep1")
    target_compile_definitions(hl2u PRIVATE HL2U_GAME_EP1=1)
elseif(HL2U_GAME STREQUAL "ep2")
    target_compile_definitions(hl2u PRIVATE HL2U_GAME_EP2=1)
endif()

if(HL2U_USE_VENDORED_NILUSR)
    if(EXISTS "${HL2U_VENDORED_NILUSR_DIR}/README.md")
        # Start wiring the port target to Nilusr headers and build-time discovery.
        target_compile_definitions(hl2u PRIVATE HL2U_HAS_NILUSR_VENDOR=1)
        target_include_directories(hl2u PUBLIC "${HL2U_VENDORED_NILUSR_DIR}/public")

        # The world module: BSP loading and, eventually, the world render path.
        # Added here rather than to ENGINE_PORT_SOURCES because every file in
        # it needs the vendored headers - it defines the byteswap datadescs
        # that public/bspfile.h only declares.
        #
        # These compile into hl2u itself rather than a static library on
        # purpose: nothing here exposes an interface through InterfaceReg, so
        # there is no whole-archive question to get wrong.
        target_sources(hl2u PRIVATE
            src/world/bsp_swap.cpp
            src/world/bsp_probe.cpp
            src/world/bsp_load.cpp
            src/world/bsp_render.cpp
            src/world/mdl_load.cpp
            src/world/mdl_anim.cpp
            # src/world/studio_glue.cpp used to be listed here: a flat file
            # cache plus its own definitions of the five studiohdr_t /
            # virtualgroup_t methods studio.cpp leaves to its host. Retired in
            # docs/ENGINE_BRINGUP.md section 9.8 (task 2b): models load through
            # g_pMDLCache now, and those five came from datacache/mdlcache.cpp
            # until section 9.13 linked engine/ModelInfo.cpp, whose they are
            # now (same g_pMDLCache calls). Its .ani swap moved with the
            # anim-block load, into src/world/ani_swap.cpp, which is compiled
            # into nilusr_datacache rather than here.
            src/world/ent_load.cpp
            src/world/sky_draw.cpp

            # The vphysics/IVP smoke test, off unless hl2u_map.txt says
            # "physics" (docs/PHYSICS.md). ivp_probe.cpp is built with IVP's
            # own include directories and defines - see the vphysics block.
            src/physics/phys_smoke.cpp
            src/physics/ivp_probe.cpp

            # nilusr/engine/gl_warp.cpp used to be listed here. It is the
            # hl2u_glwarp library now, for the same reason hl2u_platform
            # exists: R_DrawSkyBox/R_LoadSkys/R_UnloadSkys were undefined in
            # every link-probe measurement (3 symbols, 4 sites) purely because
            # the only object defining them was the executable's own. Same
            # file, same flags, same behaviour - see hl2u_glwarp below.

            # The engine-side interfaces Valve's gameui is written against.
            # These DO expose interfaces through InterfaceReg (IVEngineClient,
            # IEngineVGui, IGameUIFuncs, IXboxSystem, IEngineSound,
            # IMatchmaking), but they compile into hl2u itself rather than a
            # static library, so there is no whole-archive question: the
            # executable's own objects are always linked.
            src/engine/engine_client.cpp
            src/engine/engine_vgui.cpp
            src/engine/engine_misc.cpp
            src/engine/gameui_host.cpp
            src/engine/drc_panel.cpp
            src/engine/debug_overlay.cpp
            # The remote debug kit's engine half (docs/HARDWARE_TEST.md 9):
            # the remote console's command handler, hl2u_screenshot and the
            # watchdog ConVars. The rest is platform/wiiu/debugkit_wiiu.cpp.
            src/engine/remote_debug.cpp

            # The port's two CAppSystemGroups (docs/ENGINE_BRINGUP.md section
            # 9.4 task 2): main() starts them instead of calling Connect/Init
            # on each system by hand. Needs nilusr_appframework, which is on
            # hl2u's link line below in every configuration.
            src/engine/appsystem_group.cpp

            # Valve's engine start-up through CEngineAPI, behind the word
            # "engine" in hl2u_map.txt (docs/ENGINE_BRINGUP.md section 9.14).
            src/engine/engine_launcher.cpp
        )
        target_include_directories(hl2u PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/src"
            # bsp_load.cpp builds Valve's own worldbrushdata_t rather than a
            # port-owned structure (docs/WORLD.md section 1), so it includes
            # engine/gl_model_private.h and the headers that reaches:
            # host.h, cmodel.h, idispinfo.h, shadowmgr.h, studio.h, Overlay.h.
            #
            # These were headers only when the loader was written:
            # gl_model_private.h was checked to compile standalone against
            # exactly this set. Since docs/ENGINE_BRINGUP.md section 9.13 the
            # engine objects behind them are linked too, and bsp_load.cpp
            # fills the engine's host_state instead of defining its own.
            "${HL2U_VENDORED_NILUSR_DIR}/engine"
            "${HL2U_VENDORED_NILUSR_DIR}/public/engine"
            "${HL2U_VENDORED_NILUSR_DIR}/common"
        )

        add_custom_target(hl2u_nilusr_vendor_check ALL
            COMMAND ${CMAKE_COMMAND} -E echo "Using vendored Nilusr from ${HL2U_VENDORED_NILUSR_DIR}"
        )
        add_dependencies(hl2u hl2u_nilusr_vendor_check)

        # The commit hash the debug overlay shows (src/engine/debug_overlay.cpp),
        # regenerated on every build; see gitrev.cmake.
        set(HL2U_GITREV_HEADER "${CMAKE_BINARY_DIR}/gen/hl2u_gitrev.h")
        add_custom_target(hl2u_gitrev ALL
            COMMAND ${CMAKE_COMMAND} -DSRC_DIR=${CMAKE_SOURCE_DIR}
                    -DOUT=${HL2U_GITREV_HEADER}
                    -P ${CMAKE_CURRENT_SOURCE_DIR}/gitrev.cmake
            BYPRODUCTS ${HL2U_GITREV_HEADER})
        add_dependencies(hl2u hl2u_gitrev)
        target_include_directories(hl2u PRIVATE "${CMAKE_BINARY_DIR}/gen")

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
            # Espresso is big-endian. platform.h only sets VALVE_LITTLE_ENDIAN
            # for x86/ARM and VALVE_BIG_ENDIAN for _SGI_SOURCE/_X360, so
            # PowerPC would otherwise get NEITHER. The Little*/Big* macros
            # still work via a runtime-detection fallback, which hides the
            # real problem: VALVE_BIG_ENDIAN also controls struct field
            # ORDER. tier0/tslist.h packs Depth+Sequence into one uint32 and
            # updates them atomically (+0x10001 push, -1 pop, &0xffff0000
            # detach), which requires Depth in the low halfword. Get it
            # wrong and pop decrements the ABA sequence counter instead of
            # the depth — silent lock-free list corruption in the thread
            # pool, filesystem and texture manager.
            VALVE_BIG_ENDIAN=1
        )
        target_compile_options(nilusr_build_settings INTERFACE
            $<$<COMPILE_LANGUAGE:CXX>:-std=c++11>
            $<$<COMPILE_LANGUAGE:CXX>:-fpermissive>
            # Source assumes x86's signed char; PowerPC (like ARM) defaults
            # to unsigned, so sentinel checks such as `c == -1` and `c < 0`
            # silently never fire. Upstream's wscript does the same for
            # arm/aarch64 for exactly this reason.
            -fsigned-char
        )

        # First real slice of the engine build: mathlib (Vector/VMatrix/etc),
        # the most self-contained, least OS-coupled library in the tree.
        # ssemath.h routes through common/sse2c.h, a portable scalar
        # stand-in for the SSE intrinsics it needs on PowerPC. sse.cpp
        # reuses the portable paths its ARM port already added (its x86
        # branches are raw inline asm). Still excluded: 3dnow.cpp (x86-only
        # ISA) and randsse/ssenoise/simdvectormatrix, which nothing built
        # so far references.
        set(HL2U_NILUSR_MATHLIB_SOURCES
            nilusr/mathlib/color_conversion.cpp
            nilusr/mathlib/halton.cpp
            nilusr/mathlib/lightdesc.cpp
            nilusr/mathlib/mathlib_base.cpp
            nilusr/mathlib/sse.cpp
            nilusr/mathlib/powsse.cpp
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
            nilusr/tier0/assert_dialog.cpp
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
            nilusr/tier0/vcrmode_posix.cpp
            # HL2U: the backend of public/tier0/vprof.h's Wii U budget
            # scopes (ConVar hl2u_vprof). Port-owned; in tier0 because every
            # library that has a VPROF_BUDGET references it.
            platform/wiiu/vprof_lite_wiiu.cpp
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
            "${CMAKE_CURRENT_SOURCE_DIR}/platform/wiiu/compat"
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
            nilusr/vstdlib/jobthread.cpp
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

        # ------------------------------------------------------------------
        # hl2u_platform: the port's own Espresso/Cafe OS layer.
        #
        # These are the files ENGINE_PORT_SOURCES used to name directly. They
        # are a library now so that hl2u and hl2u_linkprobe can both have
        # them; nothing about what they are or what they do has changed.
        #
        # Defined here, immediately after nilusr_tier2, because that is the
        # deepest vendored dependency any of them has (tier2/tier2.h in
        # inputsystem_wiiu.cpp, tier1/interface.h in dlfcn_wiiu.cpp,
        # tier0/dbg.h in most of them) and nothing later is needed.
        # ------------------------------------------------------------------
        add_library(hl2u_platform STATIC
            platform/wiiu/platform_wiiu.cpp
            platform/wiiu/dlfcn_wiiu.cpp
            platform/wiiu/atomic64_wiiu.cpp
            platform/wiiu/pthread_compat_wiiu.cpp
            # POSIX entry points newlib declares but does not define, the
            # companion to pthread_compat_wiiu.cpp above: alarm (tier0's
            # watchdog), getuid/getpwuid (host_phonehome's user lookup),
            # getrusage (baseserver's CPU stat) and futimes (XUnzip's mtime
            # stamp). Every one of them is a facility this console does not
            # have, and in every case Valve's caller already handles the
            # answer given - see the reasons in the file.
            platform/wiiu/libc_compat_wiiu.cpp
            platform/wiiu/tls_wiiu.cpp
            # Minimal IInputSystem. vguimatsurface dereferences g_pInputSystem
            # unconditionally every frame; Source's real one is SDL-based.
            platform/wiiu/inputsystem_wiiu.cpp
            # The remote debug kit (platform_wiiu.h; docs/HARDWARE_TEST.md
            # section 9): remote console on TCP 4406, hang watchdog, crash
            # handler, and TV/GamePad screenshots.
            platform/wiiu/debugkit_wiiu.cpp
            platform/wiiu/screenshot_wiiu.cpp
            # The GX2 core guard: link wraps (HL2U_GX2_COREGUARD_WRAPS below)
            # that check every command-writing GX2 call runs on GX2's core.
            platform/wiiu/gx2_coreguard_wiiu.cpp
            platform/wiiu/gx2_servant_wiiu.cpp
            # "fscore0": every file call on core 0 (HL2U_FS_CORE_WRAPS below).
            platform/wiiu/fs_core_wiiu.cpp
            # Valve's button/axis name tables, for the four name functions of
            # IInputSystem. The rest of nilusr/inputsystem is the SDL/Win32
            # input system this library replaces.
            "${HL2U_VENDORED_NILUSR_DIR}/inputsystem/key_translation.cpp"
        )
        target_include_directories(hl2u_platform PUBLIC
            "${CMAKE_CURRENT_SOURCE_DIR}/include"
            "${HL2U_VENDORED_NILUSR_DIR}/public"
        )
        target_link_libraries(hl2u_platform PUBLIC
            nilusr_tier2 nilusr_tier1 nilusr_mathlib nilusr_build_settings)

        # ------------------------------------------------------------------
        # nilusr_public_shared: public/ sources that belong to no module.
        #
        # docs/ENGINE_BRINGUP.md section 3.5's "compile once" row, built.
        # Every file here is a public/ source that several .vpc projects list
        # by $File because on PC each of those projects is a separate DLL with
        # its own symbol table. In one image they are one object each, and the
        # duplicate the linker reports is not a disagreement about behaviour -
        # the copies are identical - it is just the DLL layout showing through.
        #
        # Measured before this target existed, from the probe log:
        #   filesystem_init.cpp     nilusr_engine_bootstrap + nilusr_vgui2
        #                           -> 33 reports, the largest non-game pair
        #   filesystem_helpers.cpp  nilusr_engine_bootstrap +
        #                           nilusr_materialsystem + both game DLLs
        #                           -> ParseFileInternal, 4 copies
        #   networkvar.cpp          nilusr_engine_bootstrap + both game DLLs
        #                           -> g_bUseNetworkVars, 3 copies
        #   dt_recv.cpp, sentence.cpp  the game client only, but engine.vpc
        #                           lists both (engine.vpc:265, :334) and the
        #                           engine's references to RecvProp/RecvTable
        #                           and CSentence were being satisfied by the
        #                           client archive - which is exactly the
        #                           cross-module dependency section 3.5's
        #                           export list was about.
        #
        # public/client_class.cpp is deliberately NOT here, and that is a
        # change from what section 3.5 predicted. It predicted g_pClientClassHead
        # would have to be exported by the client module because no other
        # module provided it; since step A that is false - engine/
        # cdll_engine_int.cpp:1669 defines its own, as it does on PC, where
        # client.dll and engine.dll each keep their own ClientClass list and
        # ClientDLL_GetAllClasses() prefers the client's through g_ClientDLL.
        # A third, shared definition would be a NEW permanent duplicate
        # against the engine's. Left in the client archive, where B2
        # localisation makes it private - which is the PC arrangement exactly.
        #
        # DONT_PROTECT_FILEIO_FUNCTIONS is the superset of the flag sets these
        # files are compiled under today (nilusr_vgui2 and nilusr_filesystem
        # both set it); it only lifts protected_things.h's compile-time poison
        # on fopen and friends, and changes no generated code.
        # ------------------------------------------------------------------
        add_library(nilusr_public_shared STATIC
            nilusr/public/filesystem_init.cpp
            nilusr/public/filesystem_helpers.cpp
            nilusr/public/networkvar.cpp
            nilusr/public/dt_recv.cpp
            nilusr/public/sentence.cpp
            # The five below were added after the first localisation pass
            # (step E) measured what the game modules would still have to
            # export, which is the only way to find them: before localisation
            # the linker resolves these references silently against whichever
            # game archive it reaches first, and nothing reports it.
            #
            #   collisionutils.cpp      IsPointInBox, IntersectRayWithOBB,
            #     IsBoxIntersectingRay and 26 more, wanted by nilusr_engine
            #     AND nilusr_public_disp. engine.vpc lists it.
            #   dt_send.cpp             SendProp/SendTable/g_StandardSendProxies,
            #     wanted by nilusr_engine. The exact mirror of dt_recv.cpp
            #     above; engine.vpc lists both.
            #   registry.cpp            the IRegistry* `registry` global,
            #     wanted by nilusr_engine and nilusr_engine_bootstrap.
            #   dt_utlvector_common.cpp AllocateStringHelper.
            #   interpolatortypes.cpp   Interpolator_CurveInterpolate and
            #     friends, wanted by nilusr_choreoobjects. The only one of the
            #     five engine.vpc does NOT list - upstream it is per-game-DLL,
            #     and choreoobjects.vpc's own consumers supply it.
            nilusr/public/collisionutils.cpp
            nilusr/public/dt_send.cpp
            nilusr/public/registry.cpp
            nilusr/public/dt_utlvector_common.cpp
            nilusr/public/interpolatortypes.cpp
        )
        target_compile_definitions(nilusr_public_shared PRIVATE
            DONT_PROTECT_FILEIO_FUNCTIONS=1)
        target_link_libraries(nilusr_public_shared PUBLIC
            nilusr_tier2 nilusr_tier1 nilusr_mathlib nilusr_build_settings)

        # Studio model decode, straight from the vendored tree - the layer the
        # port used to hand-roll in src/world/mdl_load.cpp + mdl_anim.cpp.
        #
        #   studiobyteswap.cpp - StudioByteSwap::ByteswapMDL/VVD/VTX/ANI. The
        #     DECLARE_BYTESWAP_DATADESC()s on mstudiobone_t, Vertex_t and
        #     StripHeader_t in studio.h / optimize.h exist for exactly this:
        #     swap the whole file once, in place, and everything downstream is
        #     endian-agnostic by construction.
        #   studio.cpp        - studiohdr_t / CStudioHdr accessors and
        #     virtualmodel_t::AppendModels (the by-name $includemodel skeleton
        #     merge the port reimplemented in mdl_anim.cpp).
        #   bone_setup.cpp    - InitPose / CalcPose / CalcBoneQuaternion /
        #     ExtractAnimValue: the real frame decode, with procedural bones and
        #     blending the hand-rolled frame-0 version never had.
        #
        # Verified with powerpc-eabi-g++ -fsyntax-only against exactly the
        # world-module flags: 0 errors. Undefined-symbol analysis: everything
        # resolves against nilusr_tier1 (datamanager, byteswap, utl) and
        # nilusr_mathlib (quaternion/matrix), plus the studiohdr_t::
        # GetVirtualModel / FindModel / GetAnimBlock glue that every consumer
        # of studio.cpp has to supply itself - datacache/mdlcache.cpp's copies
        # here (docs/ENGINE_BRINGUP.md section 9.8).
        #
        # Exposes no InterfaceReg, so it stays out of HL2U_WHOLE_ARCHIVE_LIBS.
        add_library(nilusr_studio STATIC
            nilusr/common/studiobyteswap.cpp
            nilusr/public/studio.cpp
            # virtualmodel_t::AppendModels/Sequences/Animations - the $includemodel
            # skeleton/sequence merge. Lives in its own file upstream, not studio.cpp.
            nilusr/public/studio_virtualmodel.cpp
            nilusr/public/bone_setup.cpp
        )
        target_include_directories(nilusr_studio PUBLIC
            "${HL2U_VENDORED_NILUSR_DIR}/common"
        )
        target_link_libraries(nilusr_studio PUBLIC
            nilusr_tier1 nilusr_mathlib nilusr_build_settings)

        # Valve's soundscript system, unmodified.
        #
        # A soundscript is the indirection between a name a map uses
        # ("Trainyard.train_idle") and the wav, volume, pitch and soundlevel it
        # means. HL2 ships 5640 of them across 61 files, and almost everything
        # in the game is referenced this way rather than by filename, so the
        # port needs the resolver before any of it can be played.
        #
        # Taken vendored rather than hand-rolled, per the rule in
        # docs/WORLD.md: all three files compile for this target untouched. The
        # only surprise was where interval.h lives - game/shared, which usually
        # means the game DLL and cbase.h - but it is a standalone two-function
        # header and interval.cpp compiles on its own. Checked by compiling it,
        # not by reading the include line, which is the method section 9.10.13
        # records getting wrong twice.
        add_library(nilusr_soundemitter STATIC
            nilusr/soundemittersystem/soundemittersystembase.cpp
            # CSoundParametersInternal: the volume/pitch/channel/soundlevel
            # string parsing ("VOL_NORM", "SNDLVL_60dB", "PITCH_LOW").
            nilusr/public/SoundParametersInternal.cpp
            # ReadInterval/RandomInterval, for the "0.5,0.8" range spellings.
            nilusr/game/shared/interval.cpp
        )
        target_include_directories(nilusr_soundemitter PUBLIC
            "${HL2U_VENDORED_NILUSR_DIR}/soundemittersystem"
            "${HL2U_VENDORED_NILUSR_DIR}/game/shared"
        )
        target_link_libraries(nilusr_soundemitter PUBLIC
            nilusr_tier1 nilusr_mathlib nilusr_build_settings)

        # scenefilecache: SceneFileCache002, the resident image of compiled
        # VCDs (scenes/scenes.image, in hl2_pak.vpk). Both game DLLs list it
        # in their shared app systems (IServerDLLSharedAppSystems /
        # IClientDLLSharedAppSystems), so CModAppSystemGroup::Create fails
        # without it (docs/ENGINE_BRINGUP.md section 9.14). Upstream it is
        # its own DLL over tier0/tier1 (scenefilecache/wscript); choreoscene.h
        # is used for SCENE_BINARY_TAG only. Linked as a localised module
        # object (hl2u_add_game_module, below), like datacache: it defines
        # IsBufferBinaryVCD, which game/shared/choreoscene.cpp also defines,
        # and a DLL does not export it.
        add_library(nilusr_scenefilecache STATIC
            nilusr/scenefilecache/SceneFileCache.cpp
        )
        target_include_directories(nilusr_scenefilecache PUBLIC
            "${HL2U_VENDORED_NILUSR_DIR}/game/shared"
        )
        target_link_libraries(nilusr_scenefilecache PUBLIC
            nilusr_tier1 nilusr_mathlib nilusr_build_settings)

        # Sixth slice: vpklib + filesystem — VPK archive reading and the
        # filesystem_stdio implementation the engine mounts content
        # through. Source lists mirror upstream vpklib/ and filesystem/
        # wscript; memoverride.cpp is excluded as elsewhere.
        add_library(nilusr_vpklib STATIC nilusr/vpklib/packedstore.cpp)
        target_link_libraries(nilusr_vpklib PUBLIC
            nilusr_tier1 nilusr_mathlib nilusr_build_settings)

        set(HL2U_NILUSR_FILESYSTEM_SOURCES
            nilusr/filesystem/basefilesystem.cpp
            nilusr/filesystem/packfile.cpp
            nilusr/filesystem/filetracker.cpp
            nilusr/filesystem/filesystem_async.cpp
            nilusr/filesystem/filesystem_stdio.cpp
            nilusr/filesystem/linux_support.cpp
            nilusr/filesystem/QueuedLoader.cpp
            nilusr/public/kevvaluescompiler.cpp
            nilusr/public/zip_utils.cpp
        )
        add_library(nilusr_filesystem STATIC ${HL2U_NILUSR_FILESYSTEM_SOURCES})
        target_include_directories(nilusr_filesystem PRIVATE
            "${HL2U_VENDORED_NILUSR_DIR}/filesystem"
        )
        target_compile_definitions(nilusr_filesystem PRIVATE
            FILESYSTEM_STDIO_EXPORTS=1
            DONT_PROTECT_FILEIO_FUNCTIONS=1
            SUPPORT_PACKED_STORE=1
        )
        target_link_libraries(nilusr_filesystem PUBLIC
            nilusr_vpklib nilusr_tier2 nilusr_vstdlib nilusr_build_settings)

        target_link_libraries(nilusr_mathlib PUBLIC nilusr_tier0)

        # Seventh slice: bitmap + vtf — image format conversion and VTF
        # texture loading, both prerequisites of materialsystem.
        set(HL2U_NILUSR_BITMAP_SOURCES
            nilusr/bitmap/ImageByteSwap.cpp
            nilusr/bitmap/colorconversion.cpp
            nilusr/bitmap/float_bm.cpp
            nilusr/bitmap/float_bm2.cpp
            nilusr/bitmap/float_bm3.cpp
            nilusr/bitmap/float_bm_bilateral_filter.cpp
            nilusr/bitmap/float_cube.cpp
            nilusr/bitmap/imageformat.cpp
            nilusr/bitmap/psd.cpp
            nilusr/bitmap/resample.cpp
            nilusr/bitmap/tgaloader.cpp
            nilusr/bitmap/tgawriter.cpp
            nilusr/bitmap/bitmap.cpp
            nilusr/bitmap/float_bm4.cpp
        )
        add_library(nilusr_bitmap STATIC ${HL2U_NILUSR_BITMAP_SOURCES})
        target_include_directories(nilusr_bitmap PRIVATE
            "${HL2U_VENDORED_NILUSR_DIR}/thirdparty/stb"
        )
        target_link_libraries(nilusr_bitmap PUBLIC
            nilusr_tier2 nilusr_mathlib nilusr_build_settings)

        set(HL2U_NILUSR_VTF_SOURCES
            nilusr/vtf/convert_x360.cpp
            nilusr/vtf/vtf.cpp
            nilusr/vtf/s3tc_decode.cpp
        )
        add_library(nilusr_vtf STATIC ${HL2U_NILUSR_VTF_SOURCES})
        target_link_libraries(nilusr_vtf PUBLIC
            nilusr_bitmap nilusr_tier2 nilusr_mathlib nilusr_build_settings)

        # Eighth slice: materialsystem.
        #
        # The repo currently boots the material system on the empty backend,
        # and we are now scaffolding the Wii U-specific backend beside it.
        # The empty implementation remains the fallback compatibility layer
        # while the new GX2 target is brought up. The long-term plan is to
        # replace this shim with a real GX2-backed IShaderAPI/IShaderDevice.
        set(HL2U_NILUSR_SHADERLIB_SOURCES
            nilusr/materialsystem/shaderlib/BaseShader.cpp
            nilusr/materialsystem/shaderlib/ShaderDLL.cpp
            nilusr/materialsystem/shaderlib/shaderlib_cvar.cpp
        )
        add_library(nilusr_shaderlib STATIC ${HL2U_NILUSR_SHADERLIB_SOURCES})
        target_include_directories(nilusr_shaderlib PUBLIC
            "${HL2U_VENDORED_NILUSR_DIR}/materialsystem"
        )
        target_link_libraries(nilusr_shaderlib PUBLIC
            nilusr_tier2 nilusr_mathlib nilusr_build_settings)

        # -------------------------------------------------------------
        # Offline shader pipeline.
        #
        # Latte has no runtime shader compiler, so every shader is assembled
        # on the host by tools/latte-assembler and the result — a GFD (.gsh)
        # container — is embedded in the RPX as a byte array. Loading them off
        # the SD card comes later, with the shader pack described in
        # docs/RENDERER.md section 5.3; a bring-up shader that needs files
        # copied to an SD card before it can fail would be testing deployment,
        # not the GPU.
        #
        # The assembler is not part of devkitPro and is gitignored here (it is
        # built by tools/latte-assembler/build.sh), so a tree without it must
        # still build: bin2c.cmake emits an empty array, and the runtime
        # reports the absence in one log line.
        # -------------------------------------------------------------
        set(HL2U_SHADER_SRC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../shaders/latte")
        set(HL2U_SHADER_GEN_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated/shaders")
        set(HL2U_BIN2C "${CMAKE_CURRENT_SOURCE_DIR}/../tools/bin2c.cmake")

        option(HL2U_AUTO_BUILD_TOOLS
               "Automatically build host tools (latte-assembler) at configure time if missing"
               ON)
        option(HL2U_ALLOW_EMPTY_SHADERS
               "Allow building with empty shader stubs when latte-assembler is unavailable"
               OFF)

        find_program(HL2U_LATTE_ASSEMBLER
            NAMES latte-assembler
            PATHS "${CMAKE_CURRENT_SOURCE_DIR}/../tools/bin"
            NO_DEFAULT_PATH)

        if(NOT HL2U_LATTE_ASSEMBLER AND HL2U_AUTO_BUILD_TOOLS)
            message(STATUS "HL2U: latte-assembler not found in tools/bin - building host tool via tools/latte-assembler/build.sh ...")
            execute_process(
                COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/../tools/latte-assembler/build.sh"
                WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/.."
                RESULT_VARIABLE _latte_build_rc)
            if(NOT _latte_build_rc EQUAL 0)
                message(WARNING "HL2U: tools/latte-assembler/build.sh exited with status ${_latte_build_rc}")
            endif()
            unset(HL2U_LATTE_ASSEMBLER CACHE)
            find_program(HL2U_LATTE_ASSEMBLER
                NAMES latte-assembler
                PATHS "${CMAKE_CURRENT_SOURCE_DIR}/../tools/bin"
                NO_DEFAULT_PATH)
        endif()

        if(NOT HL2U_LATTE_ASSEMBLER)
            if(HL2U_ALLOW_EMPTY_SHADERS)
                message(WARNING
                    "latte-assembler not found in tools/bin - shaders will not be "
                    "built and the GX2 backend will have nothing to draw with. "
                    "Run tools/latte-assembler/build.sh from the devkitPro MSYS2 shell.")
            else()
                message(FATAL_ERROR
                    "latte-assembler not found in tools/bin and could not be built automatically.\n"
                    "Make sure a host C++17 compiler is installed (in devkitPro MSYS2: `pacman -S --needed gcc`), "
                    "or run `sh tools/latte-assembler/build.sh` manually.\n"
                    "To build without shaders anyway, pass -DHL2U_ALLOW_EMPTY_SHADERS=ON.")
            endif()
        endif()

        # Assembles shaders/latte/<name>.{vsh,psh} into a .gsh and wraps it in
        # a header defining <symbol> / <symbol>Size.
        #
        # An optional third argument names a different pixel shader to pair
        # with, and a fourth a different vertex shader, for the common case of
        # several programs sharing one trivial half. Copying the source instead
        # would leave two files to keep in sync for no benefit.
        #
        #   hl2u_add_latte_shader(<name> <symbol> [<psh-name> [<vsh-name>]])
        function(hl2u_add_latte_shader name symbol)
            if(ARGC GREATER 3)
                set(_vsh "${HL2U_SHADER_SRC_DIR}/${ARGV3}.vsh")
            else()
                set(_vsh "${HL2U_SHADER_SRC_DIR}/${name}.vsh")
            endif()
            if(ARGC GREATER 2)
                set(_psh "${HL2U_SHADER_SRC_DIR}/${ARGV2}.psh")
            else()
                set(_psh "${HL2U_SHADER_SRC_DIR}/${name}.psh")
            endif()
            set(_gsh "${HL2U_SHADER_GEN_DIR}/${name}.gsh")
            set(_hdr "${HL2U_SHADER_GEN_DIR}/${name}_gsh.h")

            if(HL2U_LATTE_ASSEMBLER)
                add_custom_command(
                    OUTPUT "${_gsh}"
                    COMMAND ${CMAKE_COMMAND} -E make_directory "${HL2U_SHADER_GEN_DIR}"
                    COMMAND "${HL2U_LATTE_ASSEMBLER}" assemble --align
                            --vsh "${_vsh}" --psh "${_psh}" "${_gsh}"
                    # The assembler itself is a dependency: it is built out of
                    # tree and rebuilding it changes its output (it has had at
                    # least one bug that silently dropped shader metadata), so
                    # a newer binary has to force a reassemble.
                    DEPENDS "${_vsh}" "${_psh}" "${HL2U_LATTE_ASSEMBLER}"
                    COMMENT "Assembling Latte shader ${name}"
                    VERBATIM)

                add_custom_command(
                    OUTPUT "${_hdr}"
                    COMMAND ${CMAKE_COMMAND} "-DINPUT=${_gsh}" "-DOUTPUT=${_hdr}"
                            "-DSYMBOL=${symbol}" -P "${HL2U_BIN2C}"
                    DEPENDS "${_gsh}" "${HL2U_BIN2C}"
                    COMMENT "Embedding ${name}.gsh"
                    VERBATIM)

                add_custom_target(hl2u_shader_${name} DEPENDS "${_hdr}")
                add_dependencies(nilusr_shaderapiwiiu hl2u_shader_${name})
            else()
                # No assembler. Generate the header now, at configure time, so
                # the #include still resolves.
                #
                # If a .gsh from an earlier build is still in the build tree it
                # gets re-embedded rather than discarded - losing the host tool
                # should not silently break a renderer that was working. But
                # nothing will ever regenerate that file, so an edit to the
                # .vsh would be ignored without a word. Say which case this is.
                if(EXISTS "${_gsh}")
                    message(STATUS
                        "  ${name}: re-embedding the previously assembled .gsh. "
                        "Edits to shaders/latte/${name}.* will NOT take effect.")
                else()
                    message(STATUS "  ${name}: not built, embedding an empty blob.")
                endif()

                execute_process(COMMAND ${CMAKE_COMMAND}
                    "-DINPUT=${_gsh}" "-DOUTPUT=${_hdr}" "-DSYMBOL=${symbol}"
                    -P "${HL2U_BIN2C}")
            endif()
        endfunction()

        # The port's own Source shaders. Separate from the vendored
        # stdshaders tree because these are ours, not Valve's - and because
        # stdshaders is 745 files that do not compile without the DX shader
        # binaries they were written against.
        #
        # Must be whole-archived: every shader registers itself from a static
        # initializer that nothing references by symbol.
        add_library(nilusr_shaderwiiu STATIC
            nilusr/materialsystem/shaderwiiu/wiiu_vertexcolor.cpp
            nilusr/materialsystem/shaderwiiu/wiiu_textured.cpp
            nilusr/materialsystem/shaderwiiu/wiiu_world3d.cpp
            nilusr/materialsystem/shaderwiiu/wiiu_lightmapped.cpp
            nilusr/materialsystem/shaderwiiu/wiiu_worldvertextransition.cpp
            nilusr/materialsystem/shaderwiiu/wiiu_vertexlit.cpp
            nilusr/materialsystem/shaderwiiu/wiiu_modulate.cpp
            nilusr/materialsystem/shaderwiiu/wiiu_water.cpp
            nilusr/materialsystem/shaderwiiu/wiiu_character.cpp
            # Wireframe_DX9: the material system's missing-shader fallback,
            # which the engine's debug materials need (section 9.14).
            nilusr/materialsystem/shaderwiiu/wiiu_wireframe.cpp
            # The shaders the engine's own materials name (ENGINE_BRINGUP 9.14:
            # DepthWrite, WriteZ, ShadowBuild, Shadow, EyeGlint,
            # BufferClearObeyStencil and the mat_* diagnostic overlays).
            nilusr/materialsystem/shaderwiiu/wiiu_writez.cpp
            nilusr/materialsystem/shaderwiiu/wiiu_depthwrite.cpp
            nilusr/materialsystem/shaderwiiu/wiiu_shadow.cpp
            nilusr/materialsystem/shaderwiiu/wiiu_shadowbuild.cpp
            nilusr/materialsystem/shaderwiiu/wiiu_shadowmodel.cpp
            nilusr/materialsystem/shaderwiiu/wiiu_eyeglint.cpp
            nilusr/materialsystem/shaderwiiu/wiiu_eyes.cpp
            nilusr/materialsystem/shaderwiiu/wiiu_eyerefract.cpp
            nilusr/materialsystem/shaderwiiu/wiiu_portal.cpp
            nilusr/materialsystem/shaderwiiu/wiiu_portalrefract.cpp
            nilusr/materialsystem/shaderwiiu/wiiu_refract.cpp
            nilusr/materialsystem/shaderwiiu/wiiu_setz.cpp
            nilusr/materialsystem/shaderwiiu/wiiu_core.cpp
            nilusr/materialsystem/shaderwiiu/wiiu_vortwarp.cpp
            nilusr/materialsystem/shaderwiiu/wiiu_bufferclear.cpp
            nilusr/materialsystem/shaderwiiu/wiiu_debugshaders.cpp
            nilusr/materialsystem/shaderwiiu/wiiu_sprite.cpp
            nilusr/materialsystem/shaderwiiu/wiiu_cable.cpp
            nilusr/materialsystem/shaderwiiu/wiiu_volumeclouds.cpp
            nilusr/materialsystem/shaderwiiu/wiiu_aftershock.cpp
            nilusr/materialsystem/shaderwiiu/wiiu_windowimposter.cpp
            nilusr/materialsystem/shaderwiiu/wiiu_spritecard.cpp
            nilusr/materialsystem/shaderwiiu/wiiu_particlesphere.cpp
            nilusr/materialsystem/shaderwiiu/wiiu_occlusion.cpp
            nilusr/materialsystem/shaderwiiu/wiiu_screenspace.cpp)
        target_include_directories(nilusr_shaderwiiu PRIVATE
            "${HL2U_VENDORED_NILUSR_DIR}/materialsystem"
        )
        target_link_libraries(nilusr_shaderwiiu PUBLIC
            nilusr_shaderlib nilusr_tier2 nilusr_mathlib nilusr_build_settings)

        # The active shader backend: a real GX2 IShaderAPI / IShaderDevice /
        # IShaderShadow / IHardwareConfigInternal implementation. The bulk of
        # those interfaces is defaulted in shaderapiwiiu_stubs.h (generated
        # from the preprocessed headers); the .cpp overrides what actually
        # does something.
        add_library(nilusr_shaderapiwiiu STATIC
            nilusr/materialsystem/shaderapiwiiu/shaderapiwiiu.cpp
            nilusr/materialsystem/shaderapiwiiu/gx2_format.cpp
            nilusr/materialsystem/shaderapiwiiu/gx2_framebuffer.cpp
            nilusr/materialsystem/shaderapiwiiu/gx2_texture.cpp
            nilusr/materialsystem/shaderapiwiiu/gx2_mesh.cpp
            nilusr/materialsystem/shaderapiwiiu/gx2_shader.cpp
            nilusr/materialsystem/shaderapiwiiu/gx2_renderstate.cpp
            nilusr/materialsystem/shaderapiwiiu/gx2_draw.cpp
            nilusr/materialsystem/shaderapiwiiu/gx2_meshrender.cpp
            nilusr/materialsystem/shaderapiwiiu/gx2_program.cpp
            nilusr/materialsystem/shaderapiwiiu/gx2_builtinshaders.cpp
            nilusr/materialsystem/shaderapiwiiu/gx2_programcache.cpp
            nilusr/materialsystem/shaderapiwiiu/gx2_shadowstate.cpp
            nilusr/materialsystem/shaderapiwiiu/gx2_sampler.cpp
            nilusr/materialsystem/shaderapiwiiu/gx2_debugdraw.cpp
            nilusr/materialsystem/shaderapiwiiu/gx2_gpudebug.cpp
            nilusr/materialsystem/shaderapiwiiu/gx2_frame.cpp
            nilusr/materialsystem/shaderapiwiiu/gx2_thread.cpp
        )
        target_include_directories(nilusr_shaderapiwiiu PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/include"
            "${HL2U_VENDORED_NILUSR_DIR}/materialsystem"
            "${HL2U_VENDORED_NILUSR_DIR}"
            "${HL2U_VENDORED_NILUSR_DIR}/thirdparty/stb"   # gx2_debugdraw.cpp's error screen
            # generated/shaders/*.gsh.h, included as "shaders/<name>_gsh.h"
            "${CMAKE_CURRENT_BINARY_DIR}/generated"
        )
        # PUBLIC so main.cpp can reach gx2_debugdraw.h. Everything else in
        # here stays private to the backend.
        target_include_directories(nilusr_shaderapiwiiu PUBLIC
            "${HL2U_VENDORED_NILUSR_DIR}/materialsystem/shaderapiwiiu"
        )

        hl2u_add_latte_shader(debug_pos_col g_DebugPosColShader)
        # Shares debug_pos_col's pixel shader - it only passes the interpolated
        # colour through, which is all either vertex shader needs.
        hl2u_add_latte_shader(debug_transform g_DebugTransformShader debug_pos_col)
        hl2u_add_latte_shader(debug_textured g_DebugTexturedShader)
        hl2u_add_latte_shader(tex_vertexcolor g_TexVertexColorShader)
        hl2u_add_latte_shader(lightmapped g_LightmappedShader)
        hl2u_add_latte_shader(vertexlit g_VertexLitShader)
        hl2u_add_latte_shader(vertexlitenvmap g_VertexLitEnvMapShader)
        # HL2U: VertexLitGeneric with $bumpmap (Valve's bump path), generated by
        # tools/gen_vertexlitbump_programs.py: three vertex halves by skinning
        # combo, each paired with the plain and the $envmap pixel half.
        hl2u_add_latte_shader(vertexlitbump g_VertexLitBumpShader)
        hl2u_add_latte_shader(vertexlitbumpskinned g_VertexLitBumpSkinnedShader vertexlitbump)
        hl2u_add_latte_shader(vertexlitbumpweighted g_VertexLitBumpWeightedShader vertexlitbump)
        hl2u_add_latte_shader(vertexlitbumpenvmap g_VertexLitBumpEnvMapShader vertexlitbumpenvmap vertexlitbump)
        hl2u_add_latte_shader(vertexlitbumpenvmapskinned g_VertexLitBumpEnvMapSkinnedShader vertexlitbumpenvmap vertexlitbumpskinned)
        hl2u_add_latte_shader(vertexlitbumpenvmapweighted g_VertexLitBumpEnvMapWeightedShader vertexlitbumpenvmap vertexlitbumpweighted)
        # HL2U: the flashlight passes, unshadowed, generated by
        # tools/gen_flashlight_programs.py: the world pass (one vertex half,
        # plain and WorldVertexTransition pixel halves) and VertexLitGeneric's
        # FLASHLIGHT combo by skinning combo.
        hl2u_add_latte_shader(lmflashlight g_LmFlashlightShader)
        hl2u_add_latte_shader(lmflashlightwvt g_LmFlashlightWvtShader lmflashlightwvt lmflashlight)
        hl2u_add_latte_shader(vlflashlight g_VlFlashlightShader)
        hl2u_add_latte_shader(vlflashlightskinned g_VlFlashlightSkinnedShader vlflashlight)
        hl2u_add_latte_shader(vlflashlightweighted g_VlFlashlightWeightedShader vlflashlight)
        # HL2U: cheap Water (Valve's watercheap_vs20 / _ps2x, BLEND 0), generated
        # by tools/gen_watercheap_programs.py: one vertex half, the pixel half
        # by FRESNEL and MULTITEXTURE.
        hl2u_add_latte_shader(watercheap g_WaterCheapShader)
        hl2u_add_latte_shader(watercheapf g_WaterCheapFShader watercheapf watercheap)
        hl2u_add_latte_shader(watercheapm g_WaterCheapMShader watercheapm watercheap)
        hl2u_add_latte_shader(watercheapfm g_WaterCheapFMShader watercheapfm watercheap)
        # HL2U: UnlitTwoTexture (Valve's unlittwotexture_vs20 / _ps2x).
        hl2u_add_latte_shader(unlittwotexture g_UnlitTwoTextureShader unlittwotexture unlittwotexture)
        hl2u_add_latte_shader(unlittwotextureskinned g_UnlitTwoTextureSkinnedShader unlittwotexture unlittwotextureskinned)
        hl2u_add_latte_shader(unlittwotextureweighted g_UnlitTwoTextureWeightedShader unlittwotexture unlittwotextureweighted)
        # HL2U: full Water (Valve's water_vs20 / water_ps2x), generated by tools/gen_water_programs.py.
        hl2u_add_latte_shader(water_r0_m0_t0_a0 g_Water_R0_M0_T0_A0Shader water_r0_m0_t0_a0 water)
        hl2u_add_latte_shader(water_r1_m0_t0_a0 g_Water_R1_M0_T0_A0Shader water_r1_m0_t0_a0 water)
        hl2u_add_latte_shader(water_r0_m1_t0_a0 g_Water_R0_M1_T0_A0Shader water_r0_m1_t0_a0 water)
        hl2u_add_latte_shader(water_r1_m1_t0_a0 g_Water_R1_M1_T0_A0Shader water_r1_m1_t0_a0 water)
        hl2u_add_latte_shader(water_r0_m0_t1_a0 g_Water_R0_M0_T1_A0Shader water_r0_m0_t1_a0 waterm)
        hl2u_add_latte_shader(water_r1_m0_t1_a0 g_Water_R1_M0_T1_A0Shader water_r1_m0_t1_a0 waterm)
        hl2u_add_latte_shader(water_r0_m1_t1_a0 g_Water_R0_M1_T1_A0Shader water_r0_m1_t1_a0 waterm)
        hl2u_add_latte_shader(water_r1_m1_t1_a0 g_Water_R1_M1_T1_A0Shader water_r1_m1_t1_a0 waterm)
        hl2u_add_latte_shader(water_r0_m0_t0_a1 g_Water_R0_M0_T0_A1Shader water_r0_m0_t0_a1 water)
        hl2u_add_latte_shader(water_r1_m0_t0_a1 g_Water_R1_M0_T0_A1Shader water_r1_m0_t0_a1 water)
        hl2u_add_latte_shader(water_r0_m1_t0_a1 g_Water_R0_M1_T0_A1Shader water_r0_m1_t0_a1 water)
        hl2u_add_latte_shader(water_r1_m1_t0_a1 g_Water_R1_M1_T0_A1Shader water_r1_m1_t0_a1 water)
        hl2u_add_latte_shader(water_r0_m0_t1_a1 g_Water_R0_M0_T1_A1Shader water_r0_m0_t1_a1 waterm)
        hl2u_add_latte_shader(water_r1_m0_t1_a1 g_Water_R1_M0_T1_A1Shader water_r1_m0_t1_a1 waterm)
        hl2u_add_latte_shader(water_r0_m1_t1_a1 g_Water_R0_M1_T1_A1Shader water_r0_m1_t1_a1 waterm)
        hl2u_add_latte_shader(water_r1_m1_t1_a1 g_Water_R1_M1_T1_A1Shader water_r1_m1_t1_a1 waterm)
        # WindowImposter: a cubemap along the eye-to-vertex direction.
        hl2u_add_latte_shader(windowimposter g_WindowImposterShader)
        # gpu-readback probes (shaderapiwiiu.cpp RunGpuReadbackTests): DOT4
        # slot placement, its old broken encoding as a control, cube faces.
        hl2u_add_latte_shader(dbg_alu g_DbgAluShader debug_pos_col dbg_alu)
        hl2u_add_latte_shader(dbg_badslot g_DbgBadSlotShader debug_pos_col dbg_badslot)
        hl2u_add_latte_shader(dbg_cube g_DbgCubeShader dbg_cube debug_pos_col)
        # Detail-textured world surfaces: its own pixel half, but the vertex
        # half is identical to the plain lightmapped one, so it is shared.
        hl2u_add_latte_shader(lightmapped_detail g_LightmappedDetailShader
                              lightmapped_detail lightmapped)
        # ShatteredGlass (func_breakable_surf): dedicated vertex/pixel pair
        # preserving TexCoord2 detail UVs, cutout alpha, unlit factor, and
        # optional envmap/Fresnel reflection.
        hl2u_add_latte_shader(shatteredglass g_ShatteredGlassShader)
        hl2u_add_latte_shader(shatteredglass_envmap g_ShatteredGlassEnvMapShader
                              shatteredglass_envmap shatteredglass)
        # Core: Episode One's Citadel reactor core (skinning 0..3).
        hl2u_add_latte_shader(core g_CoreShader)
        hl2u_add_latte_shader(coreskinned g_CoreSkinnedShader core coreskinned)
        hl2u_add_latte_shader(coreweighted g_CoreWeightedShader core coreweighted)
        # VortWarp (tools/gen_vortwarp_programs.py) and the eyes and teeth under
        # $intro: Episode One's Vortigaunts and the Alyx of its opening.
        hl2u_add_latte_shader(vortwarp g_VortWarpShader)
        hl2u_add_latte_shader(vortwarpskinned g_VortWarpSkinnedShader vortwarp vortwarpskinned)
        hl2u_add_latte_shader(vortwarpweighted g_VortWarpWeightedShader vortwarp vortwarpweighted)
        hl2u_add_latte_shader(eyeswarp g_EyesWarpShader eyes eyeswarp)
        hl2u_add_latte_shader(eyeswarpskinned g_EyesWarpSkinnedShader eyes eyeswarpskinned)
        hl2u_add_latte_shader(eyeswarpweighted g_EyesWarpWeightedShader eyes eyeswarpweighted)
        hl2u_add_latte_shader(teethwarp g_TeethWarpShader vertexlit teethwarp)
        hl2u_add_latte_shader(teethwarpskinned g_TeethWarpSkinnedShader vertexlit teethwarpskinned)
        hl2u_add_latte_shader(teethwarpweighted g_TeethWarpWeightedShader vertexlit teethwarpweighted)
        # Skinned variant; same pixel half, the vertex work differs.
        hl2u_add_latte_shader(vertexlitskinned g_VertexLitSkinnedShader
                              vertexlit)
        # Weighted skinning; same pixel half again, up to three bones blended.
        hl2u_add_latte_shader(vertexlitweighted g_VertexLitWeightedShader
                              vertexlit)
        # Its own pixel shader; the vertex half is identical to the plain
        # lightmapped one, so it is shared rather than copied.
        hl2u_add_latte_shader(worldvertextransition g_WorldVertexTransitionShader
                              worldvertextransition lightmapped)
        # Its own pixel shader, but the transform vertex shader, so a
        # missing program still draws in the right place.
        hl2u_add_latte_shader(debug_magenta g_DebugMagentaShader
                              debug_magenta debug_transform)
        # The engine's own materials' shaders (shaderwiiu/wiiu_shadow.cpp and
        # friends). depthuv*.vsh are the shared vertex halves - position,
        # texcoord transform, modulation colour - in unskinned, rigid and
        # weighted forms; three pixel halves pair with each.
        hl2u_add_latte_shader(shadow g_ShadowShader)
        hl2u_add_latte_shader(eyeglint g_EyeGlintShader)
        # Eyes and Teeth: vertex halves generated from the vertexlit
        # ones by tools/gen_eyes_programs.py; teeth share vertexlit's pixel half.
        hl2u_add_latte_shader(eyes g_EyesShader)
        hl2u_add_latte_shader(eyesskinned g_EyesSkinnedShader eyes)
        hl2u_add_latte_shader(eyesweighted g_EyesWeightedShader eyes)
        hl2u_add_latte_shader(teeth g_TeethShader vertexlit)
        hl2u_add_latte_shader(teethskinned g_TeethSkinnedShader vertexlit)
        hl2u_add_latte_shader(teethweighted g_TeethWeightedShader vertexlit)
        # EyeRefract: the eyes vertex halves, its own pixel half.
        hl2u_add_latte_shader(eyerefract g_EyeRefractShader eyerefract eyes)
        hl2u_add_latte_shader(eyerefractskinned g_EyeRefractSkinnedShader eyerefract eyesskinned)
        hl2u_add_latte_shader(eyerefractweighted g_EyeRefractWeightedShader eyerefract eyesweighted)
        hl2u_add_latte_shader(shadowbuild g_ShadowBuildShader
                              shadowbuild depthuv)
        hl2u_add_latte_shader(shadowbuildskinned g_ShadowBuildSkinnedShader
                              shadowbuild depthuvskinned)
        hl2u_add_latte_shader(shadowbuildweighted g_ShadowBuildWeightedShader
                              shadowbuild depthuvweighted)
        # ShadowModel: a render-to-texture shadow projected onto a model.
        hl2u_add_latte_shader(shadowmodel g_ShadowModelShader)
        hl2u_add_latte_shader(shadowmodelskinned g_ShadowModelSkinnedShader
                              shadowmodel shadowmodelskinned)
        hl2u_add_latte_shader(shadowmodelweighted g_ShadowModelWeightedShader
                              shadowmodel shadowmodelweighted)
        hl2u_add_latte_shader(depthwrite g_DepthWriteShader
                              depthwrite depthuv)
        hl2u_add_latte_shader(depthwriteskinned g_DepthWriteSkinnedShader
                              depthwrite depthuvskinned)
        hl2u_add_latte_shader(depthwriteweighted g_DepthWriteWeightedShader
                              depthwrite depthuvweighted)
        hl2u_add_latte_shader(depthwritecolor g_DepthWriteColorShader
                              depthwrite_color depthuv)
        hl2u_add_latte_shader(depthwritecolorskinned g_DepthWriteColorSkinnedShader
                              depthwrite_color depthuvskinned)
        hl2u_add_latte_shader(depthwritecolorweighted g_DepthWriteColorWeightedShader
                              depthwrite_color depthuvweighted)
        # Refract: screen-space refraction ((b0/b1) x (e0/e1) x skinning 0..3).
        hl2u_add_latte_shader(refract_b0_e0 g_RefractB0E0Shader
                              refract_b0_e0 refract)
        hl2u_add_latte_shader(refract_b0_e0_skinned g_RefractB0E0SkinnedShader
                              refract_b0_e0 refractskinned)
        hl2u_add_latte_shader(refract_b0_e0_weighted g_RefractB0E0WeightedShader
                              refract_b0_e0 refractweighted)
        hl2u_add_latte_shader(refract_b1_e0 g_RefractB1E0Shader
                              refract_b1_e0 refract)
        hl2u_add_latte_shader(refract_b1_e0_skinned g_RefractB1E0SkinnedShader
                              refract_b1_e0 refractskinned)
        hl2u_add_latte_shader(refract_b1_e0_weighted g_RefractB1E0WeightedShader
                              refract_b1_e0 refractweighted)
        hl2u_add_latte_shader(refract_b0_e1 g_RefractB0E1Shader
                              refract_b0_e1 refract)
        hl2u_add_latte_shader(refract_b0_e1_skinned g_RefractB0E1SkinnedShader
                              refract_b0_e1 refractskinned)
        hl2u_add_latte_shader(refract_b0_e1_weighted g_RefractB0E1WeightedShader
                              refract_b0_e1 refractweighted)
        hl2u_add_latte_shader(refract_b1_e1 g_RefractB1E1Shader
                              refract_b1_e1 refract)
        hl2u_add_latte_shader(refract_b1_e1_skinned g_RefractB1E1SkinnedShader
                              refract_b1_e1 refractskinned)
        hl2u_add_latte_shader(refract_b1_e1_weighted g_RefractB1E1WeightedShader
                              refract_b1_e1 refractweighted)
        # Portal's portal surfaces (tools/gen_portal_programs.py).
        hl2u_add_latte_shader(portalrefract_s0 g_PortalRefractS0Shader portalrefract_s0 portalrefract)
        hl2u_add_latte_shader(portalrefract_s1 g_PortalRefractS1Shader portalrefract_s1 portalrefract)
        hl2u_add_latte_shader(portalrefract_s2 g_PortalRefractS2Shader portalrefract_s2 portalrefract)
        hl2u_add_latte_shader(portal g_PortalShader)
        hl2u_add_latte_shader(portalaltview g_PortalAltViewShader portal portalaltview)
        # tools/gen_volumeclouds_programs.py: Episode Two's Citadel storm.
        hl2u_add_latte_shader(volumeclouds g_VolumeCloudsShader)
        hl2u_add_latte_shader(volumecloudsskinned g_VolumeCloudsSkinnedShader volumeclouds)
        hl2u_add_latte_shader(volumecloudsweighted g_VolumeCloudsWeightedShader volumeclouds)
        # tools/gen_aftershock_programs.py: Episode Two's Combine sphere.
        hl2u_add_latte_shader(aftershock g_AftershockShader)
        hl2u_add_latte_shader(aftershockskinned g_AftershockSkinnedShader aftershock)
        hl2u_add_latte_shader(aftershockweighted g_AftershockWeightedShader aftershock)
        # The mat_* diagnostic overlays. DebugLuxels reuses the textured pixel
        # half; Fillrate the transform vertex half.
        hl2u_add_latte_shader(debugluxel g_DebugLuxelShader
                              tex_vertexcolor debugluxel)
        hl2u_add_latte_shader(fillrate g_FillrateShader
                              fillrate debug_transform)
        hl2u_add_latte_shader(debugdepth g_DebugDepthShader)
        # Sprite: the textured vertex half, its own pixel half.
        hl2u_add_latte_shader(sprite g_SpriteShader
                              sprite tex_vertexcolor)
        hl2u_add_latte_shader(spriteskinned g_SpriteSkinnedShader
                              sprite tex_vertexcolorskinned)
        hl2u_add_latte_shader(spriteweighted g_SpriteWeightedShader
                              sprite tex_vertexcolorweighted)
        # Cable: its own pair.
        hl2u_add_latte_shader(cable g_CableShader cable cable)
        # $selfillum (tools/gen_selfillum_programs.py): the pixel half differs, and
        # the world's vertex half applies $basetexturetransform.
        hl2u_add_latte_shader(lightmapped_si g_LightmappedSiShader lightmapped_si lightmapped_si)
        hl2u_add_latte_shader(lightmapped_detail_si g_LightmappedDetailSiShader lightmapped_detail_si lightmapped_si)
        hl2u_add_latte_shader(vertexlit_si g_VertexLitSiShader vertexlit_si vertexlit)
        hl2u_add_latte_shader(vertexlit_si_skinned g_VertexLitSiSkinnedShader vertexlit_si vertexlitskinned)
        hl2u_add_latte_shader(vertexlit_si_weighted g_VertexLitSiWeightedShader vertexlit_si vertexlitweighted)
        hl2u_add_latte_shader(vertexlitenvmap_si g_VertexLitEnvMapSiShader vertexlitenvmap_si vertexlitenvmap)
        hl2u_add_latte_shader(vertexlitbump_si g_VertexLitBumpSiShader vertexlitbump_si vertexlitbump)
        hl2u_add_latte_shader(vertexlitbump_si_skinned g_VertexLitBumpSiSkinnedShader vertexlitbump_si vertexlitbumpskinned)
        hl2u_add_latte_shader(vertexlitbump_si_weighted g_VertexLitBumpSiWeightedShader vertexlitbump_si vertexlitbumpweighted)
        hl2u_add_latte_shader(vertexlitbumpenvmap_si g_VertexLitBumpEnvMapSiShader vertexlitbumpenvmap_si vertexlitbump)
        hl2u_add_latte_shader(vertexlitbumpenvmap_si_skinned g_VertexLitBumpEnvMapSiSkinnedShader vertexlitbumpenvmap_si vertexlitbumpskinned)
        hl2u_add_latte_shader(vertexlitbumpenvmap_si_weighted g_VertexLitBumpEnvMapSiWeightedShader vertexlitbumpenvmap_si vertexlitbumpweighted)
        # Height fog into alpha, for the world under water (tools/gen_heightfog_programs.py).
        hl2u_add_latte_shader(lightmapped_hf g_LightmappedHfShader lightmapped_hf lightmapped_hf)
        hl2u_add_latte_shader(worldvertextransition_hf g_WorldVertexTransitionHfShader worldvertextransition_hf lightmapped_hf)
        hl2u_add_latte_shader(lightmapped_detail_hf g_LightmappedDetailHfShader lightmapped_detail_hf lightmapped_hf)
        hl2u_add_latte_shader(lightmapped_si_hf g_LightmappedSiHfShader lightmapped_si_hf lightmapped_si_hf)
        hl2u_add_latte_shader(lightmapped_detail_si_hf g_LightmappedDetailSiHfShader lightmapped_detail_si_hf lightmapped_si_hf)
        hl2u_add_latte_shader(vertexlitenvmap_hf g_VertexLitEnvMapHfShader vertexlitenvmap_hf vertexlitenvmap_hf)
        hl2u_add_latte_shader(vertexlit_hf g_VertexLitHfShader vertexlit_hf vertexlit_hf)
        hl2u_add_latte_shader(vertexlitskinned_hf g_VertexLitSkinnedHfShader vertexlit_hf vertexlitskinned_hf)
        hl2u_add_latte_shader(vertexlitweighted_hf g_VertexLitWeightedHfShader vertexlit_hf vertexlitweighted_hf)
        hl2u_add_latte_shader(vertexlitbump_hf g_VertexLitBumpHfShader vertexlitbump_hf vertexlitbump_hf)
        hl2u_add_latte_shader(vertexlitbumpskinned_hf g_VertexLitBumpSkinnedHfShader vertexlitbump_hf vertexlitbumpskinned_hf)
        hl2u_add_latte_shader(vertexlitbumpweighted_hf g_VertexLitBumpWeightedHfShader vertexlitbump_hf vertexlitbumpweighted_hf)
        hl2u_add_latte_shader(vertexlitbumpenvmap_hf g_VertexLitBumpEnvMapHfShader vertexlitbumpenvmap_hf vertexlitbump_hf)
        hl2u_add_latte_shader(vertexlitbumpenvmapskinned_hf g_VertexLitBumpEnvMapSkinnedHfShader vertexlitbumpenvmap_hf vertexlitbumpskinned_hf)
        hl2u_add_latte_shader(vertexlitbumpenvmapweighted_hf g_VertexLitBumpEnvMapWeightedHfShader vertexlitbumpenvmap_hf vertexlitbumpweighted_hf)
        hl2u_add_latte_shader(vertexlitenvmap_si_hf g_VertexLitEnvMapSiHfShader vertexlitenvmap_si_hf vertexlitenvmap_hf)
        hl2u_add_latte_shader(vertexlit_si_hf g_VertexLitSiHfShader vertexlit_si_hf vertexlit_hf)
        hl2u_add_latte_shader(vertexlit_si_skinned_hf g_VertexLitSiSkinnedHfShader vertexlit_si_hf vertexlitskinned_hf)
        hl2u_add_latte_shader(vertexlit_si_weighted_hf g_VertexLitSiWeightedHfShader vertexlit_si_hf vertexlitweighted_hf)
        hl2u_add_latte_shader(vertexlitbump_si_hf g_VertexLitBumpSiHfShader vertexlitbump_si_hf vertexlitbump_hf)
        hl2u_add_latte_shader(vertexlitbump_si_skinned_hf g_VertexLitBumpSiSkinnedHfShader vertexlitbump_si_hf vertexlitbumpskinned_hf)
        hl2u_add_latte_shader(vertexlitbump_si_weighted_hf g_VertexLitBumpSiWeightedHfShader vertexlitbump_si_hf vertexlitbumpweighted_hf)
        hl2u_add_latte_shader(vertexlitbumpenvmap_si_hf g_VertexLitBumpEnvMapSiHfShader vertexlitbumpenvmap_si_hf vertexlitbump_hf)
        hl2u_add_latte_shader(vertexlitbumpenvmap_si_skinned_hf g_VertexLitBumpEnvMapSiSkinnedHfShader vertexlitbumpenvmap_si_hf vertexlitbumpskinned_hf)
        hl2u_add_latte_shader(vertexlitbumpenvmap_si_weighted_hf g_VertexLitBumpEnvMapSiWeightedHfShader vertexlitbumpenvmap_si_hf vertexlitbumpweighted_hf)
        hl2u_add_latte_shader(particlesphere g_ParticleSphereShader
                              particlesphere particlesphere)
        # The screen-space effects: ssfx.vsh with each ss_*.psh.
        hl2u_add_latte_shader(ss_bloomadd g_SsBloomaddShader
                              ss_bloomadd ssfx)
        hl2u_add_latte_shader(ss_copy g_SsCopyShader
                              ss_copy ssfx)
        hl2u_add_latte_shader(ss_constant g_SsConstantShader
                              ss_constant ssfx)
        hl2u_add_latte_shader(ss_lumcompare g_SsLumcompareShader
                              ss_lumcompare ssfx)
        hl2u_add_latte_shader(ss_downsample_nohdr g_SsDownsampleNohdrShader
                              ss_downsample_nohdr ssfx)
        hl2u_add_latte_shader(ss_downsample_avg g_SsDownsampleAvgShader
                              ss_downsample_avg ssfx)
        hl2u_add_latte_shader(ss_blur g_SsBlurShader
                              ss_blur ssfx)
        hl2u_add_latte_shader(ss_engine_post g_SsEnginePostShader
                              ss_engine_post ssfx)
        hl2u_add_latte_shader(ss_engine_post_cc1 g_SsEnginePostCc1Shader
                              ss_engine_post_cc1 ssfx)
        hl2u_add_latte_shader(ss_engine_post_cc2 g_SsEnginePostCc2Shader
                              ss_engine_post_cc2 ssfx)
        hl2u_add_latte_shader(ss_engine_post_cc3 g_SsEnginePostCc3Shader
                              ss_engine_post_cc3 ssfx)
        hl2u_add_latte_shader(ss_engine_post_cc4 g_SsEnginePostCc4Shader
                              ss_engine_post_cc4 ssfx)
        hl2u_add_latte_shader(ss_floatcombine g_SsFloatcombineShader
                              ss_floatcombine ssfx)
        hl2u_add_latte_shader(ss_motion1 g_SsMotion1Shader
                              ss_motion1 ssfx)
        hl2u_add_latte_shader(ss_motion2 g_SsMotion2Shader
                              ss_motion2 ssfx)
        hl2u_add_latte_shader(ss_motion3 g_SsMotion3Shader
                              ss_motion3 ssfx)
        hl2u_add_latte_shader(ss_intro0 g_SsIntro0Shader
                              ss_intro0 ssfx)
        hl2u_add_latte_shader(ss_intro1 g_SsIntro1Shader
                              ss_intro1 ssfx)
        hl2u_add_latte_shader(ss_intro2 g_SsIntro2Shader
                              ss_intro2 ssfx)
        hl2u_add_latte_shader(ss_intro3 g_SsIntro3Shader
                              ss_intro3 ssfx)
        hl2u_add_latte_shader(ss_intro4 g_SsIntro4Shader
                              ss_intro4 ssfx)
        hl2u_add_latte_shader(ss_intro5 g_SsIntro5Shader
                              ss_intro5 ssfx)
        hl2u_add_latte_shader(ss_intro6 g_SsIntro6Shader
                              ss_intro6 ssfx)
        hl2u_add_latte_shader(ss_intro7 g_SsIntro7Shader
                              ss_intro7 ssfx)
        hl2u_add_latte_shader(ss_intro8 g_SsIntro8Shader
                              ss_intro8 ssfx)
        # SpriteCard: vertex halves spritecard{0,1,2,dual}.vsh by pixel halves
        # spritecard_*.psh (the pairs the HL2 content uses).
        hl2u_add_latte_shader(sc_anim_0 g_SC_anim_0
                              spritecard_anim spritecard0)
        hl2u_add_latte_shader(sc_anim_1 g_SC_anim_1
                              spritecard_anim spritecard1)
        hl2u_add_latte_shader(sc_anim_2 g_SC_anim_2
                              spritecard_anim spritecard2)
        hl2u_add_latte_shader(sc_plain_0 g_SC_plain_0
                              spritecard_plain spritecard0)
        hl2u_add_latte_shader(sc_plain_1 g_SC_plain_1
                              spritecard_plain spritecard1)
        hl2u_add_latte_shader(sc_plain_2 g_SC_plain_2
                              spritecard_plain spritecard2)
        hl2u_add_latte_shader(sc_animself_0 g_SC_animself_0
                              spritecard_animself spritecard0)
        hl2u_add_latte_shader(sc_animself_1 g_SC_animself_1
                              spritecard_animself spritecard1)
        hl2u_add_latte_shader(sc_animself_2 g_SC_animself_2
                              spritecard_animself spritecard2)
        hl2u_add_latte_shader(sc_self_0 g_SC_self_0
                              spritecard_self spritecard0)
        hl2u_add_latte_shader(sc_self_1 g_SC_self_1
                              spritecard_self spritecard1)
        hl2u_add_latte_shader(sc_self_2 g_SC_self_2
                              spritecard_self spritecard2)
        hl2u_add_latte_shader(sc_animadd2_0 g_SC_animadd2_0
                              spritecard_animadd2 spritecard0)
        hl2u_add_latte_shader(sc_animadd2_1 g_SC_animadd2_1
                              spritecard_animadd2 spritecard1)
        hl2u_add_latte_shader(sc_animadd2_2 g_SC_animadd2_2
                              spritecard_animadd2 spritecard2)
        hl2u_add_latte_shader(sc_dualanim g_SC_dualanim
                              spritecard_dualanim spritecarddual)
        hl2u_add_latte_shader(sc_dualanimself g_SC_dualanimself
                              spritecard_dualanimself spritecarddual)
        # tools/gen_splinecard_program.py: $splinetype, the rope particles.
        hl2u_add_latte_shader(sc_spline g_SC_spline
                              spritecard_plain splinecard)
        # nilusr_bitmap for ImageLoader::GetMemRequired/ImageFormatInfo, which
        # gx2_format.cpp uses to size uploads from the source format rather
        # than assuming 4 bytes per texel.
        target_link_libraries(nilusr_shaderapiwiiu PUBLIC
            nilusr_bitmap nilusr_tier2 nilusr_mathlib nilusr_build_settings)

        # Built as a compile-only reference, and deliberately NOT linked into
        # hl2u. It registers the same interface version strings as
        # shaderapiwiiu (SHADERAPI/SHADER_DEVICE/SHADER_DEVICE_MGR/
        # HARDWARECONFIG/DEBUG_TEXTURE_INFO/SHADERSHADOW). InterfaceReg
        # prepends to a global list and CreateInterface returns the first
        # match, so linking both would make the choice of backend depend on
        # static initialiser order — and the whole-archive flags below would
        # guarantee both sets registered. Keep it out of
        # HL2U_WHOLE_ARCHIVE_LIBS and out of the hl2u link line.
        add_library(nilusr_shaderapiempty STATIC
            nilusr/materialsystem/shaderapiempty/shaderapiempty.cpp)
        target_include_directories(nilusr_shaderapiempty PRIVATE
            "${HL2U_VENDORED_NILUSR_DIR}/materialsystem"
        )
        target_link_libraries(nilusr_shaderapiempty PUBLIC
            nilusr_tier2 nilusr_mathlib nilusr_build_settings)

        set(HL2U_NILUSR_MATERIALSYSTEM_SOURCES
            nilusr/materialsystem/CColorCorrection.cpp
            nilusr/materialsystem/cmaterial.cpp
            nilusr/materialsystem/cmaterial_queuefriendly.cpp
            nilusr/materialsystem/CMaterialSubRect.cpp
            nilusr/materialsystem/cmaterialvar.cpp
            nilusr/materialsystem/cmatnullrendercontext.cpp
            nilusr/materialsystem/colorspace.cpp
            nilusr/materialsystem/ctexture.cpp
            # public/filesystem_helpers.cpp moved to nilusr_public_shared:
            # nilusr_engine_bootstrap and both game DLLs list it too, so four
            # copies of ParseFileInternal met on the probe's link line.
            nilusr/materialsystem/imagepacker.cpp
            nilusr/materialsystem/mat_stub.cpp
            nilusr/materialsystem/materialsystem_global.cpp
            nilusr/materialsystem/morph.cpp
            nilusr/materialsystem/occlusionquerymgr.cpp
            nilusr/materialsystem/shadersystem.cpp
            nilusr/materialsystem/texturemanager.cpp
            nilusr/materialsystem/pch_materialsystem.cpp
            nilusr/materialsystem/cmaterialdict.cpp
            nilusr/materialsystem/cmaterialsystem.cpp
            nilusr/materialsystem/cmatlightmaps.cpp
            nilusr/materialsystem/cmatrendercontext.cpp
            nilusr/materialsystem/cmatqueuedrendercontext.cpp
            nilusr/materialsystem/ctexturecompositor.cpp
        )
        add_library(nilusr_materialsystem STATIC
            ${HL2U_NILUSR_MATERIALSYSTEM_SOURCES})
        target_include_directories(nilusr_materialsystem PRIVATE
            "${HL2U_VENDORED_NILUSR_DIR}/materialsystem"
            "${HL2U_VENDORED_NILUSR_DIR}"
        )
        target_link_libraries(nilusr_materialsystem PUBLIC
            nilusr_shaderlib nilusr_vtf nilusr_bitmap nilusr_tier2
            nilusr_vstdlib nilusr_mathlib nilusr_build_settings)

        # First non-rendering engine integration slice. Keep this compile-only
        # until the host/client/server module boundary is wired: the legacy
        # engine target mixes renderer, audio, and platform entry points in one
        # shared library. This target proves the host, filesystem, networking,
        # and system glue can compile for Espresso without changing the active
        # GX2 backend.
        set(HL2U_NILUSR_ENGINE_BOOTSTRAP_SOURCES
            nilusr/engine/common.cpp
            nilusr/engine/cvar.cpp
            nilusr/engine/filesystem_engine.cpp
            nilusr/engine/host.cpp
            nilusr/engine/host_cmd.cpp
            nilusr/engine/host_state.cpp
            nilusr/engine/initmathlib.cpp
            nilusr/engine/net_chan.cpp
            nilusr/engine/net_synctags.cpp
            nilusr/engine/net_ws.cpp
            nilusr/engine/networkstringtable.cpp
            nilusr/engine/networkstringtableclient.cpp
            nilusr/engine/networkstringtableserver.cpp
            nilusr/engine/quakedef.cpp
            nilusr/engine/sys_dll.cpp
            nilusr/engine/sys_dll2.cpp
            nilusr/engine/sys_engine.cpp
            nilusr/engine/sys_stubwind.cpp
            nilusr/engine/zone.cpp
            # public/filesystem_helpers.cpp, filesystem_init.cpp and
            # networkvar.cpp moved to nilusr_public_shared - each was
            # compiled by two to four targets at once. See that target.
        )
        add_library(nilusr_engine_bootstrap STATIC
            ${HL2U_NILUSR_ENGINE_BOOTSTRAP_SOURCES})
        target_include_directories(nilusr_engine_bootstrap PUBLIC
            "${HL2U_VENDORED_NILUSR_DIR}/engine"
            "${HL2U_VENDORED_NILUSR_DIR}/public"
            "${HL2U_VENDORED_NILUSR_DIR}/public/engine"
            "${HL2U_VENDORED_NILUSR_DIR}/public/engine/audio"
            "${HL2U_VENDORED_NILUSR_DIR}/public/tier0"
            "${HL2U_VENDORED_NILUSR_DIR}/public/tier1"
            "${HL2U_VENDORED_NILUSR_DIR}/common"
            "${HL2U_VENDORED_NILUSR_DIR}/engine/audio"
            "${CMAKE_CURRENT_SOURCE_DIR}/platform/wiiu/compat")
        target_compile_definitions(nilusr_engine_bootstrap PRIVATE
            ENGINE_DLL=1
            DISABLE_STEAM=1
            NO_STEAM=1
            NO_WARN_X86_INTRINSICS=1
            VERSION_SAFE_STEAM_API_INTERFACES=1
            USE_CONVARS=1)
        # This is a compile-only probe. Do not link its dependencies here:
        # doing so would force the renderer/VGUI archives to rebuild whenever
        # the engine slice is tested.
        target_link_libraries(nilusr_engine_bootstrap PRIVATE nilusr_build_settings)

        # Compile-only HL2 server slice. The client VPC pulls in renderer and
        # material-facing code, so it stays outside this non-rendering pass;
        # server gameplay is the next independent module boundary to validate.
        # Resolve the exact HL2 source set from server_base.vpc and
        # server_hl2.vpc. A recursive glob also picks up other games,
        # stale experiments, and sources whose headers belong to a different
        # Nilusr revision.
        find_package(Python3 COMPONENTS Interpreter REQUIRED)
        set(HL2U_GAME_SERVER_MANIFEST
            "${CMAKE_CURRENT_BINARY_DIR}/generated/${HL2U_GAME}_server_sources.cmake")
        file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/generated")
        execute_process(
            COMMAND "${Python3_EXECUTABLE}"
                    "${CMAKE_CURRENT_SOURCE_DIR}/../tools/vpc_sources.py"
                    --nilusr "${HL2U_VENDORED_NILUSR_DIR}"
                    --project "game/server${HL2U_VPC_SUFFIX}"
                    --output-variable HL2U_NILUSR_GAME_SERVER_SOURCES
                    # Compiled once into nilusr_public_shared instead - see
                    # that target. These are public/ sources that several
                    # .vpc projects list by $File because on PC each project
                    # is its own DLL; here they are one object each.
                    --exclude public/filesystem_helpers.cpp
                    --exclude public/networkvar.cpp
                    --exclude public/collisionutils.cpp
                    --exclude public/dt_send.cpp
                    --exclude public/registry.cpp
                    --exclude public/dt_utlvector_common.cpp
                    --exclude public/interpolatortypes.cpp
            WORKING_DIRECTORY "${HL2U_VENDORED_NILUSR_DIR}/game/server"
            RESULT_VARIABLE HL2U_VPC_RESULT
            OUTPUT_VARIABLE HL2U_VPC_OUTPUT
            ERROR_VARIABLE HL2U_VPC_ERROR)
        if(NOT HL2U_VPC_RESULT EQUAL 0)
            message(FATAL_ERROR
                "Failed to generate the HL2 server source manifest: "
                "${HL2U_VPC_ERROR}")
        endif()
        file(WRITE "${HL2U_GAME_SERVER_MANIFEST}" "${HL2U_VPC_OUTPUT}")
        include("${HL2U_GAME_SERVER_MANIFEST}")
        add_library(nilusr_game_server STATIC
            ${HL2U_NILUSR_GAME_SERVER_SOURCES})
        target_include_directories(nilusr_game_server PUBLIC
            ${HL2U_GAME_SERVER_INCLUDES}
            "${HL2U_VENDORED_NILUSR_DIR}/game/server"
            "${HL2U_VENDORED_NILUSR_DIR}/game/server/hl2"
            "${HL2U_VENDORED_NILUSR_DIR}/game/shared"
            "${HL2U_VENDORED_NILUSR_DIR}/game/shared/hl2"
            "${HL2U_VENDORED_NILUSR_DIR}/utils/common"
            "${HL2U_VENDORED_NILUSR_DIR}/public"
            "${HL2U_VENDORED_NILUSR_DIR}/public/tier0"
            "${HL2U_VENDORED_NILUSR_DIR}/public/tier1"
            "${HL2U_VENDORED_NILUSR_DIR}/common"
            "${CMAKE_CURRENT_SOURCE_DIR}/platform/wiiu/compat")
        target_compile_definitions(nilusr_game_server PRIVATE
            GAME_DLL=1
            HL2_DLL=1
            ${HL2U_GAME_DEFINES}
            SWDS=1
            USES_SAVERESTORE=1
            DISABLE_STEAM=1
            NO_STEAM=1
            NO_WARN_X86_INTRINSICS=1
            VERSION_SAFE_STEAM_API_INTERFACES=1)
        if(HL2U_VPC_SUFFIX STREQUAL ":episodic")
            # server_episodic.vpc's additions to the two settings above.
            target_include_directories(nilusr_game_server PUBLIC
                "${HL2U_VENDORED_NILUSR_DIR}/game/shared/episodic"
                "${HL2U_VENDORED_NILUSR_DIR}/game/server/episodic")
            target_compile_definitions(nilusr_game_server PRIVATE HL2_EPISODIC=1)
        endif()
        # Linked into hl2u since docs/ENGINE_BRINGUP.md section 9.13, as the
        # localised nilusr_game_server_module.o (hl2u_add_game_module below),
        # never as this raw archive.
        target_link_libraries(nilusr_game_server PRIVATE nilusr_build_settings)

        # tier3: the appsystem glue layer VGUI sits on. vgui2's CVGui derives
        # from CTier3AppSystem, so Connect/Disconnect pull in
        # ConnectTier3Libraries and the g_pVGui* globals from here.
        set(HL2U_NILUSR_TIER3_SOURCES
            nilusr/tier3/tier3.cpp
            nilusr/tier3/mdlutils.cpp
            nilusr/tier3/choreoutils.cpp
            nilusr/tier3/scenetokenprocessor.cpp
            # studiohdrstub.cpp is deliberately NOT here. It defines the same
            # studiohdr_t/virtualgroup_t methods datacache/mdlcache.cpp does
            # (hl2u's copies since docs/ENGINE_BRINGUP.md section 9.8; the
            # retired src/world/studio_glue.cpp's before that), and the linker
            # would catch the collision. Upstream these never meet: the stub
            # serves tools that link no datacache of their own. See
            # docs/WORLD.md section 9.10.10.
        )
        add_library(nilusr_tier3 STATIC ${HL2U_NILUSR_TIER3_SOURCES})
        target_include_directories(nilusr_tier3 PUBLIC
            "${HL2U_VENDORED_NILUSR_DIR}/public/tier3"
        )
        target_link_libraries(nilusr_tier3 PUBLIC
            nilusr_tier2 nilusr_mathlib nilusr_build_settings)

        # ------------------------------------------------------------------
        # Ninth slice: VGUI.
        #
        # This is the stack the main menu is actually built out of:
        #   vgui_surfacelib  - font rasterisation (freetype on non-Windows)
        #   vgui2            - the panel/scheme/localisation core
        #   vgui_controls    - the widgets themselves
        #   vguimatsurface   - ISurface implemented on top of materialsystem
        #
        # Source-list shape follows upstream's wscripts, with two deliberate
        # differences noted at each target: Windows-only files are dropped,
        # and shared helpers that another target already compiles are not
        # repeated (they would be duplicate symbols once whole-archived).
        # ------------------------------------------------------------------
        set(HL2U_NILUSR_VGUI_SURFACELIB_SOURCES
            nilusr/vgui2/vgui_surfacelib/BitmapFont.cpp
            nilusr/vgui2/vgui_surfacelib/FontAmalgam.cpp
            nilusr/vgui2/vgui_surfacelib/FontEffects.cpp
            nilusr/vgui2/vgui_surfacelib/FontManager.cpp
            # linuxfont.cpp is the freetype backend; Win32Font/osxfont are the
            # GDI and CoreText ones and do not apply.
            nilusr/vgui2/vgui_surfacelib/linuxfont.cpp
        )
        # linuxfont.cpp rasterises through freetype. wiiu-cmake already puts
        # portlibs/ppc on CMAKE_FIND_ROOT_PATH, so the stock FindFreetype
        # module resolves the cross-compiled copy. Link the static deps
        # pkg-config reports (bz2/png/z/brotli) explicitly — there is no
        # shared-library loader to pull them in implicitly.
        find_package(Freetype REQUIRED)
        foreach(_dep bz2 png16 z brotlidec brotlicommon)
            find_library(HL2U_FT_${_dep} ${_dep} REQUIRED)
            list(APPEND HL2U_FREETYPE_DEPS "${HL2U_FT_${_dep}}")
        endforeach()

        add_library(nilusr_vgui_surfacelib STATIC
            ${HL2U_NILUSR_VGUI_SURFACELIB_SOURCES})
        target_include_directories(nilusr_vgui_surfacelib PUBLIC
            "${HL2U_VENDORED_NILUSR_DIR}/vgui2"
        )
        target_link_libraries(nilusr_vgui_surfacelib PUBLIC
            nilusr_tier3 nilusr_tier2 nilusr_mathlib nilusr_build_settings
            Freetype::Freetype ${HL2U_FREETYPE_DEPS})

        set(HL2U_NILUSR_VGUI2_SOURCES
            nilusr/vgui2/src/Bitmap.cpp
            nilusr/vgui2/src/Border.cpp
            nilusr/vgui2/src/ScalableImageBorder.cpp
            nilusr/vgui2/src/ImageBorder.cpp
            nilusr/vgui2/src/fileimage.cpp
            # public/filesystem_init.cpp moved to nilusr_public_shared; this
            # target and nilusr_engine_bootstrap both compiled it, which was
            # 33 of the probe's duplicate reports - its largest non-game pair.
            nilusr/public/UnicodeFileHelpers.cpp
            # Despite the name, upstream builds InputWin32.cpp on every
            # platform - it is the generic vgui input core, not a Win32 shim.
            nilusr/vgui2/src/InputWin32.cpp
            nilusr/vgui2/src/LocalizedStringTable.cpp
            nilusr/vgui2/src/MemoryBitmap.cpp
            nilusr/vgui2/src/MessageListener.cpp
            nilusr/vgui2/src/Scheme.cpp
            nilusr/vgui2/src/vgui.cpp
            nilusr/vgui2/src/vgui_internal.cpp
            nilusr/vgui2/src/vgui_key_translation.cpp
            nilusr/vgui2/src/VPanel.cpp
            nilusr/vgui2/src/VPanelWrapper.cpp
            nilusr/vgui2/src/keyrepeat.cpp
            # POSIX branch. Surface.cpp/System.cpp are the Win32 ones, and
            # Surface.cpp would also register a second ISurface under
            # VGUI_SURFACE_INTERFACE_VERSION alongside vguimatsurface's.
            nilusr/vgui2/src/system_posix.cpp
        )
        add_library(nilusr_vgui2 STATIC ${HL2U_NILUSR_VGUI2_SOURCES})
        target_include_directories(nilusr_vgui2 PUBLIC
            "${HL2U_VENDORED_NILUSR_DIR}/vgui2/src"
        )
        target_compile_definitions(nilusr_vgui2 PRIVATE
            DONT_PROTECT_FILEIO_FUNCTIONS=1)
        target_link_libraries(nilusr_vgui2 PUBLIC
            nilusr_vgui_surfacelib nilusr_tier3 nilusr_tier2 nilusr_mathlib
            nilusr_build_settings)

        file(GLOB HL2U_NILUSR_VGUI_CONTROLS_SOURCES
            "${HL2U_VENDORED_NILUSR_DIR}/vgui2/vgui_controls/*.cpp")
        add_library(nilusr_vgui_controls STATIC
            ${HL2U_NILUSR_VGUI_CONTROLS_SOURCES}
            nilusr/public/vgui_controls/vgui_controls.cpp)
        target_link_libraries(nilusr_vgui_controls PUBLIC
            nilusr_vgui2 nilusr_tier2 nilusr_mathlib nilusr_build_settings)

        set(HL2U_NILUSR_VGUIMATSURFACE_SOURCES
            nilusr/vguimatsurface/Clip2D.cpp
            nilusr/vguimatsurface/Cursor.cpp
            nilusr/vguimatsurface/FontTextureCache.cpp
            nilusr/vguimatsurface/Input.cpp
            nilusr/vguimatsurface/MatSystemSurface.cpp
            nilusr/vguimatsurface/TextureDictionary.cpp
            # Upstream also lists vgui_key_translation.cpp,
            # filesystem_helpers.cpp and vgui_controls.cpp here. Each is
            # already compiled into nilusr_vgui2 / nilusr_materialsystem /
            # nilusr_vgui_controls; repeating them here would be a duplicate
            # symbol once these archives are linked whole.
            # memorybitmap.cpp is Windows-only.
            #
            # asanstubs.cpp is excluded deliberately. It defines every
            # vgui::VPanel method as an empty body so that upstream's
            # standalone vguimatsurface DLL links without pulling in vgui2's
            # VPanel.cpp. Here both end up in one image: the linker reports
            # them as duplicate definitions, and had it instead picked the
            # stubs, every panel would silently lay out at position 0 with
            # zero size. nilusr_vgui2 supplies the real implementation.
        )
        add_library(nilusr_vguimatsurface STATIC
            ${HL2U_NILUSR_VGUIMATSURFACE_SOURCES})
        target_include_directories(nilusr_vguimatsurface PRIVATE
            "${HL2U_VENDORED_NILUSR_DIR}/vguimatsurface"
        )
        target_compile_definitions(nilusr_vguimatsurface PRIVATE
            VGUIMATSURFACE_DLL_EXPORT=1
            GAMEUI_EXPORTS=1
            DONT_PROTECT_FILEIO_FUNCTIONS=1)
        target_link_libraries(nilusr_vguimatsurface PUBLIC
            nilusr_vgui_controls nilusr_vgui2 nilusr_vgui_surfacelib
            nilusr_materialsystem nilusr_tier2 nilusr_mathlib
            nilusr_build_settings)

        # Valve's gameui: the real Half-Life 2 main menu.
        #
        # The source list is upstream's GameUI.vpc, verbatim, including the two
        # files it marks [!$POSIX] and therefore excludes here:
        #   LogoFile.cpp        Win32 spray/logo file handling
        #   ChangeGameDialog.cpp Win32-only mod switching
        # Neither compiles against POSIX headers upstream either, so excluding
        # them is following the vpc rather than working around a port problem.
        #
        # Everything else in the module compiles unmodified against this
        # port's flags. That is worth stating plainly because it was not
        # expected: 67 of the 70 files built clean on the first attempt, and
        # the third only needed jpeglib.h on the include path. gameui is not
        # Windows-coupled - GameUI_Interface.cpp has a POSIX branch, and POSIX
        # is already defined here.
        file(GLOB HL2U_NILUSR_GAMEUI_SOURCES
            "${HL2U_VENDORED_NILUSR_DIR}/gameui/*.cpp"
            "${HL2U_VENDORED_NILUSR_DIR}/gameui/matchmaking/*.cpp")
        list(REMOVE_ITEM HL2U_NILUSR_GAMEUI_SOURCES
            "${HL2U_VENDORED_NILUSR_DIR}/gameui/LogoFile.cpp"
            "${HL2U_VENDORED_NILUSR_DIR}/gameui/ChangeGameDialog.cpp")

        # common/imageutils.cpp decodes JPEG through libjpeg, which devkitPro
        # ships as a portlib. Found the same way freetype's static deps are -
        # there is no shared-library loader here, so it has to be explicit.
        find_library(HL2U_LIB_JPEG jpeg REQUIRED)
        # jpeglib.h sits directly in portlibs/ppc/include, which nothing else
        # in this build needs - freetype brings its own subdirectory along via
        # its imported target, so this one has to be asked for by name.
        find_path(HL2U_JPEG_INCLUDE jpeglib.h REQUIRED)

        add_library(nilusr_gameui STATIC
            ${HL2U_NILUSR_GAMEUI_SOURCES}
            # Shared GameUI support code that lives outside gameui/ upstream.
            nilusr/common/GameUI/ObjectList.cpp
            nilusr/common/GameUI/scriptobject.cpp
            nilusr/common/GameUI/cvarslider.cpp
            nilusr/common/language.cpp
            # Spray/logo image conversion for OptionsSubMultiplayer. Needs
            # libjpeg, which devkitPro ships as a portlib.
            nilusr/common/imageutils.cpp
            # matsyscontrols.cpp only - the rest of vgui2/matsys_controls is
            # the asset browser and model viewer for the Source tools, none of
            # which gameui references. VGui_InitMatSysInterfacesList, which
            # CGameUI::Initialize calls, is in this one file.
            nilusr/vgui2/matsys_controls/matsyscontrols.cpp
            # There is no Steam client here. CGameUI::Initialize calls
            # steamapicontext->Init() unconditionally, so the stub has to
            # resolve or the link fails on the whole CSteamAPIContext surface.
            nilusr/stub_steam/steam_api.cpp
        )
        target_include_directories(nilusr_gameui PUBLIC
            "${HL2U_VENDORED_NILUSR_DIR}/gameui"
            "${HL2U_VENDORED_NILUSR_DIR}/common/GameUI"
        )
        target_include_directories(nilusr_gameui PRIVATE
            "${HL2U_VENDORED_NILUSR_DIR}/vgui2/src"
            "${HL2U_JPEG_INCLUDE}"
        )
        target_compile_definitions(nilusr_gameui PRIVATE
            GAMEUI_EXPORTS=1
            VERSION_SAFE_STEAM_API_INTERFACES=1
            DONT_PROTECT_FILEIO_FUNCTIONS=1)
        target_link_libraries(nilusr_gameui PUBLIC
            nilusr_vguimatsurface nilusr_vgui_controls nilusr_vgui2
            nilusr_materialsystem nilusr_bitmap nilusr_tier3 nilusr_tier2
            nilusr_mathlib nilusr_build_settings
            ${HL2U_LIB_JPEG})

        # The controller menus Valve ships with Half-Life 2 on the Steam Deck,
        # from the author's MIT release (nilusr/game/gamepadui/LICENSE). The
        # art, fonts, layouts and text come from the player's own game files.
        # The client asks for it by GAMEPADUI_INTERFACE_VERSION, so it is
        # whole-archived with gameui below.
        file(GLOB HL2U_GAMEPADUI_SOURCES
            "${HL2U_VENDORED_NILUSR_DIR}/game/gamepadui/*.cpp")
        add_library(nilusr_gamepadui STATIC ${HL2U_GAMEPADUI_SOURCES})
        target_include_directories(nilusr_gamepadui PRIVATE
            "${HL2U_VENDORED_NILUSR_DIR}/game/gamepadui"
            "${HL2U_VENDORED_NILUSR_DIR}/game/shared"
            "${HL2U_VENDORED_NILUSR_DIR}/common")
        target_compile_definitions(nilusr_gamepadui PRIVATE
            $<IF:$<STREQUAL:${HL2U_GAME},portal>,GAMEPADUI_GAME_PORTAL=1,GAMEPADUI_GAME_HL2=1>
            VERSION_SAFE_STEAM_API_INTERFACES=1)
        target_link_libraries(nilusr_gamepadui PUBLIC nilusr_gameui)

        # Every library here publishes itself through
        # EXPOSE_SINGLE_INTERFACE_GLOBALVAR, registering into the
        # InterfaceReg list from a static initializer. Callers reach those
        # interfaces by version *string* via CreateInterface, so nothing
        # references the objects by symbol and a normal static link drops
        # them outright — CreateInterface then finds nothing at runtime
        # while the build still reports success. Any future module that
        # exposes an interface this way belongs in this list.
        #
        # Raw ld flags rather than $<LINK_LIBRARY:WHOLE_ARCHIVE,...>: the
        # CafeOS platform module does not define that link feature, and
        # the generator expression silently expands to nothing, dropping
        # the library from the link line entirely.
        # ------------------------------------------------------------------
        # hl2u_glwarp: Valve's own skybox, compiled unmodified.
        #
        # src/world/sky_draw.cpp is the adapter between the port's camera and
        # this, rather than a second implementation of the same box - which is
        # what it was, complete with a face-order bug (docs/WORLD.md 9.8.1)
        # that gl_warp's own skytexorder table makes impossible.
        #
        # Compiles clean against the world-module flags. The three symbols it
        # needs that no linked library provides - g_CurrentViewOrigin,
        # g_CurrentViewForward and mat_loadtextures - are defined in
        # sky_draw.cpp, the same way bsp_load.cpp defines host_state.
        #
        # The include list below is hl2u's own, verbatim, because that is the
        # flag set this file has always compiled against; the point of the
        # library is only to put the object somewhere both targets can reach.
        # It is NOT whole-archived: it exposes no InterfaceReg, and every
        # symbol in it is referenced by name, so an ordinary archive link
        # pulls it in.
        #
        # nilusr_engine still excludes engine/gl_warp.cpp by name - now
        # because this target compiles it, rather than because hl2u does.
        # ------------------------------------------------------------------
        add_library(hl2u_glwarp STATIC nilusr/engine/gl_warp.cpp)
        target_include_directories(hl2u_glwarp PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/include"
            "${CMAKE_CURRENT_SOURCE_DIR}/src"
            "${HL2U_VENDORED_NILUSR_DIR}/public"
            "${HL2U_VENDORED_NILUSR_DIR}/engine"
            "${HL2U_VENDORED_NILUSR_DIR}/public/engine"
            "${HL2U_VENDORED_NILUSR_DIR}/common")
        target_link_libraries(hl2u_glwarp PUBLIC
            nilusr_materialsystem nilusr_studio nilusr_tier3 nilusr_tier2
            nilusr_mathlib nilusr_build_settings)

        # ------------------------------------------------------------------
        # hl2u_rlight: Valve's render-BSP ray, R_LightVec, compiled unmodified.
        #
        # src/world/bsp_render.cpp uses it for the visibility test on the
        # world lights it picks for each model - "can this point see the
        # sky / reach this lamp" - which is what stopped indoor props being
        # lit by the sun (docs/WORLD.md 9.14.6). Valve asks that question of
        # the collision BSP, but the vendored cmodel*.cpp cannot link here
        # without modelloader.cpp and every port-vs-engine collision that
        # brings (measured, same section); gl_rlight.cpp links on its own.
        #
        # Same arrangement as hl2u_glwarp above, for the same reasons: hl2u's
        # include list verbatim, not whole-archived (no InterfaceReg; every
        # symbol used is referenced by name). The five symbols it needs that
        # no linked library provides - r_surfacevisframe, d_lightstylevalue,
        # CDebugOverlay::AddLineOverlay, SurfHasBumpedLightmaps and
        # DispInfo_IndexArray - are defined in bsp_render.cpp, each marked
        # with where its real definition lives. nilusr_engine excludes
        # engine/gl_rlight.cpp by name because this target compiles it.
        # ------------------------------------------------------------------
        add_library(hl2u_rlight STATIC nilusr/engine/gl_rlight.cpp)
        target_include_directories(hl2u_rlight PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/include"
            "${CMAKE_CURRENT_SOURCE_DIR}/src"
            "${HL2U_VENDORED_NILUSR_DIR}/public"
            "${HL2U_VENDORED_NILUSR_DIR}/engine"
            "${HL2U_VENDORED_NILUSR_DIR}/public/engine"
            "${HL2U_VENDORED_NILUSR_DIR}/common")
        target_link_libraries(hl2u_rlight PUBLIC
            nilusr_materialsystem nilusr_tier2 nilusr_tier1
            nilusr_mathlib nilusr_build_settings)

        # ---- nilusr_appframework -------------------------------------------
        #
        # CAppSystemGroup - Source's application framework: the object that
        # owns the ordered list of IAppSystems, calls Connect/Init/Shutdown on
        # each in dependency order, and hands out the factory they resolve one
        # another through. hl2u runs under two of them
        # (src/engine/appsystem_group.cpp, docs/ENGINE_BRINGUP.md section 9.4
        # task 2), so this is defined here, in every configuration, rather
        # than inside HL2U_FULL_ENGINE where it began (the link probe still
        # links it from there: engine/sys_dll2.cpp's CModAppSystemGroup and
        # its friends were its first 11 undefined symbols, 18 sites).
        #
        # appframework.vpc lists five sources. Three are other platforms'
        # (vguimatsysapp.cpp and winapp.cpp are [$WIN32], sdlmgr.cpp is [$SDL],
        # glmrendererinfo_osx.mm is [$OSXALL]) and the POSIX pair is what is
        # here. Its fifth entry, public/filesystem_init.cpp, is deliberately
        # NOT repeated: nilusr_engine_bootstrap and nilusr_vgui2 already
        # compile it, and a third copy would be a duplicate definition the
        # moment all three archives meet. Both files compile unmodified.
        #
        # posixapp.cpp is the POSIX entry-point wrapper. It defines AppMain and
        # CSteamApplication, NOT main(), so it can sit in this archive without
        # fighting hl2u's or the probe's own main(); hl2u references nothing
        # in it, so ld does not pull it. No InterfaceReg in either file, so
        # this is an ordinary (not whole-archive) link.
        add_library(nilusr_appframework STATIC
            nilusr/appframework/AppSystemGroup.cpp
            nilusr/appframework/posixapp.cpp)
        target_include_directories(nilusr_appframework PUBLIC
            "${HL2U_VENDORED_NILUSR_DIR}/public/appframework")
        target_include_directories(nilusr_appframework PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/platform/wiiu/compat")
        target_link_libraries(nilusr_appframework PUBLIC
            nilusr_tier3 nilusr_tier2 nilusr_mathlib nilusr_build_settings)

        set(HL2U_WHOLE_ARCHIVE_LIBS
            # hl2u_platform is first in this list on purpose. It is here for
            # two independent reasons, neither of them the "registers an
            # interface" one the rest of the list is about - although
            # inputsystem_wiiu.cpp does register IInputSystem, so that reason
            # applies too:
            #
            #  - tls_wiiu.cpp defines __syscall_tls_create/set/get/delete,
            #    which libsysbase resolves as WEAK references. Nothing
            #    references them strongly, so in an ordinary archive link the
            #    linker would not pull that object in at all, the weak
            #    references would resolve to zero, and tier0's thread-local
            #    g_nThreadID would kill the process before main() with
            #    "Out of thread local storage!" - the exact failure the
            #    docs/PORTING_NOTES.md's TLS note describes, reintroduced silently.
            #  - Being first keeps these objects where they used to be. They
            #    were hl2u's own sources, i.e. at the very front of the link
            #    line, which on this toolchain means their constructors run
            #    LAST (devkitPPC walks .ctors backward - see docs/PORTING_NOTES.md's
            #    init_priority note). First in this group is the nearest
            #    position to that, and tier0 stays last on the whole line,
            #    which is the invariant that note actually depends on.
            hl2u_platform
            # CSoundEmitterSystemBase registers VSoundEmitter002 from a static
            # initializer and nothing calls into the library by symbol, so a
            # normal link drops the object entirely and the factory lookup
            # returns NULL - the same trap as cvar.cpp below.
            nilusr_soundemitter
            nilusr_filesystem
            nilusr_materialsystem
            nilusr_shaderapiwiiu
            # Source shaders register from static initializers too - see the
            # note on nilusr_shaderwiiu above.
            nilusr_shaderwiiu
            # vstdlib/cvar.cpp registers CCvar under CVAR_INTERFACE_VERSION
            # purely from a static initializer, so a normal link drops it.
            # ConnectTier1Libraries() then resolves that version string to
            # cmaterialsystem's GetICVar() forwarder, which returns the
            # still-null g_pCVar and assigns it straight back — leaving
            # g_pCVar permanently NULL. WasConVarSpecifiedOnCommandLine()
            # dereferences it without a guard on the OverrideConfig path, so
            # this is a null deref during material system startup, not just
            # "console variables do not work".
            nilusr_vstdlib
            # vgui2 registers IVGui/ISchemeManager/ILocalize/ISystem/IPanel/
            # IInput, and vguimatsurface registers ISurface — all from static
            # initializers, all resolved by version string.
            nilusr_vgui2
            nilusr_vguimatsurface
            # gameui registers IGameUI under GAMEUI_INTERFACE_VERSION from a
            # static initializer, and enginehost::StartGameUI reaches it by
            # that string alone - so a normal static link drops the whole
            # module and CreateInterface returns NULL at runtime while the
            # build still succeeds.
            nilusr_gameui
            nilusr_gamepadui
        )
        # Archives the engine module objects need on hl2u's line, at a fixed
        # point in the ordinary (non-whole-archive) part of it. See the
        # "hl2u: datacache, studiorender, vphysics" block below
        # (docs/ENGINE_BRINGUP.md sections 9.4 task 1 and 9.8) for the
        # objects themselves.
        #
        # What nilusr_vphysics_module.o needs that hl2u did not already link,
        # measured from the first link's undefined list: IVP, and
        # GetTempPolyhedron / CPolyhedron_AllocByNew from
        # mathlib/polyhedron.cpp. Placed ahead of nilusr_mathlib/tier1/tier0,
        # which both need, and NOT appended after nilusr_tier0 by a later
        # target_link_libraries call: every object ld pulls from them would
        # then sit after tier0's in .ctors and construct before the allocator
        # does (docs/PORTING_NOTES.md, init_priority note). Not whole-archived: neither
        # registers an interface, so only what vphysics references is wanted.
        #
        # By archive path, not target name, because nilusr_ivp's include
        # directories and defines (VPHYSICS_EXPORTS, HAVANA_CONSTRAINTS,
        # HAVOK_MOPP, IVP_VERSION_SDK) are PUBLIC: linked by name, they
        # propagate to hl2u's own sources and recompile all fifteen of them
        # with IVP's flags - measured, on the first attempt at this.
        # $<LINK_ONLY:> would be the idiomatic fix but is ignored here: it
        # needs policy CMP0131 (CMake 3.24), and this file's
        # cmake_minimum_required(3.10) leaves that OLD - also measured. A path
        # carries no usage requirements and no transitive link dependencies;
        # both archives' own dependencies (mathlib, tier1, tier0) are already
        # after this point on the line. The build ordering the target name
        # would have given is restored with add_dependencies below.
        #
        # (Called HL2U_FULL_ENGINE_HL2U_LIBS, and empty in the default build,
        # until section 9.8 put these modules in every configuration.)
        #
        # mathlib_simd (randsse/ssenoise) and tier0_extra (fasttimer,
        # cpumonitoring, systeminformation - g_ClockSpeed, the page size, the
        # CPU frequency and Plat_GetPagedPoolInfo) joined this list with the
        # engine (docs/ENGINE_BRINGUP.md section 9.13), placed here for the same
        # reason: ahead of the mathlib and tier0 they need, never after tier0.
        set(HL2U_ENGINE_MODULE_LIBS
            $<TARGET_FILE:nilusr_ivp>
            $<TARGET_FILE:nilusr_mathlib_polyhedron>
            $<TARGET_FILE:nilusr_mathlib_simd>
            $<TARGET_FILE:nilusr_tier0_extra>)
        # The real engine (docs/ENGINE_BRINGUP.md section 9.13, task 9's link):
        # see the "hl2u: the rest of the engine" block further down for what
        # and why. Whole-archived, after HL2U_WHOLE_ARCHIVE_LIBS so that
        # hl2u_platform stays first in the group; on this toolchain that means
        # the engine's static constructors run after tier0's, tier1's and the
        # rest of the line's and before the group's own (docs/PORTING_NOTES.md, init_priority
        # note) - engine.dll is likewise loaded before materialsystem.dll and
        # the others on PC. By archive path, like HL2U_ENGINE_MODULE_LIBS, so
        # none of nilusr_engine's PUBLIC include directories (engine/,
        # public/tier0, common/, ...) reach hl2u's own sources' flags.
        set(HL2U_ENGINE_WHOLE_ARCHIVE_LIBS
            $<TARGET_FILE:nilusr_engine>
            $<TARGET_FILE:nilusr_engine_bootstrap>)
        # What the engine and the two game modules reference that hl2u did
        # not otherwise link: the particle runtime, matsys_controls' panels,
        # DMX, the choreo object model, displacement building/collision and
        # the XZip/lump-file/UDP helpers. The libraries hl2u_linkprobe
        # whole-archives; here ordinary archives, because none of them
        # registers an interface, so only what something references is
        # pulled. Ahead of vgui_controls/appframework/public_shared and the
        # tier libraries they all call into. By path, as above.
        set(HL2U_ENGINE_SUPPORT_LIBS
            $<TARGET_FILE:nilusr_particles>
            $<TARGET_FILE:nilusr_matsys_controls>
            $<TARGET_FILE:nilusr_dmxloader>
            $<TARGET_FILE:nilusr_choreoobjects>
            $<TARGET_FILE:nilusr_public_disp>
            $<TARGET_FILE:nilusr_public_netutils>)
        target_link_libraries(hl2u PRIVATE
            -Wl,--whole-archive
            ${HL2U_WHOLE_ARCHIVE_LIBS}
            ${HL2U_ENGINE_WHOLE_ARCHIVE_LIBS}
            -Wl,--no-whole-archive
            # Valve's skybox, moved out of hl2u's own sources so the probe can
            # have it too. Ahead of the vgui/material stack because gl_warp.cpp
            # calls into materialsystem and tier2, not the other way round.
            hl2u_glwarp
            # R_LightVec, for bsp_render.cpp's model-light visibility test.
            hl2u_rlight
            ${HL2U_ENGINE_SUPPORT_LIBS}
            nilusr_vgui_controls
            nilusr_vgui_surfacelib
            # CAppSystemGroup, for src/engine/appsystem_group.cpp. Ahead of
            # nilusr_public_shared and the tier libraries it calls into.
            nilusr_appframework
            # The compile-once public/ sources, placed by measurement rather
            # than by taste: nm says the archives that reference them are
            # appframework, engine, engine_bootstrap, game_client,
            # matsys_controls, vgui_controls and vphysics - everything above
            # this line - while it needs nothing but tier0, tier1 and mathlib,
            # which are all below it. ld's single left-to-right pass therefore
            # resolves both directions here and nowhere earlier; put ahead of
            # vgui_controls (where it first went) and AnimationController.o's
            # ParseFileInternal calls go unresolved.
            nilusr_public_shared
            nilusr_shaderlib
            nilusr_vtf nilusr_bitmap
            nilusr_vpklib nilusr_tier3 nilusr_tier2
            nilusr_studio
            ${HL2U_ENGINE_MODULE_LIBS}
            nilusr_mathlib
            nilusr_tier1 nilusr_tier0)

        # __wrap_getcwd (platform/wiiu/libc_compat_wiiu.cpp) strips the
        # devoptab prefix libsysbase puts on getcwd's answer, "fs:/vol/...",
        # which Source's path code does not read as absolute.
        # docs/ENGINE_BRINGUP.md section 9.12.
        target_link_options(hl2u PRIVATE -Wl,--wrap=getcwd)

        # __wrap_realloc (same file) moves growing blocks with memcpy: Cemu's
        # recompiler mis-runs newlib's inline copy for a 40-byte chunk and
        # drops its 8th word. docs/ENGINE_BRINGUP.md section 9.12.
        target_link_options(hl2u PRIVATE -Wl,--wrap=realloc)

        # HL2U: who has interrupts off on each core, for the hang dump
        # (platform/wiiu/debugkit_wiiu.cpp, end; docs/HARDWARE_TEST.md 10.4).
        target_link_options(hl2u PRIVATE -Wl,--wrap=OSUninterruptibleSpinLock_Acquire
                            -Wl,--wrap=OSUninterruptibleSpinLock_Release
                            -Wl,--wrap=OSDisableInterrupts -Wl,--wrap=OSRestoreInterrupts)

        # __wrap_GX2GetSystemTVScanMode (platform/wiiu/platform_wiiu.cpp) is
        # how the render resolution is chosen: WHBGfxInit sizes the TV buffers
        # from that call and takes no parameters. HL2U_RENDER_HEIGHT
        # (include/platform_wiiu.h), 720 by default. docs/RENDERER.md 3.5.
        target_link_options(hl2u PRIVATE -Wl,--wrap=GX2GetSystemTVScanMode)

        # The GX2 core guard (platform/wiiu/gx2_coreguard_wiiu.cpp): every
        # GX2 function the image uses that writes commands or drives the
        # display goes through a trampoline that checks the calling core
        # (GX2 belongs to the core that called GX2Init; the main thread may
        # run elsewhere with hl2u_qms_main_core). Keep the list in step with
        # HL2U_GX2_GUARDED in that file. docs/RENDERER.md section 13.
        # With core2main (docs/RENDERER.md 16) a call off GX2's core is
        # forwarded to the GX2 servant on core 1 instead of logged, so the
        # list is every GX2 import that writes commands, waits on the GPU or
        # display, or allocates GX2R buffers.
        set(HL2U_GX2_COREGUARD_WRAPS
            GX2Init GX2Shutdown GX2ResetGPU GX2Flush GX2DrawDone GX2Invalidate
            GX2DrawEx GX2DrawIndexedEx GX2ClearColor GX2ClearDepthStencilEx
            GX2CopySurface GX2CopyColorBufferToScanBuffer GX2SwapScanBuffers
            GX2SetSwapInterval GX2SetTVBuffer GX2SetDRCBuffer GX2SetTVEnable
            GX2SetDRCEnable GX2SetTVScale GX2SetDRCScale GX2SetContextState
            GX2SetupContextStateEx GX2SetColorBuffer GX2SetDepthBuffer
            GX2SetAttribBuffer GX2SetFetchShader GX2SetVertexShader
            GX2SetPixelShader GX2SetPixelTexture GX2SetPixelSampler
            GX2SetVertexUniformReg GX2SetPixelUniformReg GX2SetAlphaTestReg
            GX2SetBlendControlReg GX2SetColorControlReg
            GX2SetDepthStencilControlReg GX2SetPolygonControlReg
            GX2SetPolygonOffsetReg GX2SetStencilMaskReg
            GX2SetTargetChannelMasksReg GX2SetScissor GX2SetViewport
            GX2SampleTopGPUCycle GX2SampleBottomGPUCycle GX2RUnlockBufferEx
            GX2RDestroyBufferEx GX2RCreateBuffer GX2RLockBufferEx
            GX2SetAlphaTest GX2SetColorControl GX2SetCullOnlyControl
            GX2SetDepthOnlyControl GX2SetTargetChannelMasks GX2WaitForVsync
            GX2WaitTimeStamp GX2GetSwapStatus)
        foreach(_fn IN LISTS HL2U_GX2_COREGUARD_WRAPS)
            target_link_options(hl2u PRIVATE "-Wl,--wrap=${_fn}")
        endforeach()
        # __wrap_OSCreateThread (platform/wiiu/gx2_servant_wiiu.cpp): logs
        # every thread created and applies HL2U_SetNextThreadCore's core to a
        # thread created with ANY affinity (wut's pthreads), so threads land
        # on their core at creation - the console does not move a running
        # thread (docs/RENDERER.md 16).
        target_link_options(hl2u PRIVATE -Wl,--wrap=OSCreateThread)

        # The FSA functions wut's devoptab uses, for the "fscore0" switch
        # (platform/wiiu/fs_core_wiiu.cpp; docs/HARDWARE_TEST.md section 8).
        set(HL2U_FS_CORE_WRAPS
            FSAAddClient FSADelClient FSAGetDeviceInfo FSAMount FSAUnmount
            FSAChangeDir FSAChangeMode FSACloseFile FSACloseDir FSAReadDir
            FSAOpenDir FSARewindDir FSAGetStatFile FSAFlushFile FSAMakeDir
            FSAGetStat FSAOpenFileEx FSAReadFile FSARename FSARemove
            FSASetPosFile FSAGetFreeSpaceSize FSATruncateFile FSAWriteFile)
        foreach(_fn IN LISTS HL2U_FS_CORE_WRAPS)
            target_link_options(hl2u PRIVATE "-Wl,--wrap=${_fn}")
        endforeach()

        # ==================================================================
        # The engine systems hl2u links in every configuration: datacache,
        # studiorender and vphysics (+ IVP and polyhedron), as localised
        # module objects. Defined inside HL2U_FULL_ENGINE until
        # docs/ENGINE_BRINGUP.md section 9.8 (task 2b) made the model cache
        # the only model path; the definitions below are unchanged from
        # there apart from nilusr_datacache gaining src/world/ani_swap.cpp.
        # ==================================================================

        # ---- nilusr_studiorender -------------------------------------------
        #
        # The missing link between nilusr_studio (parsed studiohdr_t, computed
        # bones) and actual GPU draws: skinning, flex morphs, decals, LOD and
        # triangle extraction, all emitted as IMesh calls.
        file(GLOB HL2U_NILUSR_STUDIORENDER_SOURCES
            "${HL2U_VENDORED_NILUSR_DIR}/studiorender/*.cpp")
        add_library(nilusr_studiorender STATIC
            ${HL2U_NILUSR_STUDIORENDER_SOURCES})
        target_include_directories(nilusr_studiorender PRIVATE
            "${HL2U_VENDORED_NILUSR_DIR}/studiorender")
        target_compile_definitions(nilusr_studiorender PRIVATE
            STUDIORENDER_EXPORTS=1
            PROTECTED_THINGS_ENABLE=1)
        target_link_libraries(nilusr_studiorender PUBLIC
            nilusr_studio nilusr_tier3 nilusr_tier2 nilusr_mathlib
            nilusr_build_settings)

        # ---- nilusr_datacache ----------------------------------------------
        #
        # datacache.vpc also lists public/studio.cpp,
        # public/studio_virtualmodel.cpp and common/studiobyteswap.cpp. Those
        # are exactly the files nilusr_studio already compiles, so this target
        # links against nilusr_studio instead of recompiling them - a blind
        # vpc-to-CMake translation would be three duplicate definitions.
        #
        # src/world/ani_swap.cpp is the one port file in it: the per-block
        # .ani byteswap mdlcache.cpp's anim-block load calls (// HL2U: there;
        # docs/ENGINE_BRINGUP.md section 9.8, docs/WORLD.md 9.10.11). In this
        # library rather than in hl2u so the module object stays
        # self-contained - hl2u_linkprobe links nilusr_datacache_module.o
        # without hl2u's own sources - and so the function is localised with
        # the rest of the module. src/ is on the include path for it alone
        # (mdlcache.cpp includes "world/ani_swap.h").
        add_library(nilusr_datacache STATIC
            nilusr/datacache/datacache.cpp
            nilusr/datacache/mdlcache.cpp
            src/world/ani_swap.cpp)
        target_include_directories(nilusr_datacache PRIVATE
            "${HL2U_VENDORED_NILUSR_DIR}/datacache"
            "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_compile_definitions(nilusr_datacache PRIVATE
            MDLCACHE_DLL_EXPORT=1)
        target_link_libraries(nilusr_datacache PUBLIC
            nilusr_studio nilusr_tier3 nilusr_tier2 nilusr_mathlib
            nilusr_build_settings)

        # ---- nilusr_mathlib_polyhedron ------------------------------------------
        #
        # Bring-up step 1, docs/ENGINE_BRINGUP.md section 5 point 7, first
        # half. nilusr_mathlib's own comment (and docs/PORTING_NOTES.md) says
        # polyhedron.cpp was excluded because it "pulls in
        # tier1/utlvector.h -> vstdlib/random.h -> tier1/interface.h, which
        # needs real dlopen()-based module loading (CreateInterface)... real
        # tier1 support, not a mathlib concern."
        #
        # Compiling it standalone (powerpc-eabi-g++ -c, nilusr_mathlib's
        # exact flags) shows that reasoning was half right and half stale:
        # interface.h does need dlopen()/dlclose()/dlsym() declarations from
        # <dlfcn.h> - but this tree has had a real one since bring-up,
        # platform/wiiu/compat/dlfcn.h, which nilusr_tier1 already exposes
        # PUBLIC and nilusr_tier0 already links against. nilusr_mathlib
        # itself just never had that include directory, because nothing
        # else under mathlib/ reaches tier1/interface.h. With
        # platform/wiiu/compat added, polyhedron.cpp compiles with zero
        # errors or warnings - confirmed by the same standalone command
        # with that one -I added.
        #
        # Not folded into nilusr_mathlib directly: that target is linked into
        # hl2u by name, and a one-file library that depends on nilusr_mathlib
        # keeps polyhedron.o off hl2u's line unless something asks for it.
        # vphysics does (GetTempPolyhedron, CPolyhedron_AllocByNew), so since
        # docs/ENGINE_BRINGUP.md section 9.4 task 1 hl2u links it by archive
        # path, through HL2U_ENGINE_MODULE_LIBS; defined outside
        # HL2U_FULL_ENGINE since section 9.8.
        add_library(nilusr_mathlib_polyhedron STATIC
            nilusr/mathlib/polyhedron.cpp)
        target_include_directories(nilusr_mathlib_polyhedron PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/platform/wiiu/compat")
        target_link_libraries(nilusr_mathlib_polyhedron PUBLIC
            nilusr_mathlib nilusr_build_settings)

        # ---- nilusr_ivp -----------------------------------------------------
        #
        # The Ipion/Havana physics engine vphysics is a thin adapter over.
        # Vendored from the nested third_party/nilusr ivp submodule. The tree
        # holds 184 sources; the five .vpc projects in it
        # (ivp_physics, ivp_compactbuilder, havana_constraints, hk_base,
        # hk_math) declare 172 of them. The other 12 are orphaned demo/example
        # code that was never in any upstream build target either, and two of
        # those 12 are also the only two files in the tree that do not compile.
        file(GLOB_RECURSE HL2U_NILUSR_IVP_SOURCES
            "${HL2U_VENDORED_NILUSR_DIR}/ivp/*.cpp"
            "${HL2U_VENDORED_NILUSR_DIR}/ivp/*.cxx")
        foreach(_orphan
                # hk_math files not listed in hk_math.vpc
                havana/havok/hk_math/dense_vector.cpp
                havana/havok/hk_math/vecmath.cpp
                havana/havok/hk_math/vector4.cpp
                # hk_physics files not listed in havana_constraints.vpc
                havana/havok/hk_physics/constraint/car_wheel/car_wheel_constraint.cpp
                havana/havok/hk_physics/types/object.cpp
                havana/havok/hk_physics/types/sorted_set.cpp
                havana/havok/hk_physics/types/types.cpp
                # not listed in ivp_physics.vpc
                ivp_collision/ivp_sphere_solver.cxx
                ivp_utility/ivu_mapping.cxx
                ivp_controller/ivp_controller_fake_jetski.cpp # also: #include <windows.h>, unguarded
                # not listed in ivp_compactbuilder.vpc
                ivp_compact_builder/3dsimport_load.cxx
                ivp_compact_builder/3dsimport_out.cxx)         # also: uses FILE* without <cstdio>
            list(REMOVE_ITEM HL2U_NILUSR_IVP_SOURCES
                "${HL2U_VENDORED_NILUSR_DIR}/ivp/${_orphan}")
        endforeach()
        list(LENGTH HL2U_NILUSR_IVP_SOURCES HL2U_NILUSR_IVP_COUNT)
        message(STATUS "nilusr_ivp: ${HL2U_NILUSR_IVP_COUNT} sources")

        set(HL2U_NILUSR_IVP_INCLUDES
            "${HL2U_VENDORED_NILUSR_DIR}/ivp/ivp_intern"
            "${HL2U_VENDORED_NILUSR_DIR}/ivp/ivp_collision"
            "${HL2U_VENDORED_NILUSR_DIR}/ivp/ivp_physics"
            "${HL2U_VENDORED_NILUSR_DIR}/ivp/ivp_surface_manager"
            "${HL2U_VENDORED_NILUSR_DIR}/ivp/ivp_utility"
            "${HL2U_VENDORED_NILUSR_DIR}/ivp/ivp_controller"
            "${HL2U_VENDORED_NILUSR_DIR}/ivp/ivp_compact_builder"
            "${HL2U_VENDORED_NILUSR_DIR}/ivp/havana/havok"
            "${HL2U_VENDORED_NILUSR_DIR}/ivp/havana")
        add_library(nilusr_ivp STATIC ${HL2U_NILUSR_IVP_SOURCES})
        target_include_directories(nilusr_ivp PUBLIC
            ${HL2U_NILUSR_IVP_INCLUDES})
        # Union of the defines the five .vpc projects set; they are nearly
        # identical to each other.
        target_compile_definitions(nilusr_ivp PUBLIC
            VPHYSICS_EXPORTS=1
            HAVANA_CONSTRAINTS=1
            HAVOK_MOPP=1
            IVP_VERSION_SDK=1)
        target_link_libraries(nilusr_ivp PUBLIC
            nilusr_tier1 nilusr_mathlib nilusr_build_settings)

        # ---- nilusr_vphysics -------------------------------------------------
        #
        # Valve's IPhysics/IPhysicsObject/IPhysicsEnvironment adapter over IVP.
        # perftest/ and traceperf/ are separate benchmark .vpc projects, not
        # part of the vphysics module.
        file(GLOB HL2U_NILUSR_VPHYSICS_SOURCES
            "${HL2U_VENDORED_NILUSR_DIR}/vphysics/*.cpp")
        add_library(nilusr_vphysics STATIC ${HL2U_NILUSR_VPHYSICS_SOURCES})
        # perftest/perftest.cpp   - needs matsysapp.h, a tools test harness
        # traceperf/traceperf.cpp - #include <windows.h>, unguarded
        # (neither is picked up by the non-recursive glob above; named here so
        #  the omission is deliberate rather than accidental)
        target_include_directories(nilusr_vphysics PRIVATE
            "${HL2U_VENDORED_NILUSR_DIR}/vphysics")
        target_compile_definitions(nilusr_vphysics PRIVATE
            VPHYSICS_EXPORTS=1
            HAVANA_CONSTRAINTS=1
            HAVOK_MOPP=1)
        target_link_libraries(nilusr_vphysics PUBLIC
            nilusr_ivp nilusr_tier2 nilusr_mathlib nilusr_build_settings)

        # ---- hl2u_add_game_module: one symbol table per module -------------
        #
        # docs/ENGINE_BRINGUP.md section 3.5's option B2, built exactly as its
        # "The CMake shape this implies" paragraph describes.
        #
        # game/client and game/server are two different programs that share
        # source text (section 3.1: 1839 CLIENT_DLL conditions across 354
        # files, and shared_classnames.h renaming CBaseEntity to C_BaseEntity
        # for one of them). On PC they are two DLLs with two symbol tables and
        # they never meet. Here they do, and 1789 of the probe's duplicate
        # reports are that and nothing else.
        #
        # A DLL does not rename its private symbols; it just does not export
        # them. The static-link equivalent is a partial link followed by a
        # whitelist:
        #
        #   ld -r --force-group-allocation --whole-archive <archive>
        #                                              -> <name>_partial.o
        #   objcopy --keep-global-symbols=<exports>    -> <name>_module.o
        #
        # The partial link is what makes it correct rather than the objcopy
        # alone: --keep-global-symbols localises per object file, so running it
        # on the archive would leave thousands of references BETWEEN members of
        # the same archive dangling. It is also what retires the
        # whole-archive question for these two targets - an object file is
        # always fully linked, so the interface-registering static
        # constructors can no longer be dropped, and neither module needs to
        # be in a --whole-archive group any more.
        #
        # The exports files start as a comment and nothing else. Every name
        # added to one is a claim that another module needs this module's
        # definition and no one else provides it; the audit in
        # docs/TESTING.md section 9 is what keeps that honest.
        #
        # They live under linkprobe/ because the probe was the first thing to
        # link these objects. hl2u links all five since docs/ENGINE_BRINGUP.md
        # section 9.13; the files stayed where they were.
        #
        # COMDAT groups, and why every weak symbol is localised too
        # (docs/ENGINE_BRINGUP.md sections 2.6 and 9.13). The partial link
        # runs with --force-group-allocation, which dissolves the archive's
        # COMDAT section groups into ordinary sections - folding duplicate
        # instantiations INSIDE the module, as a DLL's own link does - and
        # then the objcopy keeps nothing global but the exports file's names.
        #
        # Section 2.6 met the first half of this problem without the second:
        # localising a weak (COMDAT) symbol while its section group survived
        # left the group's signature global, ld discarded one module's copy of
        # e.g. CUtlMemory<char>::Grow by signature in favour of another
        # module's, and the first module's now-local reference pointed into a
        # discarded section. The fix then was to keep every weak symbol
        # global. That linked, but it is not what a DLL does: a weak symbol
        # left global is folded by NAME with every other definition of that
        # name in the image, and two modules can define the same name
        # differently. Section 9.13 found it at runtime - game/server's
        # CGameUI entity (game_ui.cpp) and gameui's CGameUI both have a weak
        # vtable _ZTV7CGameUI; the server module's won, gameui's object was
        # built with the entity's vtable, and IGameUI::PostInit ran
        # CGameUI::~CGameUI from game_ui.cpp. Measured by size alone there were
        # 22 such mismatched names between the modules and the rest of hl2u
        # (CBasePanel's and CMessage's vtables among them) and 47 between the
        # client and server modules (CSoundEmitterSystem, CCollisionEvent,
        # CPlayerLocalData, ...), and same-sized mismatches cannot be counted
        # that way at all. With the groups dissolved there is no signature
        # left to discard by, so localising weak symbols is safe, and each
        # module keeps its own copy of every inline function, template
        # instantiation, vtable and typeinfo - DLL semantics. What that
        # un-shares, measured: no weak data in vphysics, one assert-once flag
        # each in datacache and studiorender, and in the game modules
        # assert-once flags, CUtlRBTree sentinels, const lookup tables, the
        # AllocTempVector ring, and vgui message/key-map pointers that are
        # filled from vgui_controls' one global dictionary either way - all
        # harmless to duplicate. typeinfo is compared by name on this target
        # (__GXX_MERGED_TYPEINFO_NAMES is 0), so dynamic_cast across a module
        # boundary still works.
        #
        # So docs/TESTING.md section 9's audit can again be read literally:
        # nm --extern-only --defined-only <name>_module.o prints exactly what
        # the exports file lists.
        #
        # (This function used to take an optional VARIANT argument, for
        # nilusr_datacache_hl2u: a second localisation of datacache that
        # exported its five studiohdr_t/virtualgroup_t methods to hl2u while
        # no engine/ModelInfo.cpp was on hl2u's line - docs/ENGINE_BRINGUP.md
        # section 9.8. ModelInfo.cpp is on it since section 9.13, so hl2u
        # links the same nilusr_datacache_module.o as the probe and the
        # variant is gone.)
        function(hl2u_add_game_module _target)
            set(_name "${_target}")
            set(_exports
                "${CMAKE_CURRENT_SOURCE_DIR}/linkprobe/${_name}_exports.txt")
            set(_partial "${CMAKE_CURRENT_BINARY_DIR}/${_name}_partial.o")
            set(_module  "${CMAKE_CURRENT_BINARY_DIR}/${_name}_module.o")
            add_custom_command(
                OUTPUT "${_module}"
                COMMAND ${CMAKE_LINKER} -r --force-group-allocation
                        --whole-archive "$<TARGET_FILE:${_target}>"
                        --no-whole-archive
                        -o "${_partial}"
                COMMAND ${CMAKE_OBJCOPY}
                        "--keep-global-symbols=${_exports}"
                        "${_partial}" "${_module}"
                DEPENDS ${_target} "${_exports}"
                COMMENT "Localising ${_target} into ${_name}_module.o"
                VERBATIM)
            add_custom_target(${_name}_module DEPENDS "${_module}")
            set(${_name}_MODULE_OBJECT "${_module}" PARENT_SCOPE)
        endfunction()

        # ---- hl2u: datacache, studiorender, vphysics -------------------------
        #
        # docs/ENGINE_BRINGUP.md section 9.4, task 1: the first of the real
        # engine's systems to reach hl2u's own link line - in a
        # -DHL2U_FULL_ENGINE=ON tree at first, in every configuration since
        # section 9.8 (task 2b), when the model cache became hl2u's only model
        # path. Linked the way hl2u_linkprobe links them - the localised
        # *_module.o objects from hl2u_add_game_module above, never the raw
        # archives - so every strong symbol in them stays local and none can
        # displace a definition hl2u already has. (Until section 9.13 there was
        # one deliberate exception, nilusr_datacache_hl2u_module.o, exporting
        # datacache's five studiohdr_t/virtualgroup_t methods for nilusr_studio
        # because no engine/ModelInfo.cpp was linked. It is, now, and those
        # five are ModelInfo.cpp's - the same g_pMDLCache calls.) What each one does contribute is its static
        # constructors: MDLCache004, VStudioDataCache005, VDataCache003,
        # VStudioRender025, VPhysics031, VPhysicsCollision007 and
        # VPhysicsSurfaceProps001 join the one InterfaceReg list (task 2's
        # CHL2UAppSystemGroup Connects and Inits five of them), plus their
        # ConVars.
        #
        # As plain objects they are "hl2u's own sources" to the linker: at the
        # front of the line, so their constructors run last, after tier0's
        # allocator (docs/PORTING_NOTES.md, init_priority note), and no --whole-archive is
        # needed - an object file is always linked whole. The two archives
        # they need that hl2u did not already link, nilusr_ivp and
        # nilusr_mathlib_polyhedron (both for vphysics), are placed in the
        # ordinary part of hl2u's link line through HL2U_ENGINE_MODULE_LIBS
        # (defined next to that line, above) rather than appended here, for
        # the constructor-order reason given there.
        hl2u_add_game_module(nilusr_datacache)
        hl2u_add_game_module(nilusr_studiorender)
        hl2u_add_game_module(nilusr_vphysics)
        hl2u_add_game_module(nilusr_scenefilecache)
        # src/physics/ivp_probe.cpp reads compact surfaces through IVP's own
        # classes and calls IVP's inline float code, so it is compiled exactly
        # as nilusr_ivp's sources are: IVP's include directories and its four
        # PUBLIC defines, on this one file (linking nilusr_ivp by name would
        # put them on every hl2u source - see HL2U_ENGINE_MODULE_LIBS).
        set_property(SOURCE src/physics/ivp_probe.cpp APPEND PROPERTY
            INCLUDE_DIRECTORIES ${HL2U_NILUSR_IVP_INCLUDES})
        set_property(SOURCE src/physics/ivp_probe.cpp APPEND PROPERTY
            COMPILE_DEFINITIONS VPHYSICS_EXPORTS=1 HAVANA_CONSTRAINTS=1
            HAVOK_MOPP=1 IVP_VERSION_SDK=1)
        set_source_files_properties(
            "${nilusr_datacache_MODULE_OBJECT}"
            "${nilusr_studiorender_MODULE_OBJECT}"
            "${nilusr_vphysics_MODULE_OBJECT}"
            "${nilusr_scenefilecache_MODULE_OBJECT}"
            PROPERTIES EXTERNAL_OBJECT TRUE GENERATED TRUE)
        target_sources(hl2u PRIVATE
            "${nilusr_datacache_MODULE_OBJECT}"
            "${nilusr_studiorender_MODULE_OBJECT}"
            "${nilusr_vphysics_MODULE_OBJECT}"
            "${nilusr_scenefilecache_MODULE_OBJECT}")
        # ...and the main app system group Connects and Inits them (section
        # 9.4 task 2). On the one source that needs it, so no other hl2u
        # object's flags change between the two configurations.
        set_property(SOURCE src/engine/appsystem_group.cpp APPEND PROPERTY
            COMPILE_DEFINITIONS HL2U_LINKS_ENGINE_MODULES=1)
        add_dependencies(hl2u
            nilusr_datacache_module nilusr_studiorender_module
            nilusr_vphysics_module nilusr_scenefilecache_module
            # linked by archive path through HL2U_ENGINE_MODULE_LIBS,
            # so CMake does not infer these two from the link line
            nilusr_ivp nilusr_mathlib_polyhedron)

        # ==================================================================
        # The rest of the real engine: nilusr_engine, the HL2 client DLL and
        # the libraries the engine needs.
        #
        # Built and linked into hl2u in every configuration since
        # docs/ENGINE_BRINGUP.md section 9.13 (task 9's link). Until then
        # everything from here down was behind HL2U_FULL_ENGINE and existed to
        # answer one question with a number - how far is the vendored engine
        # + the two game DLLs from linking as a single Wii U image - which
        # hl2u_linkprobe answered. The probe (and soundsystem) are still
        # behind that option, further down.
        # ==================================================================

        # ---- nilusr_choreoobjects -------------------------------------------
        #
        # Bring-up step 1, docs/ENGINE_BRINGUP.md section 5 point 2:
        # game/shared/choreo{actor,channel,event,scene}.cpp - the VCD/scene
        # object model (CChoreoScene, CChoreoEvent, CChoreoActor,
        # CChoreoChannel) that CAI_BaseActor (server) and C_BaseFlex
        # (client) both drive during a scripted scene.
        #
        # Upstream compiles these once, into a standalone static lib -
        # choreoobjects.vpc - that both client_base.vpc and
        # server_base.vpc reference, rather than each DLL compiling its own
        # copy the way game/shared's other files do. Confirmed by reading
        # the four files themselves: none of them has a CLIENT_DLL/GAME_DLL
        # branch, so unlike the rest of game/shared (section 3.1) this is
        # not "two genuinely different classes that happen to share a
        # filename" - it is the same CChoreoScene either way. Compiling it
        # twice (once per game DLL, the way vpc_sources.py's per-project
        # source lists would if choreoobjects.vpc's $Library reference were
        # naively expanded) would be 4 duplicate-definition reports for no
        # reason; compiling it once here and linking the one archive into
        # both nilusr_game_client and nilusr_game_server matches what
        # upstream's build actually does and keeps the probe's
        # duplicate-definition count from growing.
        #
        # sceneimage.cpp is choreoobjects.vpc's fifth file and is NOT
        # included here: it pulls in scenefilecache/SceneImageFile.h,
        # scriplib.h and cmdlib.h - offline scene-compiler headers, not
        # runtime ones - and the probe's undefined-symbol list has no
        # CSceneImage reference for either game DLL to justify chasing that
        # down in this pass.
        add_library(nilusr_choreoobjects STATIC
            nilusr/game/shared/choreoactor.cpp
            nilusr/game/shared/choreochannel.cpp
            nilusr/game/shared/choreoevent.cpp
            nilusr/game/shared/choreoscene.cpp
        )
        target_include_directories(nilusr_choreoobjects PUBLIC
            "${HL2U_VENDORED_NILUSR_DIR}/game/shared"
        )
        target_include_directories(nilusr_choreoobjects PRIVATE
            "${HL2U_VENDORED_NILUSR_DIR}/utils/common"
        )
        target_link_libraries(nilusr_choreoobjects PUBLIC
            nilusr_tier2 nilusr_mathlib nilusr_build_settings)

        # nilusr_game_server (the target above) is extended here rather than
        # at its own add_library site because nilusr_choreoobjects is defined
        # here, after it. (This block was behind HL2U_FULL_ENGINE until
        # docs/ENGINE_BRINGUP.md section 9.13; it is unconditional now.) Whichever of this and
        # nilusr_game_client's own target_link_libraries CMake evaluates
        # second is what makes ai_baseactor.cpp's and c_baseflex.cpp's
        # CChoreoScene/CChoreoEvent calls resolve against the one archive.
        target_link_libraries(nilusr_game_server PRIVATE nilusr_choreoobjects)

        # ---- nilusr_engine ------------------------------------------------
        #
        # Every .cpp under engine/ that a per-file -fsyntax-only sweep proved
        # compiles for Espresso, minus the files another target already owns
        # and minus the other-platform backends. Globbed-and-subtracted rather
        # than listed: the exclusions are the interesting part, and each one
        # carries its reason.
        file(GLOB HL2U_NILUSR_ENGINE_SOURCES
            "${HL2U_VENDORED_NILUSR_DIR}/engine/*.cpp"
            "${HL2U_VENDORED_NILUSR_DIR}/engine/audio/*.cpp"
            "${HL2U_VENDORED_NILUSR_DIR}/engine/voice_codecs/*/*.cpp")

        set(HL2U_NILUSR_ENGINE_EXCLUDED
            # --- already compiled by nilusr_engine_bootstrap. Kept there;
            #     compiling them here too is a duplicate definition the moment
            #     both archives are on one link line.
            common.cpp cvar.cpp filesystem_engine.cpp host.cpp host_cmd.cpp
            host_state.cpp initmathlib.cpp net_chan.cpp net_synctags.cpp
            net_ws.cpp networkstringtable.cpp networkstringtableclient.cpp
            networkstringtableserver.cpp quakedef.cpp sys_dll.cpp sys_dll2.cpp
            sys_engine.cpp sys_stubwind.cpp zone.cpp

            # --- already compiled into hl2u itself by the world module
            #     (src/world/sky_draw.cpp is the adapter around it), so it
            #     would collide with the executable's own objects.
            gl_warp.cpp

            # --- compiled by hl2u_rlight for bsp_render.cpp's model-light
            #     visibility test; the probe links that library instead.
            gl_rlight.cpp

            # --- other-platform audio/voice device backends. None has a Wii U
            #     equivalent and the port already has its own AX backend at
            #     engine_port/src/audio/snd_wiiu.cpp.
            audio/snd_dev_sdl.cpp          # SDL audio device
            audio/voice_record_sdl.cpp     # SDL capture device
            audio/snd_dev_direct.cpp       # Windows DirectSound (dsound.h)
            audio/voice_record_dsound.cpp  # Windows DirectSound capture
            audio/snd_dev_wave.cpp         # Win32 winmm waveOut (HGLOBAL, waveOut*)
            audio/snd_dev_xaudio.cpp       # Windows/Xbox XAudio2 (IXAudio2, CXboxVoice)
            audio/snd_wave_mixer_xma.cpp   # Xbox 360 XMA hardware decode
            audio/voice_mixer_controls.cpp # Windows mixer API (MIXERCONTROL)
            audio/snd_dev_mac_audioqueue.cpp   # macOS AudioToolbox/AudioQueue.h
            audio/voice_record_mac_audioqueue.cpp # macOS Carbon/Carbon.h
            audio/snd_dev_openal.cpp       # OpenAL; not available for Wii U here
            # audio/snd_win.cpp is no longer excluded. Its backend-selection
            # chain used to end in #else #error #endif with no Wii U branch;
            # commit 05a390e gives it an #elif defined( __WIIU__ ) selecting
            # Audio_GetNullDevice() - the same CAudioDeviceNull
            # (snd_dev_common.cpp, already compiled) that Valve's own headless
            # path falls back to. It is the only definition of g_AudioDevice,
            # snd_firsttime, IAudioDevice::AutoDetectInit and SNDDMA_Shutdown.
            # audio/voice.cpp was never excluded; the same commit gives its
            # IVoiceRecord chain a __WIIU__ branch so it stops calling
            # CreateVoiceRecord_OpenAL, which voice_record_openal.cpp only
            # defines under HAVE_OPENAL (unset here, so that file is an empty
            # translation unit - left in the archive rather than excluded,
            # because an empty object is not a porting decision).
            audio/snd_stubs.cpp            # #include "audio/public/voice.h" - no such path exists in this tree

            # --- window / video-mode plumbing.
            #     sys_getmodes.cpp is NOT excluded any more: it now carries
            #     __WIIU__ branches alongside its WIN32/USE_SDL ones (see the
            #     file itself), and -D__WIIU__ is already in the global
            #     CMAKE_CXX_FLAGS this whole build compiles with (confirmed
            #     via nilusr_tier0's WAF_CFLAGS log string, which mirrors
            #     CMAKE_CXX_FLAGS verbatim), so no extra define is needed
            #     here. This is the real bring-up work the rest of section 5
            #     step 3 still describes - IVideoMode's actual behavior is
            #     unverified beyond "the object file has no undefined or
            #     compile-error surprises" - but the file compiles and
            #     belongs in this archive now.
            sys_mainwind.cpp               # SDL.h / objc/message.h / winlite.h; sys_stubwind.cpp (bootstrap) stands in

            # --- Win32-only feature branches inside otherwise-portable files.
            #     cdll_engine_int.cpp (FlashWindowEx) and
            #     vgui_baseui_interface.cpp (IsIconic) used to live here. Both
            #     now carry __WIIU__ branches (commits 776209f, 592bf0b) and
            #     compile with this target's flags unchanged, so they are in
            #     the archive: cdll_engine_int.cpp is g_ClientDLL/entitylist/
            #     engineClient/ClientDLL_* (266 sites at the step-1 measurement)
            #     and vgui_baseui_interface.cpp is EngineVGui() (90).

            # --- incomplete vendoring: these would not compile on any
            #     platform, so no amount of porting work fixes them here.
            logofile_shared.cpp            # uses CLogoFilename/SVC_LogoFileData; no header declares them
            sv_logofile.cpp                # same missing declarations
            vgui_budgetfpspanel.cpp        # #include "vgui_BudgetFPSPanel.H" - header was never vendored

            # --- one-line fixes, deliberately not made in this pass so the
            #     measurement stays honest about what is untouched source.
            # sv_rcon.cpp is no longer excluded. Its one blocker really was
            # the single missing name the old comment named: everything else
            # its POSIX branch reaches - <sys/socket.h>, <netinet/in.h>,
            # <netinet/tcp.h>, <sys/ioctl.h>, send/recv/close/ioctl - comes
            # from wut's nsysnet unchanged, with no shim in
            # platform/wiiu/compat needed. Verified by compiling it against
            # this target's exact flags: MSG_NOSIGNAL was the only error, and
            # it is now defined for __WIIU__ alongside OSX in the file's own
            # #if chain. Defines RCONServer() and the CRConServer methods.
            # sv_uploadgamestats.cpp is no longer excluded: <arpa/inet.h> is
            # now included for __WIIU__ (wut declares htons only there), and
            # both game DLLs' Init require the ServerUploadGameStats001 it
            # registers (docs/ENGINE_BRINGUP.md section 9.14).
            # sv_steamauth.cpp is no longer excluded: its Steam #if now has a
            # Wii U branch (commit ea85ef0), so CSteam3Server and Steam3Server()
            # - 63 of the probe's reference sites on their own - come from the
            # vendored file rather than from a stub that would have to track it.
            voice_codecs/celt/voiceencoder_celt.cpp  # iframeencoder.h exists but frame_encoder/ is not on the include path
            voice_codecs/opus/voiceencoder_opus.cpp  # same include-path gap
            voice_codecs/speex/VoiceEncoder_Speex.cpp # same include-path gap
        )
        foreach(_excl IN LISTS HL2U_NILUSR_ENGINE_EXCLUDED)
            list(REMOVE_ITEM HL2U_NILUSR_ENGINE_SOURCES
                "${HL2U_VENDORED_NILUSR_DIR}/engine/${_excl}")
        endforeach()

        # common/netmessages.cpp: the wire-protocol message classes
        # (NET_Tick, NET_SetConVar, SVC_*, CLC_*). engine.vpc lists it
        # alongside engine/*.cpp (it is only physically under common/
        # because replay.vpc also needs it), so it belongs in this
        # target rather than a new one-file library. Bring-up step 1,
        # docs/ENGINE_BRINGUP.md section 5 point 1: this alone resolves
        # 64 of the 436 undefined symbols (357 reference sites) - every
        # NET_*/SVC_*/CLC_* vtable the probe reported missing was simply
        # this one uncompiled file.
        list(APPEND HL2U_NILUSR_ENGINE_SOURCES
            "${HL2U_VENDORED_NILUSR_DIR}/common/netmessages.cpp")

        # The other two common/ files engine.vpc lists, added with
        # sv_steamauth.cpp because they are the rest of that family:
        #   steamid.cpp      - CSteamID::Render()/SetFromString(), the textual
        #                      "STEAM_0:1:..." form. sv_steamauth.cpp and the
        #                      server browser both call it; nothing else in the
        #                      tree defines it (stub_steam/steam_api.cpp
        #                      supplies the flat SteamAPI_* C functions only,
        #                      not CSteamID's own methods).
        #   SourceAppInfo.cpp - GetAppSteamAppId()/GetAppModName(), the
        #                      k_App_HL2 -> ("hl2", 220) table.
        # Both compile unchanged; neither needs a define or include this
        # target does not already have.
        list(APPEND HL2U_NILUSR_ENGINE_SOURCES
            "${HL2U_VENDORED_NILUSR_DIR}/common/steamid.cpp"
            "${HL2U_VENDORED_NILUSR_DIR}/common/SourceAppInfo.cpp")

        list(LENGTH HL2U_NILUSR_ENGINE_SOURCES HL2U_NILUSR_ENGINE_COUNT)
        message(STATUS "nilusr_engine: ${HL2U_NILUSR_ENGINE_COUNT} engine/ sources")

        add_library(nilusr_engine STATIC ${HL2U_NILUSR_ENGINE_SOURCES})
        # Same include/define conventions as nilusr_engine_bootstrap - these
        # are the flags the compile survey measured against.
        target_include_directories(nilusr_engine PUBLIC
            "${HL2U_VENDORED_NILUSR_DIR}/engine"
            "${HL2U_VENDORED_NILUSR_DIR}/public"
            "${HL2U_VENDORED_NILUSR_DIR}/public/engine"
            "${HL2U_VENDORED_NILUSR_DIR}/public/engine/audio"
            "${HL2U_VENDORED_NILUSR_DIR}/public/tier0"
            "${HL2U_VENDORED_NILUSR_DIR}/public/tier1"
            "${HL2U_VENDORED_NILUSR_DIR}/common"
            "${HL2U_VENDORED_NILUSR_DIR}/engine/audio"
            "${CMAKE_CURRENT_SOURCE_DIR}/platform/wiiu/compat")
        # HL2U: vaudio_minimp3's decoder (voice_codecs/minimp3/mp3codecs.cpp,
        # EXPOSE_INTERFACE IVAudio) over lieff/minimp3, CC0, vendored from the
        # nilusr submodule's thirdparty/ - minimp3.h and minimp3_ex.h. Whole-archived
        # with the rest of nilusr_engine, so its InterfaceReg survives the link.
        target_include_directories(nilusr_engine PRIVATE
            "${HL2U_VENDORED_NILUSR_DIR}/thirdparty/minimp3")
        target_compile_definitions(nilusr_engine PRIVATE
            ENGINE_DLL=1
            DISABLE_STEAM=1
            NO_STEAM=1
            NO_WARN_X86_INTRINSICS=1
            VERSION_SAFE_STEAM_API_INTERFACES=1
            USE_CONVARS=1)
        target_link_libraries(nilusr_engine PUBLIC
            nilusr_tier3 nilusr_tier2 nilusr_mathlib nilusr_build_settings)

        # ---- nilusr_game_client -------------------------------------------
        #
        # The HL2 client DLL, resolved from client_base.vpc + client_hl2.vpc by
        # the same tools/vpc_sources.py that already produces the server list.
        # game/shared is compiled a second time here with CLIENT_DLL; the
        # server target compiles the same files with GAME_DLL. That is how
        # Source is built, and the two sets of symbols are genuinely different
        # classes (C_BaseEntity vs CBaseEntity), not a duplicate.
        set(HL2U_GAME_CLIENT_MANIFEST
            "${CMAKE_CURRENT_BINARY_DIR}/generated/${HL2U_GAME}_client_sources.cmake")
        execute_process(
            COMMAND "${Python3_EXECUTABLE}"
                    "${CMAKE_CURRENT_SOURCE_DIR}/../tools/vpc_sources.py"
                    --nilusr "${HL2U_VENDORED_NILUSR_DIR}"
                    --project "game/client${HL2U_VPC_SUFFIX}"
                    --output-variable HL2U_NILUSR_GAME_CLIENT_SOURCES
                    # Compiled once into nilusr_public_shared instead - see
                    # that target. These are public/ sources that several
                    # .vpc projects list by $File because on PC each project
                    # is its own DLL; here they are one object each.
                    # public/client_class.cpp is NOT in this list: the engine
                    # defines g_pClientClassHead itself now, and the client's
                    # own copy is what B2 localisation makes private.
                    --exclude public/filesystem_helpers.cpp
                    --exclude public/networkvar.cpp
                    --exclude public/dt_recv.cpp
                    --exclude public/sentence.cpp
                    --exclude public/collisionutils.cpp
                    # public/registry.cpp is server-only; client_base.vpc's
                    # nearby "registry" entry is stringregistry.cpp, a
                    # different file. The --exclude hard-error caught the
                    # mistake, which is what it is for.
                    --exclude public/dt_utlvector_common.cpp
                    --exclude public/interpolatortypes.cpp
                    # mumble.cpp, in_mouse.cpp and mp3player.cpp used to be
                    # excluded here. All three are compiled now:
                    #   in_mouse.cpp - CInput::ActivateMouse and friends; its
                    #     #if chain ended in a bare #error and now has a Wii U
                    #     branch (commit aa6bb2e). 17 of the 22 symbols in the
                    #     probe's "client files excluded" family are its.
                    #   mumble.cpp - MumbleSystem(); its mmap() use is now
                    #     compiled out for this platform (same commit).
                    #   mp3player.cpp - MP3Player_Create/Destroy. It compiled
                    #     all along: its $Folder "MP3" [$WIN32||$POSIX] gate is
                    #     true for this build (POSIX is defined), so unlike the
                    #     replay/sixense entries below it was never a
                    #     folder-gate artefact and should not have been excluded.
                    # The rest of this list is not part of the HL2 client at
                    # all: the $Folder conditionals guarding it are false, but
                    # vpc_parser.py evaluates [$TAG] only on the line it is
                    # written on, so a folder-level gate does not propagate to
                    # the files inside it. Excluding them reproduces what
                    # upstream's own vpc means.
                    #
                    # $Folder "Sixense" - thirdparty/sixensesdk/include is not
                    # in this tree, and the hardware is discontinued.
                    --exclude sixense/in_sixense.cpp
                    --exclude sixense/in_sixense_gesture_bindings.cpp
                    --exclude game/shared/sixense/sixense_convars.cpp
                    # $Folder "UI" [$BUILD_REPLAY]
                    --exclude replay/replaycamera.cpp
                    --exclude replay/cdll_replay.cpp
                    --exclude replay/vgui/replaybrowserbasepage.cpp
                    --exclude replay/vgui/replaybrowserbasepanel.cpp
                    --exclude replay/vgui/replayconfirmquitdlg.cpp
                    --exclude replay/vgui/replaybrowserdetailspanel.cpp
                    --exclude replay/vgui/replaybrowseritemmanager.cpp
                    --exclude replay/vgui/replaybrowserlistitempanel.cpp
                    --exclude replay/vgui/replaybrowserlistpanel.cpp
                    --exclude replay/vgui/replaybrowsermainpanel.cpp
                    --exclude replay/vgui/replaybrowsermovieplayerpanel.cpp
                    --exclude replay/vgui/replaybrowserpreviewpanel.cpp
                    --exclude replay/vgui/replaybrowserrenderdialog.cpp
                    --exclude replay/vgui/replayinputpanel.cpp
                    --exclude replay/vgui/replaymessagepanel.cpp
                    --exclude replay/vgui/replayperformanceeditor.cpp
                    --exclude replay/vgui/replayperformancesavedlg.cpp
                    --exclude replay/vgui/replayrenderoverlay.cpp
                    --exclude replay/vgui/replayreminderpanel.cpp
            WORKING_DIRECTORY "${HL2U_VENDORED_NILUSR_DIR}/game/client"
            RESULT_VARIABLE HL2U_VPC_CLIENT_RESULT
            OUTPUT_VARIABLE HL2U_VPC_CLIENT_OUTPUT
            ERROR_VARIABLE HL2U_VPC_CLIENT_ERROR)
        if(NOT HL2U_VPC_CLIENT_RESULT EQUAL 0)
            message(FATAL_ERROR
                "Failed to generate the HL2 client source manifest: "
                "${HL2U_VPC_CLIENT_ERROR}")
        endif()
        file(WRITE "${HL2U_GAME_CLIENT_MANIFEST}" "${HL2U_VPC_CLIENT_OUTPUT}")
        include("${HL2U_GAME_CLIENT_MANIFEST}")
        list(LENGTH HL2U_NILUSR_GAME_CLIENT_SOURCES HL2U_NILUSR_GAME_CLIENT_COUNT)
        message(STATUS
            "nilusr_game_client: ${HL2U_NILUSR_GAME_CLIENT_COUNT} sources")

        add_library(nilusr_game_client STATIC
            ${HL2U_NILUSR_GAME_CLIENT_SOURCES}
            # in_touch.cpp is named here because tools/vpc_sources.py cannot
            # find it: no .vpc in the tree mentions it. This is NOT the
            # $Folder-conditional parser quirk of docs/ENGINE_BRINGUP.md
            # section 8 - checked by grepping every .vpc under game/ for
            # "in_touch", which finds nothing at all, while the sibling
            # touch.cpp IS listed (client_base.vpc:500). The only build file
            # that names it is nillerusr's own waf script,
            # game/client/wscript:72, which prepends it unconditionally
            # (`source = [ 'in_touch.cpp' ]`) before appending the VPC-derived
            # list. So the upstream fork added touch.cpp to the vpc and
            # in_touch.cpp only to the wscript; any VPC-driven build of this
            # tree is missing it. It is not optional: input.h:139 declares
            # CInput::TouchMove and in_main.cpp:951 calls it unconditionally,
            # which is the probe's one undefined CInput::TouchMove(CUserCmd*).
            nilusr/game/client/in_touch.cpp)
        target_include_directories(nilusr_game_client PUBLIC
            ${HL2U_GAME_CLIENT_INCLUDES}
            "${HL2U_VENDORED_NILUSR_DIR}/game/client"
            "${HL2U_VENDORED_NILUSR_DIR}/game/client/hl2"
            "${HL2U_VENDORED_NILUSR_DIR}/game/client/hl2/elements"
            "${HL2U_VENDORED_NILUSR_DIR}/game/client/game_controls"
            "${HL2U_VENDORED_NILUSR_DIR}/game/shared"
            "${HL2U_VENDORED_NILUSR_DIR}/game/shared/hl2"
            "${HL2U_VENDORED_NILUSR_DIR}/utils/common"
            "${HL2U_VENDORED_NILUSR_DIR}"
            "${HL2U_VENDORED_NILUSR_DIR}/public"
            "${HL2U_VENDORED_NILUSR_DIR}/public/tier0"
            "${HL2U_VENDORED_NILUSR_DIR}/public/tier1"
            "${HL2U_VENDORED_NILUSR_DIR}/materialsystem"
            "${HL2U_VENDORED_NILUSR_DIR}/common"
            "${CMAKE_CURRENT_SOURCE_DIR}/platform/wiiu/compat")
        # client_base.vpc / client_hl2.vpc $PreprocessorDefinitions, minus its
        # strncpy=use_Q_strncpy_instead / _snprintf=use_Q_snprintf_instead
        # renames: those textually rewrite devkitPPC's own <cstring>
        # declarations and break every TU that reaches it.
        target_compile_definitions(nilusr_game_client PRIVATE
            CLIENT_DLL=1
            HL2_CLIENT_DLL=1
            ${HL2U_GAME_DEFINES}
            GAMEPADUI=1
            VECTOR=1
            NO_STRING_T=1
            PROTECTED_THINGS_ENABLE=1
            DISABLE_STEAM=1
            NO_STEAM=1
            NO_WARN_X86_INTRINSICS=1
            VERSION_SAFE_STEAM_API_INTERFACES=1)
        if(HL2U_VPC_SUFFIX STREQUAL ":episodic")
            # client_episodic.vpc's additions to the two settings above.
            target_include_directories(nilusr_game_client PUBLIC
                "${HL2U_VENDORED_NILUSR_DIR}/game/shared/episodic")
            target_compile_definitions(nilusr_game_client PRIVATE HL2_EPISODIC=1)
        endif()
        target_link_libraries(nilusr_game_client PUBLIC
            nilusr_tier3 nilusr_tier2 nilusr_vgui_controls nilusr_materialsystem
            nilusr_mathlib nilusr_build_settings nilusr_choreoobjects)

        # ---- nilusr_soundsystem ---------------------------------------------
        #
        # HL2U_FULL_ENGINE only: nothing links it (see HL2U_LINKPROBE_NEW_LIBS
        # below for why the probe stopped), so it is not built by default.
        #
        # WAV I/O, the audio-source abstraction and the mixing math. The other
        # three files in this module are the Win32 waveOut device backend and
        # its mmreg.h-dependent wave-format/ADPCM helpers; they #include
        # <windows.h> unguarded and call real winmm APIs, and the port already
        # has an AX backend, so they are replaced rather than ported.
        if(HL2U_FULL_ENGINE)
        add_library(nilusr_soundsystem STATIC
            nilusr/soundsystem/soundsystem.cpp
            nilusr/soundsystem/snd_audio_source.cpp
            nilusr/soundsystem/snd_io.cpp
            nilusr/soundsystem/snd_wave_mixer.cpp
            # snd_dev_wave.cpp        - Win32 waveOut device
            # snd_wave_source.cpp     - Windows WAVEFORMATEX wave parsing
            # snd_wave_mixer_adpcm.cpp - Windows ADPCM coefficient tables
        )
        target_include_directories(nilusr_soundsystem PRIVATE
            "${HL2U_VENDORED_NILUSR_DIR}/soundsystem")
        target_compile_definitions(nilusr_soundsystem PRIVATE
            SOUNDSYSTEM_EXPORTS=1)
        target_link_libraries(nilusr_soundsystem PUBLIC
            nilusr_tier2 nilusr_mathlib nilusr_build_settings)
        endif() # HL2U_FULL_ENGINE (nilusr_soundsystem)

        # ---- nilusr_dmxloader --------------------------------------------------
        #
        # Bring-up step 1, docs/ENGINE_BRINGUP.md section 5 point 4: DMX
        # (Valve's typed-attribute document format) load/save -
        # CDmxElement/CDmxAttribute and the text/binary (de)serializers.
        # dmxloader.vpc lists exactly these 5 files; all compile unmodified.
        # Defined ahead of nilusr_particles below so that target can link
        # against it - particles.cpp and builtin_initializers.cpp both
        # already #include dmxloader/*.h for CDmxElement, which is exactly
        # the 9-symbol dmxloader family the probe reported as a dependency
        # of the particles family.
        add_library(nilusr_dmxloader STATIC
            nilusr/dmxloader/dmxattribute.cpp
            nilusr/dmxloader/dmxelement.cpp
            nilusr/dmxloader/dmxloader.cpp
            nilusr/dmxloader/dmxloadertext.cpp
            nilusr/dmxloader/dmxserializationdictionary.cpp
        )
        target_include_directories(nilusr_dmxloader PUBLIC
            "${HL2U_VENDORED_NILUSR_DIR}/public/dmxloader"
        )
        target_compile_definitions(nilusr_dmxloader PRIVATE
            DMXLOADER_LIB=1)
        target_link_libraries(nilusr_dmxloader PUBLIC
            nilusr_tier2 nilusr_mathlib nilusr_build_settings)

        # ---- nilusr_particles ------------------------------------------------
        #
        # Bring-up step 1, docs/ENGINE_BRINGUP.md section 5 point 3: the
        # particle-system runtime (CParticleSystemMgr, CParticleCollection,
        # every builtin operator/initializer/emitter/force/renderer).
        # particles.vpc lists 10 files; 9 are compiled here.
        #
        # builtin_particle_forces.cpp was excluded through docs/ENGINE_BRINGUP.md
        # section 2.6's predecessor passes as unbuildable: it #includes
        # "../common/blobulator/Physics/PhysParticle.h",
        # "PhysParticleCache_inl.h" and "PhysTiler.h", and no
        # common/blobulator directory exists anywhere in this tree (checked
        # with `find . -ipath '*blobulator*'` from the repo root - nothing,
        # not even under third_party). That premise does not survive actually
        # trying to compile the file, which section 2.6 does: the three
        # includes are gated behind `#ifdef USE_BLOBULATOR`, no target in
        # this CMakeLists (nor nillerusr's own particles.vpc/wscript, whose
        # `defines = []` is checked in) ever defines USE_BLOBULATOR, and the
        # file's own second half unconditionally `#undef`s it anyway
        # ("TODO (Ilya): Must fix this code" - upstream's own comment) before
        # the one class that needs it, C_OP_LennardJonesForce. So the
        # blobulator-gated code - the #includes and that one class - is dead
        # on every platform, this port included, and the file compiles
        # cleanly to a real AddBuiltInParticleForceGenerators() registering
        # the three operators that do not need Blobulator: C_OP_RandomForce,
        # C_OP_TwistAroundAxis, C_OP_AttractToControlPoint. Verified with a
        # standalone -fsyntax-only pass and a full compile against
        # nilusr_particles' exact flags (0 errors, the object defines
        # _Z33AddBuiltInParticleForceGeneratorsv and no Lennard-Jones
        # symbols) before trusting this comment over the old one.
        #
        # No new include dirs needed: everything these files reach
        # (materialsystem/*.h, vtf/vtf.h, studio.h, dmxloader/*.h,
        # tier1/tier2 headers) resolves through the public/ directory that
        # nilusr_materialsystem, nilusr_vtf, nilusr_studio, nilusr_tier2 and
        # nilusr_mathlib already expose PUBLIC. The dmxloader/*.h includes
        # are headers only at this point (step 4 below compiles
        # dmxloader/*.cpp); until then CDmxElement stays undefined, which is
        # exactly the 9-symbol dmxloader family the probe already separates
        # from this one.
        add_library(nilusr_particles STATIC
            nilusr/particles/addbuiltin_ops.cpp
            nilusr/particles/builtin_constraints.cpp
            nilusr/particles/builtin_initializers.cpp
            nilusr/particles/builtin_particle_emitters.cpp
            nilusr/particles/builtin_particle_forces.cpp
            nilusr/particles/builtin_particle_ops.cpp
            nilusr/particles/builtin_particle_render_ops.cpp
            nilusr/particles/particle_sort.cpp
            nilusr/particles/particles.cpp
            nilusr/particles/psheet.cpp
        )
        target_link_libraries(nilusr_particles PUBLIC
            nilusr_materialsystem nilusr_vtf nilusr_studio nilusr_tier2
            nilusr_mathlib nilusr_build_settings nilusr_dmxloader)

        # ---- nilusr_matsys_controls --------------------------------------------
        #
        # Bring-up step 1, docs/ENGINE_BRINGUP.md section 5 point 5: the rest
        # of vgui2/matsys_controls/ - the asset/MDL/VMT/VTF picker and
        # preview panels the Source tools (and gameui's model preview) are
        # built from. matsys_controls.vpc lists 21 files; matsyscontrols.cpp
        # itself is excluded here because nilusr_gameui already compiles it
        # (docs/ENGINE_BRINGUP.md section "gameui", CMakeLists comment near
        # HL2U_NILUSR_GAMEUI_SOURCES) - repeating it here would collide the
        # moment both archives are whole-archived onto one link line.
        #
        # g_pPhysicsCollision (mdlpanel.cpp's collision-mesh preview) is
        # already defined in tier3/tier3.cpp, so this does not need to link
        # nilusr_vphysics - it is a global pointer ConnectTier3Libraries
        # fills in at runtime, not a symbol vphysics itself defines.
        file(GLOB HL2U_NILUSR_MATSYS_CONTROLS_SOURCES
            "${HL2U_VENDORED_NILUSR_DIR}/vgui2/matsys_controls/*.cpp")
        list(REMOVE_ITEM HL2U_NILUSR_MATSYS_CONTROLS_SOURCES
            "${HL2U_VENDORED_NILUSR_DIR}/vgui2/matsys_controls/matsyscontrols.cpp")
        list(LENGTH HL2U_NILUSR_MATSYS_CONTROLS_SOURCES HL2U_NILUSR_MATSYS_CONTROLS_COUNT)
        message(STATUS
            "nilusr_matsys_controls: ${HL2U_NILUSR_MATSYS_CONTROLS_COUNT} sources")
        add_library(nilusr_matsys_controls STATIC
            ${HL2U_NILUSR_MATSYS_CONTROLS_SOURCES})
        target_include_directories(nilusr_matsys_controls PRIVATE
            "${HL2U_VENDORED_NILUSR_DIR}/vgui2/src"
        )
        # nilusr_studiorender is PRIVATE, not PUBLIC like the rest of this
        # list: docs/ENGINE_BRINGUP.md section 2.6 localises nilusr_studiorender
        # for hl2u_linkprobe (it is one of the three archives that measure as
        # exporting nothing - mstudiomodel_t::CacheVertexData duplicates
        # engine/l_studio.cpp's copy), replacing the raw archive on the
        # probe's link line with a module object that keeps nothing global.
        # nilusr_matsys_controls is the one other place in this file that
        # links nilusr_studiorender at all; left PUBLIC, CMake would still
        # propagate the un-localised archive to hl2u_linkprobe through this
        # edge and the localisation would be silently defeated. PRIVATE costs
        # nothing here - nilusr_matsys_controls has no consumer of its own
        # (it is named explicitly in HL2U_LINKPROBE_NEW_LIBS below because
        # nothing links it by dependency either) - so there is no third party
        # this could stop propagating to.
        target_link_libraries(nilusr_matsys_controls PUBLIC
            nilusr_vgui_controls nilusr_vgui2 nilusr_materialsystem
            nilusr_bitmap nilusr_vtf nilusr_studio
            nilusr_dmxloader nilusr_tier3 nilusr_tier2 nilusr_mathlib
            nilusr_build_settings
            PRIVATE nilusr_studiorender)

        # ---- nilusr_public_disp ------------------------------------------------
        #
        # Bring-up step 1, docs/ENGINE_BRINGUP.md section 5 point 6, first
        # half: displacement surface building and collision -
        # CDispUtilsHelper (public/disp_common.h) and friends. None of these
        # five files has a dedicated upstream .vpc of their own - every
        # consumer (engine, tools) lists them by $File - so this groups them
        # the way nilusr_choreoobjects groups choreoobjects.vpc: one archive,
        # named for what it is rather than for a project file that does not
        # exist.
        #
        # dispcoll.cpp is excluded, like section 1.3's "one-line fixes,
        # deliberately not made in this pass" entries. Verified with a
        # standalone -fsyntax-only pass against these exact flags: the file
        # has exactly one error, and it is not a Wii U/PowerPC problem.
        # CDispCollTree::GetNodeIndexFromComponents (line 348) declares
        # `int shift` in the init-statement of its first for-loop, then
        # reuses the bare name `shift` (no `int`) in a second, later loop at
        # line 359 - relying on the pre-standard MSVC for-scope leak
        # (`/Zc:forScope-`) where a for-loop's declared variable survives
        # into the enclosing block. Standard C++ (and GCC here) scopes it to
        # the loop, so line 359 is "not declared in this scope" on any
        # ISO-conformant compiler, x86 Linux/macOS included. Not the kind of
        # __WIIU__/__PPC__ fix this pass makes; recorded instead.
        add_library(nilusr_public_disp STATIC
            nilusr/public/builddisp.cpp
            # dispcoll.cpp - see above, a pre-standard for-scope bug
            nilusr/public/dispcoll_common.cpp
            nilusr/public/disp_common.cpp
            nilusr/public/disp_powerinfo.cpp
        )
        target_link_libraries(nilusr_public_disp PUBLIC
            nilusr_tier2 nilusr_mathlib nilusr_build_settings)
        # Upstream these four files are engine sources (engine.vpc and
        # engine/wscript list them), compiled with ENGINE_DLL - and
        # dispcoll_common.h changes CDispCollTree's layout on it: its
        # CDispVector members are CUtlVector<T, CHunkMemory<T>> in the engine
        # and CUtlMemoryAligned<T,16> elsewhere. Built without it, this
        # archive's CDispCollTree (DispCollTrees_Alloc's `new[]`,
        # AABBTree_Create) was a different size from the one
        # engine/cmodel_bsp.cpp indexes g_pDispCollTrees with: tree 0 built,
        # tree 1 was a pointer into the middle of the array, and the first
        # map load through the engine died there (docs/ENGINE_BRINGUP.md
        # section 9.15). Only engine images link this archive.
        target_compile_definitions(nilusr_public_disp PRIVATE ENGINE_DLL=1)

        # ---- nilusr_public_netutils ----------------------------------------------
        #
        # Bring-up step 1, docs/ENGINE_BRINGUP.md section 5 point 6, second
        # half: the Info-ZIP-derived archive reader/writer (XZip.cpp/
        # XUnzip.cpp - CreateZipZ/OpenZipU/FindZipItemA/UnzipItem/ZipAdd/
        # ZipGetMemory/CloseZipZ/CloseZipU), lumpfiles.cpp
        # (GenerateLumpFileName, the .lmp sidecar-file convention BSP tools
        # use) and blockingudpsocket.cpp (CBlockingUDPSocket, a synchronous
        # UDP helper distinct from the engine's own net_ws.cpp async
        # sockets). Unrelated to each other upstream, but all three compile
        # clean against the POSIX branches this build already selects, and
        # none is big enough to be its own bring-up line item.
        #
        # Not the same code as public/zip_utils.cpp (already compiled into
        # nilusr_filesystem): that is Valve's own flat pack-file format
        # (IsZipFile/GetOffsetOfFile over zip_uncompressed.h's structs);
        # XZip.cpp/XUnzip.cpp are the general-purpose Info-ZIP HZIP/ZRESULT
        # API declared in public/zip/XZip.h and public/zip/XUnzip.h. Checked
        # by reading both sets of headers - no type or symbol in common.
        add_library(nilusr_public_netutils STATIC
            nilusr/public/XZip.cpp
            nilusr/public/XUnzip.cpp
            nilusr/public/lumpfiles.cpp
            nilusr/public/blockingudpsocket.cpp
        )
        target_link_libraries(nilusr_public_netutils PUBLIC
            nilusr_tier1 nilusr_tier0 nilusr_build_settings)

        # ---- nilusr_mathlib_simd -------------------------------------------
        #
        # The other two files nilusr_mathlib's comment excludes as "nothing
        # built so far references [them]". Step 1 made that stale: compiling
        # polyhedron.cpp was the first thing in this build to call RandSIMD /
        # SeedRandSIMD / GetSIMDRandContext / ReleaseSIMDRandContext
        # (randsse.cpp), and the particle and displacement code calls
        # NoiseSIMD (ssenoise.cpp) - 5 symbols, 48 reference sites, the
        # largest single family left after step 1.
        #
        # They compile untouched. The SSE intrinsics they are written in route
        # through common/sse2c.h, the portable scalar stand-in nilusr_mathlib
        # already builds sse.cpp/powsse.cpp/sseconst.cpp against, so there was
        # nothing platform-shaped here at all - verified by compiling both
        # against nilusr_mathlib's exact flags: zero errors, zero warnings.
        #
        # simdvectormatrix.cpp, the third name in that comment, is still not
        # compiled: nothing on the link line references CSIMDVectorMatrix, and
        # it also compiles clean, so it is a one-line addition the day
        # something does.
        #
        # Separate from nilusr_mathlib for the same reason as
        # nilusr_mathlib_polyhedron above: that target is linked into hl2u
        # unconditionally and this pass adds nothing to hl2u's link line.
        add_library(nilusr_mathlib_simd STATIC
            nilusr/mathlib/randsse.cpp
            nilusr/mathlib/ssenoise.cpp)
        target_link_libraries(nilusr_mathlib_simd PUBLIC
            nilusr_mathlib nilusr_build_settings)

        # ---- nilusr_tier0_extra -------------------------------------------------
        #
        # Bring-up step 1, docs/ENGINE_BRINGUP.md section 5 point 7, second
        # half: the two tier0/ files nilusr_tier0's own source list leaves
        # out. Both were simply never tried - each has an unguarded-looking
        # #include <windows.h> that turns out to be guarded a few lines up
        # (PLATFORM_WINDOWS_PC32 for cpumonitoring.cpp, IS_WINDOWS_PC for
        # systeminformation.cpp), and both fall through to a real portable
        # branch when that macro is unset: cpumonitoring.cpp's #else returns
        # a zero-initialized CPUFrequencyResults (no data available, which
        # is honest - this console has no Valve-style thermal-throttle
        # monitor to read), and systeminformation.cpp's returns a hardcoded
        # 4 KB page size and SYSCALL_UNSUPPORTED. Verified compiling clean
        # with nilusr_tier0's exact flags plus its own tier0/ and
        # platform/wiiu/compat include dirs (for pch_tier0.h and the same
        # dlfcn.h shim polyhedron.cpp needed).
        #
        # A separate library for the same isolation reason as
        # nilusr_mathlib_polyhedron above: nilusr_tier0 is linked into hl2u
        # unconditionally.
        # fasttimer.cpp joins them for the same reason and with the same
        # isolation: it is the only definition of g_ClockSpeed,
        # g_ClockSpeedSecondsMultiplier, g_ClockSpeedMillisecondsMultiplier
        # and CClockSpeedInit::Init (30 reference sites at the step-1
        # measurement), and nilusr_tier0's list never had it because nothing
        # hl2u links calls CFastTimer. It needed one vendored fix, recorded in
        # docs/ENGINE_BRINGUP.md: g_ClockSpeed must be the rate of the counter
        # CCycleCount::Sample() reads, and on PowerPC that is the time-base
        # register, not the core clock. See the // HL2U: comment in the file.
        add_library(nilusr_tier0_extra STATIC
            nilusr/tier0/cpumonitoring.cpp
            nilusr/tier0/systeminformation.cpp
            nilusr/tier0/fasttimer.cpp)
        target_include_directories(nilusr_tier0_extra PRIVATE
            "${HL2U_VENDORED_NILUSR_DIR}/tier0"
            "${CMAKE_CURRENT_SOURCE_DIR}/platform/wiiu/compat")
        target_link_libraries(nilusr_tier0_extra PUBLIC
            nilusr_tier0 nilusr_build_settings)

        # ---- the game modules: one symbol table each -------------------------
        #
        # hl2u_add_game_module() is defined above, outside HL2U_FULL_ENGINE,
        # since hl2u itself links three localised modules in every
        # configuration (docs/ENGINE_BRINGUP.md section 9.8). Its comment is
        # the design record for the mechanism.

        hl2u_add_game_module(nilusr_game_client)
        hl2u_add_game_module(nilusr_game_server)

        # docs/ENGINE_BRINGUP.md section 5.1.2, now measured rather than
        # forecast: nilusr_datacache, nilusr_studiorender and nilusr_vphysics
        # are the three of the probe's fourteen remaining duplicate reports'
        # archives that, like the two game modules above, export nothing any
        # other module needs. The function's name says "game module" because
        # that is what it was written for, but nothing in it is - the
        # mechanism is "partial-link this whole archive, then keep only a
        # named whitelist global", and that is exactly what these three need
        # too. Re-derived for this pass with the same test section 3.5 used
        # for the game modules and step E used again in section 2.5: take
        # every strong symbol each archive defines, intersect with every
        # undefined reference in the rest of build_full's archives, subtract
        # everything another archive also defines - empty for all three.
        # (`developer` and `physprops` are worth naming explicitly: both are
        # ALSO defined by nilusr_game_client/nilusr_game_server, which today
        # means nothing, because those two are already localised above and
        # their raw-archive copies do not reach the image either.)
        #
        # Each of these three has at most one other consumer inside this
        # CMakeLists (nilusr_matsys_controls links nilusr_studiorender;
        # nilusr_datacache and nilusr_vphysics have none), so unlike section
        # 2.6's other localisation - the four single-symbol duplicates in
        # nilusr_materialsystem/nilusr_vgui_surfacelib/nilusr_gameui, which
        # hl2u links directly from half a dozen places - replacing the raw
        # archive with the localised module object on hl2u_linkprobe's link
        # line is enough on its own, once nilusr_matsys_controls's own link
        # to nilusr_studiorender stops being PUBLIC (see its target_link_libraries
        # call above) so it cannot drag the un-localised archive back in.
        #
        # All three are localised above, in the "hl2u: datacache,
        # studiorender, vphysics" block, and hl2u and the probe link the same
        # three objects. (nilusr_datacache used to be localised twice, the
        # second time as nilusr_datacache_hl2u exporting the five
        # studiohdr_t/virtualgroup_t methods for hl2u, which had no
        # engine/ModelInfo.cpp - section 9.8. It has since section 9.13.)

        set_source_files_properties(
            "${nilusr_game_client_MODULE_OBJECT}"
            "${nilusr_game_server_MODULE_OBJECT}"
            PROPERTIES EXTERNAL_OBJECT TRUE GENERATED TRUE)

        # ---- the four single-symbol duplicates -------------------------------
        #
        # docs/ENGINE_BRINGUP.md section 2.6's last four: COM_GetModDirectory()
        # (engine/common.cpp vs materialsystem/shadersystem.cpp), mat_debugalttab
        # (engine/matsys_interface.cpp vs materialsystem/cmaterialsystem.cpp),
        # cl_language (engine/cl_main.cpp vs vgui_surfacelib/linuxfont.cpp) and
        # g_pSourceVR (engine/sys_dll2.cpp vs gameui/GameUI_Interface.cpp).
        #
        # The first version of this fix localised the non-owning copy
        # in place (objcopy --localize-symbols on nilusr_materialsystem/
        # nilusr_vgui_surfacelib/nilusr_gameui's own archive, the same
        # target hl2u links too, since severing every PUBLIC edge that
        # reaches these three the way nilusr_studiorender's one edge was
        # severed above would have meant rewriting half this file). It
        # measured clean on hl2u_linkprobe - and then broke hl2u itself in
        # build_full: gameui/BasePanel.cpp, NewGameDialog.cpp and
        # SaveGameDialog_Xbox.cpp all call COM_GetModDirectory() too, and
        # hl2u's baseline link has no engine or engine_bootstrap on it at
        # all (section 1's "compile-only" note on nilusr_engine_bootstrap).
        # materialsystem's copy was the ONLY one hl2u's universe ever had;
        # localising it there did not choose the engine's definition over
        # materialsystem's, it deleted the only definition hl2u could see.
        # The "verified: nothing outside the pair references this" check
        # this file's *_delocalize.txt files ran was scoped to "every OTHER
        # archive" and missed that gameui - one of the three ARCHIVES BEING
        # EDITED - is also a CONSUMER of a DIFFERENT one of the three.
        #
        # The actual fix does not need to make the non-owning copy invisible
        # at all - only lower its precedence. `objcopy --weaken-symbols=<file>`
        # turns exactly the listed names weak without touching their
        # visibility: a weak definition is still there for anything that
        # needs it and nothing else provides (hl2u's gameui, calling
        # materialsystem's COM_GetModDirectory - unchanged, still works, the
        # symbol is not gone), but a linker forced to choose between a weak
        # and a strong definition of the same name always takes the strong
        # one, silently, which is exactly the ordinary "weak symbol
        # overridden" rule every C program already relies on, not a special
        # case built for this. In hl2u_linkprobe, where nilusr_engine's
        # strong copies are also on the line, this is what makes the engine's
        # definition win, per docs/ENGINE_BRINGUP.md section 3.5's standing
        # answer for an engine-owned ConVar or function two modules both
        # declare - without deleting materialsystem/vgui_surfacelib/gameui's
        # own copy for anyone else still reaching for it.
        #
        # This also drops the partial-link step localising needed (see the
        # first version's own comment, preserved in git history, on why
        # nilusr_gameui_delocalize.txt's cross-file reference mattered for
        # THAT mechanism): weakening never removes a definition, so
        # BasePanel.o and OptionsSubVideo.o's own references to
        # GameUI_Interface.o's g_pSourceVR keep resolving through the
        # archive exactly as before, and objcopy can run directly on the
        # archive in place - no merge, no re-wrapping into a one-member
        # archive, no risk of the archive appearing twice on some link line
        # and self-colliding the way a bare merged object did.
        #
        # Attached in every configuration since docs/ENGINE_BRINGUP.md section
        # 9.13, because hl2u links nilusr_engine/nilusr_engine_bootstrap in
        # every configuration now and the four collide on hl2u's line exactly
        # as they did on the probe's (it was gated to HL2U_FULL_ENGINE before,
        # when only the probe linked the engine). In hl2u the engine's strong
        # copies win. All four are the same definition on both sides (same
        # body, same ConVar name/default/flags, same NULL), and on PC the
        # engine is the module that owns each: COM_ is engine/common.cpp's
        # utility namespace, mat_debugalttab is the engine's Alt-Tab state,
        # cl_language is client state cl_main.cpp sets, and g_pSourceVR is
        # the VR hook sys_dll2.cpp fills.
        function(hl2u_weaken_symbols _target)
            set(_symlist
                "${CMAKE_CURRENT_SOURCE_DIR}/linkprobe/${_target}_weaken.txt")
            # TARGET-form add_custom_command has no DEPENDS keyword (CMake
            # warns and ignores it if given - CMP0175) - it always runs
            # after every build of _target, which is what POST_BUILD means.
            # The symbols file changing without _target's own sources
            # changing would not retrigger this step; not a concern this
            # pass, since these three lists are fixed by the measurement
            # above, not edited independently afterwards.
            add_custom_command(TARGET ${_target} POST_BUILD
                COMMAND ${CMAKE_OBJCOPY}
                        "--weaken-symbols=${_symlist}"
                        "$<TARGET_FILE:${_target}>"
                COMMENT "Weakening ${_target}'s probe-only duplicate symbol(s) in place"
                VERBATIM)
        endfunction()

        hl2u_weaken_symbols(nilusr_materialsystem)
        hl2u_weaken_symbols(nilusr_vgui_surfacelib)
        hl2u_weaken_symbols(nilusr_gameui)

        # ---- hl2u: the rest of the engine -------------------------------------
        #
        # docs/ENGINE_BRINGUP.md section 9.4 task 9, the link half (section
        # 9.13): hl2u links what hl2u_linkprobe has linked since section 2.6.
        #
        #  - nilusr_engine and nilusr_engine_bootstrap, whole-archived, through
        #    HL2U_ENGINE_WHOLE_ARCHIVE_LIBS on hl2u's link line above. Nothing
        #    in hl2u calls into the engine yet, so an ordinary archive link
        #    would pull nothing; and the engine's interfaces (VEngineClient,
        #    VEngineServer, VEngineVGui, ...) register from static
        #    constructors that only a whole-archive link keeps - the same
        #    reason HL2U_WHOLE_ARCHIVE_LIBS exists.
        #  - the libraries the engine needs that hl2u did not link, as
        #    ordinary archives (HL2U_ENGINE_SUPPORT_LIBS above): none of them
        #    registers an interface, so only what the engine references is
        #    wanted.
        #  - the two game DLLs, as the localised objects hl2u_add_game_module
        #    made above - here, as hl2u's own sources, like the three modules
        #    in the "hl2u: datacache, studiorender, vphysics" block.
        #
        # Nothing calls Host_Init: main() still drives every frame through the
        # port's renderer. What this adds at runtime is static constructors -
        # ConVars, InterfaceRegs, entity and panel factories - which section
        # 9.13 measures under Cemu.
        target_sources(hl2u PRIVATE
            "${nilusr_game_client_MODULE_OBJECT}"
            "${nilusr_game_server_MODULE_OBJECT}")
        add_dependencies(hl2u
            nilusr_game_client_module nilusr_game_server_module
            # linked by archive path (HL2U_ENGINE_WHOLE_ARCHIVE_LIBS,
            # HL2U_ENGINE_SUPPORT_LIBS, HL2U_ENGINE_MODULE_LIBS), so CMake
            # does not infer these from the link line
            nilusr_engine nilusr_engine_bootstrap
            nilusr_particles nilusr_matsys_controls nilusr_dmxloader
            nilusr_choreoobjects nilusr_public_disp nilusr_public_netutils
            nilusr_mathlib_simd nilusr_tier0_extra)

        if(HL2U_FULL_ENGINE)

        # ---- hl2u_linkprobe ---------------------------------------------------
        #
        # An empty main() linked --whole-archive against every module above
        # plus every library hl2u itself links, in hl2u's order with tier0
        # last. This target is EXPECTED TO FAIL to link. The undefined-symbol
        # list it produces is the measurement; see docs/ENGINE_BRINGUP.md.
        #
        # (Written when hl2u linked none of this. hl2u links the engine and
        # both game modules too since docs/ENGINE_BRINGUP.md section 9.13; the
        # probe stays as the empty-main() measurement of the same set.)
        set(HL2U_LINKPROBE_NEW_LIBS
            nilusr_engine
            nilusr_engine_bootstrap
            # nilusr_game_client and nilusr_game_server are NOT here. The
            # probe links their localised module objects instead - see
            # hl2u_add_game_module above - and an object file needs no
            # --whole-archive, so they also do not belong in any
            # whole-archive group. Their transitive link dependencies still
            # have to reach the line, which is what the explicit
            # nilusr_choreoobjects entry below is for: it used to arrive as
            # their dependency.
            nilusr_choreoobjects
            # nilusr_studiorender, nilusr_datacache and nilusr_vphysics are
            # NOT here either, for the same reason nilusr_game_client and
            # nilusr_game_server are not: docs/ENGINE_BRINGUP.md section 2.6
            # localises all three with hl2u_add_game_module above, and the
            # probe links their module objects (added to add_executable
            # below) instead of the raw archives.
            # nilusr_soundsystem is NOT on this line any more, and that is a
            # finding rather than a convenience. soundsystem/ is Source's
            # standalone soundsystem.dll for the tools (Hammer, Faceposer) -
            # the engine's own audio is engine/audio/, which nilusr_engine
            # compiles. Measured with nm over every build_full archive: of the
            # 116 external symbols libnilusr_soundsystem.a defines, 64 are
            # defined nowhere else, and not one of those 64 appears in any
            # other archive's undefined list. The 52 it shares are duplicates
            # of engine/audio's own (CAudioMixerWave and friends - the 12
            # engine-vs-soundsystem reports in docs/ENGINE_BRINGUP.md section
            # 3). Its two remaining undefined symbols, Audio_CreateWaveDevice()
            # and Audio_CreateMemoryWave(), are referenced only from
            # soundsystem.cpp and snd_audio_source.cpp - i.e. by itself. It
            # stays a compiled target (it is still in the build, and section 1
            # counted it), it is just not part of the image being measured.
            nilusr_ivp
            # nilusr_particles has no consumer to arrive as a dependency of - it
            # exposes no InterfaceReg and nothing in this build calls into
            # it by symbol - so it has to be named explicitly or CMake
            # would not even build it for this target, let alone link it.
            nilusr_particles
            # Same reasoning as nilusr_particles above: nothing links
            # nilusr_matsys_controls by dependency, so it needs to be named
            # explicitly to reach hl2u_linkprobe's build, let alone its link
            # line.
            nilusr_matsys_controls
            # Likewise unreferenced by any other target's link libraries.
            nilusr_public_disp
            nilusr_public_netutils
            nilusr_mathlib_polyhedron
            nilusr_mathlib_simd
            nilusr_appframework
            nilusr_tier0_extra)
        add_executable(hl2u_linkprobe linkprobe/main.cpp
            "${nilusr_game_client_MODULE_OBJECT}"
            "${nilusr_game_server_MODULE_OBJECT}"
            "${nilusr_datacache_MODULE_OBJECT}"
            "${nilusr_studiorender_MODULE_OBJECT}"
            "${nilusr_vphysics_MODULE_OBJECT}")
        add_dependencies(hl2u_linkprobe
            nilusr_game_client_module nilusr_game_server_module
            nilusr_datacache_module nilusr_studiorender_module
            nilusr_vphysics_module)
        target_link_libraries(hl2u_linkprobe PRIVATE
            -Wl,--whole-archive
            ${HL2U_LINKPROBE_NEW_LIBS}
            ${HL2U_WHOLE_ARCHIVE_LIBS}
            -Wl,--no-whole-archive
            # Valve's skybox, moved out of hl2u's own sources so the probe can
            # have it too. Ahead of the vgui/material stack because gl_warp.cpp
            # calls into materialsystem and tier2, not the other way round.
            hl2u_glwarp
            # R_LightVec, for bsp_render.cpp's model-light visibility test.
            hl2u_rlight
            nilusr_vgui_controls
            nilusr_vgui_surfacelib
            # The compile-once public/ sources, placed by measurement rather
            # than by taste: nm says the archives that reference them are
            # appframework, engine, engine_bootstrap, game_client,
            # matsys_controls, vgui_controls and vphysics - everything above
            # this line - while it needs nothing but tier0, tier1 and mathlib,
            # which are all below it. ld's single left-to-right pass therefore
            # resolves both directions here and nowhere earlier; put ahead of
            # vgui_controls (where it first went) and AnimationController.o's
            # ParseFileInternal calls go unresolved.
            nilusr_public_shared
            nilusr_shaderlib
            nilusr_vtf nilusr_bitmap
            nilusr_vpklib nilusr_tier3 nilusr_tier2
            nilusr_studio
            nilusr_mathlib
            nilusr_tier1 nilusr_tier0)
        # Duplicate definitions between the modules are themselves a finding,
        # so the link is NOT run with --allow-multiple-definition: a collision
        # is meant to stop it and be read. Set this to ON to get past a known
        # set of collisions and reach the undefined-symbol list behind them.
        option(HL2U_LINKPROBE_ALLOW_MULTIPLE_DEFINITION
            "Let hl2u_linkprobe past duplicate definitions to reach the undefined list" OFF)
        if(HL2U_LINKPROBE_ALLOW_MULTIPLE_DEFINITION)
            target_link_options(hl2u_linkprobe PRIVATE
                -Wl,--allow-multiple-definition)
        endif()

        endif() # HL2U_FULL_ENGINE
    else()
        message(WARNING "HL2U_USE_VENDORED_NILUSR is ON but engine_port/nilusr is missing")
    endif()
endif()

if(WIIU_BUILD OR CAFEOS)
    if(HL2U_GAME STREQUAL "portal")
        set(HL2U_META_DIR "${CMAKE_SOURCE_DIR}/assets/meta/portal")
    else()
        set(HL2U_META_DIR "${CMAKE_SOURCE_DIR}/assets/meta")
    endif()
    # A second game must not overwrite hl2u.wuhb in sd:/wiiu/apps.
    set_target_properties(hl2u PROPERTIES OUTPUT_NAME "${HL2U_OUTPUT_NAME}")
    wut_create_rpx(hl2u)
    wut_create_wuhb(hl2u
        NAME "${HL2U_GAME_TITLE}"
        SHORTNAME "${HL2U_GAME_SHORTNAME}"
        AUTHOR "HL2U Contributors"
        ICON "${HL2U_META_DIR}/icon.png"
        TVSPLASH "${HL2U_META_DIR}/tv_splash.png"
        DRCSPLASH "${HL2U_META_DIR}/drc_splash.png"
    )
endif()
