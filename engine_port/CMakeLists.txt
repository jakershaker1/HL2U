cmake_minimum_required(VERSION 3.10)
project(engine_port)

option(WIIU_BUILD "Enable WiiU-specific build settings" OFF)
option(HL2U_USE_VENDORED_NILUSR "Use vendored Nilusr tree from engine_port/nilusr" ON)

set(HL2U_VENDORED_NILUSR_DIR "${CMAKE_CURRENT_SOURCE_DIR}/nilusr")

set(ENGINE_PORT_SOURCES
        src/main.cpp
        platform/wiiu/platform_wiiu.cpp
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
