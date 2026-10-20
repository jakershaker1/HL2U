# Writes hl2u_gitrev.h with the short commit hash of the checkout, at BUILD
# time (add_custom_target in CMakeLists.txt), so a rebuild without a
# reconfigure still names the commit it was built from. The file is only
# rewritten when the hash changes, so an unchanged hash recompiles nothing.
# Run as: cmake -DSRC_DIR=<repo> -DOUT=<header> -P gitrev.cmake
set(HL2U_GITREV "nogit")
find_program(HL2U_GIT_EXE git)
if(HL2U_GIT_EXE)
    execute_process(COMMAND "${HL2U_GIT_EXE}" rev-parse --short=8 HEAD
        WORKING_DIRECTORY "${SRC_DIR}"
        OUTPUT_VARIABLE _rev OUTPUT_STRIP_TRAILING_WHITESPACE
        RESULT_VARIABLE _rc ERROR_QUIET)
    if(_rc EQUAL 0 AND _rev)
        set(HL2U_GITREV "${_rev}")
    endif()
endif()
set(_content "#pragma once\n#define HL2U_GIT_REV \"${HL2U_GITREV}\"\n")
set(_old "")
if(EXISTS "${OUT}")
    file(READ "${OUT}" _old)
endif()
if(NOT _old STREQUAL _content)
    file(WRITE "${OUT}" "${_content}")
endif()
