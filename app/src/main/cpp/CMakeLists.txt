cmake_minimum_required(VERSION 3.24)
project(pitchmaster LANGUAGES C CXX)

include(FetchContent)
set(FETCHCONTENT_QUIET OFF)

# 1. Google Oboe
FetchContent_Declare(
    oboe
    GIT_REPOSITORY https://github.com/google/oboe.git
    GIT_TAG 1.9.0
    GIT_SHALLOW TRUE
)

# 2. Rubber Band Library v3
FetchContent_Declare(
    rubberband
    GIT_REPOSITORY https://github.com/breakfastquay/rubberband.git
    GIT_TAG v3.3.0
    GIT_SHALLOW TRUE
)

# 3. Signalsmith Stretch
FetchContent_Declare(
    signalsmith_stretch
    GIT_REPOSITORY https://github.com/Signalsmith-Audio/signalsmith-stretch.git
    GIT_TAG main
    GIT_SHALLOW TRUE
)

# 4. dr_libs (WAV / FLAC / MP3 single-header decoders)
FetchContent_Declare(
    dr_libs
    GIT_REPOSITORY https://github.com/mackron/dr_libs.git
    GIT_TAG master
    GIT_SHALLOW TRUE
)

# 5. libFLAC (lossless 16/24-bit encoder)
set(BUILD_CXXLIBS OFF CACHE BOOL "" FORCE)
set(BUILD_PROGRAMS OFF CACHE BOOL "" FORCE)
set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
set(BUILD_DOCS OFF CACHE BOOL "" FORCE)
set(INSTALL_MANPAGES OFF CACHE BOOL "" FORCE)
set(INSTALL_PKGCONFIG_MODULES OFF CACHE BOOL "" FORCE)
set(INSTALL_CMAKE_CONFIG_MODULE OFF CACHE BOOL "" FORCE)
set(WITH_OGG OFF CACHE BOOL "" FORCE)
set(ENABLE_MULTITHREADING OFF CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)

FetchContent_Declare(
    flac
    GIT_REPOSITORY https://github.com/xiph/flac.git
    GIT_TAG 1.4.3
    GIT_SHALLOW TRUE
)

FetchContent_MakeAvailable(oboe rubberband signalsmith_stretch dr_libs flac)

# Locate signalsmith-stretch.h reliably
if(EXISTS "${signalsmith_stretch_SOURCE_DIR}/signalsmith-stretch.h")
    set(SS_INCLUDE_DIR "${signalsmith_stretch_SOURCE_DIR}")
else()
    file(GLOB_RECURSE SS_HEADERS "${signalsmith_stretch_SOURCE_DIR}/signalsmith-stretch.h")
    if(SS_HEADERS)
        list(GET SS_HEADERS 0 SS_FIRST_HEADER)
        get_filename_component(SS_INCLUDE_DIR "${SS_FIRST_HEADER}" DIRECTORY)
    else()
        set(SS_INCLUDE_DIR "${signalsmith_stretch_SOURCE_DIR}")
    endif()
endif()
message(STATUS "[PitchMaster] signalsmith_stretch dir: ${signalsmith_stretch_SOURCE_DIR}")
message(STATUS "[PitchMaster] SS_INCLUDE_DIR: ${SS_INCLUDE_DIR}")

# Build Rubber Band single compilation unit
add_library(rubberband_static STATIC
    ${rubberband_SOURCE_DIR}/single/RubberBandSingle.cpp
)
target_include_directories(rubberband_static PUBLIC
    ${rubberband_SOURCE_DIR}
)
target_compile_options(rubberband_static PRIVATE -Wno-everything -O3)

add_library(pitchmaster SHARED
    AudioFileIO.cpp
    AudioEngine.cpp
    native-lib.cpp
)

target_include_directories(pitchmaster PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${signalsmith_stretch_SOURCE_DIR}
    ${SS_INCLUDE_DIR}
    ${dr_libs_SOURCE_DIR}
    ${rubberband_SOURCE_DIR}
)

if(EXISTS "${signalsmith_stretch_SOURCE_DIR}/include")
    target_include_directories(pitchmaster PRIVATE "${signalsmith_stretch_SOURCE_DIR}/include")
endif()

target_compile_options(pitchmaster PRIVATE -Wall -Wextra -Wno-unused-parameter)

target_link_libraries(pitchmaster PRIVATE
    oboe
    rubberband_static
    FLAC
    log
    m
)

# Link signalsmith-stretch target if defined (brings transitive deps like signalsmith-linear)
set(SS_LINKED_TARGET "NONE")
foreach(_ss_target
    signalsmith-stretch::signalsmith-stretch
    signalsmith::stretch
    signalsmith-stretch
    signalsmith_stretch
    SignalsmithStretch
)
    if(TARGET ${_ss_target})
        target_link_libraries(pitchmaster PRIVATE ${_ss_target})
        set(SS_LINKED_TARGET "${_ss_target}")
        break()
    endif()
endforeach()
message(STATUS "[PitchMaster] SS_LINKED_TARGET: ${SS_LINKED_TARGET}")
