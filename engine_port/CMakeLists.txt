cmake_minimum_required(VERSION 3.10)
project(engine_port)

option(WIIU_BUILD "Enable WiiU-specific build settings" OFF)

set(ENGINE_PORT_SOURCES
        src/main.cpp
        platform/wiiu/platform_wiiu.cpp
)

add_executable(hl2u ${ENGINE_PORT_SOURCES})
target_include_directories(hl2u PUBLIC include)

if(WIIU_BUILD OR CAFEOS)
    wut_create_rpx(hl2u)
    wut_create_wuhb(hl2u
        NAME "HL2U"
        SHORTNAME "HL2U"
        AUTHOR "HL2U project"
    )
endif()
