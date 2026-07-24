#
# This file is part of AtomVM.
#
# Copyright 2026 AtomVM contributors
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

cmake_minimum_required(VERSION 3.13)

# File/posix NIFs remain off on Windows MVP. Sockets use Winsock (see lib/CMakeLists).
set(HAVE_OPEN "" CACHE INTERNAL "Have symbol open" FORCE)
set(HAVE_CLOSE "" CACHE INTERNAL "Have symbol close" FORCE)
set(HAVE_OPENDIR "" CACHE INTERNAL "Have symbol opendir" FORCE)
set(HAVE_CLOSEDIR "" CACHE INTERNAL "Have symbol closedir" FORCE)
set(HAVE_READDIR "" CACHE INTERNAL "Have symbol readdir" FORCE)
set(HAVE_MKFIFO "" CACHE INTERNAL "Have symbol mkfifo" FORCE)
set(HAVE_UNLINK "" CACHE INTERNAL "Have symbol unlink" FORCE)
set(HAVE_EXECVE "" CACHE INTERNAL "Have symbol execve" FORCE)
set(HAVE_CLOSEFROM "" CACHE INTERNAL "Have symbol closefrom" FORCE)
set(HAVE_GETCWD "" CACHE INTERNAL "Have symbol getcwd" FORCE)
set(HAVE_CLOCK_SETTIME "" CACHE INTERNAL "Have symbol clock_settime" FORCE)
set(HAVE_SETTIMEOFDAY "" CACHE INTERNAL "Have symbol settimeofday" FORCE)
set(HAVE_LSEEK "" CACHE INTERNAL "Have symbol lseek" FORCE)
set(HAVE_PREAD "" CACHE INTERNAL "Have symbol pread" FORCE)
set(HAVE_PWRITE "" CACHE INTERNAL "Have symbol pwrite" FORCE)
set(HAVE_FSYNC "" CACHE INTERNAL "Have symbol fsync" FORCE)
set(HAVE_FTRUNCATE "" CACHE INTERNAL "Have symbol ftruncate" FORCE)
set(HAVE_RENAME "" CACHE INTERNAL "Have symbol rename" FORCE)
set(HAVE_STAT "" CACHE INTERNAL "Have symbol stat" FORCE)
set(HAVE_FSTAT "" CACHE INTERNAL "Have symbol fstat" FORCE)
set(HAVE_MKDIR "" CACHE INTERNAL "Have symbol mkdir" FORCE)
set(HAVE_RMDIR "" CACHE INTERNAL "Have symbol rmdir" FORCE)
set(HAVE_TCGETATTR "" CACHE INTERNAL "Have symbol tcgetattr" FORCE)

add_executable(AtomVM main.c)
set_target_properties(AtomVM PROPERTIES RUNTIME_OUTPUT_DIRECTORY ../../)
target_compile_features(AtomVM PUBLIC c_std_11)

if(MSVC)
    target_compile_options(AtomVM PUBLIC /W3)
    # MSVC C11 atomics / flexible array members live behind /experimental:c11atomics on older toolsets;
    # VS 2022 17.x accepts c_std_11. Disable noisy CRT secure warnings for POSIX-ish names.
    target_compile_definitions(AtomVM PUBLIC _CRT_SECURE_NO_WARNINGS)
    # Windows has no POSIX environ swap; use setenv-style TZ fallback in nifs.c.
    target_compile_definitions(AtomVM PUBLIC AVM_TZ_USE_SETENV_FALLBACK=1)
endif()

add_subdirectory(lib)
target_include_directories(AtomVM PUBLIC lib/)

# MSVC does not support -dumpmachine; provide a stable triple for version string.
if (NOT DEFINED AVM_SYSTEM_ARCHITECTURE_STRING OR "${AVM_SYSTEM_ARCHITECTURE_STRING}" STREQUAL "")
    if (CMAKE_SYSTEM_PROCESSOR MATCHES "^(AMD64|x86_64)$")
        set(AVM_SYSTEM_ARCHITECTURE_STRING "x86_64-pc-windows_msvc")
    elseif (CMAKE_SYSTEM_PROCESSOR MATCHES "^(ARM64|aarch64)$")
        set(AVM_SYSTEM_ARCHITECTURE_STRING "aarch64-pc-windows_msvc")
    else()
        set(AVM_SYSTEM_ARCHITECTURE_STRING "${CMAKE_SYSTEM_PROCESSOR}-pc-windows_msvc")
    endif()
endif()

add_subdirectory(../../libAtomVM libAtomVM)
# sys/socket.h probes fail on MSVC; enable OTP_SOCKET_BSD via Winsock instead.
target_compile_definitions(libAtomVM PUBLIC HAVE_SOCKET HAVE_SELECT)
target_link_libraries(AtomVM PRIVATE libAtomVM)

set(
    PLATFORM_LIB_SUFFIX
    ${CMAKE_SYSTEM_NAME}-${CMAKE_SYSTEM_PROCESSOR}
)
target_link_libraries(AtomVM PRIVATE libAtomVM${PLATFORM_LIB_SUFFIX})
target_link_libraries(AtomVM PRIVATE ws2_32)

install(TARGETS AtomVM DESTINATION bin)
