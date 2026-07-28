/*
 * This file is part of AtomVM.
 *
 * Copyright 2026 AtomVM contributors
 *
 * SPDX-License-Identifier: Apache-2.0 OR LGPL-2.1-or-later
 */

/**
 * @file platform_atomic.h
 * @brief MSVC-friendly atomics via Windows Interlocked APIs.
 * @details MSVC needs /experimental:c11atomics for stdatomic.h; AtomVM uses
 * this header instead so SMP builds work with stock MSVC C11.
 */

#ifndef _PLATFORM_ATOMIC_H
#define _PLATFORM_ATOMIC_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* No C11 _Atomic qualifier; use Interlocked RMW for concurrent updates. */
#define ATOMIC

/* Prefer spinlock path for 64-bit ref_ticks (globalcontext.h). */
#ifndef ATOMIC_LLONG_LOCK_FREE
#define ATOMIC_LLONG_LOCK_FREE 0
#endif

#define ATOMIC_COMPARE_EXCHANGE_WEAK_PTR(object, expected, desired) \
    smp_atomic_compare_exchange_weak_ptr((void **) (object), (void **) (expected), (void *) (desired))

#define ATOMIC_COMPARE_EXCHANGE_WEAK_INT(object, expected, desired) \
    smp_atomic_compare_exchange_weak_sized(                         \
        (void *) (object), (void *) (expected), (uint64_t) (uintptr_t) (desired), sizeof(*(object)))

static inline bool smp_atomic_compare_exchange_weak_ptr(void **object, void **expected, void *desired)
{
    void *old = InterlockedCompareExchangePointer((PVOID volatile *) object, desired, *expected);
    if (old == *expected) {
        return true;
    }
    *expected = old;
    return false;
}

static inline bool smp_atomic_compare_exchange_weak_sized(
    void *object, void *expected, uint64_t desired, size_t size)
{
    switch (size) {
        case sizeof(LONG): {
            LONG *obj = (LONG *) object;
            LONG *exp = (LONG *) expected;
            LONG old = InterlockedCompareExchange(obj, (LONG) desired, *exp);
            if (old == *exp) {
                return true;
            }
            *exp = old;
            return false;
        }
#if defined(_WIN64)
        case sizeof(LONG64): {
            LONG64 *obj = (LONG64 *) object;
            LONG64 *exp = (LONG64 *) expected;
            LONG64 old = InterlockedCompareExchange64(obj, (LONG64) desired, *exp);
            if (old == *exp) {
                return true;
            }
            *exp = old;
            return false;
        }
#endif
        default:
            /* Unsupported width — treat as failure. */
            return false;
    }
}

static inline size_t smp_atomic_fetch_add_size(size_t *object, size_t delta)
{
#if defined(_WIN64)
    return (size_t) InterlockedExchangeAdd64((volatile LONG64 *) object, (LONG64) delta);
#else
    return (size_t) InterlockedExchangeAdd((volatile LONG *) object, (LONG) delta);
#endif
}

static inline size_t smp_atomic_fetch_sub_size(size_t *object, size_t delta)
{
#if defined(_WIN64)
    return (size_t) InterlockedExchangeAdd64((volatile LONG64 *) object, -(LONG64) delta);
#else
    return (size_t) InterlockedExchangeAdd((volatile LONG *) object, -(LONG) delta);
#endif
}

static inline size_t smp_atomic_fetch_or_size(size_t *object, size_t mask)
{
#if defined(_WIN64)
    LONG64 old;
    LONG64 desired;
    do {
        old = (LONG64) *object;
        desired = old | (LONG64) mask;
    } while (InterlockedCompareExchange64((volatile LONG64 *) object, desired, old) != old);
    return (size_t) old;
#else
    LONG old;
    LONG desired;
    do {
        old = (LONG) *object;
        desired = old | (LONG) mask;
    } while (InterlockedCompareExchange((volatile LONG *) object, desired, old) != old);
    return (size_t) old;
#endif
}

#endif /* _PLATFORM_ATOMIC_H */
