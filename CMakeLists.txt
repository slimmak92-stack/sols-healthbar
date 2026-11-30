cmake_minimum_required(VERSION 3.20)
project(chabar_asi LANGUAGES CXX C)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(FetchContent)
FetchContent_Declare(
    minhook
    GIT_REPOSITORY https://github.com/TsudaKageyu/minhook.git
    GIT_TAG        v1.3.3
)

FetchContent_Declare(
    safetyhook
    GIT_REPOSITORY https://github.com/cursey/safetyhook.git
    GIT_TAG        v0.6.4
)
FetchContent_MakeAvailable(minhook safetyhook)

# plugin-sdk (DK22Pac) is needed by EarlyPatches.cpp / FpsFixes.cpp (plugin.h, CPad.h, CTimer.h ...).
# Set PLUGIN_SDK_DIR to your plugin-sdk folder (env var or -DPLUGIN_SDK_DIR=...).
if(NOT DEFINED PLUGIN_SDK_DIR AND DEFINED ENV{PLUGIN_SDK_DIR})
    set(PLUGIN_SDK_DIR "$ENV{PLUGIN_SDK_DIR}")
endif()
if(NOT PLUGIN_SDK_DIR)
    message(FATAL_ERROR "Set PLUGIN_SDK_DIR to your plugin-sdk folder (see README).")
endif()

set(MINHOOK_SOURCES
    "${minhook_SOURCE_DIR}/src/buffer.c"
    "${minhook_SOURCE_DIR}/src/hook.c"
    "${minhook_SOURCE_DIR}/src/trampoline.c"
    "${minhook_SOURCE_DIR}/src/hde/hde32.c"
)

add_library(chabar SHARED
    src/main.cpp
    src/EarlyPatches.cpp
    src/FpsFixes.cpp
    src/SampDamageFix.cpp
    ${MINHOOK_SOURCES}
)

target_include_directories(chabar PRIVATE
    "${minhook_SOURCE_DIR}/include"
    "${minhook_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${PLUGIN_SDK_DIR}/plugin_sa"
    "${PLUGIN_SDK_DIR}/plugin_sa/game_sa"
    "${PLUGIN_SDK_DIR}/shared"
    "${PLUGIN_SDK_DIR}/shared/game"
)
target_compile_definitions(chabar PRIVATE GTASA _GTA_SA_ PLUGIN_SGV_10US _CRT_SECURE_NO_WARNINGS)

target_link_libraries(chabar PRIVATE d3d9 safetyhook
    "${PLUGIN_SDK_DIR}/output/lib/plugin.lib")

set_target_properties(chabar PROPERTIES
    OUTPUT_NAME "chabar"
    SUFFIX ".asi"
    PREFIX ""
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
)

if(MSVC)
    target_compile_definitions(chabar PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_compile_options(chabar PRIVATE /O2 /Oi /Ot /GL /fp:fast /W3)
    target_link_options(chabar PRIVATE /LTCG)
endif()
