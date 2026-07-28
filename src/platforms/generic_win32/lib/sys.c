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

#include "win32_sys.h"

#include "avmpack.h"
#include "defaultatoms.h"
#include "globalcontext.h"
#include "iff.h"
#include "module.h"
#include "otp_net.h"
#include "otp_socket.h"
#include "otp_socket_platform.h"
#if ATOMVM_HAS_MBEDTLS
#include "otp_ssl.h"
#endif
#include "platform_defaultatoms.h"
#include "resources.h"
#include "smp.h"
#include "socket_driver.h"
#include "synclist.h"
#include "utils.h"

/* listeners.h requires these static helpers before inclusion. */
static void event_listener_add_to_polling_set(struct EventListener *listener, GlobalContext *glb)
{
    UNUSED(listener);
    /* Poll set is rebuilt every sys_poll_events entry. */
    struct GenericWin32PlatformData *platform = glb->platform_data;
    platform->select_events_poll_count = -1;
}

static void listener_event_remove_from_polling_set(listener_event_t event, GlobalContext *glb)
{
    UNUSED(event);
    struct GenericWin32PlatformData *platform = glb->platform_data;
    platform->select_events_poll_count = -1;
}

static bool event_listener_is_event(EventListener *listener, listener_event_t event)
{
    return listener->fd == event;
}

#include "listeners.h"

#ifdef ATOMVM_HAS_MBEDTLS
#if defined(MBEDTLS_VERSION_NUMBER) && (MBEDTLS_VERSION_NUMBER >= 0x03000000)
#include <mbedtls/build_info.h>
#else
#include <mbedtls/config.h>
#endif
#include "sys_mbedtls.h"
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

// #define ENABLE_TRACE
#include "trace.h"

/*
 * Event loop:
 * - IOCP hub: wait, wake, driver WSARecv/WSARecvFrom/AcceptEx/ConnectEx completions.
 * - Readiness: WSAPoll for enif_select (NIF) only.
 * NIF sockets are never CreateIoCompletionPort-associated.
 */

static bool win32_iocp_ops_pending(struct GenericWin32PlatformData *platform)
{
    SMP_MUTEX_LOCK(platform->iocp_mutex);
    bool pending = !list_is_empty(&platform->pending_ops);
    SMP_MUTEX_UNLOCK(platform->iocp_mutex);
    return pending;
}

static bool win32_iocp_socket_is_associated_unlocked(struct GenericWin32PlatformData *platform, SOCKET s)
{
    for (size_t i = 0; i < platform->iocp_sockets_count; i++) {
        if (platform->iocp_sockets[i] == s) {
            return true;
        }
    }
    return false;
}

bool win32_iocp_associate_socket(GlobalContext *glb, SOCKET s)
{
    struct GenericWin32PlatformData *platform = glb->platform_data;
    SMP_MUTEX_LOCK(platform->iocp_mutex);
    if (win32_iocp_socket_is_associated_unlocked(platform, s)) {
        SMP_MUTEX_UNLOCK(platform->iocp_mutex);
        return true;
    }
    /* Associate while holding the lock so two threads cannot double-associate. */
    HANDLE port = CreateIoCompletionPort((HANDLE) s, platform->iocp, (ULONG_PTR) s, 0);
    if (port == NULL) {
        SMP_MUTEX_UNLOCK(platform->iocp_mutex);
        return false;
    }
    if (platform->iocp_sockets_count == platform->iocp_sockets_capacity) {
        size_t new_cap = platform->iocp_sockets_capacity ? platform->iocp_sockets_capacity * 2 : 8;
        SOCKET *grown = realloc(platform->iocp_sockets, new_cap * sizeof(SOCKET));
        if (IS_NULL_PTR(grown)) {
            SMP_MUTEX_UNLOCK(platform->iocp_mutex);
            return false;
        }
        platform->iocp_sockets = grown;
        platform->iocp_sockets_capacity = new_cap;
    }
    platform->iocp_sockets[platform->iocp_sockets_count++] = s;
    SMP_MUTEX_UNLOCK(platform->iocp_mutex);
    return true;
}

