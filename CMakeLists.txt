cmake_minimum_required(VERSION 3.20)
project(chabar_asi LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(MINHOOK_BUILD_TEST OFF CACHE BOOL "" FORCE)

include(FetchContent)
FetchContent_Declare(
    minhook
    GIT_REPOSITORY https://github.com/TsudaKageyu/minhook.git
    GIT_TAG        v1.3.3
)
FetchContent_MakeAvailable(minhook)

add_library(chabar SHARED src/main.cpp)

target_include_directories(chabar PRIVATE "${minhook_SOURCE_DIR}/include")
target_link_libraries(chabar PRIVATE minhook d3d9)

set_target_properties(chabar PROPERTIES
    OUTPUT_NAME "chabar"
    SUFFIX ".asi"
    PREFIX ""
    ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
)

if(MSVC)
    target_compile_definitions(chabar PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_compile_options(chabar PRIVATE /O2 /Oi /Ot /GL /fp:fast /W3)
    target_link_options(chabar PRIVATE /LTCG)
endif()
