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

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "win32_sys.h"

#include "avmpack.h"
#include "defaultatoms.h"
#include "globalcontext.h"
#include "iff.h"
#include "module.h"
#include "otp_net.h"
#include "otp_socket.h"
#include "otp_socket_platform.h"
#include "resources.h"
#include "smp.h"
#include "synclist.h"
#include "utils.h"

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

void platform_defaultatoms_init(GlobalContext *glb)
{
    UNUSED(glb);
}

void sys_init_platform(GlobalContext *glb)
{
    struct GenericWin32PlatformData *platform = malloc(sizeof(struct GenericWin32PlatformData));
    if (IS_NULL_PTR(platform)) {
        fprintf(stderr, "Out of memory initializing Windows platform\n");
        AVM_ABORT();
    }
    memset(platform, 0, sizeof(*platform));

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
    free(platform->poll_fds);
    free(platform);
    glb->platform_data = NULL;
}

void sys_poll_events(GlobalContext *glb, int timeout_ms)
{
    struct GenericWin32PlatformData *platform = glb->platform_data;

    if (timeout_ms == 0 && synclist_is_empty(&glb->select_events)
        && synclist_is_empty(&glb->listeners)) {
        return;
    }

    int select_events_poll_count = platform->select_events_poll_count;
    struct ListHead *select_events = synclist_wrlock(&glb->select_events);
    size_t either_count = 0;
    if (select_events_poll_count < 0) {
        select_event_count_and_destroy_closed(select_events, NULL, NULL, &either_count, glb);
        platform->select_events_poll_count = (int) either_count;
        select_events_poll_count = (int) either_count;
    } else {
        either_count = (size_t) select_events_poll_count;
    }

    if (either_count > platform->poll_fds_capacity) {
        WSAPOLLFD *grown = realloc(platform->poll_fds, either_count * sizeof(WSAPOLLFD));
        if (IS_NULL_PTR(grown) && either_count > 0) {
            synclist_unlock(&glb->select_events);
            AVM_ABORT();
        }
        platform->poll_fds = grown;
        platform->poll_fds_capacity = either_count;
    }

    size_t fd_index = 0;
    struct ListHead *item;
    LIST_FOR_EACH (item, select_events) {
        struct SelectEvent *select_event = GET_LIST_ENTRY(item, struct SelectEvent, head);
        if (select_event->read || select_event->write) {
            platform->poll_fds[fd_index].fd = (SOCKET) (uintptr_t) select_event->event;
            platform->poll_fds[fd_index].events = 0;
            if (select_event->read) {
                platform->poll_fds[fd_index].events |= POLLRDNORM;
            }
            if (select_event->write) {
                platform->poll_fds[fd_index].events |= POLLWRNORM;
            }
            platform->poll_fds[fd_index].revents = 0;
            fd_index++;
        }
    }
    synclist_unlock(&glb->select_events);

    if (fd_index == 0) {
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

    INT timeout = (timeout_ms < 0) ? -1 : (INT) timeout_ms;
    int nready = WSAPoll(platform->poll_fds, (ULONG) fd_index, timeout);
    if (nready <= 0) {
        return;
    }

    for (size_t i = 0; i < fd_index && nready > 0; i++) {
        short re = platform->poll_fds[i].revents;
        if (re == 0) {
            continue;
        }
        nready--;
        bool is_read = (re & (POLLRDNORM | POLLHUP | POLLERR)) != 0;
        bool is_write = (re & (POLLWRNORM | POLLERR)) != 0;
        if (is_read || is_write) {
            select_event_notify((ErlNifEvent) (intptr_t) platform->poll_fds[i].fd, is_read, is_write,
                glb);
        }
    }
}

void sys_listener_destroy(struct ListHead *item)
{
    EventListener *listener = GET_LIST_ENTRY(item, EventListener, listeners_list_head);
    free((void *) listener);
}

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
    UNUSED(event);
    UNUSED(is_write);
    struct GenericWin32PlatformData *platform = global->platform_data;
    platform->select_events_poll_count = -1;
}

void sys_unregister_select_event(GlobalContext *global, ErlNifEvent event, bool is_write)
{
    UNUSED(event);
    UNUSED(is_write);
    struct GenericWin32PlatformData *platform = global->platform_data;
    platform->select_events_poll_count = -1;
}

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
    UNUSED(glb);
    UNUSED(driver_name);
    UNUSED(opts);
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
