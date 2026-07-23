/*
 * This file is part of AtomVM.
 *
 * Copyright 2026 AtomVM contributors
 *
 * SPDX-License-Identifier: Apache-2.0 OR LGPL-2.1-or-later
 */

/*
 * POSIX-ish helpers missing from the MSVC CRT, used by portable libAtomVM code.
 * Prototypes are declared in utils.h under #if defined(_WIN32).
 */

#include "utils.h"

#include <stdio.h>
#include <stdlib.h>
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

/* POSIX-ish env helpers used by nifs.c TZ fallback path. */
int setenv(const char *name, const char *value, int overwrite)
{
    if (!overwrite && getenv(name) != NULL) {
        return 0;
    }
    size_t len = strlen(name) + 1 + strlen(value) + 1;
    char *entry = malloc(len);
    if (entry == NULL) {
        return -1;
    }
    snprintf(entry, len, "%s=%s", name, value);
    int rc = _putenv(entry);
    /* _putenv copies on some CRT versions; free always to avoid leak of our buffer. */
    free(entry);
    return rc;
}

int unsetenv(const char *name)
{
    size_t len = strlen(name) + 2;
    char *entry = malloc(len);
    if (entry == NULL) {
        return -1;
    }
    snprintf(entry, len, "%s=", name);
    int rc = _putenv(entry);
    free(entry);
    return rc;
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