void win32_iocp_forget_socket(GlobalContext *glb, SOCKET s)
{
    struct GenericWin32PlatformData *platform = glb->platform_data;
    SMP_MUTEX_LOCK(platform->iocp_mutex);
    for (size_t i = 0; i < platform->iocp_sockets_count; i++) {
        if (platform->iocp_sockets[i] == s) {
            platform->iocp_sockets[i]
                = platform->iocp_sockets[platform->iocp_sockets_count - 1];
            platform->iocp_sockets_count--;
            break;
        }
    }
    SMP_MUTEX_UNLOCK(platform->iocp_mutex);
}

struct Win32IocpOp *win32_iocp_op_alloc(enum Win32IocpOpKind kind)
{
    struct Win32IocpOp *op = calloc(1, sizeof(*op));
    if (IS_NULL_PTR(op)) {
        return NULL;
    }
    op->kind = kind;
    op->cancelled = false;
    op->addr_len = (int) sizeof(op->addr);
    op->accept_socket = INVALID_SOCKET;
    return op;
}

void win32_iocp_op_free(struct Win32IocpOp *op)
{
    if (IS_NULL_PTR(op)) {
        return;
    }
    if (op->accept_socket != INVALID_SOCKET) {
        closesocket(op->accept_socket);
        op->accept_socket = INVALID_SOCKET;
    }
    free(op->buf);
    free(op);
}

void win32_iocp_op_track(GlobalContext *glb, struct Win32IocpOp *op)
{
    struct GenericWin32PlatformData *platform = glb->platform_data;
    SMP_MUTEX_LOCK(platform->iocp_mutex);
    list_append(&platform->pending_ops, &op->list_head);
    SMP_MUTEX_UNLOCK(platform->iocp_mutex);
}

void win32_iocp_cancel_socket_ops(GlobalContext *glb, SOCKET s)
{
    struct GenericWin32PlatformData *platform = glb->platform_data;
    struct ListHead *item;
    bool any = false;
    SMP_MUTEX_LOCK(platform->iocp_mutex);
    LIST_FOR_EACH (item, &platform->pending_ops) {
        struct Win32IocpOp *op = GET_LIST_ENTRY(item, struct Win32IocpOp, list_head);
        if (op->kind != Win32IocpOpWake && op->socket == s && !op->cancelled) {
            op->cancelled = true;
            any = true;
        }
    }
    SMP_MUTEX_UNLOCK(platform->iocp_mutex);
    /* Ask Winsock to complete in-flight ops; matching GQCS frees them. */
    if (any) {
        CancelIoEx((HANDLE) s, NULL);
    }
}

/**
 * @brief Dequeue one completion. Returns true if an op was consumed.
 */
static bool win32_iocp_drain_one(GlobalContext *glb, struct GenericWin32PlatformData *platform,
    DWORD timeout_ms)
{
    DWORD transferred = 0;
    ULONG_PTR key = 0;
    OVERLAPPED *ov = NULL;
    BOOL ok = GetQueuedCompletionStatus(platform->iocp, &transferred, &key, &ov, timeout_ms);
    if (ov == NULL) {
        return false;
    }
    UNUSED(key);

    struct Win32IocpOp *op = CONTAINER_OF(ov, struct Win32IocpOp, overlapped);
    SMP_MUTEX_LOCK(platform->iocp_mutex);
    list_remove(&op->list_head);
    SMP_MUTEX_UNLOCK(platform->iocp_mutex);

    switch (op->kind) {
        case Win32IocpOpWake:
            win32_iocp_op_free(op);
            break;
        case Win32IocpOpDriverRecv:
        case Win32IocpOpDriverRecvFrom:
        case Win32IocpOpDriverAccept:
        case Win32IocpOpDriverConnect:
        case Win32IocpOpDriverDns:
            if (op->cancelled || (!ok && GetLastError() == ERROR_OPERATION_ABORTED)) {
                win32_iocp_op_free(op);
            } else {
                socket_driver_iocp_complete(glb, op, ok, transferred);
                /* complete owns free/re-arm of op */
            }
            break;
        default:
            win32_iocp_op_free(op);
            break;
    }
    return true;
}

