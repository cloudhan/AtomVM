/*
 * This file is part of AtomVM.
 *
 * Copyright 2026 AtomVM contributors
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *    http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 *
 * SPDX-License-Identifier: Apache-2.0 OR LGPL-2.1-or-later
 */

#ifndef _WIN32_SYS_H_
#define _WIN32_SYS_H_

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>

#include "list.h"
#include "sys.h"
#include "term_typedef.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef ATOMVM_HAS_MBEDTLS
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#ifndef AVM_NO_SMP
#include "smp.h"
#endif
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* MVP: no selectable listeners (sockets arrive with IOCP in a later phase). */
typedef int listener_event_t;

struct EventListener
{
    struct ListHead listeners_list_head;
    event_handler_t handler;
    listener_event_t fd;
};

struct GenericWin32PlatformData
{
    int64_t qpc_frequency; /* QueryPerformanceFrequency */

    /* WSAPoll set for enif_select (otp_socket). -1 means dirty / rebuild. */
    int select_events_poll_count;
    WSAPOLLFD *poll_fds;
    size_t poll_fds_capacity;

#ifdef ATOMVM_HAS_MBEDTLS
#ifndef AVM_NO_SMP
    Mutex *entropy_mutex;
    Mutex *random_mutex;
#endif
    mbedtls_entropy_context entropy_ctx;
    bool entropy_is_initialized;
    mbedtls_ctr_drbg_context random_ctx;
    bool random_is_initialized;
#endif
};

#ifdef __cplusplus
}
#endif

#endif
