/*
 * This file is part of AtomVM.
 *
 * Copyright 2026 AtomVM contributors
 *
 * SPDX-License-Identifier: Apache-2.0 OR LGPL-2.1-or-later
 */

/**
 * @file unistd.h
 * @brief Minimal POSIX unistd/fcntl surface for MSVC builds of posix_nifs.
 */

#ifndef AVM_WIN32_UNISTD_H_
#define AVM_WIN32_UNISTD_H_

#include <BaseTsd.h>
#include <direct.h>
#include <errno.h>
#include <fcntl.h>
#include <io.h>
#include <process.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/types.h>

#ifndef _SSIZE_T_DEFINED
typedef SSIZE_T ssize_t;
#define _SSIZE_T_DEFINED
#endif
#ifndef _OFF_T_DEFINED
typedef __int64 off_t;
#define _OFF_T_DEFINED
#endif
#ifndef _MODE_T_DEFINED
typedef unsigned short mode_t;
#define _MODE_T_DEFINED
#endif

#ifndef PATH_MAX
#define PATH_MAX _MAX_PATH
#endif

#ifndef O_NONBLOCK
#define O_NONBLOCK 0
#endif
#ifndef O_CLOEXEC
#define O_CLOEXEC 0
#endif
#ifndef O_NOCTTY
#define O_NOCTTY 0
#endif
#ifndef O_DIRECTORY
#define O_DIRECTORY 0
#endif
#ifndef O_NOFOLLOW
#define O_NOFOLLOW 0
#endif
#ifndef O_SYNC
#define O_SYNC 0
#endif
#ifndef O_DSYNC
#define O_DSYNC 0
#endif
#ifndef O_RSYNC
#define O_RSYNC 0
#endif

#ifndef STDIN_FILENO
#define STDIN_FILENO 0
#define STDOUT_FILENO 1
#define STDERR_FILENO 2
#endif

#ifndef SEEK_SET
#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2
#endif

/* Map CRT names used by posix_nifs.c */
#ifndef AVM_WIN32_POSIX_MAPPED
#define AVM_WIN32_POSIX_MAPPED
#define open _open
#define close _close
#define read _read
#define write _write
#define lseek _lseeki64
#define getcwd _getcwd
#define unlink _unlink
#define rmdir _rmdir
#define fstat _fstat64
#define stat _stat64
/* mkdir(path, mode) — ignore mode on Windows */
static inline int avm_win32_mkdir(const char *path, mode_t mode)
{
    (void) mode;
    return _mkdir(path);
}
#define mkdir avm_win32_mkdir
#endif

#ifdef __cplusplus
extern "C" {
#endif

int fsync(int fd);
int ftruncate(int fd, off_t length);
ssize_t pread(int fd, void *buf, size_t count, off_t offset);
ssize_t pwrite(int fd, const void *buf, size_t count, off_t offset);

#ifdef __cplusplus
}
#endif

#endif /* AVM_WIN32_UNISTD_H_ */
