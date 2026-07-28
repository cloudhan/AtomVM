/*
 * This file is part of AtomVM.
 *
 * Copyright 2026 AtomVM contributors
 *
 * SPDX-License-Identifier: Apache-2.0 OR LGPL-2.1-or-later
 */

/**
 * @file smp.c
 * @brief Windows SMP: threads, mutex, condvar, rwlock for AtomVM schedulers.
 */

#include "smp.h"

#ifndef AVM_NO_SMP

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <stdlib.h>

#include "scheduler.h"
#include "utils.h"

struct Mutex
{
    CRITICAL_SECTION cs;
};

struct CondVar
{
    CONDITION_VARIABLE cv;
};

/* smp.h allows replacing RWLock with a mutex when platform RW locks are awkward. */
struct RWLock
{
    CRITICAL_SECTION cs;
};

struct SchedulerThreadList
{
    HANDLE thread;
    struct SchedulerThreadList *next;
};

static CRITICAL_SECTION scheduler_threads_lock;
static INIT_ONCE scheduler_threads_lock_once = INIT_ONCE_STATIC_INIT;
static struct SchedulerThreadList *scheduler_threads = NULL;

static BOOL CALLBACK init_scheduler_threads_lock(PINIT_ONCE once, PVOID param, PVOID *context)
{
    UNUSED(once);
    UNUSED(param);
    UNUSED(context);
    InitializeCriticalSection(&scheduler_threads_lock);
    return TRUE;
}

static void ensure_scheduler_threads_lock(void)
{
    (void) InitOnceExecuteOnce(&scheduler_threads_lock_once, init_scheduler_threads_lock, NULL, NULL);
}

static _Thread_local bool g_sub_main_thread = false;

static DWORD WINAPI scheduler_thread_entry_point(LPVOID arg)
{
    g_sub_main_thread = true;
    (void) scheduler_entry_point((GlobalContext *) arg);
    return 0;
}

void smp_scheduler_start(GlobalContext *ctx)
{
    ensure_scheduler_threads_lock();
    HANDLE thread = CreateThread(NULL, 0, scheduler_thread_entry_point, ctx, 0, NULL);
    if (thread == NULL) {
        AVM_ABORT();
    }
    struct SchedulerThreadList *node = malloc(sizeof(*node));
    if (IS_NULL_PTR(node)) {
        CloseHandle(thread);
        AVM_ABORT();
    }
    node->thread = thread;
    EnterCriticalSection(&scheduler_threads_lock);
    node->next = scheduler_threads;
    scheduler_threads = node;
    LeaveCriticalSection(&scheduler_threads_lock);
}

void smp_scheduler_join_all(void)
{
    ensure_scheduler_threads_lock();
    struct SchedulerThreadList *list;
    EnterCriticalSection(&scheduler_threads_lock);
    list = scheduler_threads;
    scheduler_threads = NULL;
    LeaveCriticalSection(&scheduler_threads_lock);
    while (list) {
        struct SchedulerThreadList *next = list->next;
        (void) WaitForSingleObject(list->thread, INFINITE);
        CloseHandle(list->thread);
        free(list);
        list = next;
    }
}

bool smp_is_main_thread(GlobalContext *glb)
{
    UNUSED(glb);
    return !g_sub_main_thread;
}

Mutex *smp_mutex_create(void)
{
    Mutex *result = malloc(sizeof(Mutex));
    if (IS_NULL_PTR(result)) {
        AVM_ABORT();
    }
    InitializeCriticalSection(&result->cs);
    return result;
}

void smp_mutex_destroy(Mutex *mtx)
{
    DeleteCriticalSection(&mtx->cs);
    free(mtx);
}

void smp_mutex_lock(Mutex *mtx)
{
    EnterCriticalSection(&mtx->cs);
}

bool smp_mutex_trylock(Mutex *mtx)
{
    return TryEnterCriticalSection(&mtx->cs) != 0;
}

void smp_mutex_unlock(Mutex *mtx)
{
    LeaveCriticalSection(&mtx->cs);
}

CondVar *smp_condvar_create(void)
{
    CondVar *result = malloc(sizeof(CondVar));
    if (IS_NULL_PTR(result)) {
        AVM_ABORT();
    }
    InitializeConditionVariable(&result->cv);
    return result;
}

void smp_condvar_destroy(CondVar *cv)
{
    /* CONDITION_VARIABLE has no destroy API. */
    free(cv);
}

void smp_condvar_wait(CondVar *cv, Mutex *mtx)
{
    if (!SleepConditionVariableCS(&cv->cv, &mtx->cs, INFINITE)) {
        AVM_ABORT();
    }
}

void smp_condvar_signal(CondVar *cv)
{
    WakeConditionVariable(&cv->cv);
}

RWLock *smp_rwlock_create(void)
{
    RWLock *result = malloc(sizeof(RWLock));
    if (IS_NULL_PTR(result)) {
        AVM_ABORT();
    }
    InitializeCriticalSection(&result->cs);
    return result;
}

void smp_rwlock_destroy(RWLock *lock)
{
    DeleteCriticalSection(&lock->cs);
    free(lock);
}

void smp_rwlock_rdlock(RWLock *lock)
{
    EnterCriticalSection(&lock->cs);
}

bool smp_rwlock_tryrdlock(RWLock *lock)
{
    return TryEnterCriticalSection(&lock->cs) != 0;
}

void smp_rwlock_wrlock(RWLock *lock)
{
    EnterCriticalSection(&lock->cs);
}

void smp_rwlock_unlock(RWLock *lock)
{
    LeaveCriticalSection(&lock->cs);
}

int smp_get_online_processors(void)
{
    DWORD count = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    if (count == 0) {
        SYSTEM_INFO si;
        GetSystemInfo(&si);
        count = si.dwNumberOfProcessors;
    }
    if (count == 0) {
        return 1;
    }
    return (int) count;
}

#endif /* !AVM_NO_SMP */