static void win32_iocp_drain_all_ready(GlobalContext *glb, struct GenericWin32PlatformData *platform)
{
    while (win32_iocp_drain_one(glb, platform, 0)) {
    }
}

static void win32_poll_notify_selects(GlobalContext *glb, WSAPOLLFD *fds, size_t count, int nready)
{
    for (size_t i = 0; i < count && nready > 0; i++) {
        short re = fds[i].revents;
        if (re == 0) {
            continue;
        }
        nready--;
        bool is_read = (re & (POLLRDNORM | POLLHUP | POLLERR)) != 0;
        bool is_write = (re & (POLLWRNORM | POLLERR)) != 0;
        if (is_read || is_write) {
            select_event_notify((ErlNifEvent) (intptr_t) fds[i].fd, is_read, is_write, glb);
        }
    }
}

void sys_init_platform(GlobalContext *glb)
{
    struct GenericWin32PlatformData *platform = malloc(sizeof(struct GenericWin32PlatformData));
    if (IS_NULL_PTR(platform)) {
        fprintf(stderr, "Out of memory initializing Windows platform\n");
        AVM_ABORT();
    }
    memset(platform, 0, sizeof(*platform));
    list_init(&platform->pending_ops);
#ifndef AVM_NO_SMP
    platform->iocp_mutex = smp_mutex_create();
    if (IS_NULL_PTR(platform->iocp_mutex)) {
        free(platform);
        AVM_ABORT();
    }
#endif

    LARGE_INTEGER freq;
    if (!QueryPerformanceFrequency(&freq) || freq.QuadPart == 0) {
        fprintf(stderr, "QueryPerformanceFrequency failed\n");
        free(platform);
        AVM_ABORT();
    }
    platform->qpc_frequency = freq.QuadPart;
    platform->select_events_poll_count = -1;
    platform->poll_fds = NULL;
    platform->poll_fds_capacity = 0;
    platform->iocp_sockets = NULL;
    platform->iocp_sockets_count = 0;
    platform->iocp_sockets_capacity = 0;

    /* Completion / wait hub. NIF sockets are not associated with this port. */
    platform->iocp = CreateIoCompletionPort(INVALID_HANDLE_VALUE, NULL, 0, 1);
    if (platform->iocp == NULL) {
        fprintf(stderr, "CreateIoCompletionPort failed: %lu\n", GetLastError());
        free(platform);
        AVM_ABORT();
    }

    otp_socket_platform_init();

#if ATOMVM_HAS_MBEDTLS
#ifndef AVM_NO_SMP
    platform->entropy_mutex = smp_mutex_create();
    if (IS_NULL_PTR(platform->entropy_mutex)) {
        AVM_ABORT();
    }
    platform->random_mutex = smp_mutex_create();
    if (IS_NULL_PTR(platform->random_mutex)) {
        AVM_ABORT();
    }
#endif
    platform->entropy_is_initialized = false;
    platform->random_is_initialized = false;
#endif

    glb->platform_data = platform;

    otp_net_init(glb);
    otp_socket_init(glb);
#if ATOMVM_HAS_MBEDTLS
    otp_ssl_init(glb);
#endif
}

