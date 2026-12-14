# Copyright (c) ZeroC, Inc.

cmake_minimum_required(VERSION 3.24)

# Like the Ice makefiles, which build the Slice library for macOS 14 and later.
set(CMAKE_OSX_DEPLOYMENT_TARGET "14.0" CACHE STRING "The minimum macOS version to run on")

project(ice-language-server VERSION 0.1.0 LANGUAGES CXX)

# An Ice source tree with its static Slice and IceUtil libraries built.
set(ICE_SOURCE_DIR "" CACHE PATH "The Ice source tree to build with")
if(NOT ICE_SOURCE_DIR)
    message(FATAL_ERROR "Set ICE_SOURCE_DIR to an Ice source tree.")
endif()

if(WIN32)
    # The Ice MSBuild projects name each library after the Ice version, such as slice39a0.lib, and the NuGet restore of
    # cpp/msbuild/ice.proj downloads mcpp.
    file(GLOB SLICE_LIBRARY "${ICE_SOURCE_DIR}/cpp/lib/x64/Release/slice[0-9]*.lib")
    file(GLOB ICE_UTIL_LIBRARY "${ICE_SOURCE_DIR}/cpp/lib/x64/Release/iceutil[0-9]*.lib")
    file(GLOB MCPP_LIBRARY
        "${ICE_SOURCE_DIR}/cpp/msbuild/packages/ZeroC.MCPP.*/build/native/lib/x64/Release/mcppmt.lib")
    foreach(library IN ITEMS SLICE_LIBRARY ICE_UTIL_LIBRARY MCPP_LIBRARY)
        if(NOT ${library})
            message(FATAL_ERROR "${library} not found in ${ICE_SOURCE_DIR}.")
        endif()
    endforeach()
else()
    # The Ice makefiles put the libraries in cpp/lib, or on Linux in its lib64 or multiarch directory.
    set(ice_library_directories
        "${ICE_SOURCE_DIR}/cpp/lib"
        "${ICE_SOURCE_DIR}/cpp/lib64"
        "${ICE_SOURCE_DIR}/cpp/lib/${CMAKE_LIBRARY_ARCHITECTURE}")
    find_library(SLICE_LIBRARY NAMES libSlice.a PATHS ${ice_library_directories} NO_DEFAULT_PATH REQUIRED)
    find_library(ICE_UTIL_LIBRARY NAMES libIceUtil.a PATHS ${ice_library_directories} NO_DEFAULT_PATH REQUIRED)
    find_library(MCPP_LIBRARY NAMES libmcpp.a mcpp REQUIRED)
endif()

# The server formats with the formatter of icefmt.
add_executable(ice-language-server
    src/Json.cpp
    src/LanguageServer.cpp
    src/Main.cpp
    ../icefmt/src/Formatter.cpp
    ../icefmt/src/Layout.cpp
    ../icefmt/src/SyntaxParser.cpp
    ../icefmt/src/SyntaxScanner.cpp)

target_compile_features(ice-language-server PRIVATE cxx_std_20)
set_target_properties(ice-language-server PROPERTIES CXX_EXTENSIONS OFF)
target_compile_definitions(ice-language-server PRIVATE ICE_LANGUAGE_SERVER_VERSION="${PROJECT_VERSION}")
target_include_directories(ice-language-server PRIVATE ../icefmt/src)
target_include_directories(ice-language-server SYSTEM PRIVATE
    "${ICE_SOURCE_DIR}/cpp/src"
    "${ICE_SOURCE_DIR}/cpp/include")
target_link_libraries(ice-language-server PRIVATE "${SLICE_LIBRARY}" "${ICE_UTIL_LIBRARY}" "${MCPP_LIBRARY}")

if(MSVC)
    target_compile_options(ice-language-server PRIVATE /W4 /utf-8)
    # Like the Ice MSBuild projects of the Slice compilers, which build the Slice library with the static runtime.
    target_compile_definitions(ice-language-server PRIVATE ICE_BUILDING_SLICE_COMPILERS)
    set_target_properties(ice-language-server PROPERTIES MSVC_RUNTIME_LIBRARY MultiThreaded)
    # The file functions of the IceUtil library call the Windows shell API.
    target_link_libraries(ice-language-server PRIVATE Shlwapi)
else()
    target_compile_options(ice-language-server PRIVATE
        -Wall -Wextra -Wshadow -Wconversion -Wsign-conversion -Wpedantic)
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    # Like the Ice makefiles, which link the Slice compilers statically, so that the executable runs on distributions
    # with an older C library than the build machine's. A static PIE also loads at a random address.
    set_target_properties(ice-language-server PROPERTIES POSITION_INDEPENDENT_CODE ON)
    target_link_options(ice-language-server PRIVATE -static-pie)
endif()
if(APPLE)
    # Like the Ice makefiles: mcpp's common symbols ask for more alignment than the linker gives a segment.
    target_link_options(ice-language-server PRIVATE -Wl,-max_default_common_align,0x4000)
endif()
