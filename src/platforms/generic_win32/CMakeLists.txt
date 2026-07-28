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

# POSIX file NIFs via CRT + posix_compat shims (see lib/posix_compat, win32_posix.c).
# pread/pwrite implemented (non-atomic seek/read/write). Still missing: mkfifo,
# execve/spawn, tcgetattr, posix_select on CRT fds.
set(HAVE_OPEN 1 CACHE INTERNAL "Have symbol open" FORCE)
set(HAVE_CLOSE 1 CACHE INTERNAL "Have symbol close" FORCE)
set(HAVE_OPENDIR 1 CACHE INTERNAL "Have symbol opendir" FORCE)
set(HAVE_CLOSEDIR 1 CACHE INTERNAL "Have symbol closedir" FORCE)
set(HAVE_READDIR 1 CACHE INTERNAL "Have symbol readdir" FORCE)
set(HAVE_MKFIFO "" CACHE INTERNAL "Have symbol mkfifo" FORCE)
set(HAVE_UNLINK 1 CACHE INTERNAL "Have symbol unlink" FORCE)
set(HAVE_EXECVE "" CACHE INTERNAL "Have symbol execve" FORCE)
# Process spawn is a platform API (CreateProcess), not fake execve.
set(HAVE_PLATFORM_PROCESS 1 CACHE INTERNAL "Have platform_process_spawn" FORCE)
set(HAVE_CLOSEFROM "" CACHE INTERNAL "Have symbol closefrom" FORCE)
set(HAVE_GETCWD 1 CACHE INTERNAL "Have symbol getcwd" FORCE)
set(HAVE_PATH_MAX 1 CACHE INTERNAL "Have symbol PATH_MAX" FORCE)
set(HAVE_CLOCK_SETTIME "" CACHE INTERNAL "Have symbol clock_settime" FORCE)
set(HAVE_SETTIMEOFDAY "" CACHE INTERNAL "Have symbol settimeofday" FORCE)
set(HAVE_LSEEK 1 CACHE INTERNAL "Have symbol lseek" FORCE)
set(HAVE_PREAD 1 CACHE INTERNAL "Have symbol pread" FORCE)
set(HAVE_PWRITE 1 CACHE INTERNAL "Have symbol pwrite" FORCE)
set(HAVE_FSYNC 1 CACHE INTERNAL "Have symbol fsync" FORCE)
set(HAVE_FTRUNCATE 1 CACHE INTERNAL "Have symbol ftruncate" FORCE)
set(HAVE_RENAME 1 CACHE INTERNAL "Have symbol rename" FORCE)
set(HAVE_STAT 1 CACHE INTERNAL "Have symbol stat" FORCE)
set(HAVE_FSTAT 1 CACHE INTERNAL "Have symbol fstat" FORCE)
set(HAVE_MKDIR 1 CACHE INTERNAL "Have symbol mkdir" FORCE)
set(HAVE_RMDIR 1 CACHE INTERNAL "Have symbol rmdir" FORCE)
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

# Interlocked-based atomics for SMP (MSVC lacks stock C11 stdatomic).
set(HAVE_PLATFORM_ATOMIC_H ON)
# Make platform_atomic.h visible while configuring/building libAtomVM.
include_directories(${CMAKE_CURRENT_SOURCE_DIR}/lib)

add_subdirectory(../../libAtomVM libAtomVM)
# sys/socket.h probes fail on MSVC; enable OTP_SOCKET_BSD via Winsock instead.
target_compile_definitions(libAtomVM PUBLIC HAVE_SOCKET HAVE_SELECT)
# Process spawn is platform_process (CreateProcess), not execve.
target_compile_definitions(libAtomVM PUBLIC HAVE_PLATFORM_PROCESS)
# posix_nifs includes <unistd.h>/<dirent.h> — provide MSVC shims.
target_include_directories(libAtomVM PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/lib/posix_compat)
# Also expose platform_atomic.h / platform headers to libAtomVM consumers.
target_include_directories(libAtomVM PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/lib)
target_link_libraries(AtomVM PRIVATE libAtomVM)

set(
    PLATFORM_LIB_SUFFIX
    ${CMAKE_SYSTEM_NAME}-${CMAKE_SYSTEM_PROCESSOR}
)
target_link_libraries(AtomVM PRIVATE libAtomVM${PLATFORM_LIB_SUFFIX})
target_link_libraries(AtomVM PRIVATE ws2_32)

install(TARGETS AtomVM DESTINATION bin)
