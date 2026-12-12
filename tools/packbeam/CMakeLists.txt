#
# This file is part of AtomVM.
#
# Copyright 2025 Paul Guyot <pguyot@kallisys.net>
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
project (PackBEAM)

set(PACKBEAM_PATH "" CACHE PATH "Path to PackBEAM source tree. If unset, hex package will be used")
# Optional: prebuilt packbeam escript (skips rebar3 escriptize). Useful on Windows.
set(PACKBEAM_PREBUILT "" CACHE FILEPATH "Prebuilt packbeam escript to copy into the build tree")

if(NOT PACKBEAM_PATH STREQUAL "")
    file(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/_checkouts)
    file(REMOVE ${CMAKE_CURRENT_BINARY_DIR}/_checkouts/packbeam)
    if(WIN32)
        execute_process(COMMAND ${CMAKE_COMMAND} -E copy_directory ${PACKBEAM_PATH} ${CMAKE_CURRENT_BINARY_DIR}/_checkouts/packbeam)
    else()
        execute_process(COMMAND ${CMAKE_COMMAND} -E create_symlink ${PACKBEAM_PATH} ${CMAKE_CURRENT_BINARY_DIR}/_checkouts/packbeam)
    endif()
endif()

set(PACKBEAM_SCRIPT ${CMAKE_CURRENT_BINARY_DIR}/packbeam)

if(WIN32)
    set(PACKBEAM_LAUNCHER ${CMAKE_CURRENT_BINARY_DIR}/packbeam.cmd)
    set(AVM_PACKBEAM ${PACKBEAM_LAUNCHER} CACHE FILEPATH "packbeam launcher" FORCE)
else()
    set(AVM_PACKBEAM ${PACKBEAM_SCRIPT} CACHE FILEPATH "packbeam launcher" FORCE)
endif()

if(PACKBEAM_PREBUILT AND EXISTS "${PACKBEAM_PREBUILT}")
    message(STATUS "Using prebuilt packbeam: ${PACKBEAM_PREBUILT}")
    add_custom_command(
        OUTPUT ${PACKBEAM_SCRIPT}
        COMMAND ${CMAKE_COMMAND} -E copy ${PACKBEAM_PREBUILT} ${PACKBEAM_SCRIPT}
        DEPENDS ${PACKBEAM_PREBUILT}
        COMMENT "Copying prebuilt packbeam"
        VERBATIM
    )
    if(WIN32)
        file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/write_packbeam_cmd.cmake
[=[
file(WRITE "${LAUNCHER}" "@echo off\r\nescript \"%~dp0packbeam\" %*\r\n")
]=])
        add_custom_command(
            OUTPUT ${PACKBEAM_LAUNCHER}
            COMMAND ${CMAKE_COMMAND} -DLAUNCHER=${PACKBEAM_LAUNCHER} -P ${CMAKE_CURRENT_BINARY_DIR}/write_packbeam_cmd.cmake
            DEPENDS ${PACKBEAM_SCRIPT}
            COMMENT "Writing packbeam.cmd launcher"
            VERBATIM
        )
        set(_packbeam_outputs ${PACKBEAM_SCRIPT} ${PACKBEAM_LAUNCHER})
    else()
        set(_packbeam_outputs ${PACKBEAM_SCRIPT})
    endif()
else()
    find_program(REBAR3 rebar3)
    if(NOT REBAR3)
        message(FATAL_ERROR "rebar3 is required but was not found (or set PACKBEAM_PREBUILT)")
    endif()

    if(WIN32)
        file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/write_packbeam_cmd.cmake
[=[
file(WRITE "${LAUNCHER}" "@echo off\r\nescript \"%~dp0packbeam\" %*\r\n")
]=])
        add_custom_command(
            OUTPUT ${PACKBEAM_SCRIPT} ${PACKBEAM_LAUNCHER}
            DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/rebar.config
            COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/rebar.config ${CMAKE_CURRENT_BINARY_DIR}/rebar.config
            COMMAND ${REBAR3} escriptize
            COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_BINARY_DIR}/_build/default/bin/packbeam ${PACKBEAM_SCRIPT}
            COMMAND ${CMAKE_COMMAND} -DLAUNCHER=${PACKBEAM_LAUNCHER} -P ${CMAKE_CURRENT_BINARY_DIR}/write_packbeam_cmd.cmake
            WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
            VERBATIM
            COMMENT "Building packbeam escript via rebar3"
        )
        set(_packbeam_outputs ${PACKBEAM_SCRIPT} ${PACKBEAM_LAUNCHER})
    else()
        add_custom_command(
            OUTPUT ${PACKBEAM_SCRIPT}
            DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/rebar.config
            COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/rebar.config ${CMAKE_CURRENT_BINARY_DIR}/rebar.config
            COMMAND ${REBAR3} escriptize
            COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_BINARY_DIR}/_build/default/bin/packbeam ${PACKBEAM_SCRIPT}
            WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
            VERBATIM
            COMMENT "Building packbeam escript via rebar3"
        )
        set(_packbeam_outputs ${PACKBEAM_SCRIPT})
    endif()
endif()

add_custom_target(
    PackBEAM ALL
    DEPENDS ${_packbeam_outputs}
)

install(
    FILES ${PACKBEAM_SCRIPT}
    DESTINATION bin
    PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ GROUP_EXECUTE WORLD_READ WORLD_EXECUTE
)
if(WIN32 AND DEFINED PACKBEAM_LAUNCHER)
    install(FILES ${PACKBEAM_LAUNCHER} DESTINATION bin)
endif()
