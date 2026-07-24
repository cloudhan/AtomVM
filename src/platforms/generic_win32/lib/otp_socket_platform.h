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

#ifndef __OTP_SOCKET_PLATFORM_H__
#define __OTP_SOCKET_PLATFORM_H__

/*
 * Thin OS shim for the portable OTP_SOCKET_BSD path in libAtomVM/otp_socket.c.
 *
 * Windows does not get a second copy of otp_socket NIFs. Instead this header
 * supplies Winsock2 includes, SHUT_* aliases, and a few helpers so otp_socket.c
 * stays free of hard-coded _WIN32 call-site ifdefs for close/nonblock/errno.
 */

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>

#include <errno.h>
#include <basetsd.h>
#include <stdbool.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

/* MSVC / Windows SDK have no POSIX ssize_t; use SSIZE_T (signed size). */
#ifndef _SSIZE_T_DEFINED
typedef SSIZE_T ssize_t;
#define _SSIZE_T_DEFINED
#endif

/* POSIX SHUT_* names used by otp_socket.c (Winsock uses SD_*). */
#ifndef SHUT_RD
#define SHUT_RD SD_RECEIVE
#endif
#ifndef SHUT_WR
#define SHUT_WR SD_SEND
#endif
#ifndef SHUT_RDWR
#define SHUT_RDWR SD_BOTH
#endif

/* MSG_NOSIGNAL is not a Winsock flag; ignore for send paths that pass it. */
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

#define AVM_LOGD(tag, format, ...) \
    ;

#define AVM_LOGI(tag, format, ...) \
    fprintf(stderr, "I %s: " format " (%s:%i)\n", tag, ##__VA_ARGS__, __FILE__, __LINE__);

#define AVM_LOGW(tag, format, ...) \
    fprintf(stderr, "W %s: " format " (%s:%i)\n", tag, ##__VA_ARGS__, __FILE__, __LINE__);

#define AVM_LOGE(tag, format, ...) \
    fprintf(stderr, "E %s: " format " (%s:%i)\n", tag, ##__VA_ARGS__, __FILE__, __LINE__);

bool otp_socket_platform_supports_peek(void);

/**
 * @brief Initialize Winsock (WSAStartup). Idempotent.
 */
void otp_socket_platform_init(void);

/**
 * @brief Close a socket fd stored as int (SOCKET cast). Maps WSA error to errno.
 */
int otp_socket_os_close(int fd);

/**
 * @brief Set non-blocking mode (ioctlsocket FIONBIO). Maps WSA error to errno.
 */
int otp_socket_os_set_nonblock(int fd);

/**
 * @brief Last socket error as a CRT/POSIX-style errno for posix_errno_to_term.
 * @details Call immediately after a failed Winsock API (no intervening Winsock calls).
 */
int otp_socket_os_errno(void);

/**
 * @brief Capture WSAGetLastError into a value usable as otp_socket_os_errno().
 * @details otp_socket.c uses this after operations that do not go through the
 * helpers above (bind, connect, send, …).
 */
void otp_socket_os_capture_error(void);

/**
 * @brief True if err is would-block / eagain (MSVC: EAGAIN!=EWOULDBLOCK).
 */
static inline bool otp_socket_os_is_would_block(int err)
{
#if defined(EWOULDBLOCK) && (EWOULDBLOCK != EAGAIN)
    return err == EAGAIN || err == EWOULDBLOCK;
#else
    return err == EAGAIN;
#endif
}

#ifdef __cplusplus
}
#endif

#endif
