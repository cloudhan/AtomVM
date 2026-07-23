#
# This file is part of AtomVM.
#
# Copyright 2017-2021 Davide Bettio <davide@uninstall.it>
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#    http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.
#
# SPDX-License-Identifier: Apache-2.0 OR LGPL-2.1-or-later
#

cmake_minimum_required (VERSION 3.13)
project (tests)

# test-jit_stream_flash uses GCC-only attributes; skip on MSVC for now.
set(AVM_HAVE_TEST_ERLANG ON)
set(AVM_HAVE_TEST_JIT_STREAM_FLASH ON)
if(WIN32)
    set(AVM_HAVE_TEST_JIT_STREAM_FLASH OFF)
    message(STATUS "Windows: enabling test-erlang + lib AVM suites; skipping test-jit_stream_flash")
endif()

if(AVM_HAVE_TEST_ERLANG)
    add_executable(test-erlang test.c)
    target_compile_features(test-erlang PUBLIC c_std_11)
endif()
add_executable(test-enif test-enif.c)
add_executable(test-heap test-heap.c)
if(AVM_HAVE_TEST_JIT_STREAM_FLASH)
    add_executable(test-jit_stream_flash test-jit_stream_flash.c ../src/libAtomVM/jit_stream_flash.c)
    target_compile_features(test-jit_stream_flash PUBLIC c_std_11)
endif()
add_executable(test-mailbox test-mailbox.c)
add_executable(test-structs test-structs.c)

target_compile_features(test-enif PUBLIC c_std_11)
target_compile_features(test-heap PUBLIC c_std_11)
target_compile_features(test-mailbox PUBLIC c_std_11)
target_compile_features(test-structs PUBLIC c_std_11)

if(CMAKE_COMPILER_IS_GNUCC)
    if(AVM_HAVE_TEST_ERLANG)
        target_compile_options(test-erlang PUBLIC -Wall -pedantic -Wextra -ggdb)
    endif()
    target_compile_options(test-enif PUBLIC -Wall -pedantic -Wextra -ggdb)
    target_compile_options(test-heap PUBLIC -Wall -pedantic -Wextra -ggdb)
    if(AVM_HAVE_TEST_JIT_STREAM_FLASH)
        target_compile_options(test-jit_stream_flash PUBLIC -Wall -pedantic -Wextra -ggdb)
    endif()
    target_compile_options(test-mailbox PUBLIC -Wall -pedantic -Wextra -ggdb)
    target_compile_options(test-structs PUBLIC -Wall -pedantic -Wextra -ggdb)
endif()

if(${CMAKE_SYSTEM_NAME} STREQUAL "Linux")
    include(CheckFunctionExists)
    include(CheckLibraryExists)
    check_library_exists(rt clock_gettime "time.h" HAVE_CLOCK_GETTIME)
    if (HAVE_CLOCK_GETTIME)
        find_library(LIBRT rt REQUIRED)
        if(AVM_HAVE_TEST_ERLANG)
            target_link_libraries(test-erlang PRIVATE ${LIBRT})
        endif()
        target_link_libraries(test-enif PRIVATE ${LIBRT})
        target_link_libraries(test-heap PRIVATE ${LIBRT})
        if(AVM_HAVE_TEST_JIT_STREAM_FLASH)
            target_link_libraries(test-jit_stream_flash PRIVATE ${LIBRT})
        endif()
        target_link_libraries(test-mailbox PRIVATE ${LIBRT})
        target_link_libraries(test-structs PRIVATE ${LIBRT})
    else()
        # might also be in libc
        check_library_exists(c clock_gettime "" HAVE_CLOCK_GETTIME)
    endif()
endif()

include(MbedTLS)
if (MbedTLS_FOUND)
    if(AVM_HAVE_TEST_ERLANG)
        target_link_libraries(test-erlang PRIVATE MbedTLS::mbedtls)
    endif()
    target_link_libraries(test-enif PRIVATE MbedTLS::mbedtls)
    target_link_libraries(test-heap PRIVATE MbedTLS::mbedtls)
    if(AVM_HAVE_TEST_JIT_STREAM_FLASH)
        target_link_libraries(test-jit_stream_flash PRIVATE MbedTLS::mbedtls)
    endif()
    target_link_libraries(test-mailbox PRIVATE MbedTLS::mbedtls)
    target_link_libraries(test-structs PRIVATE MbedTLS::mbedtls)
endif()

set(
    PLATFORM_LIB_SUFFIX
    ${CMAKE_SYSTEM_NAME}-${CMAKE_SYSTEM_PROCESSOR}
)

if((${CMAKE_SYSTEM_NAME} STREQUAL "Darwin") OR
   (${CMAKE_SYSTEM_NAME} STREQUAL "Linux") OR
   (${CMAKE_SYSTEM_NAME} STREQUAL "FreeBSD") OR
   (${CMAKE_SYSTEM_NAME} STREQUAL "DragonFly"))
    set(AVM_PLATFORM_INCLUDE_DIR ../src/platforms/generic_unix/lib)