void sys_free_platform(GlobalContext *glb)
{
    struct GenericWin32PlatformData *platform = glb->platform_data;
#if ATOMVM_HAS_MBEDTLS
#if !defined(AVM_NO_SMP)
    smp_mutex_destroy(platform->entropy_mutex);
    smp_mutex_destroy(platform->random_mutex);
#endif
    if (platform->random_is_initialized) {
        mbedtls_ctr_drbg_free(&platform->random_ctx);
    }
    if (platform->entropy_is_initialized) {
        mbedtls_entropy_free(&platform->entropy_ctx);
    }
#endif
    /* Drain posted wake/listener ops before closing the port. */
    struct ListHead *item;
    SMP_MUTEX_LOCK(platform->iocp_mutex);
    LIST_FOR_EACH (item, &platform->pending_ops) {
        struct Win32IocpOp *op = GET_LIST_ENTRY(item, struct Win32IocpOp, list_head);
        op->cancelled = true;
    }
    SMP_MUTEX_UNLOCK(platform->iocp_mutex);
    for (int i = 0; i < 64 && win32_iocp_ops_pending(platform); i++) {
        if (!win32_iocp_drain_one(glb, platform, 10)) {
            break;
        }
    }
    struct ListHead *tmp;
    SMP_MUTEX_LOCK(platform->iocp_mutex);
    MUTABLE_LIST_FOR_EACH (item, tmp, &platform->pending_ops) {
        struct Win32IocpOp *op = GET_LIST_ENTRY(item, struct Win32IocpOp, list_head);
        list_remove(&op->list_head);
        win32_iocp_op_free(op);
    }
    SMP_MUTEX_UNLOCK(platform->iocp_mutex);
    if (platform->iocp) {
        CloseHandle(platform->iocp);
    }
    free(platform->iocp_sockets);
    free(platform->poll_fds);
#ifndef AVM_NO_SMP
    smp_mutex_destroy(platform->iocp_mutex);
#endif
    free(platform);
    glb->platform_data = NULL;
}

