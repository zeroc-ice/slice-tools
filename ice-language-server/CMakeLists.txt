# Copyright (c) ZeroC, Inc.

cmake_minimum_required(VERSION 3.24)

project(ice-language-server VERSION 0.1.0 LANGUAGES CXX)

# An Ice source tree where 'make -C cpp Slice IceUtil' built the static Slice and IceUtil libraries.
set(ICE_SOURCE_DIR "" CACHE PATH "The Ice source tree to build with")
if(NOT ICE_SOURCE_DIR)
    message(FATAL_ERROR "Set ICE_SOURCE_DIR to an Ice source tree.")
endif()

# The Ice makefiles put the libraries in cpp/lib, or on Linux in its lib64 or multiarch directory.
set(ice_library_directories
    "${ICE_SOURCE_DIR}/cpp/lib"
    "${ICE_SOURCE_DIR}/cpp/lib64"
    "${ICE_SOURCE_DIR}/cpp/lib/${CMAKE_LIBRARY_ARCHITECTURE}")
find_library(SLICE_LIBRARY NAMES libSlice.a PATHS ${ice_library_directories} NO_DEFAULT_PATH REQUIRED)
find_library(ICE_UTIL_LIBRARY NAMES libIceUtil.a PATHS ${ice_library_directories} NO_DEFAULT_PATH REQUIRED)
find_library(MCPP_LIBRARY NAMES libmcpp.a mcpp REQUIRED)

add_executable(ice-language-server
    src/Json.cpp
    src/LanguageServer.cpp
    src/Main.cpp)

target_compile_features(ice-language-server PRIVATE cxx_std_20)
set_target_properties(ice-language-server PROPERTIES CXX_EXTENSIONS OFF)
target_compile_definitions(ice-language-server PRIVATE ICE_LANGUAGE_SERVER_VERSION="${PROJECT_VERSION}")
target_include_directories(ice-language-server SYSTEM PRIVATE
    "${ICE_SOURCE_DIR}/cpp/src"
    "${ICE_SOURCE_DIR}/cpp/include")
target_link_libraries(ice-language-server PRIVATE "${SLICE_LIBRARY}" "${ICE_UTIL_LIBRARY}" "${MCPP_LIBRARY}")
target_compile_options(ice-language-server PRIVATE -Wall -Wextra -Wshadow -Wconversion -Wsign-conversion -Wpedantic)

if(APPLE)
    # Like the Ice makefiles: mcpp's common symbols ask for more alignment than the linker gives a segment.
    target_link_options(ice-language-server PRIVATE -Wl,-max_default_common_align,0x4000)
endif()
