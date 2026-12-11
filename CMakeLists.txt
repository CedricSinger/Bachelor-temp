cmake_minimum_required(VERSION 3.28)
project(sequenced_routes VERSION 0.2.0 LANGUAGES CXX)


# Release als Standard
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
    set_property(CACHE CMAKE_BUILD_TYPE PROPERTY STRINGS Debug Release RelWithDebInfo)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)

option(SR_NATIVE         "Mit -march=native bauen (nicht portabel; in Messausgaben vermerkt)" OFF)
option(SR_STATIC_RUNTIME "MinGW: statisch linken, Programme laufen ohne MSYS2 im PATH" ON)
option(SR_BUILD_SERVER   "Server bauen (braucht Boost)" ON)

# Gemeinsame Einstellungen aller eigenen Ziele
add_library(sr_options INTERFACE)
target_compile_options(sr_options INTERFACE -Wall -Wextra -Wpedantic)
if(SR_NATIVE)
    target_compile_options(sr_options INTERFACE -march=native)
endif()
if(MINGW AND SR_STATIC_RUNTIME)
    target_link_options(sr_options INTERFACE -static)
endif()

# Effektive Flags für die Build-Angaben
string(TOUPPER "${CMAKE_BUILD_TYPE}" _bt)
set(SR_EFFECTIVE_FLAGS "${CMAKE_CXX_FLAGS} ${CMAKE_CXX_FLAGS_${_bt}} -Wall -Wextra -Wpedantic")
if(SR_NATIVE)
    string(APPEND SR_EFFECTIVE_FLAGS " -march=native")
endif()
string(STRIP "${SR_EFFECTIVE_FLAGS}" SR_EFFECTIVE_FLAGS)


# Abhängigkeiten
find_package(Threads REQUIRED)

include(FetchContent)
# Nur Quellen holen (Header-only)
FetchContent_Declare(protozero
    GIT_REPOSITORY https://github.com/mapbox/protozero.git
    GIT_TAG        v1.7.1
    GIT_SHALLOW    TRUE
    SOURCE_SUBDIR  _none_)
FetchContent_Declare(libosmium
    GIT_REPOSITORY https://github.com/osmcode/libosmium.git
    GIT_TAG        v2.20.0
    GIT_SHALLOW    TRUE
    SOURCE_SUBDIR  _none_)
FetchContent_MakeAvailable(protozero libosmium)

if(MINGW AND SR_STATIC_RUNTIME)
    set(ZLIB_USE_STATIC_LIBS ON)
endif()
find_package(ZLIB REQUIRED)
add_library(sr_osmium INTERFACE)
target_include_directories(sr_osmium SYSTEM INTERFACE
    ${protozero_SOURCE_DIR}/include
    ${libosmium_SOURCE_DIR}/include)
target_link_libraries(sr_osmium INTERFACE ZLIB::ZLIB Threads::Threads)
if(WIN32)
    target_compile_definitions(sr_osmium INTERFACE _FILE_OFFSET_BITS=64)
endif()


# Git-Stand für die Build-Angaben
set(SR_GIT_REV "unknown")
find_package(Git QUIET)
if(GIT_FOUND)
    execute_process(COMMAND ${GIT_EXECUTABLE} rev-parse --short HEAD
        WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
        OUTPUT_VARIABLE SR_GIT_REV OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    execute_process(COMMAND ${GIT_EXECUTABLE} status --porcelain --untracked-files=no
        WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
        OUTPUT_VARIABLE _git_dirty OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    if(_git_dirty)
        string(APPEND SR_GIT_REV "-dirty")
    endif()
endif()

add_subdirectory(core)
add_subdirectory(apps/preprocess)
add_subdirectory(apps/bench)
add_subdirectory(apps/build_ch)
if(SR_BUILD_SERVER)
    add_subdirectory(apps/server)
endif()

enable_testing()
add_subdirectory(tests)