void sys_poll_events(GlobalContext *glb, int timeout_ms)
{
    struct GenericWin32PlatformData *platform = glb->platform_data;

    if (timeout_ms == 0 && synclist_is_empty(&glb->select_events)
        && synclist_is_empty(&glb->listeners) && !win32_iocp_ops_pending(platform)) {
        return;
    }

    /* --- Readiness plane: rebuild WSAPoll set from select_events --- */
    struct ListHead *select_events = synclist_wrlock(&glb->select_events);
    size_t either_count = 0;
    select_event_count_and_destroy_closed(select_events, NULL, NULL, &either_count, glb);
    platform->select_events_poll_count = (int) either_count;

    size_t need_cap = either_count + 8;
    if (need_cap > platform->poll_fds_capacity) {
        WSAPOLLFD *grown = realloc(platform->poll_fds, need_cap * sizeof(WSAPOLLFD));
        if (IS_NULL_PTR(grown) && need_cap > 0) {
            synclist_unlock(&glb->select_events);
            AVM_ABORT();
        }
        platform->poll_fds = grown;
        platform->poll_fds_capacity = need_cap;
    }

    size_t poll_index = 0;
    struct ListHead *item;
    LIST_FOR_EACH (item, select_events) {
        struct SelectEvent *select_event = GET_LIST_ENTRY(item, struct SelectEvent, head);
        if (!select_event->read && !select_event->write) {
            continue;
        }
        /* NIF sockets only: never CreateIoCompletionPort on these handles. */
        platform->poll_fds[poll_index].fd = (SOCKET) (uintptr_t) select_event->event;
        platform->poll_fds[poll_index].events = 0;
        if (select_event->read) {
            platform->poll_fds[poll_index].events |= POLLRDNORM;
        }
        if (select_event->write) {
            platform->poll_fds[poll_index].events |= POLLWRNORM;
        }
        platform->poll_fds[poll_index].revents = 0;
        poll_index++;
    }
    synclist_unlock(&glb->select_events);

    /* Accept listeners only (fd >= 0). Driver recv uses IOCP completion plane. */
    size_t listener_base = poll_index;
    struct ListHead *listeners = synclist_rdlock(&glb->listeners);
    LIST_FOR_EACH (item, listeners) {
        EventListener *listener = GET_LIST_ENTRY(item, EventListener, listeners_list_head);
        if (listener->fd >= 0) {
            if (poll_index >= platform->poll_fds_capacity) {
                size_t new_cap = platform->poll_fds_capacity ? platform->poll_fds_capacity * 2 : 8;
                WSAPOLLFD *grown = realloc(platform->poll_fds, new_cap * sizeof(WSAPOLLFD));
                if (IS_NULL_PTR(grown)) {
                    synclist_unlock(&glb->listeners);
                    AVM_ABORT();
                }
                platform->poll_fds = grown;
                platform->poll_fds_capacity = new_cap;
            }
            platform->poll_fds[poll_index].fd = (SOCKET) (uintptr_t) listener->fd;
            platform->poll_fds[poll_index].events = POLLRDNORM;
            platform->poll_fds[poll_index].revents = 0;
            poll_index++;
        }
    }
    synclist_unlock(&glb->listeners);
    size_t listener_count = poll_index - listener_base;
    size_t select_poll_count = listener_base;

    bool have_poll = poll_index > 0;
    /*
     * With SMP/task-driver, sys_signal posts a wake packet on the IOCP port.
     * Always treat the hub as waitable so we never Sleep/WSAPoll forever
     * without a way for PostQueuedCompletionStatus to interrupt.
     */
#if !defined(AVM_NO_SMP) || defined(AVM_TASK_DRIVER_ENABLED)
    const bool iocp_can_wake = true;
#else
    const bool iocp_can_wake = false;
#endif
    bool have_iocp = win32_iocp_ops_pending(platform) || iocp_can_wake;

    if (!have_iocp && !have_poll) {
        /* Single-scheduler only: no concurrent sys_signal. */
        if (timeout_ms == SYS_POLL_EVENTS_DO_NOT_WAIT) {
            return;
        }
        if (timeout_ms == SYS_POLL_EVENTS_WAIT_FOREVER) {
            Sleep(INFINITE);
            return;
        }
        if (timeout_ms > 0) {
            Sleep((DWORD) timeout_ms);
        }
        return;
    }

    DWORD remaining = (timeout_ms < 0) ? INFINITE : (DWORD) timeout_ms;

    for (;;) {
        /* Passive recv/accept deadlines: reply {error,timeout} + CancelIoEx. */
        if (socket_driver_check_timeouts(glb)) {
            win32_iocp_drain_all_ready(glb, platform);
            return;
        }

        bool iocp_work = false;
        while (win32_iocp_drain_one(glb, platform, 0)) {
            iocp_work = true;
        }

        if (have_poll) {
            int nready = WSAPoll(platform->poll_fds, (ULONG) poll_index, 0);
            if (nready > 0) {
                if (select_poll_count > 0) {
                    win32_poll_notify_selects(glb, platform->poll_fds, select_poll_count, nready);
                }
                if (listener_count > 0) {
                    listeners = synclist_wrlock(&glb->listeners);
                    for (size_t li = 0; li < listener_count; li++) {
                        short re = platform->poll_fds[listener_base + li].revents;
                        if (re & (POLLRDNORM | POLLHUP | POLLERR)) {
                            listener_event_t ev
                                = (listener_event_t) platform->poll_fds[listener_base + li].fd;
                            process_listener_handler(glb, ev, listeners, NULL, NULL);
                        }
                    }
                    synclist_unlock(&glb->listeners);
                }
                return;
            }
        }

        if (iocp_work) {
            return;
        }
        if (remaining == 0) {
            return;
        }

        /* Do not sleep past the next passive op deadline. */
        uint64_t to_deadline = socket_driver_ms_to_next_deadline(glb);
        if (to_deadline != UINT64_MAX) {
            DWORD cap = (to_deadline > (uint64_t) INFINITE) ? INFINITE : (DWORD) to_deadline;
            if (remaining == INFINITE || cap < remaining) {
                remaining = cap;
            }
        }

        /* Poll-only (no SMP wake): may block on WSAPoll alone. */
        if (have_poll && !iocp_can_wake && !win32_iocp_ops_pending(platform)) {
            INT to = (remaining == INFINITE) ? -1 : (INT) remaining;
            int nready = WSAPoll(platform->poll_fds, (ULONG) poll_index, to);
            if (nready <= 0) {
                if (socket_driver_check_timeouts(glb)) {
                    win32_iocp_drain_all_ready(glb, platform);
                }
                return;
            }
            if (select_poll_count > 0) {
                win32_poll_notify_selects(glb, platform->poll_fds, select_poll_count, nready);
            }
            if (listener_count > 0) {
                listeners = synclist_wrlock(&glb->listeners);
                for (size_t li = 0; li < listener_count; li++) {
                    short re = platform->poll_fds[listener_base + li].revents;
                    if (re & (POLLRDNORM | POLLHUP | POLLERR)) {
                        listener_event_t ev
                            = (listener_event_t) platform->poll_fds[listener_base + li].fd;
                        process_listener_handler(glb, ev, listeners, NULL, NULL);
                    }
                }
                synclist_unlock(&glb->listeners);
            }
            return;
        }

        if (!have_poll) {
            /* IOCP-only (or SMP idle wake): GQCS is interruptible via PQCS. */
            if (!win32_iocp_drain_one(glb, platform, remaining)) {
                if (socket_driver_check_timeouts(glb)) {
                    win32_iocp_drain_all_ready(glb, platform);
                }
                return;
            }
            win32_iocp_drain_all_ready(glb, platform);
            return;
        }

        /*
         * Both planes: slice IOCP wait. On progress, sample poll before return
         * (dual-wait invariant — never leave poll readiness unobserved).
         */
        DWORD slice = (remaining == INFINITE) ? 10 : (remaining > 10 ? 10 : remaining);
        if (win32_iocp_drain_one(glb, platform, slice)) {
            win32_iocp_drain_all_ready(glb, platform);
            if (have_poll) {
                int nready = WSAPoll(platform->poll_fds, (ULONG) poll_index, 0);
                if (nready > 0) {
                    if (select_poll_count > 0) {
                        win32_poll_notify_selects(
                            glb, platform->poll_fds, select_poll_count, nready);
                    }
                    if (listener_count > 0) {
                        listeners = synclist_wrlock(&glb->listeners);
                        for (size_t li = 0; li < listener_count; li++) {
                            short re = platform->poll_fds[listener_base + li].revents;
                            if (re & (POLLRDNORM | POLLHUP | POLLERR)) {
                                listener_event_t ev = (listener_event_t)
                                    platform->poll_fds[listener_base + li].fd;
                                process_listener_handler(glb, ev, listeners, NULL, NULL);
                            }
                        }
                        synclist_unlock(&glb->listeners);
                    }
                }
            }
            return;
        }
        if (remaining != INFINITE) {
            if (remaining <= slice) {
                if (socket_driver_check_timeouts(glb)) {
                    win32_iocp_drain_all_ready(glb, platform);
                }
                return;
            }
            remaining -= slice;
        }
    }
}

