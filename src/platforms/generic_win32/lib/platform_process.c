/*
 * This file is part of AtomVM.
 *
 * Copyright 2026 AtomVM contributors
 *
 * SPDX-License-Identifier: Apache-2.0 OR LGPL-2.1-or-later
 */

/**
 * @file platform_process.c
 * @brief Windows CreateProcess backend for atomvm:subprocess/4.
 */

#include "platform_process.h"

#include <errno.h>
#include <fcntl.h>
#include <io.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

/** @brief True if arg must be quoted for CreateProcess/cmd parsing. */
static bool arg_needs_quotes(const char *arg)
{
    if (arg[0] == '\0') {
        return true;
    }
    for (const char *p = arg; *p; p++) {
        unsigned char c = (unsigned char) *p;
        if (c <= ' ' || c == '"') {
            return true;
        }
    }
    return false;
}

static size_t encoded_arg_len(const char *arg)
{
    if (!arg_needs_quotes(arg)) {
        return strlen(arg);
    }
    size_t n = 2; /* surrounding quotes */
    for (const char *p = arg; *p; p++) {
        if (*p == '"') {
            n += 2; /* \" */
        } else {
            n += 1;
        }
    }
    return n;
}

static char *append_encoded_arg(char *dst, const char *arg)
{
    if (!arg_needs_quotes(arg)) {
        size_t n = strlen(arg);
        memcpy(dst, arg, n);
        return dst + n;
    }
    *dst++ = '"';
    for (const char *p = arg; *p; p++) {
        if (*p == '"') {
            *dst++ = '\\';
            *dst++ = '"';
        } else {
            *dst++ = *p;
        }
    }
    *dst++ = '"';
    return dst;
}

/**
 * @brief Build CreateProcess command line: path [argv[1]...]
 * @details Do not quote tokens like /c — cmd.exe rejects "/c".
 */
static char *build_cmdline(const char *path, char *const argv[])
{
    size_t total = encoded_arg_len(path) + 1;
    if (argv != NULL) {
        for (int i = 1; argv[i] != NULL; i++) {
            total += 1 + encoded_arg_len(argv[i]);
        }
    }
    char *buf = malloc(total);
    if (buf == NULL) {
        return NULL;
    }
    char *w = append_encoded_arg(buf, path);
    if (argv != NULL) {
        for (int i = 1; argv[i] != NULL; i++) {
            *w++ = ' ';
            w = append_encoded_arg(w, argv[i]);
        }
    }
    *w = '\0';
    return buf;
}

/** @brief Double-NUL env block from "KEY=VAL" vector, or NULL if envp is NULL. */
static char *build_env_block(char *const envp[])
{
    if (envp == NULL) {
        return NULL;
    }
    size_t total = 1;
    for (int i = 0; envp[i] != NULL; i++) {
        total += strlen(envp[i]) + 1;
    }
    char *block = malloc(total);
    if (block == NULL) {
        return NULL;
    }
    char *w = block;
    for (int i = 0; envp[i] != NULL; i++) {
        size_t n = strlen(envp[i]);
        memcpy(w, envp[i], n + 1);
        w += n + 1;
    }
    *w = '\0';
    return block;
}

int platform_process_spawn(const char *path, char *const argv[], char *const envp[],
    int32_t *out_pid, int *out_stdout_fd)
{
    if (path == NULL || out_pid == NULL || out_stdout_fd == NULL) {
        return EINVAL;
    }

    char *cmdline = build_cmdline(path, argv);
    if (cmdline == NULL) {
        return ENOMEM;
    }
    char *env_block = build_env_block(envp);
    if (envp != NULL && env_block == NULL) {
        free(cmdline);
        return ENOMEM;
    }

    SECURITY_ATTRIBUTES sa;
    memset(&sa, 0, sizeof(sa));
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE rd = NULL;
    HANDLE wr = NULL;
    if (!CreatePipe(&rd, &wr, &sa, 0)) {
        free(cmdline);
        free(env_block);
        return EIO;
    }
    /* Parent keeps read end private. */
    if (!SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0)) {
        CloseHandle(rd);
        CloseHandle(wr);
        free(cmdline);
        free(env_block);
        return EIO;
    }

    STARTUPINFOA si;
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    si.hStdOutput = wr;
    si.hStdError = wr;

    PROCESS_INFORMATION pi;
    memset(&pi, 0, sizeof(pi));

    DWORD flags = CREATE_NO_WINDOW;
    BOOL ok = CreateProcessA(
        path, cmdline, NULL, NULL, TRUE, flags, env_block, NULL, &si, &pi);

    /* Parent no longer needs the write end. */
    CloseHandle(wr);
    free(cmdline);
    free(env_block);

    if (!ok) {
        CloseHandle(rd);
        DWORD err = GetLastError();
        if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) {
            return ENOENT;
        }
        if (err == ERROR_ACCESS_DENIED) {
            return EACCES;
        }
        return EIO;
    }

    CloseHandle(pi.hThread);

    int fd = _open_osfhandle((intptr_t) rd, _O_RDONLY | _O_BINARY);
    if (fd < 0) {
        CloseHandle(rd);
        TerminateProcess(pi.hProcess, 1);
        CloseHandle(pi.hProcess);
        return EIO;
    }
    /* rd ownership transferred to CRT fd. */

    *out_pid = (int32_t) pi.dwProcessId;
    *out_stdout_fd = fd;
    CloseHandle(pi.hProcess);
    return 0;
}
