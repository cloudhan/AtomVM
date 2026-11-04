/*
 * This file is part of AtomVM.
 *
 * Copyright 2026 AtomVM contributors
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *    http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 *
 * SPDX-License-Identifier: Apache-2.0 OR LGPL-2.1-or-later
 */

#include "otp_socket_platform.h"

#include <stdint.h>
#include <stdlib.h>

static int map_wsa_to_errno(int wsa)
{
    switch (wsa) {
        case 0:
            return 0;
        case WSAEINTR:
            return EINTR;
        case WSAEBADF:
            return EBADF;
        case WSAEACCES:
            return EACCES;
        case WSAEFAULT:
            return EFAULT;
        case WSAEINVAL:
            return EINVAL;
        case WSAEMFILE:
            return EMFILE;
        case WSAEWOULDBLOCK:
            return EWOULDBLOCK;
        case WSAEINPROGRESS:
            return EINPROGRESS;
        case WSAEOPNOTSUPP:
            return EOPNOTSUPP;
        case WSAEPROTOTYPE:
            return EPROTOTYPE;
        case WSAENOTCONN:
            return ENOTCONN;
        case WSAECONNRESET:
            return ECONNRESET;
        case WSAECONNABORTED:
            return ECONNABORTED;
        case WSAETIMEDOUT:
            return ETIMEDOUT;
        case WSAECONNREFUSED:
            return ECONNREFUSED;
        case WSAEADDRINUSE:
            return EADDRINUSE;
        case WSAENOPROTOOPT:
#ifdef ENOPROTOOPT
            return ENOPROTOOPT;
#else
            return EOPNOTSUPP;
#endif
        case WSAEMSGSIZE:
            return EMSGSIZE;
        case WSAEAFNOSUPPORT:
#ifdef EAFNOSUPPORT
            return EAFNOSUPPORT;
#else
            return EOPNOTSUPP;
#endif
        default:
            /* Fall back to CRT errno if set, else raw WSA code as int reason. */
            return errno ? errno : wsa;
    }
}

static void capture_wsa_error(void)
{
    int wsa = WSAGetLastError();
    if (wsa != 0) {
        errno = map_wsa_to_errno(wsa);
        WSASetLastError(0);
    }
}

static BOOL CALLBACK do_init_wsa(PINIT_ONCE InitOnce, PVOID Parameter, PVOID *Context)
{
    (void) InitOnce;
    (void) Parameter;
    (void) Context;
    WSADATA wsa_data;
    int rc = WSAStartup(MAKEWORD(2, 2), &wsa_data);
    if (rc != 0) {
        fprintf(stderr, "WSAStartup failed: %d\n", rc);
        abort();
    }
    return TRUE;
}

void otp_socket_platform_init(void)
{
    static INIT_ONCE init_once = INIT_ONCE_STATIC_INIT;
    InitOnceExecuteOnce(&init_once, do_init_wsa, NULL, NULL);
}

bool otp_socket_platform_supports_peek(void)
{
    /* Linux allows MSG_PEEK with a NULL buffer to size the read; Winsock does not. */
    return false;
}

int otp_socket_os_close(int fd)
{
    int r = closesocket((SOCKET) (uintptr_t) fd);
    if (r == SOCKET_ERROR) {
        capture_wsa_error();
        return -1;
    }
    return 0;
}

int otp_socket_os_set_nonblock(int fd)
{
    u_long mode = 1;
    int r = ioctlsocket((SOCKET) (uintptr_t) fd, FIONBIO, &mode);
    if (r == SOCKET_ERROR) {
        capture_wsa_error();
        return -1;
    }
    return 0;
}

void otp_socket_os_capture_error(void)
{
    capture_wsa_error();
}

int otp_socket_os_errno(void)
{
    int wsa = WSAGetLastError();
    if (wsa != 0) {
        errno = map_wsa_to_errno(wsa);
        WSASetLastError(0);
        return errno;
    }
    return errno;
}