/* sys_listener_destroy is provided by listeners.h */

void sys_register_listener(GlobalContext *global, EventListener *listener)
{
    struct ListHead *listeners = synclist_wrlock(&global->listeners);
    list_append(listeners, &listener->listeners_list_head);
    synclist_unlock(&global->listeners);
}

void sys_unregister_listener(GlobalContext *global, EventListener *listener)
{
    struct ListHead *dummy = synclist_wrlock(&global->listeners);
    UNUSED(dummy);
    list_remove(&listener->listeners_list_head);
    synclist_unlock(&global->listeners);
}

void sys_register_select_event(GlobalContext *global, ErlNifEvent event, bool is_write)
{
    /* Readiness plane only: dirty the poll set. Do not arm IOCP or associate. */
    UNUSED(event);
    UNUSED(is_write);
    struct GenericWin32PlatformData *platform = global->platform_data;
    platform->select_events_poll_count = -1;
#if !defined(AVM_NO_SMP) || defined(AVM_TASK_DRIVER_ENABLED)
    sys_signal(global);
#else
    UNUSED(global);
#endif
}

void sys_unregister_select_event(GlobalContext *global, ErlNifEvent event, bool is_write)
{
    UNUSED(event);
    UNUSED(is_write);
    struct GenericWin32PlatformData *platform = global->platform_data;
    platform->select_events_poll_count = -1;
#if !defined(AVM_NO_SMP) || defined(AVM_TASK_DRIVER_ENABLED)
    sys_signal(global);
#else
    UNUSED(global);
#endif
}

