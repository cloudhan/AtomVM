/*
 * This file is part of AtomVM.
 *
 * Copyright 2026 AtomVM contributors
 *
 * SPDX-License-Identifier: Apache-2.0 OR LGPL-2.1-or-later
 */

/**
 * @file platform_process.c
 * @brief Unix posix_spawn/fork+execve backend for atomvm:subprocess/4.
 */

#include "platform_process.h"

#include <errno.h>
#include <stdlib.h>
#include <unistd.h>

#if HAVE_POSIX_SPAWN_CLOEXEC_DEFAULT
#include <spawn.h>
#endif

extern char **environ;

int platform_process_spawn(const char *path, char *const argv[], char *const envp[],
    int32_t *out_pid, int *out_stdout_fd)
{
    if (path == NULL || out_pid == NULL || out_stdout_fd == NULL) {
        return EINVAL;
    }

    char *const *child_env = (envp != NULL) ? envp : (char *const *) environ;

    int pstdout[2];
    if (pipe(pstdout) < 0) {
        return errno;
    }

    pid_t pid;
    int r = 0;

#if HAVE_POSIX_SPAWN_CLOEXEC_DEFAULT
    posix_spawn_file_actions_t file_actions;
    posix_spawnattr_t spawn_attrs;
    bool file_actions_inited = false;
    bool spawn_attrs_inited = false;
    do {
        if ((r = posix_spawn_file_actions_init(&file_actions)) != 0) {
            break;
        }
        file_actions_inited = true;
        if ((r = posix_spawn_file_actions_adddup2(&file_actions, pstdout[1], 1)) != 0) {
            break;
        }
        if ((r = posix_spawnattr_init(&spawn_attrs)) != 0) {
            break;
        }
        spawn_attrs_inited = true;
        if ((r = posix_spawnattr_setflags(&spawn_attrs, POSIX_SPAWN_CLOEXEC_DEFAULT)) != 0) {
            break;
        }
        if ((r = posix_spawn(&pid, path, &file_actions, &spawn_attrs, argv, child_env)) != 0) {
            break;
        }
    } while (0);
    if (spawn_attrs_inited) {
        posix_spawnattr_destroy(&spawn_attrs);
    }
    if (file_actions_inited) {
        posix_spawn_file_actions_destroy(&file_actions);
    }
    if (r != 0) {
        close(pstdout[0]);
        close(pstdout[1]);
        return r;
    }
#else
    r = fork();
    if (r < 0) {
        int err = errno;
        close(pstdout[0]);
        close(pstdout[1]);
        return err;
    }
    if (r == 0) {
        /* Child: close stdin; stdout becomes the pipe write end. */
        close(0);
        close(pstdout[0]);
        if (dup2(pstdout[1], 1) < 0) {
            _exit(1);
        }
#if HAVE_CLOSEFROM
        closefrom(2);
#else
        int maxfd = (int) sysconf(_SC_OPEN_MAX);
        for (int fd = 2; fd < maxfd; fd++) {
            close(fd);
        }
#endif
        execve(path, argv, child_env);
        _exit(1);
    }
    pid = r;
#endif

    close(pstdout[1]);
    *out_pid = (int32_t) pid;
    *out_stdout_fd = pstdout[0];
    return 0;
}
