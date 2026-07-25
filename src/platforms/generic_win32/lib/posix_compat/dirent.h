/*
 * This file is part of AtomVM.
 *
 * Copyright 2026 AtomVM contributors
 *
 * SPDX-License-Identifier: Apache-2.0 OR LGPL-2.1-or-later
 */

/**
 * @file dirent.h
 * @brief Minimal dirent for MSVC (FindFirstFile-backed).
 */

#ifndef AVM_WIN32_DIRENT_H_
#define AVM_WIN32_DIRENT_H_

#include <stddef.h>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif

struct dirent
{
    unsigned long d_ino; /* always 0 on Windows shim */
    char d_name[MAX_PATH];
};

typedef struct DIR DIR;

DIR *opendir(const char *name);
struct dirent *readdir(DIR *dirp);
int closedir(DIR *dirp);

#ifdef __cplusplus
}
#endif

#endif /* AVM_WIN32_DIRENT_H_ */