#if !defined(AVM_NO_SMP) || defined(AVM_TASK_DRIVER_ENABLED)
void sys_signal(GlobalContext *glb)
{
    struct GenericWin32PlatformData *platform = glb->platform_data;
    struct Win32IocpOp *op = calloc(1, sizeof(*op));
    if (IS_NULL_PTR(op)) {
        return;
    }
    op->kind = Win32IocpOpWake;
    op->cancelled = false;
    SMP_MUTEX_LOCK(platform->iocp_mutex);
    list_append(&platform->pending_ops, &op->list_head);
    SMP_MUTEX_UNLOCK(platform->iocp_mutex);
    if (!PostQueuedCompletionStatus(platform->iocp, 0, 0, &op->overlapped)) {
        SMP_MUTEX_LOCK(platform->iocp_mutex);
        list_remove(&op->list_head);
        SMP_MUTEX_UNLOCK(platform->iocp_mutex);
        win32_iocp_op_free(op);
    }
}
#endif

void sys_time(struct timespec *t)
{
    /* 100ns intervals between Windows epoch (1601) and Unix epoch (1970). */
    static const uint64_t kEpochDiff = 116444736000000000ULL;
    FILETIME ft;
    /* Precise API (Win8+) — GetSystemTimeAsFileTime is often ~15ms coarse and
     * makes erlang:system_time(microsecond|nanosecond) appear stuck across a
     * 1ms sleep (test_system_time flaky). */
    GetSystemTimePreciseAsFileTime(&ft);
    ULARGE_INTEGER uli;
    uli.LowPart = ft.dwLowDateTime;
    uli.HighPart = ft.dwHighDateTime;
    uint64_t ticks = uli.QuadPart - kEpochDiff;
    t->tv_sec = (time_t) (ticks / 10000000ULL);
    t->tv_nsec = (long) ((ticks % 10000000ULL) * 100);
}

void sys_monotonic_time(struct timespec *t)
{
    uint64_t us = sys_monotonic_time_u64();
    t->tv_sec = (time_t) (us / 1000000ULL);
    t->tv_nsec = (long) ((us % 1000000ULL) * 1000ULL);
}

uint64_t sys_monotonic_time_u64(void)
{
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);

    /* sys_monotonic_time_u64 has no GlobalContext; re-query frequency (stable). */
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    if (f.QuadPart <= 0) {
        return 0;
    }
    return (uint64_t) ((now.QuadPart * 1000000LL) / f.QuadPart);
}

uint64_t sys_monotonic_time_ms_to_u64(uint64_t ms)
{
    return ms * 1000ULL;
}

uint64_t sys_monotonic_time_u64_to_ms(uint64_t t)
{
    return t / 1000ULL;
}

enum OpenAVMResult sys_open_avm_from_file(GlobalContext *global, const char *path, struct AVMPackData **data)
{
    UNUSED(global);
    TRACE("sys_open_avm_from_file: %s\n", path);

    FILE *f = fopen(path, "rb");
    if (IS_NULL_PTR(f)) {
        return AVM_OPEN_CANNOT_OPEN;
    }

    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return AVM_OPEN_CANNOT_READ;
    }
    long file_size = ftell(f);
    if (file_size < 0) {
        fclose(f);
        return AVM_OPEN_CANNOT_READ;
    }
    if (fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return AVM_OPEN_CANNOT_READ;
    }

    uint8_t *buf = malloc((size_t) file_size);
    if (IS_NULL_PTR(buf)) {
        fclose(f);
        return AVM_OPEN_FAILED_ALLOC;
    }

    size_t nread = fread(buf, 1, (size_t) file_size, f);
    fclose(f);
    if (nread != (size_t) file_size) {
        free(buf);
        return AVM_OPEN_CANNOT_READ;
    }

    if (UNLIKELY(!avmpack_is_valid(buf, (uint32_t) file_size))) {
        free(buf);
        return AVM_OPEN_INVALID;
    }

    struct InMemoryAVMPack *avmpack_data = malloc(sizeof(struct InMemoryAVMPack));
    if (IS_NULL_PTR(avmpack_data)) {
        free(buf);
        return AVM_OPEN_FAILED_ALLOC;
    }
    avmpack_data_init(&avmpack_data->base, &in_memory_avm_pack_info);
    avmpack_data->base.data = buf;
    *data = &avmpack_data->base;
    return AVM_OPEN_OK;
}

