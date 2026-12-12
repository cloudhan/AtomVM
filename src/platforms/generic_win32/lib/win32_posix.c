/*
 * This file is part of AtomVM.
 *
 * Copyright 2026 AtomVM contributors
 *
 * SPDX-License-Identifier: Apache-2.0 OR LGPL-2.1-or-later
 */

/**
 * @file win32_posix.c
 * @brief POSIX file/dir helpers for MSVC (posix_nifs support).
 */

#include "posix_compat/dirent.h"
#include "posix_compat/unistd.h"

#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

int fsync(int fd)
{
    if (_commit(fd) != 0) {
        return -1;
    }
    return 0;
}

int ftruncate(int fd, off_t length)
{
    if (_chsize_s(fd, (__int64) length) != 0) {
        return -1;
    }
    return 0;
}

static SRWLOCK pread_pwrite_lock = SRWLOCK_INIT;

ssize_t pread(int fd, void *buf, size_t count, off_t offset)
{
    HANDLE h = (HANDLE) _get_osfhandle(fd);
    if (h == INVALID_HANDLE_VALUE) {
        errno = EBADF;
        return -1;
    }
    if (offset < 0) {
        errno = EINVAL;
        return -1;
    }
    if (count == 0) {
        return 0;
    }
    AcquireSRWLockExclusive(&pread_pwrite_lock);
    LARGE_INTEGER zero = { 0 };
    LARGE_INTEGER saved_pos = { 0 };
    if (!SetFilePointerEx(h, zero, &saved_pos, FILE_CURRENT)) {
        ReleaseSRWLockExclusive(&pread_pwrite_lock);
        errno = EIO;
        return -1;
    }
    DWORD bytes_to_read = (DWORD) (count > MAXDWORD ? MAXDWORD : count);
    OVERLAPPED ov;
    memset(&ov, 0, sizeof(ov));
    ov.Offset = (DWORD) ((uint64_t) offset & 0xFFFFFFFFu);
    ov.OffsetHigh = (DWORD) ((uint64_t) offset >> 32);
    DWORD bytes_read = 0;
    BOOL ok = ReadFile(h, buf, bytes_to_read, &bytes_read, &ov);
    DWORD err = ok ? 0 : GetLastError();
    (void) SetFilePointerEx(h, saved_pos, NULL, FILE_BEGIN);
    ReleaseSRWLockExclusive(&pread_pwrite_lock);
    if (!ok) {
        if (err == ERROR_HANDLE_EOF) {
            return 0;
        }
        switch (err) {
            case ERROR_ACCESS_DENIED:
                errno = EACCES;
                break;
            case ERROR_INVALID_HANDLE:
                errno = EBADF;
                break;
            default:
                errno = EIO;
                break;
        }
        return -1;
    }
    return (ssize_t) bytes_read;
}

ssize_t pwrite(int fd, const void *buf, size_t count, off_t offset)
{
    HANDLE h = (HANDLE) _get_osfhandle(fd);
    if (h == INVALID_HANDLE_VALUE) {
        errno = EBADF;
        return -1;
    }
    if (offset < 0) {
        errno = EINVAL;
        return -1;
    }
    if (count == 0) {
        return 0;
    }
    AcquireSRWLockExclusive(&pread_pwrite_lock);
    LARGE_INTEGER zero = { 0 };
    LARGE_INTEGER saved_pos = { 0 };
    if (!SetFilePointerEx(h, zero, &saved_pos, FILE_CURRENT)) {
        ReleaseSRWLockExclusive(&pread_pwrite_lock);
        errno = EIO;
        return -1;
    }
    DWORD bytes_to_write = (DWORD) (count > MAXDWORD ? MAXDWORD : count);
    OVERLAPPED ov;
    memset(&ov, 0, sizeof(ov));
    ov.Offset = (DWORD) ((uint64_t) offset & 0xFFFFFFFFu);
    ov.OffsetHigh = (DWORD) ((uint64_t) offset >> 32);
    DWORD bytes_written = 0;
    BOOL ok = WriteFile(h, buf, bytes_to_write, &bytes_written, &ov);
    DWORD err = ok ? 0 : GetLastError();
    (void) SetFilePointerEx(h, saved_pos, NULL, FILE_BEGIN);
    ReleaseSRWLockExclusive(&pread_pwrite_lock);
    if (!ok) {
        switch (err) {
            case ERROR_ACCESS_DENIED:
                errno = EACCES;
                break;
            case ERROR_INVALID_HANDLE:
                errno = EBADF;
                break;
            case ERROR_DISK_FULL:
                errno = ENOSPC;
                break;
            default:
                errno = EIO;
                break;
        }
        return -1;
    }
    return (ssize_t) bytes_written;
}

struct DIR
{
    HANDLE handle;
    WIN32_FIND_DATAA data;
    int first;
    struct dirent entry;
    char pattern[MAX_PATH + 4];
};

DIR *opendir(const char *name)
{
    if (name == NULL || name[0] == '\0') {
        errno = ENOENT;
        return NULL;
    }

    DIR *dir = calloc(1, sizeof(DIR));
    if (dir == NULL) {
        errno = ENOMEM;
        return NULL;
    }

    size_t nlen = strlen(name);
    if (nlen + 3 >= sizeof(dir->pattern)) {
        free(dir);
        errno = ENAMETOOLONG;
        return NULL;
    }
    memcpy(dir->pattern, name, nlen + 1);
    /* Ensure trailing separator before "*". */
    if (dir->pattern[nlen - 1] != '\\' && dir->pattern[nlen - 1] != '/') {
        dir->pattern[nlen] = '\\';
        dir->pattern[nlen + 1] = '\0';
        nlen++;
    }
    dir->pattern[nlen] = '*';
    dir->pattern[nlen + 1] = '\0';

    dir->handle = FindFirstFileA(dir->pattern, &dir->data);
    if (dir->handle == INVALID_HANDLE_VALUE) {
        DWORD err = GetLastError();
        free(dir);
        if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) {
            errno = ENOENT;
        } else if (err == ERROR_ACCESS_DENIED) {
            errno = EACCES;
        } else {
            errno = EINVAL;
        }
        return NULL;
    }
    dir->first = 1;
    return dir;
}

struct dirent *readdir(DIR *dirp)
{
    if (dirp == NULL || dirp->handle == INVALID_HANDLE_VALUE) {
        errno = EBADF;
        return NULL;
    }

    if (!dirp->first) {
        if (!FindNextFileA(dirp->handle, &dirp->data)) {
            return NULL;
        }
    }
    dirp->first = 0;

    dirp->entry.d_ino = 0;
    strncpy(dirp->entry.d_name, dirp->data.cFileName, sizeof(dirp->entry.d_name) - 1);
    dirp->entry.d_name[sizeof(dirp->entry.d_name) - 1] = '\0';
    return &dirp->entry;
}

int closedir(DIR *dirp)
{
    if (dirp == NULL) {
        errno = EBADF;
        return -1;
    }
    if (dirp->handle != INVALID_HANDLE_VALUE) {
        FindClose(dirp->handle);
        dirp->handle = INVALID_HANDLE_VALUE;
    }
    free(dirp);
    return 0;
}
