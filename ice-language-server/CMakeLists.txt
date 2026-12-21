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
set(sources
    src/Json.cpp
    src/LanguageServer.cpp
    ../icefmt/src/Formatter.cpp
    ../icefmt/src/Layout.cpp
    ../icefmt/src/SyntaxParser.cpp
    ../icefmt/src/SyntaxScanner.cpp)
add_executable(ice-language-server ${sources} src/Main.cpp)
add_executable(ice-language-server-test ${sources} tests/LanguageServerTest.cpp)

foreach(target ice-language-server ice-language-server-test)
    target_compile_features(${target} PRIVATE cxx_std_20)
    set_target_properties(${target} PROPERTIES CXX_EXTENSIONS OFF)
    target_compile_definitions(${target} PRIVATE ICE_LANGUAGE_SERVER_VERSION="${PROJECT_VERSION}")
    target_include_directories(${target} PRIVATE src ../icefmt/src)
    target_include_directories(${target} SYSTEM PRIVATE
        "${ICE_SOURCE_DIR}/cpp/src"
        "${ICE_SOURCE_DIR}/cpp/include")
    target_link_libraries(${target} PRIVATE "${SLICE_LIBRARY}" "${ICE_UTIL_LIBRARY}" "${MCPP_LIBRARY}")

    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /utf-8)
        # Like the Ice MSBuild projects of the Slice compilers, which build the Slice library with the static runtime.
        target_compile_definitions(${target} PRIVATE ICE_BUILDING_SLICE_COMPILERS)
        set_target_properties(${target} PROPERTIES MSVC_RUNTIME_LIBRARY MultiThreaded)
        # The file functions of the IceUtil library call the Windows shell API.
        target_link_libraries(${target} PRIVATE Shlwapi)
    else()
        target_compile_options(${target} PRIVATE
            -Wall -Wextra -Wshadow -Wconversion -Wsign-conversion -Wpedantic)
    endif()

    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        # Like the Ice makefiles, which link the Slice compilers statically, so that the executable runs on
        # distributions with an older C library than the build machine's. A static PIE also loads at a random address.
        set_target_properties(${target} PROPERTIES POSITION_INDEPENDENT_CODE ON)
        target_link_options(${target} PRIVATE -static-pie)
    endif()
    if(APPLE)
        # Like the Ice makefiles: mcpp's common symbols ask for more alignment than the linker gives a segment.
        target_link_options(${target} PRIVATE -Wl,-max_default_common_align,0x4000)
    endif()
endforeach()

enable_testing()

# Each test runs the server against the files in tests. tests/LanguageServerTest.cpp maps each name to its test.
foreach(test
    validFileHasNoDiagnostics
    syntaxErrorIsReportedOnItsLine
    nameIsLookedUpInTheScopeAroundIt
    scopedNameIsLookedUpFromItsFirstScope
    nameIsTheOneUnderTheCursor
    parameterIsTheOneOfItsOperation
    enumeratorIsFoundWithoutItsEnumeration
    hoverWorksOnTheTextInTheEditor
    forwardDeclarationStandsInForItsDefinition
    definitionIsFoundInAFileThatIsNotIncluded
    definitionIsFoundInAnIncludedFile
    referencesAreThoseToTheDefinition
    referencesAreFoundInOtherFiles
    formattingWorksOnTheTextInTheEditor)
    add_test(NAME ${test} COMMAND ice-language-server-test ${test} "${CMAKE_CURRENT_SOURCE_DIR}/tests")
endforeach()
