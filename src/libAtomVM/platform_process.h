/*
 * This file is part of AtomVM.
 *
 * Copyright 2026 AtomVM contributors
 *
 * SPDX-License-Identifier: Apache-2.0 OR LGPL-2.1-or-later
 */

/**
 * @file platform_process.h
 * @brief Platform process spawn (atomvm:subprocess/4 backend).
 *
 * @details Not a POSIX execve shim. Each host implements spawn with a
 * stdout pipe using native APIs (fork/exec, CreateProcess, …).
 */

#ifndef _PLATFORM_PROCESS_H_
#define _PLATFORM_PROCESS_H_

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Spawn @p path with @p argv, optionally replacing the environment.
 *
 * @param path executable path (platform path conventions)
 * @param argv NULL-terminated argument vector; argv[0] is the process name
 * @param envp NULL-terminated list of "KEY=VAL" strings, or NULL to inherit
 * @param out_pid set to OS process id on success
 * @param out_stdout_fd set to a readable fd for the child's stdout on success
 * @return 0 on success; positive errno-style code on failure
 */
int platform_process_spawn(const char *path, char *const argv[], char *const envp[],
    int32_t *out_pid, int *out_stdout_fd);

#ifdef __cplusplus
}
#endif

#endif /* _PLATFORM_PROCESS_H_ */
