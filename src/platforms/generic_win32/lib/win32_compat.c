/*
 * This file is part of AtomVM.
 *
 * Copyright 2026 AtomVM contributors
 *
 * SPDX-License-Identifier: Apache-2.0 OR LGPL-2.1-or-later
 */

/*
 * POSIX-ish helpers missing from the MSVC CRT, used by portable libAtomVM code.
 */

#include <string.h>
#include <time.h>

void bzero(void *s, size_t n)
{
    memset(s, 0, n);
}

struct tm *gmtime_r(const time_t *timer, struct tm *buf)
{
    if (gmtime_s(buf, timer) != 0) {
        return NULL;
    }
    return buf;
}

struct tm *localtime_r(const time_t *timer, struct tm *buf)
{
    if (localtime_s(buf, timer) != 0) {
        return NULL;
    }
    return buf;
}

void *memmem(const void *haystack, size_t haystacklen, const void *needle, size_t needlelen)
{
    if (needlelen == 0) {
        return (void *) haystack;
    }
    if (haystacklen < needlelen) {
        return NULL;
    }
    const unsigned char *h = (const unsigned char *) haystack;
    const unsigned char *n = (const unsigned char *) needle;
    size_t last = haystacklen - needlelen;
    for (size_t i = 0; i <= last; i++) {
        if (h[i] == n[0] && memcmp(h + i, n, needlelen) == 0) {
            return (void *) (h + i);
        }
    }
    return NULL;
}