Module *sys_load_module_from_file(GlobalContext *global, const char *path)
{
    TRACE("sys_load_module_from_file: %s\n", path);

    FILE *f = fopen(path, "rb");
    if (IS_NULL_PTR(f)) {
        return NULL;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return NULL;
    }
    long file_size = ftell(f);
    if (file_size < 0) {
        fclose(f);
        return NULL;
    }
    if (fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return NULL;
    }

    uint8_t *buf = malloc((size_t) file_size);
    if (IS_NULL_PTR(buf)) {
        fclose(f);
        return NULL;
    }
    size_t nread = fread(buf, 1, (size_t) file_size, f);
    fclose(f);
    if (nread != (size_t) file_size) {
        free(buf);
        return NULL;
    }

    if (UNLIKELY(!iff_is_valid_beam(buf))) {
        fprintf(stderr, "%s is not a valid BEAM file.\n", path);
        free(buf);
        return NULL;
    }

    Module *new_module = module_new_from_iff_binary(global, buf, (uint32_t) file_size);
    if (IS_NULL_PTR(new_module)) {
        free(buf);
        return NULL;
    }
    /* Module holds pointers into buf; free via platform data when destroyed is not
     * wired for MVP — leak is acceptable only for short-lived CLI loads. Prefer
     * AVM packs for production use. */
    new_module->module_platform_data = buf;
    return new_module;
}

Context *sys_create_port(GlobalContext *glb, const char *driver_name, term opts)
{
    if (!strcmp(driver_name, "socket")) {
        return socket_init(glb, opts);
    }
    return NULL;
}

term sys_get_info(Context *ctx, term key)
{
    UNUSED(ctx);
    UNUSED(key);
    return UNDEFINED_ATOM;
}

#ifdef ATOMVM_HAS_MBEDTLS
int sys_mbedtls_entropy_func(void *entropy, unsigned char *buf, size_t size)
{
#ifndef MBEDTLS_THREADING_C
    struct GenericWin32PlatformData *platform
        = CONTAINER_OF(entropy, struct GenericWin32PlatformData, entropy_ctx);
    SMP_MUTEX_LOCK(platform->entropy_mutex);
    int result = mbedtls_entropy_func(entropy, buf, size);
    SMP_MUTEX_UNLOCK(platform->entropy_mutex);
    return result;
#else
    return mbedtls_entropy_func(entropy, buf, size);
#endif
}

mbedtls_entropy_context *sys_mbedtls_get_entropy_context_lock(GlobalContext *global)
{
    struct GenericWin32PlatformData *platform = global->platform_data;
    SMP_MUTEX_LOCK(platform->entropy_mutex);
    if (!platform->entropy_is_initialized) {
        mbedtls_entropy_init(&platform->entropy_ctx);
        platform->entropy_is_initialized = true;
    }
    return &platform->entropy_ctx;
}

void sys_mbedtls_entropy_context_unlock(GlobalContext *global)
{
    struct GenericWin32PlatformData *platform = global->platform_data;
    SMP_MUTEX_UNLOCK(platform->entropy_mutex);
}

mbedtls_ctr_drbg_context *sys_mbedtls_get_ctr_drbg_context_lock(GlobalContext *global)
{
    struct GenericWin32PlatformData *platform = global->platform_data;
    SMP_MUTEX_LOCK(platform->random_mutex);
    if (!platform->random_is_initialized) {
        mbedtls_ctr_drbg_init(&platform->random_ctx);
        mbedtls_entropy_context *entropy_ctx = sys_mbedtls_get_entropy_context_lock(global);
        sys_mbedtls_entropy_context_unlock(global);
        const char *seed = "AtomVM Mbed-TLS initial seed.";
        int seed_err = mbedtls_ctr_drbg_seed(&platform->random_ctx, sys_mbedtls_entropy_func,
            entropy_ctx, (const unsigned char *) seed, strlen(seed));
        if (UNLIKELY(seed_err != 0)) {
            abort();
        }
        platform->random_is_initialized = true;
    }
    return &platform->random_ctx;
}

void sys_mbedtls_ctr_drbg_context_unlock(GlobalContext *global)
{
    struct GenericWin32PlatformData *platform = global->platform_data;
    SMP_MUTEX_UNLOCK(platform->random_mutex);
}
#endif
