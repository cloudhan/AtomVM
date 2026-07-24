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
#include <windows.h>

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

/*
 * Event model (L1):
 *
 * - IOCP is the wait / completion hub (GetQueuedCompletionStatus,
 *   PostQueuedCompletionStatus for wake / future drivers).
 * - enif_select / otp_socket NIF sockets stay on a readiness plane: WSAPoll.
 *   They are NOT associated with the IOCP and do not use zero-byte WSARecv.
 * - A given SOCKET lives in one plane only. Port drivers (L2) will use real
 *   overlapped I/O on the completion plane; NIF sockets never share that path.
 */

/*
 * Listeners (socket_driver): readiness via pollable SOCKET stored as int.
 * L1 polls fd >= 0 with WSAPoll. L2 may later drive pure completion listeners
 * (fd = -1) via Win32IocpOpListener.
 */
typedef int listener_event_t;

struct EventListener
{
    struct ListHead listeners_list_head;
    event_handler_t handler;
    listener_event_t fd;
};

Context *socket_init(GlobalContext *global, term opts);

/**
 * @brief OVERLAPPED must be first so CONTAINER_OF from GQCS works.
 */
enum Win32IocpOpKind
{
    Win32IocpOpWake = 1, /* PostQueuedCompletionStatus from sys_signal */
    Win32IocpOpListener = 2 /* future: socket_driver / port overlapped ops */
};

struct Win32IocpOp
{
    OVERLAPPED overlapped;
    enum Win32IocpOpKind kind;
    bool cancelled;
    struct ListHead list_head;
    /* L2: EventListener *listener; result fields; SOCKET; etc. */
};

struct GenericWin32PlatformData
{
    int64_t qpc_frequency;

    HANDLE iocp;
    struct ListHead pending_ops;

    /* Readiness plane (enif_select): rebuild when dirty (-1). */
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
