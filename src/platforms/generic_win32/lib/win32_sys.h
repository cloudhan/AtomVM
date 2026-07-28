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
#include <ws2tcpip.h>
#include <windows.h>

#include "list.h"
#include "sys.h"
#include "term_typedef.h"

#include <stdbool.h>
#include <stdint.h>

#include "smp.h"

#ifdef ATOMVM_HAS_MBEDTLS
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Event model:
 *
 * - IOCP hub: wait / wake / driver completions (GetQueuedCompletionStatus).
 * - Readiness plane: enif_select / otp_socket via WSAPoll only.
 *   NIF sockets are NEVER CreateIoCompletionPort-associated.
 * - Completion plane (L2b): socket_driver posts real WSARecv/WSARecvFrom/AcceptEx/
 *   ConnectEx with buffers. NIF readiness stays on WSAPoll.
 * - One SOCKET, one plane.
 */

/* Pollable listener fd (legacy/unused for driver recv/accept; kept for API). */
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
    Win32IocpOpWake = 1,
    Win32IocpOpDriverRecv = 2, /* TCP WSARecv completion */
    Win32IocpOpDriverRecvFrom = 3, /* UDP WSARecvFrom completion */
    Win32IocpOpDriverAccept = 4, /* TCP AcceptEx completion */
    Win32IocpOpDriverConnect = 5, /* TCP ConnectEx completion */
    Win32IocpOpDriverDns = 6, /* getaddrinfo finished (worker → PQCS) */
};

/**
 * @brief Driver / wake completion packet.
 * @details buf is owned by the op until completion (or free on cancel drain).
 * process_id is the port Context id that owns the SOCKET.
 */
struct Win32IocpOp
{
    OVERLAPPED overlapped;
    enum Win32IocpOpKind kind;
    bool cancelled;
    struct ListHead list_head;

    /* Driver payload (Recv / RecvFrom) */
    int32_t process_id;
    SOCKET socket;
    char *buf;
    DWORD buf_len;
    DWORD flags;
    bool active; /* re-arm after active completion */
    bool binary;
    size_t buffer_pref; /* active re-arm size / passive 0-length default */
    /* Passive reply targeting (also used for active controlling_process via ctx) */
    int32_t reply_pid; /* local process id; 0 if unused */
    uint64_t ref_ticks;
    size_t req_length; /* passive TCP: accumulate until this many bytes (0 = any) */
    DWORD bytes_got; /* passive TCP partial fill of buf[0..req_length) */
    /* Passive recv/accept: monotonic ms deadline; 0 = infinity (no timeout). */
    uint64_t deadline_ms;
    /* RecvFrom peer / DNS resolved sockaddr */
    struct sockaddr_storage addr;
    int addr_len;
    /* AcceptEx: pre-created client socket (INVALID_SOCKET if unused) */
    SOCKET accept_socket;
    /* Async DNS (Win32IocpOpDriverDns): host in buf; worker posts PQCS. */
    GlobalContext *dns_glb;
    int dns_status;
    char dns_service[16];
};

struct GenericWin32PlatformData
{
    int64_t qpc_frequency;

    HANDLE iocp;
    struct ListHead pending_ops;

#ifndef AVM_NO_SMP
    /* Guards pending_ops and iocp_sockets (schedulers + DNS worker). */
    Mutex *iocp_mutex;
#endif

    /* Sockets associated with iocp (driver only). */
    SOCKET *iocp_sockets;
    size_t iocp_sockets_count;
    size_t iocp_sockets_capacity;

    /* Readiness plane (enif_select): rebuild when dirty (-1). */
#ifndef AVM_NO_SMP
    int ATOMIC select_events_poll_count;
#else
    int select_events_poll_count;
#endif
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

/* --- Completion plane helpers for socket_driver --- */

bool win32_iocp_associate_socket(GlobalContext *glb, SOCKET s);

/**
 * @brief Drop SOCKET from associate tracking after close (handles are reused).
 */
void win32_iocp_forget_socket(GlobalContext *glb, SOCKET s);

struct Win32IocpOp *win32_iocp_op_alloc(enum Win32IocpOpKind kind);
void win32_iocp_op_free(struct Win32IocpOp *op);

/**
 * @brief Soft-cancel all non-wake ops for socket and CancelIoEx.
 * @details Matching completions still free the OVERLAPPED; do not free early.
 */
void win32_iocp_cancel_socket_ops(GlobalContext *glb, SOCKET s);

/**
 * @brief Append op to pending_ops (caller posts WSARecv first or after).
 */
void win32_iocp_op_track(GlobalContext *glb, struct Win32IocpOp *op);

/**
 * @brief Called from IOCP drain for driver recv completions (socket_driver.c).
 */
void socket_driver_iocp_complete(GlobalContext *glb, struct Win32IocpOp *op, BOOL ok,
    DWORD transferred);

/**
 * @brief Fire passive recv/accept timeouts (reply + CancelIoEx); run from sys_poll_events.
 * @return true if any timeout was handled (caller should re-sample events).
 */
bool socket_driver_check_timeouts(GlobalContext *glb);

/**
 * @brief Milliseconds until the earliest passive deadline, or UINT64_MAX if none.
 */
uint64_t socket_driver_ms_to_next_deadline(GlobalContext *glb);

#ifdef __cplusplus
}
#endif

#endif
