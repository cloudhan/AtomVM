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
project(libAtomVMPlatformGenericWin32)

set(HEADER_FILES
    win32_sys.h
    mapped_file.h
    otp_socket_platform.h
    platform_defaultatoms.def
    platform_defaultatoms.h
    socket_driver.h
    ../../../libAtomVM/sys.h
    ../../../libAtomVM/otp_net.h
    ../../../libAtomVM/otp_socket.h
)

set(SOURCE_FILES
    mapped_file.c
    otp_socket_platform.c
    platform_defaultatoms.c
    platform_nifs.c
    socket_driver.c
    smp.c
    sys.c
    win32_compat.c
    win32_posix.c
    platform_process.c
    ../../../libAtomVM/inet.c
    ../../../libAtomVM/otp_net.c
    ../../../libAtomVM/otp_socket.c
)

set(
    PLATFORM_LIB_SUFFIX
    ${CMAKE_SYSTEM_NAME}-${CMAKE_SYSTEM_PROCESSOR}
)

add_library(libAtomVM${PLATFORM_LIB_SUFFIX} ${SOURCE_FILES} ${HEADER_FILES})
target_compile_features(libAtomVM${PLATFORM_LIB_SUFFIX} PUBLIC c_std_11)

if(MSVC)
    target_compile_options(libAtomVM${PLATFORM_LIB_SUFFIX} PUBLIC /W3)
    target_compile_definitions(libAtomVM${PLATFORM_LIB_SUFFIX} PUBLIC _CRT_SECURE_NO_WARNINGS)
    target_compile_definitions(libAtomVM${PLATFORM_LIB_SUFFIX} PUBLIC AVM_TZ_USE_SETENV_FALLBACK=1)
endif()

if (NOT AVM_DISABLE_SMP)
    find_package(Threads REQUIRED)
    target_link_libraries(libAtomVM${PLATFORM_LIB_SUFFIX} PUBLIC ${CMAKE_THREAD_LIBS_INIT})
endif()

# OTP_SOCKET_BSD / otp_net: Winsock provides socket, select, gethostname.
target_compile_definitions(libAtomVM${PLATFORM_LIB_SUFFIX} PUBLIC HAVE_SOCKET HAVE_SELECT HAVE_GETHOSTNAME)
target_link_libraries(libAtomVM${PLATFORM_LIB_SUFFIX} PUBLIC libAtomVM ws2_32 mswsock)
target_include_directories(libAtomVM${PLATFORM_LIB_SUFFIX} PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})

# MbedTLS: prefer system/vcpkg package; otherwise fetch (default on Windows).
option(AVM_FETCH_MBEDTLS "Fetch MbedTLS via FetchContent when find_package fails" ${WIN32})
include(MbedTLS)
if (NOT MbedTLS_FOUND AND AVM_FETCH_MBEDTLS)
    message(STATUS "MbedTLS not found; fetching via FetchContent (v3.6.3.1)")
    set(ENABLE_PROGRAMS OFF CACHE BOOL "" FORCE)
    set(ENABLE_TESTING OFF CACHE BOOL "" FORCE)
    set(ENABLE_EXPORTS OFF CACHE BOOL "" FORCE)
    include(FetchMbedTLS)
    # FetchContent creates mbedcrypto/mbedtls/mbedx509 (+ aliases on recent mbedtls).
    if (TARGET MbedTLS::mbedtls)
        set(MbedTLS_FOUND TRUE)
    elseif (TARGET mbedtls)
        add_library(MbedTLS::mbedtls ALIAS mbedtls)
        if (TARGET mbedcrypto AND NOT TARGET MbedTLS::mbedcrypto)
            add_library(MbedTLS::mbedcrypto ALIAS mbedcrypto)
        endif()
        if (TARGET mbedx509 AND NOT TARGET MbedTLS::mbedx509)
            add_library(MbedTLS::mbedx509 ALIAS mbedx509)
        endif()
        set(MbedTLS_FOUND TRUE)
    endif()
endif()

if (MbedTLS_FOUND)
    # Prefer namespaced targets; fall back to raw FetchContent target names.
    if (TARGET MbedTLS::mbedtls)
        target_link_libraries(libAtomVM${PLATFORM_LIB_SUFFIX} PUBLIC MbedTLS::mbedtls)
        set(_avm_mbedcrypto_for_check MbedTLS::mbedcrypto)
    else()
        target_link_libraries(libAtomVM${PLATFORM_LIB_SUFFIX} PUBLIC mbedtls)
        set(_avm_mbedcrypto_for_check mbedcrypto)
    endif()
    target_compile_definitions(libAtomVM${PLATFORM_LIB_SUFFIX} PUBLIC ATOMVM_HAS_MBEDTLS)
    # Crypto + SSL transport (otp_socket Winsock backend is available).
    target_sources(libAtomVM${PLATFORM_LIB_SUFFIX}
        PRIVATE
        ../../../libAtomVM/otp_crypto.c
        ../../../libAtomVM/otp_crypto.h
        ../../../libAtomVM/otp_ssl.c
        ../../../libAtomVM/otp_ssl.h
    )
    # PSA: try_compile often fails with ALIAS/imported deps; for FetchContent mbedtls 3.x
    # PSA is enabled by default — set explicitly when using fetched tree.
    set(HAVE_PSA_CRYPTO FALSE)
    if (TARGET ${_avm_mbedcrypto_for_check})
        get_target_property(_mbed_incs ${_avm_mbedcrypto_for_check} INTERFACE_INCLUDE_DIRECTORIES)
        if (_mbed_incs)
            include(CheckCSourceCompiles)
            set(CMAKE_REQUIRED_INCLUDES ${_mbed_incs})
            set(CMAKE_REQUIRED_LIBRARIES ${_avm_mbedcrypto_for_check})
            check_c_source_compiles("
                #include <mbedtls/version.h>
                #ifndef MBEDTLS_PSA_CRYPTO_C
                #error PSA Crypto not available
                #endif
                int main(void) { return 0; }
            " HAVE_PSA_CRYPTO)
            unset(CMAKE_REQUIRED_LIBRARIES)
            unset(CMAKE_REQUIRED_INCLUDES)
        endif()
    endif()
    if (NOT HAVE_PSA_CRYPTO AND AVM_FETCH_MBEDTLS)
        # Fetched mbedtls v3.6 enables PSA in default config.
        set(HAVE_PSA_CRYPTO TRUE)
        message(STATUS "Assuming PSA Crypto for fetched MbedTLS 3.x")
    endif()
    if (HAVE_PSA_CRYPTO)
        target_compile_definitions(libAtomVM${PLATFORM_LIB_SUFFIX} PUBLIC HAVE_PSA_CRYPTO)
        message(STATUS "MbedTLS PSA Crypto available")
    else()
        message(STATUS "MbedTLS found without PSA Crypto (some crypto NIFs limited)")
    endif()
    unset(_avm_mbedcrypto_for_check)
else()
    message(WARNING "Could NOT find MbedTLS; crypto/ssl modules disabled on Windows. "
        "Install MbedTLS 3.x, set MBEDTLS_ROOT_DIR, or enable AVM_FETCH_MBEDTLS.")
endif()
