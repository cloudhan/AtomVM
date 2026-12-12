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

#include <windows.h>

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <wchar.h>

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

/**
 * @brief Map a few common IANA zone names to Windows TimeZoneKeyName values.
 * @details MSVC CRT does not understand IANA names; use Dynamic TZ conversion.
 */
static const wchar_t *iana_to_windows_tz_key(const char *iana)
{
    static const struct
    {
        const char *iana;
        const wchar_t *win;
    } map[] = {
        /* Universal */
        { "UTC", L"UTC" },
        { "Etc/UTC", L"UTC" },
        { "Etc/GMT", L"UTC" },
        { "GMT", L"GMT Standard Time" },
        /* Europe */
        { "Europe/Amsterdam", L"W. Europe Standard Time" },
        { "Europe/Athens", L"GTB Standard Time" },
        { "Europe/Berlin", L"W. Europe Standard Time" },
        { "Europe/Brussels", L"Romance Standard Time" },
        { "Europe/Bucharest", L"GTB Standard Time" },
        { "Europe/Budapest", L"Central Europe Standard Time" },
        { "Europe/Copenhagen", L"Romance Standard Time" },
        { "Europe/Dublin", L"GMT Standard Time" },
        { "Europe/Helsinki", L"FLE Standard Time" },
        { "Europe/Istanbul", L"Turkey Standard Time" },
        { "Europe/Kiev", L"FLE Standard Time" },
        { "Europe/Kyiv", L"FLE Standard Time" },
        { "Europe/Lisbon", L"GMT Standard Time" },
        { "Europe/London", L"GMT Standard Time" },
        { "Europe/Madrid", L"Romance Standard Time" },
        { "Europe/Moscow", L"Russian Standard Time" },
        { "Europe/Oslo", L"W. Europe Standard Time" },
        { "Europe/Paris", L"Romance Standard Time" },
        { "Europe/Prague", L"Central Europe Standard Time" },
        { "Europe/Rome", L"W. Europe Standard Time" },
        { "Europe/Stockholm", L"W. Europe Standard Time" },
        { "Europe/Vienna", L"W. Europe Standard Time" },
        { "Europe/Warsaw", L"Central European Standard Time" },
        { "Europe/Zurich", L"W. Europe Standard Time" },
        /* Americas */
        { "America/Anchorage", L"Alaskan Standard Time" },
        { "America/Argentina/Buenos_Aires", L"Argentina Standard Time" },
        { "America/Bogota", L"SA Pacific Standard Time" },
        { "America/Buenos_Aires", L"Argentina Standard Time" },
        { "America/Caracas", L"Venezuela Standard Time" },
        { "America/Chicago", L"Central Standard Time" },
        { "America/Denver", L"Mountain Standard Time" },
        { "America/Halifax", L"Atlantic Standard Time" },
        { "America/Los_Angeles", L"Pacific Standard Time" },
        { "America/Mexico_City", L"Central Standard Time (Mexico)" },
        { "America/New_York", L"Eastern Standard Time" },
        { "America/Phoenix", L"US Mountain Standard Time" },
        { "America/Santiago", L"Pacific SA Standard Time" },
        { "America/Sao_Paulo", L"E. South America Standard Time" },
        { "America/Toronto", L"Eastern Standard Time" },
        { "America/Vancouver", L"Pacific Standard Time" },
        { "Canada/Eastern", L"Eastern Standard Time" },
        { "US/Central", L"Central Standard Time" },
        { "US/Eastern", L"Eastern Standard Time" },
        { "US/Mountain", L"Mountain Standard Time" },
        { "US/Pacific", L"Pacific Standard Time" },
        /* Asia / Pacific / Africa */
        { "Africa/Cairo", L"Egypt Standard Time" },
        { "Africa/Johannesburg", L"South Africa Standard Time" },
        { "Asia/Bangkok", L"SE Asia Standard Time" },
        { "Asia/Dubai", L"Arabian Standard Time" },
        { "Asia/Hong_Kong", L"China Standard Time" },
        { "Asia/Jakarta", L"SE Asia Standard Time" },
        { "Asia/Jerusalem", L"Israel Standard Time" },
        { "Asia/Kolkata", L"India Standard Time" },
        { "Asia/Seoul", L"Korea Standard Time" },
        { "Asia/Shanghai", L"China Standard Time" },
        { "Asia/Singapore", L"Singapore Standard Time" },
        { "Asia/Tokyo", L"Tokyo Standard Time" },
        { "Australia/Melbourne", L"AUS Eastern Standard Time" },
        { "Australia/Perth", L"W. Australia Standard Time" },
        { "Australia/Sydney", L"AUS Eastern Standard Time" },
        { "Pacific/Auckland", L"New Zealand Standard Time" },
        { "Pacific/Honolulu", L"Hawaiian Standard Time" },
        { NULL, NULL },
    };
    for (int i = 0; map[i].iana != NULL; i++) {
        if (strcmp(iana, map[i].iana) == 0) {
            return map[i].win;
        }
    }
    return NULL;
}

