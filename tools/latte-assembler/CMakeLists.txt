# Minimal standalone build of decaf-emu's latte-assembler as a HOST tool.
#
# decaf-emu's own CMake builds the whole emulator (SDL/Qt/Vulkan/glslang/...).
# latte-assembler itself only needs a small slice of that, and only for its
# `assemble` mode - the one that turns Latte GPU assembly (.vsh/.psh) into a
# GFD .gsh file. The `compile` mode is dropped: it needs glslang *and* AMD's
# proprietary Shader Analyzer executable, neither of which is available here.

cmake_minimum_required(VERSION 3.16)
project(latte-assembler-host CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT DEFINED DECAF_DIR)
    message(FATAL_ERROR "Pass -DDECAF_DIR=<path to decaf-emu checkout>")
endif()

set(LA "${DECAF_DIR}/tools/latte-assembler")

# fmt as header-only avoids building it as a separate library.
add_definitions(-DFMT_HEADER_ONLY)

# Generate grammar.h: the PEG grammar embedded as a C++ raw string. Mirrors
# what decaf's own CMakeLists does, minus the generated-cmake indirection.
set(GRAMMAR_HEADER "${CMAKE_BINARY_DIR}/grammar.h")
add_custom_command(
    OUTPUT "${GRAMMAR_HEADER}"
    COMMAND ${CMAKE_COMMAND}
            -DIN=${LA}/resources/grammar.txt
            -DOUT=${GRAMMAR_HEADER}
            -P "${CMAKE_CURRENT_SOURCE_DIR}/gen_grammar.cmake"
    # gen_grammar.cmake is a dependency too, not just the tool that runs:
    # it rewrites the Comment rule on the way through (see the note in it),
    # so editing it has to force a regenerate. Without this the stale
    # grammar.h survives and the change appears to do nothing.
    DEPENDS "${LA}/resources/grammar.txt"
            "${CMAKE_CURRENT_SOURCE_DIR}/gen_grammar.cmake"
    COMMENT "Generating grammar.h")

set(LA_SOURCES
    ${LA}/src/assembler_alu.cpp
    ${LA}/src/assembler_cf.cpp
    ${LA}/src/assembler_common.cpp
    ${LA}/src/assembler_exp.cpp
    ${LA}/src/assembler_instructions.cpp
    ${LA}/src/assembler_latte.cpp
    ${LA}/src/assembler_parse.cpp
    ${LA}/src/assembler_tex.cpp
    ${LA}/src/gfd.cpp
    ${LA}/src/gfd_psh_comment_parser.cpp
    ${LA}/src/gfd_vsh_comment_parser.cpp
    # glsl_compiler.cpp deliberately omitted (glslang + AMD Shader Analyzer).
    ${CMAKE_CURRENT_SOURCE_DIR}/main_assemble_only.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/assert_stub.cpp

    ${DECAF_DIR}/src/libgfd/src/gfd_read.cpp
    ${DECAF_DIR}/src/libgfd/src/gfd_write.cpp
    ${DECAF_DIR}/src/libgpu/src/latte/latte_instructions.cpp
)

add_executable(latte-assembler ${LA_SOURCES} "${GRAMMAR_HEADER}")

target_include_directories(latte-assembler PRIVATE
    "${LA}"
    "${LA}/src"
    "${CMAKE_BINARY_DIR}"
    "${DECAF_DIR}/src"
    "${DECAF_DIR}/src/libgfd"
    "${DECAF_DIR}/src/libgpu"
    "${DECAF_DIR}/libraries/excmd/src"
    "${DECAF_DIR}/libraries/fmt/include"
    "${DECAF_DIR}/libraries/cpp-peglib"
    "${DECAF_DIR}/libraries/cnl/include"
)

find_package(Threads REQUIRED)
target_link_libraries(latte-assembler PRIVATE Threads::Threads)

# decaf-emu type-puns heavily through its bitfield/byte-swap helpers. GCC's
# default strict-aliasing assumptions at -O2 are not safe against that.
target_compile_options(latte-assembler PRIVATE -fno-strict-aliasing)

# decaf's common/platform.h recognises only WIN32 / __APPLE__ / __linux__, and
# Cygwin is none of them - so PLATFORM_* ends up undefined. That is not merely
# cosmetic: common/byte_swap.h implements each swap as
#
#   #ifdef PLATFORM_WINDOWS ... #elif PLATFORM_APPLE ... #elif PLATFORM_LINUX ...
#   #endif        <-- no #else
#
# With no branch selected the function body is empty, and falling off the end
# of a non-void function lets GCC emit ud2. Every GFD write then dies with
# SIGILL the moment it byte-swaps a field.
#
# Cygwin does provide <byteswap.h> with bswap_16/32/64, so the PLATFORM_LINUX
# branch is the correct one to select here.
if(CYGWIN OR MSYS OR CMAKE_SYSTEM_NAME MATCHES "CYGWIN")
    target_compile_definitions(latte-assembler PRIVATE PLATFORM_LINUX PLATFORM_POSIX)

    # Fold in libstdc++/libgcc so the tool does not additionally depend on
    # msys-stdc++-6.dll and msys-gcc_s-seh-1.dll being on PATH. It still needs
    # msys-2.0.dll - that is inherent to targeting Cygwin - so run it from the
    # devkitPro MSYS2 shell, which is where this project builds anyway.
    target_link_options(latte-assembler PRIVATE -static-libstdc++ -static-libgcc)
endif()

# See undef_ctype_bits.h: Cygwin's <ctype.h> macros collide with decaf's
# bitfield member naming.
if(CYGWIN OR MSYS OR CMAKE_SYSTEM_NAME MATCHES "CYGWIN")
    target_compile_options(latte-assembler PRIVATE
        -include "${CMAKE_CURRENT_SOURCE_DIR}/undef_ctype_bits.h")
endif()