elseif(${CMAKE_SYSTEM_NAME} STREQUAL "Windows")
    set(AVM_PLATFORM_INCLUDE_DIR ../src/platforms/generic_win32/lib)
else()
    message(FATAL_ERROR "Unsupported platform: ${CMAKE_SYSTEM_NAME}")
endif()

if(AVM_HAVE_TEST_ERLANG)
    target_include_directories(test-erlang PRIVATE ${AVM_PLATFORM_INCLUDE_DIR})
    target_include_directories(test-erlang PRIVATE ../src/libAtomVM)
    target_link_libraries(test-erlang PRIVATE libAtomVM libAtomVM${PLATFORM_LIB_SUFFIX})
    if (NOT AVM_DISABLE_JIT)
        target_compile_definitions(test-erlang PRIVATE AVM_JIT_TARGET_ARCH_DIR="${AVM_JIT_TARGET_ARCH}")
    endif()
endif()
target_include_directories(test-enif PRIVATE ${AVM_PLATFORM_INCLUDE_DIR} ../src/libAtomVM)
target_include_directories(test-heap PRIVATE ${AVM_PLATFORM_INCLUDE_DIR} ../src/libAtomVM)
if(AVM_HAVE_TEST_JIT_STREAM_FLASH)
    target_include_directories(test-jit_stream_flash PRIVATE ${AVM_PLATFORM_INCLUDE_DIR} ../src/libAtomVM ${CMAKE_CURRENT_SOURCE_DIR})
    target_compile_definitions(test-jit_stream_flash PRIVATE TEST_JIT_STREAM_FLASH)
    target_link_libraries(test-jit_stream_flash PRIVATE libAtomVM libAtomVM${PLATFORM_LIB_SUFFIX})
endif()
target_include_directories(test-mailbox PRIVATE ${AVM_PLATFORM_INCLUDE_DIR} ../src/libAtomVM)
target_include_directories(test-structs PRIVATE ${AVM_PLATFORM_INCLUDE_DIR} ../src/libAtomVM)
target_link_libraries(test-enif PRIVATE libAtomVM libAtomVM${PLATFORM_LIB_SUFFIX})
target_link_libraries(test-heap PRIVATE libAtomVM libAtomVM${PLATFORM_LIB_SUFFIX})
target_link_libraries(test-mailbox PRIVATE libAtomVM libAtomVM${PLATFORM_LIB_SUFFIX})
target_link_libraries(test-structs PRIVATE libAtomVM libAtomVM${PLATFORM_LIB_SUFFIX})

# Except for XCode, also compile beams / pack lib suites.
# Note: PackBEAM and eavmlib targets are defined later in the top-level
# CMakeLists (after tests/), so we must not require TARGET PackBEAM here.
if (NOT "${CMAKE_GENERATOR}" MATCHES "Xcode")
    if (AVM_HAVE_TEST_ERLANG)
        add_subdirectory(erlang_tests)
        add_dependencies(test-erlang erlang_test_modules)
        add_subdirectory(libs/etest)
        add_subdirectory(libs/estdlib)
        add_subdirectory(libs/eavmlib)
        add_subdirectory(libs/alisp)
        # JIT suites need JIT-enabled builds and extra tooling.
        if (NOT AVM_DISABLE_JIT AND NOT WIN32)
            add_subdirectory(libs/jit)
        endif()
        if (Elixir_FOUND)
            add_subdirectory(libs/exavmlib)
        else()
            message("Unable to find elixirc -- skipping Elixir tests")
        endif()
    else()
        message(STATUS "Skipping BEAM/Erlang tests (test-erlang disabled)")
    endif()
endif()

if (COVERAGE)
    include(CodeCoverage)
    if(AVM_HAVE_TEST_ERLANG)
        append_coverage_compiler_flags_to_target(test-erlang)
        append_coverage_linker_flags_to_target(test-erlang)
    endif()
    append_coverage_compiler_flags_to_target(test-enif)
    append_coverage_compiler_flags_to_target(test-heap)
    if(AVM_HAVE_TEST_JIT_STREAM_FLASH)
        append_coverage_compiler_flags_to_target(test-jit_stream_flash)
        append_coverage_linker_flags_to_target(test-jit_stream_flash)
    endif()
    append_coverage_compiler_flags_to_target(test-mailbox)
    append_coverage_compiler_flags_to_target(test-structs)
    append_coverage_linker_flags_to_target(test-enif)
    append_coverage_linker_flags_to_target(test-heap)
    append_coverage_linker_flags_to_target(test-mailbox)
    append_coverage_linker_flags_to_target(test-structs)
    if (CMAKE_COMPILER_IS_GNUCC AND AVM_HAVE_TEST_ERLANG)
        setup_target_for_coverage_lcov(NAME coverage EXECUTABLE test-erlang DEPENDENCIES test-erlang)
    endif()
endif()