static SRWLOCK tz_cache_lock = SRWLOCK_INIT;
static DYNAMIC_TIME_ZONE_INFORMATION cached_dtzi;
static bool tz_cache_valid = false;

static bool find_dynamic_tz(const wchar_t *key, DYNAMIC_TIME_ZONE_INFORMATION *out)
{
    AcquireSRWLockShared(&tz_cache_lock);
    if (tz_cache_valid && _wcsicmp(cached_dtzi.TimeZoneKeyName, key) == 0) {
        *out = cached_dtzi;
        ReleaseSRWLockShared(&tz_cache_lock);
        return true;
    }
    ReleaseSRWLockShared(&tz_cache_lock);

    DYNAMIC_TIME_ZONE_INFORMATION dtzi;
    for (DWORD i = 0;; i++) {
        DWORD rc = EnumDynamicTimeZoneInformation(i, &dtzi);
        if (rc == ERROR_NO_MORE_ITEMS || rc != ERROR_SUCCESS) {
            break;
        }
        if (_wcsicmp(dtzi.TimeZoneKeyName, key) == 0) {
            AcquireSRWLockExclusive(&tz_cache_lock);
            cached_dtzi = dtzi;
            tz_cache_valid = true;
            ReleaseSRWLockExclusive(&tz_cache_lock);
            *out = dtzi;
            return true;
        }
    }
    return false;
}

static void filetime_to_systemtime_utc(const FILETIME *ft, SYSTEMTIME *st)
{
    FileTimeToSystemTime(ft, st);
}

static bool time_t_to_systemtime_utc(time_t t, SYSTEMTIME *st)
{
    /* Unix epoch FILETIME (100ns ticks). FILETIME starts Jan 1 1601 UTC. */
    static const int64_t kEpochDiff = 116444736000000000LL;
    int64_t ticks = (int64_t) t * 10000000LL + kEpochDiff;
    if (ticks < 0) {
        return false;
    }
    ULARGE_INTEGER uli;
    uli.QuadPart = (ULONGLONG) ticks;
    FILETIME ft;
    ft.dwLowDateTime = uli.LowPart;
    ft.dwHighDateTime = uli.HighPart;
    filetime_to_systemtime_utc(&ft, st);
    return true;
}

static inline bool is_leap_year(int year)
{
    return (year % 4 == 0 && year % 100 != 0) || (year % 400 == 0);
}

static bool systemtime_to_tm(const SYSTEMTIME *st, struct tm *out)
{
    if (st->wYear < 1900 || st->wMonth < 1 || st->wMonth > 12) {
        return false;
    }
    static const int days_before_month[2][12] = {
        { 0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334 },
        { 0, 31, 60, 91, 121, 152, 182, 213, 244, 274, 305, 335 }
    };
    int leap = is_leap_year((int) st->wYear) ? 1 : 0;
    out->tm_year = (int) st->wYear - 1900;
    out->tm_mon = (int) st->wMonth - 1;
    out->tm_mday = (int) st->wDay;
    out->tm_hour = (int) st->wHour;
    out->tm_min = (int) st->wMinute;
    out->tm_sec = (int) st->wSecond;
    out->tm_wday = (int) st->wDayOfWeek;
    out->tm_yday = days_before_month[leap][st->wMonth - 1] + ((int) st->wDay - 1);
    out->tm_isdst = -1;
    return true;
}

struct tm *win32_localtime_tz(const time_t *timer, struct tm *result, const char *tzstr)
{
    if (timer == NULL || result == NULL) {
        errno = EINVAL;
        return NULL;
    }
    if (tzstr == NULL || tzstr[0] == '\0') {
        return localtime_r(timer, result);
    }

    const wchar_t *win_key = iana_to_windows_tz_key(tzstr);
    if (win_key == NULL) {
        /* Unknown IANA name: leave errno; caller may fall back. */
        errno = EINVAL;
        return NULL;
    }

    DYNAMIC_TIME_ZONE_INFORMATION dtzi;
    if (!find_dynamic_tz(win_key, &dtzi)) {
        errno = EINVAL;
        return NULL;
    }

    SYSTEMTIME utc_st;
    if (!time_t_to_systemtime_utc(*timer, &utc_st)) {
        errno = EINVAL;
        return NULL;
    }

    SYSTEMTIME local_st;
    if (!SystemTimeToTzSpecificLocalTimeEx(&dtzi, &utc_st, &local_st)) {
        errno = EINVAL;
        return NULL;
    }
    if (!systemtime_to_tm(&local_st, result)) {
        errno = EINVAL;
        return NULL;
    }
    return result;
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
