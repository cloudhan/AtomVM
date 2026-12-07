/*
 * This file is part of AtomVM.
 *
 * Copyright 2018 Davide Bettio <davide@uninstall.it>
 * Copyright 2019 Fred Dushin <fred@dushin.net>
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

#include "socket_driver.h"
#include "atom.h"
#include "context.h"
#include "defaultatoms.h"
#include "globalcontext.h"
#include "inet.h"
#include "interop.h"
#include "mailbox.h"
#include "otp_socket_platform.h"
#include "port.h"
#include "term.h"
#include "utils.h"
#include "win32_sys.h"
#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "platform_defaultatoms.h"
#include "scheduler.h"
#include "sys.h"
#include <errno.h>
#include <mswsock.h>

// #define ENABLE_TRACE
#include "trace.h"

/* Map Winsock failures into errno for port_create_sys_error_tuple. */
static void win32_sock_error(void)
{
    otp_socket_os_capture_error();
}

static int win32_sock_open(int domain, int type, int protocol)
{
    SOCKET s = socket(domain, type, protocol);
    if (s == INVALID_SOCKET) {
        win32_sock_error();
        return -1;
    }
    return (int) s;
}


#define BUFSIZE 128

typedef struct SocketDriverData
{
    int sockfd;
    /** AF_INET or AF_INET6 */
    int domain;
    term proto;
    uint16_t port;
    term controlling_process;
    bool binary;
    bool active;
    size_t buffer;
    /* IOCP ops only — never combine with EventListener on the same SOCKET. */
    struct Win32IocpOp *passive_op;
    struct Win32IocpOp *active_op; /* TCP/UDP active continuous recv */
} SocketDriverData;

// clang-format off
// TODO define in defaultatoms
const char *const send_a = "\x4" "send";
const char *const sendto_a = "\x6" "sendto";
const char *const init_a = "\x4" "init";
const char *const bind_a = "\x4" "bind";
const char *const recvfrom_a = "\x8" "recvfrom";
const char *const recv_a = "\x4" "recv";
const char *const close_a = "\x5" "close";
const char *const closed_a = "\x6" "closed";
const char *const get_port_a = "\x8" "get_port";
const char *const accept_a = "\x6" "accept";
const char *const sockname_a = "\x8" "sockname";
const char *const peername_a = "\x8" "peername";
const char *const controlling_process_a = "\x13" "controlling_process";
const char *const not_owner_a = "\x9" "not_owner";

const char *const close_internal = "\x14" "$atomvm_socket_close";
// clang-format on

static const char *gen_tcp_moniker_atom = ATOM_STR("\xC", "$avm_gen_tcp");
static const char *native_tcp_module_atom = ATOM_STR("\xC", "gen_tcp_inet");
static const char *gen_udp_moniker_atom = ATOM_STR("\xC", "$avm_gen_udp");
static const char *native_udp_module_atom = ATOM_STR("\xC", "gen_udp_inet");

static bool arm_active_recv(Context *ctx, bool is_recvfrom);
static inline bool arm_active_tcp_recv(Context *ctx)
{
    return arm_active_recv(ctx, false);
}
static inline bool arm_active_udp_recv(Context *ctx)
{
    return arm_active_recv(ctx, true);
}
static NativeHandlerResult socket_consume_mailbox(Context *ctx);

static inline term create_socket_wrapper(term pid, const char *moniker_atom, const char *module_atom, Heap *heap, GlobalContext *global)
{
    term tuple = term_alloc_tuple(3, heap);
    term_put_tuple_element(tuple, 0, globalcontext_make_atom(global, moniker_atom));
    term_put_tuple_element(tuple, 1, pid);
    term_put_tuple_element(tuple, 2, globalcontext_make_atom(global, module_atom));

    return tuple;
}

static inline term create_tcp_socket_wrapper(term pid, Heap *heap, GlobalContext *global)
{
    return create_socket_wrapper(pid, gen_tcp_moniker_atom, native_tcp_module_atom, heap, global);
}

static inline term create_udp_socket_wrapper(term pid, Heap *heap, GlobalContext *global)
{
    return create_socket_wrapper(pid, gen_udp_moniker_atom, native_udp_module_atom, heap, global);
}

uint32_t socket_tuple_to_addr(term addr_tuple)
{
    return ((term_to_int32(term_get_tuple_element(addr_tuple, 0)) & 0xFF) << 24)
        | ((term_to_int32(term_get_tuple_element(addr_tuple, 1)) & 0xFF) << 16)
        | ((term_to_int32(term_get_tuple_element(addr_tuple, 2)) & 0xFF) << 8)
        | (term_to_int32(term_get_tuple_element(addr_tuple, 3)) & 0xFF);
}

term socket_ctx_tuple_from_addr(Context *ctx, uint32_t addr)
{
    term terms[4];
    terms[0] = term_from_int11((addr >> 24) & 0xFF);
    terms[1] = term_from_int11((addr >> 16) & 0xFF);
    terms[2] = term_from_int11((addr >> 8) & 0xFF);
    terms[3] = term_from_int11(addr & 0xFF);

    return port_create_tuple_n(ctx, 4, terms);
}

term socket_heap_tuple_from_addr(Heap *heap, uint32_t addr)
{
    term terms[4];
    terms[0] = term_from_int11((addr >> 24) & 0xFF);
    terms[1] = term_from_int11((addr >> 16) & 0xFF);
    terms[2] = term_from_int11((addr >> 8) & 0xFF);
    terms[3] = term_from_int11(addr & 0xFF);

    return port_heap_create_tuple_n(heap, 4, terms);
}

/**
 * @brief Decode WSARecvFrom peer into gen_udp address terms.
 * @details Honors ss_family: IPv4 → 4-tuple, IPv6 → 8-tuple (v4-mapped still IPv4).
 * Requires free heap for INET_ADDR6_TUPLE_SIZE.
 */
static void socket_peer_from_sockaddr(
    const struct sockaddr_storage *ss, int addr_len, Heap *heap, term *out_addr, term *out_port)
{
    uint16_t port = 0;
    term addr = term_invalid_term();

    /* Windows uses ADDRESS_FAMILY (u_short); POSIX has sa_family_t. */
    if (ss != NULL && addr_len >= (int) sizeof(ss->ss_family)) {
        if (ss->ss_family == AF_INET && addr_len >= (int) sizeof(struct sockaddr_in)) {
            const struct sockaddr_in *sin = (const struct sockaddr_in *) ss;
            addr = inet_make_addr4(ntohl(sin->sin_addr.s_addr), heap);
            port = ntohs(sin->sin_port);
        } else if (ss->ss_family == AF_INET6 && addr_len >= (int) sizeof(struct sockaddr_in6)) {
            const struct sockaddr_in6 *sin6 = (const struct sockaddr_in6 *) ss;
            port = ntohs(sin6->sin6_port);
            if (IN6_IS_ADDR_V4MAPPED(&sin6->sin6_addr)) {
                const unsigned char *b = sin6->sin6_addr.s6_addr;
                uint32_t host = ((uint32_t) b[12] << 24) | ((uint32_t) b[13] << 16)
                    | ((uint32_t) b[14] << 8) | (uint32_t) b[15];
                addr = inet_make_addr4(host, heap);
            } else {
                addr = inet_make_addr6(sin6->sin6_addr.s6_addr, heap);
            }
        }
    }
    if (term_is_invalid_term(addr)) {
        addr = inet_make_addr4(0, heap);
    }

    *out_addr = addr;
    *out_port = term_from_int28(port);
}

/**
 * @brief Fill sockaddr_storage for bind/sendto from address term + domain.
 */
static bool socket_term_to_sockaddr(
    term address, uint16_t port, int domain, struct sockaddr_storage *ss, int *addr_len)
{
    memset(ss, 0, sizeof(*ss));
    if (domain == AF_INET6) {
        struct sockaddr_in6 *sin6 = (struct sockaddr_in6 *) ss;
        sin6->sin6_family = AF_INET6;
        sin6->sin6_port = htons(port);
        if (address == UNDEFINED_ATOM) {
            sin6->sin6_addr = in6addr_any;
        } else if (term_is_tuple(address) && term_get_tuple_arity(address) == 8) {
            uint8_t bytes[16];
            if (!inet_addr6_to_bytes(address, bytes)) {
                return false;
            }
            memcpy(&sin6->sin6_addr, bytes, 16);
        } else {
            return false;
        }
        *addr_len = (int) sizeof(struct sockaddr_in6);
        return true;
    }

    struct sockaddr_in *sin = (struct sockaddr_in *) ss;
    sin->sin_family = AF_INET;
    sin->sin_port = htons(port);
    if (address == UNDEFINED_ATOM) {
        sin->sin_addr.s_addr = htonl(INADDR_ANY);
    } else if (term_is_tuple(address) && term_get_tuple_arity(address) == 4) {
        sin->sin_addr.s_addr = htonl(socket_tuple_to_addr(address));
    } else {
        return false;
    }
    *addr_len = (int) sizeof(struct sockaddr_in);
    return true;
}

term socket_create_packet_term(const char *buf, ssize_t len, int is_binary, Heap *heap, GlobalContext *glb)
{
    if (is_binary) {
        return term_from_literal_binary((void *) buf, len, heap, glb);
    } else {
        return term_from_string((const uint8_t *) buf, len, heap);
    }
}

void *socket_driver_create_data(void)
{
    struct SocketDriverData *data = calloc(1, sizeof(struct SocketDriverData));
    data->sockfd = -1;
    data->domain = AF_INET;
    data->proto = term_invalid_term();
    data->port = 0;
    data->controlling_process = term_invalid_term();
    data->binary = false;
    data->active = true;
    data->buffer = 512;
    data->passive_op = NULL;
    data->active_op = NULL;
    return (void *) data;
}

void socket_driver_delete_data(void *data)
{
    free(data);
}

static term do_bind(Context *ctx, term address, term port)
{
    SocketDriverData *socket_data = (SocketDriverData *) ctx->platform_data;
    struct sockaddr_storage serveraddr;
    int address_len = 0;
    avm_int_t p = term_to_int(port);
    if (!socket_term_to_sockaddr(address, (uint16_t) p, socket_data->domain, &serveraddr, &address_len)) {
        return port_create_error_tuple(ctx, BADARG_ATOM);
    }
    if (bind((SOCKET) (uintptr_t) socket_data->sockfd, (struct sockaddr *) &serveraddr, address_len) == SOCKET_ERROR) {
        win32_sock_error();
        return port_create_sys_error_tuple(ctx, BIND_ATOM, errno);
    } else {
        TRACE("socket_driver|do_bind: bound to %ld\n", p);
        socklen_t gsn_len = sizeof(serveraddr);
        if (getsockname((SOCKET) (uintptr_t) socket_data->sockfd, (struct sockaddr *) &serveraddr, &gsn_len) == SOCKET_ERROR) {
            win32_sock_error();
            return port_create_sys_error_tuple(ctx, GETSOCKNAME_ATOM, errno);
        } else {
            if (serveraddr.ss_family == AF_INET6) {
                socket_data->port = ntohs(((struct sockaddr_in6 *) &serveraddr)->sin6_port);
            } else {
                socket_data->port = ntohs(((struct sockaddr_in *) &serveraddr)->sin_port);
            }
            return OK_ATOM;
        }
    }
}

static term init_udp_socket(Context *ctx, SocketDriverData *socket_data, term params)
{
    GlobalContext *glb = ctx->global;

    int sockfd = win32_sock_open(socket_data->domain, SOCK_DGRAM, 0);
    if (sockfd == -1) {
        return port_create_sys_error_tuple(ctx, SOCKET_ATOM, errno);
    }
    socket_data->sockfd = sockfd;
    if (otp_socket_os_set_nonblock(socket_data->sockfd) == -1) {
        otp_socket_os_close(sockfd);
        return port_create_sys_error_tuple(ctx, FCNTL_ATOM, errno);
    }
    term address = interop_proplist_get_value_default(params, ADDRESS_ATOM, UNDEFINED_ATOM);
    term port = interop_proplist_get_value(params, PORT_ATOM);
    term ret = do_bind(ctx, address, port);
    if (ret != OK_ATOM) {
        otp_socket_os_close(sockfd);
        socket_data->sockfd = -1;
    } else if (socket_data->active) {
        /* Active UDP: IOCP completion plane (not EventListener/WSAPoll). */
        if (!arm_active_udp_recv(ctx)) {
            otp_socket_os_close(sockfd);
            socket_data->sockfd = -1;
            return port_create_error_tuple(ctx, ERROR_ATOM);
        }
    }
    UNUSED(glb);
    return ret;
}

/**
 * @brief Load ConnectEx once (SMP-safe: Interlocked state machine).
 */
static LPFN_CONNECTEX win32_get_connectex(SOCKET s)
{
    static volatile LONG state = 0; /* 0=init, 1=loading, 2=ready */
    static LPFN_CONNECTEX fn = NULL;

    LONG st = InterlockedCompareExchange(&state, 1, 0);
    if (st == 2) {
        return fn;
    }
    if (st == 1) {
        while (InterlockedCompareExchange(&state, 2, 2) != 2) {
            SwitchToThread();
        }
        return fn;
    }

    GUID guid = WSAID_CONNECTEX;
    DWORD bytes = 0;
    LPFN_CONNECTEX loaded = NULL;
    if (WSAIoctl(s, SIO_GET_EXTENSION_FUNCTION_POINTER, &guid, sizeof(guid), &loaded,
            sizeof(loaded), &bytes, NULL, NULL)
        == SOCKET_ERROR) {
        loaded = NULL;
    }
    fn = loaded;
    InterlockedExchange(&state, 2);
    return fn;
}

/**
 * @brief Worker: getaddrinfo off the scheduler; post Win32IocpOpDriverDns to IOCP.
 * @details Does not free @p op. Soft-cancel is observed when the completion is drained.
 */
static DWORD WINAPI win32_dns_resolve_worker(LPVOID param)
{
    struct Win32IocpOp *op = (struct Win32IocpOp *) param;
    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    /* domain was stored in flags for the DNS worker (AF_INET / AF_INET6). */
    hints.ai_family = (op->flags == AF_INET6) ? AF_INET6 : AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;

    struct addrinfo *server_info = NULL;
    int status = getaddrinfo(op->buf, op->dns_service, &hints, &server_info);
    op->dns_status = status;
    op->addr_len = 0;
    if (status == 0 && server_info != NULL) {
        size_t alen = server_info->ai_addrlen;
        if (alen > sizeof(op->addr)) {
            alen = sizeof(op->addr);
        }
        memcpy(&op->addr, server_info->ai_addr, alen);
        op->addr_len = (int) alen;
    }
    if (server_info != NULL) {
        freeaddrinfo(server_info);
    }

    GlobalContext *glb = op->dns_glb;
    struct GenericWin32PlatformData *platform = glb->platform_data;
    /* Custom completion packet; OVERLAPPED was never used for real I/O yet. */
    if (!PostQueuedCompletionStatus(platform->iocp, 0, 0, &op->overlapped)) {
        /* Last resort: still try to wake the hub so the op is not lost forever. */
        TRACE("socket_driver: DNS PQCS failed err=%lu\n", (unsigned long) GetLastError());
    }
    return 0;
}

/**
 * @brief Start async DNS then ConnectEx. On success, reply is deferred.
 * @return true if DNS/connect is in flight (caller must not port_send_reply);
 *         false if an error reply was already sent.
 */
static bool start_client_tcp_connect(Context *ctx, term pid, term ref, term params)
{
    GlobalContext *glb = ctx->global;
    SocketDriverData *socket_data = (SocketDriverData *) ctx->platform_data;

    term address = interop_proplist_get_value(params, ADDRESS_ATOM);
    term port = interop_proplist_get_value(params, PORT_ATOM);
    if (!term_is_list(address) || !term_is_integer(port)) {
        port_ensure_available(ctx, 12);
        port_send_reply(ctx, pid, ref, port_create_error_tuple(ctx, BADARG_ATOM));
        return false;
    }

    int sockfd = win32_sock_open(socket_data->domain, SOCK_STREAM, 0);
    if (sockfd == -1) {
        port_ensure_available(ctx, 12);
        port_send_reply(ctx, pid, ref, port_create_sys_error_tuple(ctx, SOCKET_ATOM, errno));
        return false;
    }
    SOCKET s = (SOCKET) (uintptr_t) sockfd;

    /* ConnectEx requires a bound socket (prepared before DNS completes). */
    struct sockaddr_storage local;
    int local_len = 0;
    if (!socket_term_to_sockaddr(UNDEFINED_ATOM, 0, socket_data->domain, &local, &local_len)) {
        otp_socket_os_close(sockfd);
        port_ensure_available(ctx, 12);
        port_send_reply(ctx, pid, ref, port_create_error_tuple(ctx, BADARG_ATOM));
        return false;
    }
    if (bind(s, (struct sockaddr *) &local, local_len) == SOCKET_ERROR) {
        win32_sock_error();
        otp_socket_os_close(sockfd);
        port_ensure_available(ctx, 12);
        port_send_reply(ctx, pid, ref, port_create_sys_error_tuple(ctx, BIND_ATOM, errno));
        return false;
    }

    if (win32_get_connectex(s) == NULL) {
        otp_socket_os_close(sockfd);
        port_ensure_available(ctx, 12);
        port_send_reply(ctx, pid, ref, port_create_error_tuple(ctx, ERROR_ATOM));
        return false;
    }

    if (!win32_iocp_associate_socket(glb, s)) {
        otp_socket_os_close(sockfd);
        port_ensure_available(ctx, 12);
        port_send_reply(ctx, pid, ref, port_create_error_tuple(ctx, ERROR_ATOM));
        return false;
    }

    int ok_str;
    char *addr_str = interop_term_to_string(address, &ok_str);
    if (!ok_str) {
        otp_socket_os_close(sockfd);
        win32_iocp_forget_socket(glb, s);
        port_ensure_available(ctx, 12);
        port_send_reply(ctx, pid, ref, port_create_error_tuple(ctx, BADARG_ATOM));
        return false;
    }

    struct Win32IocpOp *op = win32_iocp_op_alloc(Win32IocpOpDriverDns);
    if (IS_NULL_PTR(op)) {
        free(addr_str);
        otp_socket_os_close(sockfd);
        win32_iocp_forget_socket(glb, s);
        fprintf(stderr, "Failed to allocate memory: %s:%i.\n", __FILE__, __LINE__);
        AVM_ABORT();
    }
    op->buf = addr_str; /* owned by op until DNS complete frees it */
    op->buf_len = (DWORD) (strlen(addr_str) + 1);
    snprintf(op->dns_service, sizeof(op->dns_service), "%u", (unsigned) term_to_int(port));
    op->dns_glb = glb;
    op->dns_status = 0;
    op->process_id = ctx->process_id;
    op->socket = s;
    op->active = socket_data->active;
    op->binary = socket_data->binary;
    op->buffer_pref = socket_data->buffer;
    op->reply_pid = term_to_local_process_id(pid);
    op->ref_ticks = term_to_ref_ticks(ref);
    op->req_length = 0;
    /* Stash AF_* for DNS worker (not a WSARecv flags field for this op kind). */
    op->flags = (DWORD) socket_data->domain;
    op->addr_len = 0;

    socket_data->sockfd = sockfd;
    win32_iocp_op_track(glb, op);
    socket_data->passive_op = op; /* exclusive with recv/accept wait */

    TRACE("socket_driver:start_connect: async DNS %s:%s fd=%i domain=%i\n", addr_str, op->dns_service,
        sockfd, socket_data->domain);

    if (!QueueUserWorkItem(win32_dns_resolve_worker, op, WT_EXECUTEDEFAULT)) {
        list_remove(&op->list_head);
        socket_data->passive_op = NULL;
        win32_iocp_op_free(op);
        otp_socket_os_close(sockfd);
        win32_iocp_forget_socket(glb, s);
        socket_data->sockfd = -1;
        port_ensure_available(ctx, 12);
        port_send_reply(ctx, pid, ref, port_create_error_tuple(ctx, ERROR_ATOM));
        return false;
    }
    return true;
}

static term do_listen(SocketDriverData *socket_data, Context *ctx, term params)
{
    term backlog = interop_proplist_get_value(params, BACKLOG_ATOM);
    if (!term_is_integer(backlog)) {
        return port_create_error_tuple(ctx, BADARG_ATOM);
    }
    int status = listen((SOCKET) (uintptr_t) socket_data->sockfd, term_to_int(backlog));
    if (status == SOCKET_ERROR) {
        win32_sock_error();
        return port_create_sys_error_tuple(ctx, LISTEN_ATOM, errno);
    } else {
        return OK_ATOM;
    }
}

static term init_server_tcp_socket(Context *ctx, SocketDriverData *socket_data, term params)
{
    int sockfd = win32_sock_open(socket_data->domain, SOCK_STREAM, 0);
    if (sockfd == -1) {
        return port_create_sys_error_tuple(ctx, SOCKET_ATOM, errno);
    }
    socket_data->sockfd = sockfd;

    //
    // set socket options:
    //      reuse-address
    //      disable linger
    //
    int flag = 1;
    setsockopt((SOCKET) (uintptr_t) sockfd, SOL_SOCKET, SO_REUSEADDR, (char *) &flag, sizeof(int));
    struct linger sl;
    sl.l_onoff = 1;
    sl.l_linger = 0;
    setsockopt((SOCKET) (uintptr_t) sockfd, SOL_SOCKET, SO_LINGER, (char *) &sl, sizeof(sl));

    if (otp_socket_os_set_nonblock(socket_data->sockfd) == -1) {
        otp_socket_os_close(sockfd);
        return port_create_sys_error_tuple(ctx, FCNTL_ATOM, errno);
    }
    term address = interop_proplist_get_value_default(params, ADDRESS_ATOM, UNDEFINED_ATOM);
    term port = interop_proplist_get_value(params, PORT_ATOM);
    term ret = do_bind(ctx, address, port);
    if (ret != OK_ATOM) {
        otp_socket_os_close(sockfd);
    } else {
        ret = do_listen(socket_data, ctx, params);
        if (ret != OK_ATOM) {
            otp_socket_os_close(sockfd);
        } else {
            TRACE("socket_driver|init_server_tcp_socket: listening on port %u\n", (unsigned) term_to_int(port));
        }
    }
    return ret;
}

static Context *create_accepting_socket(GlobalContext *glb, SocketDriverData *new_socket_data)
{
    Context *new_ctx = context_new(glb);
    new_ctx->native_handler = socket_consume_mailbox;
    new_ctx->platform_data = new_socket_data;
    return new_ctx;
}

/**
 * @brief Parse common socket open options into SocketDriverData.
 * @return OK_ATOM or an error tuple (caller sends reply).
 */
static term socket_driver_parse_common_params(Context *ctx, term params)
{
    SocketDriverData *socket_data = (SocketDriverData *) ctx->platform_data;
    if (!term_is_list(params)) {
        return port_create_error_tuple(ctx, BADARG_ATOM);
    }
    term proto = interop_proplist_get_value(params, PROTO_ATOM);
    if (term_is_nil(proto)) {
        return port_create_error_tuple(ctx, BADARG_ATOM);
    }
    socket_data->proto = proto;

    term domain_term = interop_proplist_get_value_default(params, DOMAIN_ATOM, INET_ATOM);
    enum inet_domain domain = inet_atom_to_domain(domain_term, ctx->global);
    if (domain == Inet6Domain) {
        socket_data->domain = AF_INET6;
    } else if (domain == InetDomain) {
        socket_data->domain = AF_INET;
    } else {
        return port_create_error_tuple(ctx, BADARG_ATOM);
    }

    term controlling_process
        = interop_proplist_get_value_default(params, CONTROLLING_PROCESS_ATOM, term_invalid_term());
    if (!(term_is_invalid_term(controlling_process) || term_is_pid(controlling_process))) {
        return port_create_error_tuple(ctx, BADARG_ATOM);
    }
    socket_data->controlling_process = controlling_process;

    term binary = interop_proplist_get_value_default(params, BINARY_ATOM, FALSE_ATOM);
    if (!(binary == TRUE_ATOM || binary == FALSE_ATOM)) {
        return port_create_error_tuple(ctx, BADARG_ATOM);
    }
    socket_data->binary = binary == TRUE_ATOM;

    term buffer = interop_proplist_get_value_default(params, BUFFER_ATOM, term_from_int(BUFSIZE));
    if (!term_is_integer(buffer)) {
        return port_create_error_tuple(ctx, BADARG_ATOM);
    }
    avm_int_t buffer_val = term_to_int(buffer);
#if AVM_INT_MAX > SIZE_MAX
    if (buffer_val > SIZE_MAX) {
        return port_create_error_tuple(ctx, BADARG_ATOM);
    }
#endif
    socket_data->buffer = (size_t) buffer_val;

    term active = interop_proplist_get_value_default(params, ACTIVE_ATOM, FALSE_ATOM);
    if (!(active == TRUE_ATOM || active == FALSE_ATOM)) {
        return port_create_error_tuple(ctx, BADARG_ATOM);
    }
    socket_data->active = active == TRUE_ATOM;
    return OK_ATOM;
}

term socket_driver_do_init(Context *ctx, term params)
{
    SocketDriverData *socket_data = (SocketDriverData *) ctx->platform_data;
    term common = socket_driver_parse_common_params(ctx, params);
    if (common != OK_ATOM) {
        return common;
    }
    term proto = socket_data->proto;
    if (proto == UDP_ATOM) {
        return init_udp_socket(ctx, socket_data, params);
    } else if (proto == TCP_ATOM) {
        term connect = interop_proplist_get_value_default(params, CONNECT_ATOM, FALSE_ATOM);
        if (connect == TRUE_ATOM) {
            /* Client TCP uses ConnectEx via start_client_tcp_connect. */
            return port_create_error_tuple(ctx, BADARG_ATOM);
        }
        term listen = interop_proplist_get_value_default(params, LISTEN_ATOM, FALSE_ATOM);
        if (listen == TRUE_ATOM) {
            return init_server_tcp_socket(ctx, socket_data, params);
        }
        return port_create_error_tuple(ctx, BADARG_ATOM);
    }
    return port_create_error_tuple(ctx, BADARG_ATOM);
}

void socket_driver_do_close(Context *ctx)
{
    SocketDriverData *socket_data = (SocketDriverData *) ctx->platform_data;
    if (socket_data->sockfd >= 0) {
        SOCKET s = (SOCKET) (uintptr_t) socket_data->sockfd;
        /* Soft-cancel + CancelIoEx so pending WSARecv completions drain. */
        win32_iocp_cancel_socket_ops(ctx->global, s);
        socket_data->passive_op = NULL;
        socket_data->active_op = NULL;
        if (otp_socket_os_close(socket_data->sockfd) == -1) {
            TRACE("socket_driver|socket_driver_do_close: close failed\n");
        } else {
            TRACE("socket_driver|socket_driver_do_close: closed socket\n");
        }
        /* Handles are reused; drop stale associate tracking. */
        win32_iocp_forget_socket(ctx->global, s);
        socket_data->sockfd = -1;
    }
}

static term socket_driver_controlling_process(Context *ctx, term pid, term new_pid_term)
{
    struct SocketDriverData *socket_data = ctx->platform_data;

    if (UNLIKELY(!term_is_pid(new_pid_term))) {
        if (UNLIKELY(memory_ensure_free(ctx, TUPLE_SIZE(2)) != MEMORY_GC_OK)) {
            AVM_ABORT();
        }
        term error = term_alloc_tuple(2, &ctx->heap);
        term_put_tuple_element(error, 0, ERROR_ATOM);
        term_put_tuple_element(error, 1, BADARG_ATOM);
        return error;
    } else if (UNLIKELY(pid != socket_data->controlling_process)) {
        if (UNLIKELY(memory_ensure_free(ctx, TUPLE_SIZE(2)) != MEMORY_GC_OK)) {
            AVM_ABORT();
        }
        term error = term_alloc_tuple(2, &ctx->heap);
        term_put_tuple_element(error, 0, ERROR_ATOM);
        term_put_tuple_element(error, 1, globalcontext_make_atom(ctx->global, not_owner_a));
        return error;
    } else {
        socket_data->controlling_process = new_pid_term;
        return OK_ATOM;
    }
}

//
// INET API
//

term socket_driver_get_port(Context *ctx)
{
    SocketDriverData *socket_data = (SocketDriverData *) ctx->platform_data;
    port_ensure_available(ctx, 7);
    return port_create_ok_tuple(ctx, term_from_int(socket_data->port));
}

term socket_driver_sockname(Context *ctx)
{
    SocketDriverData *socket_data = (SocketDriverData *) ctx->platform_data;

    struct sockaddr_storage addr;
    socklen_t addrlen = sizeof(addr);
    int result = getsockname((SOCKET) (uintptr_t) socket_data->sockfd, (struct sockaddr *) &addr, &addrlen);
    if (result == SOCKET_ERROR) {
        win32_sock_error();
        port_ensure_available(ctx, 3);
        return port_create_error_tuple(ctx, term_from_int(errno));
    } else {
        port_ensure_available(ctx, 3 + INET_ADDR6_TUPLE_SIZE + TUPLE_SIZE(2));
        term peer_addr;
        term peer_port;
        socket_peer_from_sockaddr(&addr, (int) addrlen, &ctx->heap, &peer_addr, &peer_port);
        term addr_port = port_create_tuple2(ctx, peer_addr, peer_port);
        return port_create_tuple2(ctx, OK_ATOM, addr_port);
    }
}

term socket_driver_peername(Context *ctx)
{
    SocketDriverData *socket_data = (SocketDriverData *) ctx->platform_data;

    struct sockaddr_storage addr;
    socklen_t addrlen = sizeof(addr);
    int result = getpeername((SOCKET) (uintptr_t) socket_data->sockfd, (struct sockaddr *) &addr, &addrlen);
    if (result == SOCKET_ERROR) {
        win32_sock_error();
        port_ensure_available(ctx, 3);
        return port_create_error_tuple(ctx, term_from_int(errno));
    } else {
        port_ensure_available(ctx, 3 + INET_ADDR6_TUPLE_SIZE + TUPLE_SIZE(2));
        term peer_addr;
        term peer_port;
        socket_peer_from_sockaddr(&addr, (int) addrlen, &ctx->heap, &peer_addr, &peer_port);
        term addr_port = port_create_tuple2(ctx, peer_addr, peer_port);
        return port_create_tuple2(ctx, OK_ATOM, addr_port);
    }
}

//
// send operations
//

term socket_driver_do_send(Context *ctx, term data)
{
    SocketDriverData *socket_data = (SocketDriverData *) ctx->platform_data;

    char *buf;
    size_t len;
    if (term_is_binary(data)) {
        buf = (char *) term_binary_data(data);
        len = term_binary_size(data);
    } else if (term_is_list(data)) {
        switch (interop_iolist_size(data, &len)) {
            case InteropOk:
                break;
            case InteropMemoryAllocFail:
                return port_create_error_tuple(ctx, OUT_OF_MEMORY_ATOM);
            case InteropBadArg:
                return port_create_error_tuple(ctx, BADARG_ATOM);
        }
        buf = malloc(len);
        switch (interop_write_iolist(data, buf)) {
            case InteropOk:
                break;
            case InteropMemoryAllocFail:
                free(buf);
                return port_create_error_tuple(ctx, OUT_OF_MEMORY_ATOM);
            case InteropBadArg:
                free(buf);
                return port_create_error_tuple(ctx, BADARG_ATOM);
        }
    } else {
        return port_create_error_tuple(ctx, BADARG_ATOM);
    }

    int sent_data = send((SOCKET) (uintptr_t) socket_data->sockfd, buf, (int) len, 0);
    if (term_is_list(data)) {
        free(buf);
    }

    if (sent_data == SOCKET_ERROR) {
        int wsa = WSAGetLastError();
        if (wsa == WSAEWOULDBLOCK) {
            return port_create_error_tuple(
                ctx, globalcontext_make_atom(ctx->global, ATOM_STR("\x6", "eagain")));
        }
        win32_sock_error();
        return port_create_sys_error_tuple(ctx, SEND_ATOM, errno);
    } else {
        TRACE("socket_driver_do_send: sent data with len %li to fd %i\n", len, socket_data->sockfd);
        term sent_atom = term_from_int(sent_data);
        return port_create_ok_tuple(ctx, sent_atom);
    }
}

term socket_driver_do_sendto(Context *ctx, term dest_address, term dest_port, term data)
{
    SocketDriverData *socket_data = (SocketDriverData *) ctx->platform_data;
    struct sockaddr_storage addr;
    int addr_len = 0;
    if (!socket_term_to_sockaddr(dest_address, (uint16_t) term_to_int32(dest_port), socket_data->domain,
            &addr, &addr_len)) {
        return port_create_error_tuple(ctx, BADARG_ATOM);
    }
    char *buf;
    size_t len;
    if (term_is_binary(data)) {
        buf = (char *) term_binary_data(data);
        len = term_binary_size(data);
    } else if (term_is_list(data)) {
        switch (interop_iolist_size(data, &len)) {
            case InteropOk:
                break;
            case InteropMemoryAllocFail:
                return port_create_error_tuple(ctx, OUT_OF_MEMORY_ATOM);
            case InteropBadArg:
                return port_create_error_tuple(ctx, BADARG_ATOM);
        }
        buf = malloc(len);
        switch (interop_write_iolist(data, buf)) {
            case InteropOk:
                break;
            case InteropMemoryAllocFail:
                free(buf);
                return port_create_error_tuple(ctx, OUT_OF_MEMORY_ATOM);
            case InteropBadArg:
                free(buf);
                return port_create_error_tuple(ctx, BADARG_ATOM);
        }
    } else {
        return port_create_error_tuple(ctx, BADARG_ATOM);
    }
    int sent_data = sendto((SOCKET) (uintptr_t) socket_data->sockfd, buf, (int) len, 0, (struct sockaddr *) &addr, addr_len);
    if (term_is_list(data)) {
        free(buf);
    }
    if (sent_data == SOCKET_ERROR) {
        win32_sock_error();
        return port_create_sys_error_tuple(ctx, SENDTO_ATOM, errno);
    } else {
        TRACE("socket_driver_do_sendto: sent data with len: %li, port: %i\n", len, term_to_int32(dest_port));
        term sent_atom = term_from_int(sent_data);
        return port_create_ok_tuple(ctx, sent_atom);
    }
}

//
// receive operations
//

/**
 * @brief Arm continuous overlapped recv for active TCP/UDP (no EventListener).
 * @param is_recvfrom true → WSARecvFrom (UDP); false → WSARecv (TCP).
 */
static bool arm_active_recv(Context *ctx, bool is_recvfrom)
{
    GlobalContext *glb = ctx->global;
    SocketDriverData *socket_data = (SocketDriverData *) ctx->platform_data;
    if (!socket_data->active || socket_data->sockfd < 0) {
        return false;
    }
    if (socket_data->active_op != NULL) {
        return true;
    }
    /* Must not share SOCKET with another pending driver op. */
    if (socket_data->passive_op != NULL) {
        return false;
    }

    SOCKET s = (SOCKET) (uintptr_t) socket_data->sockfd;
    if (!win32_iocp_associate_socket(glb, s)) {
        return false;
    }

    size_t buf_size = socket_data->buffer ? socket_data->buffer : BUFSIZE;
    enum Win32IocpOpKind kind = is_recvfrom ? Win32IocpOpDriverRecvFrom : Win32IocpOpDriverRecv;
    struct Win32IocpOp *op = win32_iocp_op_alloc(kind);
    if (IS_NULL_PTR(op)) {
        fprintf(stderr, "Failed to allocate memory: %s:%i.\n", __FILE__, __LINE__);
        AVM_ABORT();
    }
    op->buf = malloc(buf_size);
    if (IS_NULL_PTR(op->buf)) {
        win32_iocp_op_free(op);
        fprintf(stderr, "Failed to allocate memory: %s:%i.\n", __FILE__, __LINE__);
        AVM_ABORT();
    }
    op->buf_len = (DWORD) buf_size;
    op->process_id = ctx->process_id;
    op->socket = s;
    op->active = true;
    op->binary = socket_data->binary;
    op->buffer_pref = buf_size;
    op->reply_pid = 0;
    op->ref_ticks = 0;
    op->req_length = 0;
    op->flags = 0;
    op->addr_len = (int) sizeof(op->addr);

    WSABUF wsabuf;
    wsabuf.buf = op->buf;
    wsabuf.len = op->buf_len;
    DWORD flags = 0;
    DWORD transferred = 0;
    int rc;
    if (is_recvfrom) {
        rc = WSARecvFrom(s, &wsabuf, 1, &transferred, &flags, (struct sockaddr *) &op->addr,
            &op->addr_len, &op->overlapped, NULL);
    } else {
        rc = WSARecv(s, &wsabuf, 1, &transferred, &flags, &op->overlapped, NULL);
    }
    if (rc == SOCKET_ERROR) {
        int wsa = WSAGetLastError();
        if (wsa != WSA_IO_PENDING) {
            win32_iocp_op_free(op);
            return false;
        }
    }
    win32_iocp_op_track(glb, op);
    socket_data->active_op = op;
    return true;
}

/**
 * @brief Convert gen_* timeout term to absolute monotonic ms deadline.
 * @return 0 for infinity / invalid non-integer (treated as no deadline).
 */
static uint64_t passive_deadline_from_timeout(term timeout)
{
    if (timeout == INFINITY_ATOM) {
        return 0;
    }
    if (!term_is_any_integer(timeout)) {
        return 0;
    }
    avm_int64_t ms = term_maybe_unbox_int64(timeout);
    if (ms < 0) {
        return 0;
    }
    uint64_t now_ms = sys_monotonic_time_u64_to_ms(sys_monotonic_time_u64());
    return now_ms + (uint64_t) ms;
}

/**
 * @brief Arm passive overlapped recv (TCP WSARecv or UDP WSARecvFrom).
 * @details TCP with length>0 accumulates via re-arm (OTP MSG_WAITALL-like).
 * Never pairs with EventListener on the same SOCKET.
 * Finite @p timeout schedules CancelIoEx + {error, timeout} via poll deadlines.
 */
static void arm_passive_iocp_recv(
    Context *ctx, term pid, term ref, term length, term timeout, bool is_recvfrom)
{
    GlobalContext *glb = ctx->global;
    SocketDriverData *socket_data = (SocketDriverData *) ctx->platform_data;
    if (socket_data->active) {
        port_ensure_available(ctx, 12);
        port_send_reply(ctx, pid, ref, port_create_error_tuple(ctx, BADARG_ATOM));
        return;
    }
    if (socket_data->passive_op != NULL) {
        port_ensure_available(ctx, 12);
        port_send_reply(ctx, pid, ref, port_create_error_tuple(ctx, BADARG_ATOM));
        return;
    }

    if (socket_data->sockfd < 0) {
        port_ensure_available(ctx, 12);
        port_send_reply(ctx, pid, ref,
            port_create_error_tuple(ctx, globalcontext_make_atom(glb, closed_a)));
        return;
    }

    SOCKET s = (SOCKET) (uintptr_t) socket_data->sockfd;
    if (!win32_iocp_associate_socket(glb, s)) {
        port_ensure_available(ctx, 12);
        port_send_reply(ctx, pid, ref, port_create_error_tuple(ctx, ERROR_ATOM));
        return;
    }

    size_t req_length = (size_t) term_to_int(length);
    size_t buf_size = (req_length == 0) ? socket_data->buffer : req_length;
    if (buf_size == 0) {
        buf_size = BUFSIZE;
    }

    enum Win32IocpOpKind kind = is_recvfrom ? Win32IocpOpDriverRecvFrom : Win32IocpOpDriverRecv;
    struct Win32IocpOp *op = win32_iocp_op_alloc(kind);
    if (IS_NULL_PTR(op)) {
        fprintf(stderr, "Failed to allocate memory: %s:%i.\n", __FILE__, __LINE__);
        AVM_ABORT();
    }
    op->buf = malloc(buf_size);
    if (IS_NULL_PTR(op->buf)) {
        win32_iocp_op_free(op);
        fprintf(stderr, "Failed to allocate memory: %s:%i.\n", __FILE__, __LINE__);
        AVM_ABORT();
    }
    op->buf_len = (DWORD) buf_size;
    op->process_id = ctx->process_id;
    op->socket = s;
    op->active = false;
    op->binary = socket_data->binary;
    op->buffer_pref = socket_data->buffer;
    op->reply_pid = term_to_local_process_id(pid);
    op->ref_ticks = term_to_ref_ticks(ref);
    op->req_length = req_length;
    op->bytes_got = 0;
    op->deadline_ms = passive_deadline_from_timeout(timeout);
    op->flags = 0;
    op->addr_len = (int) sizeof(op->addr);

    WSABUF wsabuf;
    wsabuf.buf = op->buf;
    wsabuf.len = op->buf_len;
    DWORD flags = 0;
    DWORD transferred = 0;
    int rc;
    if (is_recvfrom) {
        rc = WSARecvFrom(s, &wsabuf, 1, &transferred, &flags, (struct sockaddr *) &op->addr,
            &op->addr_len, &op->overlapped, NULL);
    } else {
        rc = WSARecv(s, &wsabuf, 1, &transferred, &flags, &op->overlapped, NULL);
    }
    if (rc == SOCKET_ERROR) {
        int wsa = WSAGetLastError();
        if (wsa != WSA_IO_PENDING) {
            /*
             * Immediate failure: no IOCP completion is queued. Free op here.
             * Peer close/reset on TCP must surface as {error, closed} (OTP-like);
             * http clients (ahttp_client) loop on recv until closed.
             */
            win32_sock_error();
            win32_iocp_op_free(op);
            port_ensure_available(ctx, 16);
            if (!is_recvfrom
                && (wsa == WSAECONNRESET || wsa == WSAECONNABORTED || wsa == WSAEDISCON
                    || wsa == WSAENOTCONN || wsa == WSAESHUTDOWN || wsa == WSAENOTSOCK
                    || wsa == WSAECONNREFUSED || wsa == ERROR_NETNAME_DELETED
                    || wsa == ERROR_CONNECTION_ABORTED)) {
                port_send_reply(ctx, pid, ref,
                    port_create_error_tuple(ctx, globalcontext_make_atom(glb, closed_a)));
            } else {
                term syscall = is_recvfrom ? RECVFROM_ATOM : RECV_ATOM;
                port_send_reply(ctx, pid, ref, port_create_sys_error_tuple(ctx, syscall, errno));
            }
            return;
        }
    }
    /* Immediate success still posts an IOCP completion when associated. */
    win32_iocp_op_track(glb, op);
    socket_data->passive_op = op;
}

void socket_driver_do_recvfrom(Context *ctx, term pid, term ref, term length, term timeout)
{
    arm_passive_iocp_recv(ctx, pid, ref, length, timeout, true);
}

void socket_driver_do_recv(Context *ctx, term pid, term ref, term length, term timeout)
{
    arm_passive_iocp_recv(ctx, pid, ref, length, timeout, false);
}

//
// accept (AcceptEx on IOCP)
//

#define ACCEPTEX_ADDR_LEN ((int) (sizeof(struct sockaddr_storage) + 16))

static LPFN_ACCEPTEX win32_get_acceptex(SOCKET listen_s)
{
    static volatile LONG state = 0; /* 0=init, 1=loading, 2=ready */
    static LPFN_ACCEPTEX fn = NULL;

    LONG st = InterlockedCompareExchange(&state, 1, 0);
    if (st == 2) {
        return fn;
    }
    if (st == 1) {
        /* Another thread is loading; spin briefly (SMP hosts only). */
        while (InterlockedCompareExchange(&state, 2, 2) != 2) {
            SwitchToThread();
        }
        return fn;
    }

    GUID guid = WSAID_ACCEPTEX;
    DWORD bytes = 0;
    LPFN_ACCEPTEX loaded = NULL;
    if (WSAIoctl(listen_s, SIO_GET_EXTENSION_FUNCTION_POINTER, &guid, sizeof(guid), &loaded,
            sizeof(loaded), &bytes, NULL, NULL)
        == SOCKET_ERROR) {
        loaded = NULL;
    }
    fn = loaded;
    InterlockedExchange(&state, 2);
    return fn;
}

void socket_driver_do_accept(Context *ctx, term pid, term ref, term timeout)
{
    GlobalContext *glb = ctx->global;
    SocketDriverData *socket_data = (SocketDriverData *) ctx->platform_data;

    if (socket_data->passive_op != NULL) {
        port_ensure_available(ctx, 12);
        port_send_reply(ctx, pid, ref, port_create_error_tuple(ctx, BADARG_ATOM));
        return;
    }

    SOCKET listen_s = (SOCKET) (uintptr_t) socket_data->sockfd;
    LPFN_ACCEPTEX AcceptExFn = win32_get_acceptex(listen_s);
    if (AcceptExFn == NULL) {
        port_ensure_available(ctx, 12);
        port_send_reply(ctx, pid, ref, port_create_error_tuple(ctx, ERROR_ATOM));
        return;
    }

    if (!win32_iocp_associate_socket(glb, listen_s)) {
        port_ensure_available(ctx, 12);
        port_send_reply(ctx, pid, ref, port_create_error_tuple(ctx, ERROR_ATOM));
        return;
    }

    SOCKET accept_s = socket(socket_data->domain, SOCK_STREAM, IPPROTO_TCP);
    if (accept_s == INVALID_SOCKET) {
        win32_sock_error();
        port_ensure_available(ctx, 12);
        port_send_reply(ctx, pid, ref, port_create_sys_error_tuple(ctx, ACCEPT_ATOM, errno));
        return;
    }

    size_t addr_buf_len = (size_t) (2 * ACCEPTEX_ADDR_LEN);
    struct Win32IocpOp *op = win32_iocp_op_alloc(Win32IocpOpDriverAccept);
    if (IS_NULL_PTR(op)) {
        closesocket(accept_s);
        fprintf(stderr, "Failed to allocate memory: %s:%i.\n", __FILE__, __LINE__);
        AVM_ABORT();
    }
    op->buf = malloc(addr_buf_len);
    if (IS_NULL_PTR(op->buf)) {
        closesocket(accept_s);
        win32_iocp_op_free(op);
        fprintf(stderr, "Failed to allocate memory: %s:%i.\n", __FILE__, __LINE__);
        AVM_ABORT();
    }
    op->buf_len = (DWORD) addr_buf_len;
    op->process_id = ctx->process_id;
    op->socket = listen_s;
    op->accept_socket = accept_s;
    op->active = false;
    op->binary = socket_data->binary;
    op->buffer_pref = socket_data->buffer;
    op->reply_pid = term_to_local_process_id(pid);
    op->ref_ticks = term_to_ref_ticks(ref);
    op->req_length = 0;
    op->deadline_ms = passive_deadline_from_timeout(timeout);
    op->flags = 0;

    DWORD bytes_received = 0;
    BOOL ok = AcceptExFn(listen_s, accept_s, op->buf, 0, (DWORD) ACCEPTEX_ADDR_LEN,
        (DWORD) ACCEPTEX_ADDR_LEN, &bytes_received, &op->overlapped);
    if (!ok) {
        int wsa = WSAGetLastError();
        if (wsa != WSA_IO_PENDING) {
            win32_sock_error();
            win32_iocp_op_free(op); /* closes accept_s */
            port_ensure_available(ctx, 12);
            port_send_reply(ctx, pid, ref, port_create_sys_error_tuple(ctx, ACCEPT_ATOM, errno));
            return;
        }
    }
    win32_iocp_op_track(glb, op);
    socket_data->passive_op = op;
}

bool socket_driver_check_timeouts(GlobalContext *glb)
{
    struct GenericWin32PlatformData *platform = glb->platform_data;
    if (IS_NULL_PTR(platform)) {
        return false;
    }

    uint64_t now_ms = sys_monotonic_time_u64_to_ms(sys_monotonic_time_u64());
    bool any = false;
    /* Snapshot timed-out ops under the lock; reply/CancelIoEx outside. */
    enum { kMaxTimeoutBatch = 32 };
    struct Win32IocpOp *timed_out[kMaxTimeoutBatch];
    size_t n_timed = 0;

    SMP_MUTEX_LOCK(platform->iocp_mutex);
    struct ListHead *item;
    LIST_FOR_EACH (item, &platform->pending_ops) {
        if (n_timed >= kMaxTimeoutBatch) {
            break;
        }
        struct Win32IocpOp *op = GET_LIST_ENTRY(item, struct Win32IocpOp, list_head);
        if (op->cancelled || op->active || op->deadline_ms == 0 || now_ms < op->deadline_ms) {
            continue;
        }
        if (op->kind != Win32IocpOpDriverRecv && op->kind != Win32IocpOpDriverRecvFrom
            && op->kind != Win32IocpOpDriverAccept) {
            continue;
        }
        /* Single reply wins: mark cancelled before CancelIoEx completion. */
        op->cancelled = true;
        timed_out[n_timed++] = op;
    }
    SMP_MUTEX_UNLOCK(platform->iocp_mutex);

    for (size_t i = 0; i < n_timed; i++) {
        struct Win32IocpOp *op = timed_out[i];
        any = true;

        Context *ctx = globalcontext_get_process_lock(glb, op->process_id);
        if (ctx != NULL) {
            SocketDriverData *socket_data = (SocketDriverData *) ctx->platform_data;
            if (socket_data != NULL && socket_data->passive_op == op) {
                socket_data->passive_op = NULL;
            }
            globalcontext_get_process_unlock(glb, ctx);
        }

        term reply_pid = term_from_local_process_id((uint32_t) op->reply_pid);
        BEGIN_WITH_STACK_HEAP(16, heap);
        term ref = term_from_ref_ticks(op->ref_ticks, &heap);
        term reply = port_heap_create_reply(
            &heap, ref, port_heap_create_error_tuple(&heap, TIMEOUT_ATOM));
        port_send_message_nolock(glb, reply_pid, reply);
        END_WITH_STACK_HEAP(heap, glb);

        /* Matching GQCS frees OVERLAPPED; do not free here. */
        (void) CancelIoEx((HANDLE) op->socket, &op->overlapped);
    }
    return any;
}

uint64_t socket_driver_ms_to_next_deadline(GlobalContext *glb)
{
    struct GenericWin32PlatformData *platform = glb->platform_data;
    if (IS_NULL_PTR(platform)) {
        return UINT64_MAX;
    }

    uint64_t now_ms = sys_monotonic_time_u64_to_ms(sys_monotonic_time_u64());
    uint64_t best = UINT64_MAX;
    SMP_MUTEX_LOCK(platform->iocp_mutex);
    struct ListHead *item;
    LIST_FOR_EACH (item, &platform->pending_ops) {
        struct Win32IocpOp *op = GET_LIST_ENTRY(item, struct Win32IocpOp, list_head);
        if (op->cancelled || op->active || op->deadline_ms == 0) {
            continue;
        }
        if (op->kind != Win32IocpOpDriverRecv && op->kind != Win32IocpOpDriverRecvFrom
            && op->kind != Win32IocpOpDriverAccept) {
            continue;
        }
        if (op->deadline_ms <= now_ms) {
            SMP_MUTEX_UNLOCK(platform->iocp_mutex);
            return 0;
        }
        uint64_t delta = op->deadline_ms - now_ms;
        if (delta < best) {
            best = delta;
        }
    }
    SMP_MUTEX_UNLOCK(platform->iocp_mutex);
    return best;
}

static NativeHandlerResult socket_consume_mailbox(Context *ctx)
{
    TRACE("START socket_consume_mailbox\n");
    if (UNLIKELY(ctx->native_handler != socket_consume_mailbox)) {
        AVM_ABORT();
    }

    port_ensure_available(ctx, 16);

    GlobalContext *glb = ctx->global;

    // Socket can be closed in another thread.
    Message *message = mailbox_first(&ctx->mailbox);
    term msg = message->message;
    if (msg == globalcontext_make_atom(glb, close_internal)) {
        socket_driver_do_close(ctx);
        // We don't need to remove message.
        return NativeTerminate;
    }

    GenMessage gen_message;
    if (UNLIKELY((port_parse_gen_message(msg, &gen_message) != GenCallMessage)
            || !term_is_tuple(gen_message.req) || term_get_tuple_arity(gen_message.req) < 1)) {
        fprintf(stderr, "Received invalid socket message.\n");
        mailbox_remove_message(&ctx->mailbox, &ctx->heap);
        return NativeContinue;
    }

    term pid = gen_message.pid;
    term ref = gen_message.ref;
    term cmd = gen_message.req;

    term cmd_name = term_get_tuple_element(cmd, 0);
    if (cmd_name == globalcontext_make_atom(glb, init_a)) {
        TRACE("init\n");
        term params = term_get_tuple_element(cmd, 1);
        term proto = interop_proplist_get_value(params, PROTO_ATOM);
        term connect = interop_proplist_get_value_default(params, CONNECT_ATOM, FALSE_ATOM);
        if (proto == TCP_ATOM && connect == TRUE_ATOM) {
            term common = socket_driver_parse_common_params(ctx, params);
            if (common != OK_ATOM) {
                port_send_reply(ctx, pid, ref, common);
            } else {
                /* Reply deferred until ConnectEx completes (or immediate error). */
                (void) start_client_tcp_connect(ctx, pid, ref, params);
            }
        } else {
            term reply = socket_driver_do_init(ctx, params);
            port_send_reply(ctx, pid, ref, reply);
        }
    } else if (cmd_name == globalcontext_make_atom(glb, sendto_a)) {
        TRACE("sendto\n");
        term dest_address = term_get_tuple_element(cmd, 1);
        term dest_port = term_get_tuple_element(cmd, 2);
        term buffer = term_get_tuple_element(cmd, 3);
        term reply = socket_driver_do_sendto(ctx, dest_address, dest_port, buffer);
        port_send_reply(ctx, pid, ref, reply);
    } else if (cmd_name == globalcontext_make_atom(glb, send_a)) {
        TRACE("send\n");
        term buffer = term_get_tuple_element(cmd, 1);
        term reply = socket_driver_do_send(ctx, buffer);
        port_send_reply(ctx, pid, ref, reply);
    } else if (cmd_name == globalcontext_make_atom(glb, recvfrom_a)) {
        TRACE("recvfrom\n");
        term length = term_get_tuple_element(cmd, 1);
        term timeout = term_get_tuple_element(cmd, 2);
        socket_driver_do_recvfrom(ctx, pid, ref, length, timeout);
    } else if (cmd_name == globalcontext_make_atom(glb, recv_a)) {
        TRACE("recv\n");
        term length = term_get_tuple_element(cmd, 1);
        term timeout = term_get_tuple_element(cmd, 2);
        socket_driver_do_recv(ctx, pid, ref, length, timeout);
    } else if (cmd_name == globalcontext_make_atom(glb, accept_a)) {
        TRACE("accept\n");
        term timeout = term_get_tuple_element(cmd, 1);
        socket_driver_do_accept(ctx, pid, ref, timeout);
    } else if (cmd_name == globalcontext_make_atom(glb, close_a)) {
        TRACE("close\n");
        port_send_reply(ctx, pid, ref, OK_ATOM);
        socket_driver_do_close(ctx);
        /* Message removed by NativeTerminate path. */
        return NativeTerminate;
    } else if (cmd_name == globalcontext_make_atom(glb, sockname_a)) {
        TRACE("sockname\n");
        term reply = socket_driver_sockname(ctx);
        port_send_reply(ctx, pid, ref, reply);
    } else if (cmd_name == globalcontext_make_atom(glb, peername_a)) {
        TRACE("peername\n");
        term reply = socket_driver_peername(ctx);
        port_send_reply(ctx, pid, ref, reply);
    } else if (cmd_name == globalcontext_make_atom(glb, get_port_a)) {
        // TODO This function is not supported in the gen_tcp or gen_udp APIs.
        // It should be removed.  (Use inet:peername and inet:sockname instead)
        TRACE("get_port\n");
        term reply = socket_driver_get_port(ctx);
        port_send_reply(ctx, pid, ref, reply);
    } else if (cmd_name == globalcontext_make_atom(glb, controlling_process_a)) {
        TRACE("controlling_process\n");
        term new_pid = term_get_tuple_element(cmd, 1);
        term reply = socket_driver_controlling_process(ctx, pid, new_pid);
        port_send_reply(ctx, pid, ref, reply);
    } else {
        TRACE("unknown cmd\n");
        port_send_reply(ctx, pid, ref, port_create_error_tuple(ctx, BADARG_ATOM));
    }

    mailbox_remove_message(&ctx->mailbox, &ctx->heap);
    TRACE("END socket_consume_mailbox\n");

    return NativeContinue;
}

Context *socket_init(GlobalContext *glb, term opts)
{
    UNUSED(opts);

    Context *ctx = context_new(glb);
    void *data = socket_driver_create_data();
    ctx->native_handler = socket_consume_mailbox;
    ctx->platform_data = data;

    return ctx;
}

static void active_tcp_send_closed(GlobalContext *glb, Context *ctx, SocketDriverData *socket_data)
{
    BEGIN_WITH_STACK_HEAP(TUPLE_SIZE(2) + TUPLE_SIZE(3), heap);
    term pid = socket_data->controlling_process;
    term socket_pid = term_port_from_local_process_id(ctx->process_id);
    term socket_wrapper = create_tcp_socket_wrapper(socket_pid, &heap, glb);
    term msgs[2] = { TCP_CLOSED_ATOM, socket_wrapper };
    term msg = port_heap_create_tuple_n(&heap, 2, msgs);
    port_send_message_nolock(glb, pid, msg);
    END_WITH_STACK_HEAP(heap, glb);
    mailbox_send(ctx, globalcontext_make_atom(glb, close_internal));
}

void socket_driver_iocp_complete(GlobalContext *glb, struct Win32IocpOp *op, BOOL ok, DWORD transferred)
{
    /* Resolve socket error before other APIs clobber last-error state. */
    int wsa_err = 0;
    if (!ok) {
        DWORD flags = 0;
        DWORD xfer = 0;
        if (!WSAGetOverlappedResult(op->socket, &op->overlapped, &xfer, FALSE, &flags)) {
            wsa_err = WSAGetLastError();
        } else {
            ok = TRUE;
            transferred = xfer;
        }
        if (wsa_err == 0 && !ok) {
            wsa_err = (int) GetLastError();
        }
    }
    if (op->cancelled || wsa_err == WSA_OPERATION_ABORTED || wsa_err == ERROR_OPERATION_ABORTED) {
        win32_iocp_op_free(op);
        return;
    }

    if (op->kind != Win32IocpOpDriverRecv && op->kind != Win32IocpOpDriverRecvFrom
        && op->kind != Win32IocpOpDriverAccept && op->kind != Win32IocpOpDriverConnect
        && op->kind != Win32IocpOpDriverDns) {
        win32_iocp_op_free(op);
        return;
    }

    bool is_recvfrom = (op->kind == Win32IocpOpDriverRecvFrom);
    bool is_accept = (op->kind == Win32IocpOpDriverAccept);
    bool is_connect = (op->kind == Win32IocpOpDriverConnect);
    bool is_dns = (op->kind == Win32IocpOpDriverDns);
    bool is_active = op->active;
    term syscall_atom = is_recvfrom ? RECVFROM_ATOM : RECV_ATOM;

    Context *ctx = globalcontext_get_process_lock(glb, op->process_id);
    SocketDriverData *socket_data = NULL;
    if (ctx != NULL) {
        socket_data = (SocketDriverData *) ctx->platform_data;
        if (socket_data != NULL) {
            if (socket_data->passive_op == op) {
                socket_data->passive_op = NULL;
            }
            if (socket_data->active_op == op) {
                socket_data->active_op = NULL;
            }
        }
    }

    /* -------- Async DNS: then post ConnectEx or error -------- */
    if (is_dns) {
        term reply_pid = term_from_local_process_id((uint32_t) op->reply_pid);
        uint64_t ref_ticks = op->ref_ticks;
        SOCKET s = op->socket;
        int dns_status = op->dns_status;
        int addr_len = op->addr_len;
        struct sockaddr_storage resolved = op->addr;
        bool want_active = op->active;

        free(op->buf);
        op->buf = NULL;
        op->buf_len = 0;
        op->dns_glb = NULL;

        if (ctx == NULL || socket_data == NULL) {
            closesocket(s);
            win32_iocp_op_free(op);
            return;
        }

        if (dns_status != 0) {
            BEGIN_WITH_STACK_HEAP(12, heap);
            term ref = term_from_ref_ticks(ref_ticks, &heap);
            term reply = port_heap_create_reply(&heap, ref,
                port_heap_create_sys_error_tuple(&heap, GETADDRINFO_ATOM, dns_status));
            port_send_message_nolock(glb, reply_pid, reply);
            END_WITH_STACK_HEAP(heap, glb);
            otp_socket_os_close(socket_data->sockfd);
            win32_iocp_forget_socket(glb, s);
            socket_data->sockfd = -1;
            globalcontext_get_process_unlock(glb, ctx);
            win32_iocp_op_free(op);
            return;
        }

        if (addr_len <= 0) {
            BEGIN_WITH_STACK_HEAP(12, heap);
            term ref = term_from_ref_ticks(ref_ticks, &heap);
            term reply = port_heap_create_reply(
                &heap, ref, port_heap_create_error_tuple(&heap, NO_SUCH_HOST_ATOM));
            port_send_message_nolock(glb, reply_pid, reply);
            END_WITH_STACK_HEAP(heap, glb);
            otp_socket_os_close(socket_data->sockfd);
            win32_iocp_forget_socket(glb, s);
            socket_data->sockfd = -1;
            globalcontext_get_process_unlock(glb, ctx);
            win32_iocp_op_free(op);
            return;
        }

        LPFN_CONNECTEX ConnectExFn = win32_get_connectex(s);
        if (ConnectExFn == NULL) {
            BEGIN_WITH_STACK_HEAP(12, heap);
            term ref = term_from_ref_ticks(ref_ticks, &heap);
            term reply = port_heap_create_reply(
                &heap, ref, port_heap_create_error_tuple(&heap, ERROR_ATOM));
            port_send_message_nolock(glb, reply_pid, reply);
            END_WITH_STACK_HEAP(heap, glb);
            otp_socket_os_close(socket_data->sockfd);
            win32_iocp_forget_socket(glb, s);
            socket_data->sockfd = -1;
            globalcontext_get_process_unlock(glb, ctx);
            win32_iocp_op_free(op);
            return;
        }

        /* Morph DNS op into ConnectEx op (same reply target / active flags). */
        memset(&op->overlapped, 0, sizeof(op->overlapped));
        op->kind = Win32IocpOpDriverConnect;
        op->cancelled = false;
        op->active = want_active;
        op->addr = resolved;
        op->addr_len = addr_len;

        BOOL cex_ok = ConnectExFn(s, (struct sockaddr *) &op->addr, op->addr_len, NULL, 0, NULL,
            &op->overlapped);
        if (!cex_ok) {
            int wsa = WSAGetLastError();
            if (wsa != WSA_IO_PENDING && wsa != ERROR_IO_PENDING) {
                win32_sock_error();
                BEGIN_WITH_STACK_HEAP(12, heap);
                term ref = term_from_ref_ticks(ref_ticks, &heap);
                term reply = port_heap_create_reply(
                    &heap, ref, port_heap_create_sys_error_tuple(&heap, CONNECT_ATOM, errno));
                port_send_message_nolock(glb, reply_pid, reply);
                END_WITH_STACK_HEAP(heap, glb);
                otp_socket_os_close(socket_data->sockfd);
                win32_iocp_forget_socket(glb, s);
                socket_data->sockfd = -1;
                globalcontext_get_process_unlock(glb, ctx);
                win32_iocp_op_free(op);
                return;
            }
        }
        win32_iocp_op_track(glb, op);
        socket_data->passive_op = op;
        TRACE("socket_driver_iocp_complete: DNS ok, ConnectEx posted fd=%i\n",
            socket_data->sockfd);
        globalcontext_get_process_unlock(glb, ctx);
        return;
    }

    /* -------- ConnectEx: ok | {error, Reason} -------- */
    if (is_connect) {
        term reply_pid = term_from_local_process_id((uint32_t) op->reply_pid);
        uint64_t ref_ticks = op->ref_ticks;
        bool want_active = op->active;
        SOCKET s = op->socket;
        win32_iocp_op_free(op);

        if (ctx == NULL || socket_data == NULL) {
            closesocket(s);
            return;
        }

        if (!ok) {
            WSASetLastError(wsa_err ? wsa_err : (int) GetLastError());
            win32_sock_error();
            BEGIN_WITH_STACK_HEAP(12, heap);
            term ref = term_from_ref_ticks(ref_ticks, &heap);
            term reply = port_heap_create_reply(
                &heap, ref, port_heap_create_sys_error_tuple(&heap, CONNECT_ATOM, errno));
            port_send_message_nolock(glb, reply_pid, reply);
            END_WITH_STACK_HEAP(heap, glb);
            otp_socket_os_close(socket_data->sockfd);
            win32_iocp_forget_socket(glb, s);
            socket_data->sockfd = -1;
            globalcontext_get_process_unlock(glb, ctx);
            return;
        }

        /* Required after ConnectEx so shutdown/getsockname work. */
        if (setsockopt(s, SOL_SOCKET, SO_UPDATE_CONNECT_CONTEXT, NULL, 0) == SOCKET_ERROR) {
            win32_sock_error();
            BEGIN_WITH_STACK_HEAP(12, heap);
            term ref = term_from_ref_ticks(ref_ticks, &heap);
            term reply = port_heap_create_reply(
                &heap, ref, port_heap_create_sys_error_tuple(&heap, CONNECT_ATOM, errno));
            port_send_message_nolock(glb, reply_pid, reply);
            END_WITH_STACK_HEAP(heap, glb);
            otp_socket_os_close(socket_data->sockfd);
            win32_iocp_forget_socket(glb, s);
            socket_data->sockfd = -1;
            globalcontext_get_process_unlock(glb, ctx);
            return;
        }

        if (otp_socket_os_set_nonblock(socket_data->sockfd) == -1) {
            BEGIN_WITH_STACK_HEAP(12, heap);
            term ref = term_from_ref_ticks(ref_ticks, &heap);
            term reply = port_heap_create_reply(
                &heap, ref, port_heap_create_sys_error_tuple(&heap, FCNTL_ATOM, errno));
            port_send_message_nolock(glb, reply_pid, reply);
            END_WITH_STACK_HEAP(heap, glb);
            otp_socket_os_close(socket_data->sockfd);
            win32_iocp_forget_socket(glb, s);
            socket_data->sockfd = -1;
            globalcontext_get_process_unlock(glb, ctx);
            return;
        }

        if (want_active) {
            if (!arm_active_tcp_recv(ctx)) {
                BEGIN_WITH_STACK_HEAP(12, heap);
                term ref = term_from_ref_ticks(ref_ticks, &heap);
                term reply = port_heap_create_reply(
                    &heap, ref, port_heap_create_error_tuple(&heap, ERROR_ATOM));
                port_send_message_nolock(glb, reply_pid, reply);
                END_WITH_STACK_HEAP(heap, glb);
                otp_socket_os_close(socket_data->sockfd);
                win32_iocp_forget_socket(glb, s);
                socket_data->sockfd = -1;
                globalcontext_get_process_unlock(glb, ctx);
                return;
            }
        }

        TRACE("socket_driver_iocp_complete: ConnectEx ok fd=%i\n", socket_data->sockfd);
        BEGIN_WITH_STACK_HEAP(12, heap);
        term ref = term_from_ref_ticks(ref_ticks, &heap);
        term reply = port_heap_create_reply(&heap, ref, OK_ATOM);
        port_send_message_nolock(glb, reply_pid, reply);
        END_WITH_STACK_HEAP(heap, glb);
        globalcontext_get_process_unlock(glb, ctx);
        return;
    }

    /* -------- AcceptEx: {ok, SocketPort} -------- */
    if (is_accept) {
        term reply_pid = term_from_local_process_id((uint32_t) op->reply_pid);
        if (!ok || ctx == NULL || socket_data == NULL) {
            if (ctx != NULL) {
                BEGIN_WITH_STACK_HEAP(12, heap);
                term ref = term_from_ref_ticks(op->ref_ticks, &heap);
                if (!ok) {
                    WSASetLastError(wsa_err ? wsa_err : (int) GetLastError());
                    win32_sock_error();
                    term reply = port_heap_create_reply(
                        &heap, ref, port_heap_create_sys_error_tuple(&heap, ACCEPT_ATOM, errno));
                    port_send_message_nolock(glb, reply_pid, reply);
                } else {
                    term reply = port_heap_create_reply(
                        &heap, ref, port_heap_create_error_tuple(&heap, ERROR_ATOM));
                    port_send_message_nolock(glb, reply_pid, reply);
                }
                END_WITH_STACK_HEAP(heap, glb);
                globalcontext_get_process_unlock(glb, ctx);
            }
            win32_iocp_op_free(op);
            return;
        }

        SOCKET accepted = op->accept_socket;
        op->accept_socket = INVALID_SOCKET; /* ownership moves to new port */

        /* Required after AcceptEx so the socket behaves as a fully connected socket. */
        SOCKET listen_s = op->socket;
        if (setsockopt(accepted, SOL_SOCKET, SO_UPDATE_ACCEPT_CONTEXT, (char *) &listen_s,
                sizeof(listen_s))
            == SOCKET_ERROR) {
            win32_sock_error();
            closesocket(accepted);
            BEGIN_WITH_STACK_HEAP(12, heap);
            term ref = term_from_ref_ticks(op->ref_ticks, &heap);
            term reply = port_heap_create_reply(
                &heap, ref, port_heap_create_sys_error_tuple(&heap, ACCEPT_ATOM, errno));
            port_send_message_nolock(glb, reply_pid, reply);
            END_WITH_STACK_HEAP(heap, glb);
            globalcontext_get_process_unlock(glb, ctx);
            win32_iocp_op_free(op);
            return;
        }

        int fd = (int) accepted;
        if (otp_socket_os_set_nonblock(fd) == -1) {
            otp_socket_os_close(fd);
            BEGIN_WITH_STACK_HEAP(12, heap);
            term ref = term_from_ref_ticks(op->ref_ticks, &heap);
            term reply = port_heap_create_reply(
                &heap, ref, port_heap_create_sys_error_tuple(&heap, FCNTL_ATOM, errno));
            port_send_message_nolock(glb, reply_pid, reply);
            END_WITH_STACK_HEAP(heap, glb);
            globalcontext_get_process_unlock(glb, ctx);
            win32_iocp_op_free(op);
            return;
        }

        TRACE("socket_driver_iocp_complete: AcceptEx fd=%i\n", fd);

        term pid = reply_pid;
        SocketDriverData *new_socket_data = socket_driver_create_data();
        new_socket_data->sockfd = fd;
        new_socket_data->domain = socket_data->domain;
        new_socket_data->proto = socket_data->proto;
        new_socket_data->active = socket_data->active;
        new_socket_data->binary = socket_data->binary;
        new_socket_data->buffer = socket_data->buffer;
        new_socket_data->controlling_process = pid;

        int32_t listen_pid = op->process_id;
        uint64_t ref_ticks = op->ref_ticks;
        win32_iocp_op_free(op);

        globalcontext_get_process_unlock(glb, ctx);
        Context *new_ctx = create_accepting_socket(glb, new_socket_data);
        ctx = globalcontext_get_process_lock(glb, listen_pid);
        if (UNLIKELY(ctx == NULL)) {
            mailbox_send(new_ctx, globalcontext_make_atom(glb, close_internal));
            return;
        }

        if (new_socket_data->active) {
            if (!arm_active_tcp_recv(new_ctx)) {
                BEGIN_WITH_STACK_HEAP(12, heap);
                term ref = term_from_ref_ticks(ref_ticks, &heap);
                term reply = port_heap_create_reply(
                    &heap, ref, port_heap_create_error_tuple(&heap, ERROR_ATOM));
                port_send_message_nolock(glb, pid, reply);
                END_WITH_STACK_HEAP(heap, glb);
                mailbox_send(new_ctx, globalcontext_make_atom(glb, close_internal));
                globalcontext_get_process_unlock(glb, ctx);
                return;
            }
        }

        term socket_pid = term_port_from_local_process_id(new_ctx->process_id);
        BEGIN_WITH_STACK_HEAP(10, heap);
        term ref = term_from_ref_ticks(ref_ticks, &heap);
        term payload = port_heap_create_ok_tuple(&heap, socket_pid);
        term reply = port_heap_create_reply(&heap, ref, payload);
        port_send_message_nolock(glb, pid, reply);
        END_WITH_STACK_HEAP(heap, glb);
        globalcontext_get_process_unlock(glb, ctx);
        return;
    }

    /* -------- Active TCP: {tcp,...} / {tcp_closed,...} + re-arm -------- */
    if (is_active && !is_recvfrom) {
        if (ctx == NULL || socket_data == NULL) {
            win32_iocp_op_free(op);
            return;
        }

        bool closed = !ok || transferred == 0;
        if (closed) {
            active_tcp_send_closed(glb, ctx, socket_data);
            globalcontext_get_process_unlock(glb, ctx);
            win32_iocp_op_free(op);
            return;
        }

        TRACE("socket_driver_iocp_complete: active TCP %lu bytes\n", (unsigned long) transferred);

        bool binary = socket_data->binary;
        int ensure_packet_avail;
        if (binary) {
            ensure_packet_avail = term_binary_heap_size(transferred);
        } else {
            ensure_packet_avail = (int) transferred * 2;
        }
        Heap heap;
        size_t requested_size = TUPLE_SIZE(3) + TUPLE_SIZE(3) + (size_t) ensure_packet_avail;
        if (UNLIKELY(memory_init_heap(&heap, requested_size) != MEMORY_GC_OK)) {
            fprintf(stderr, "Failed to allocate memory: %s:%i.\n", __FILE__, __LINE__);
            AVM_ABORT();
        }
        term pid = socket_data->controlling_process;
        term packet
            = socket_create_packet_term(op->buf, (ssize_t) transferred, binary ? 1 : 0, &heap, glb);
        term socket_pid = term_port_from_local_process_id(ctx->process_id);
        term socket_wrapper = create_tcp_socket_wrapper(socket_pid, &heap, glb);
        term msgs[3] = { TCP_ATOM, socket_wrapper, packet };
        term msg = port_heap_create_tuple_n(&heap, 3, msgs);
        port_send_message_nolock(glb, pid, msg);
        memory_destroy_heap(&heap, glb);

        win32_iocp_op_free(op);

        if (socket_data->active && socket_data->sockfd >= 0) {
            if (!arm_active_tcp_recv(ctx)) {
                active_tcp_send_closed(glb, ctx, socket_data);
            }
        }
        globalcontext_get_process_unlock(glb, ctx);
        return;
    }

    /* -------- Active UDP: {udp,...} + re-arm (never auto-close) -------- */
    if (is_active && is_recvfrom) {
        if (ctx == NULL || socket_data == NULL) {
            win32_iocp_op_free(op);
            return;
        }

        if (!ok) {
            /* Match L2a: deliver {udp, Socket, {error,...}} and keep listening. */
            BEGIN_WITH_STACK_HEAP(TUPLE_SIZE(3) + TUPLE_SIZE(3) + TUPLE_SIZE(2) + TUPLE_SIZE(2), heap);
            term pid = socket_data->controlling_process;
            term socket_pid = term_port_from_local_process_id(ctx->process_id);
            term socket_wrapper = create_udp_socket_wrapper(socket_pid, &heap, glb);
            WSASetLastError(wsa_err ? wsa_err : (int) GetLastError());
            win32_sock_error();
            term msgs[3] = { UDP_ATOM, socket_wrapper,
                port_heap_create_sys_error_tuple(&heap, RECVFROM_ATOM, errno) };
            term msg = port_heap_create_tuple_n(&heap, 3, msgs);
            port_send_message_nolock(glb, pid, msg);
            END_WITH_STACK_HEAP(heap, glb);
        } else {
            TRACE("socket_driver_iocp_complete: active UDP %lu bytes\n", (unsigned long) transferred);
            bool binary = socket_data->binary;
            int ensure_packet_avail;
            if (binary) {
                ensure_packet_avail = term_binary_heap_size(transferred);
            } else {
                ensure_packet_avail = (int) transferred * 2;
            }
            Heap heap;
            size_t requested_size
                = TUPLE_SIZE(5) + TUPLE_SIZE(3) + INET_ADDR6_TUPLE_SIZE + (size_t) ensure_packet_avail;
            if (UNLIKELY(memory_init_heap(&heap, requested_size) != MEMORY_GC_OK)) {
                fprintf(stderr, "Failed to allocate memory: %s:%i.\n", __FILE__, __LINE__);
                AVM_ABORT();
            }
            term pid = socket_data->controlling_process;
            term addr;
            term port;
            socket_peer_from_sockaddr(&op->addr, op->addr_len, &heap, &addr, &port);
            term packet = socket_create_packet_term(
                op->buf, (ssize_t) transferred, binary ? 1 : 0, &heap, glb);
            term socket_pid = term_port_from_local_process_id(ctx->process_id);
            term socket_wrapper = create_udp_socket_wrapper(socket_pid, &heap, glb);
            term msgs[5] = { UDP_ATOM, socket_wrapper, addr, port, packet };
            term msg = port_heap_create_tuple_n(&heap, 5, msgs);
            port_send_message_nolock(glb, pid, msg);
            memory_destroy_heap(&heap, glb);
        }

        win32_iocp_op_free(op);

        /* Always re-arm while active; UDP has no connection to tear down. */
        if (socket_data->active && socket_data->sockfd >= 0) {
            (void) arm_active_udp_recv(ctx);
        }
        globalcontext_get_process_unlock(glb, ctx);
        return;
    }

    /* -------- Passive TCP / UDP -------- */
    term reply_pid = term_from_local_process_id((uint32_t) op->reply_pid);

    if (!ok) {
        /*
         * TCP: map disconnects to {error, closed} and tear down the port.
         * UDP: always sys-error reply; datagram sockets stay open (L2a match).
         */
        bool as_closed = !is_recvfrom
            && (wsa_err == ERROR_NETNAME_DELETED || wsa_err == ERROR_CONNECTION_ABORTED
                || wsa_err == WSAECONNRESET || wsa_err == WSAECONNABORTED || wsa_err == WSAEDISCON
                || wsa_err == WSAENOTSOCK || wsa_err == WSAECONNREFUSED);
        BEGIN_WITH_STACK_HEAP(16, heap);
        term ref = term_from_ref_ticks(op->ref_ticks, &heap);
        term payload;
        if (as_closed) {
            payload = port_heap_create_error_tuple(&heap, globalcontext_make_atom(glb, closed_a));
        } else {
            WSASetLastError(wsa_err);
            win32_sock_error();
            payload = port_heap_create_sys_error_tuple(&heap, syscall_atom, errno);
        }
        term reply = port_heap_create_reply(&heap, ref, payload);
        port_send_message_nolock(glb, reply_pid, reply);
        END_WITH_STACK_HEAP(heap, glb);
        if (ctx != NULL) {
            if (!is_recvfrom) {
                mailbox_send(ctx, globalcontext_make_atom(glb, close_internal));
            }
            globalcontext_get_process_unlock(glb, ctx);
        }
        win32_iocp_op_free(op);
        return;
    }

    if (!is_recvfrom && transferred == 0) {
        /* TCP graceful peer close. (UDP zero-length datagram is valid data.) */
        BEGIN_WITH_STACK_HEAP(16, heap);
        term ref = term_from_ref_ticks(op->ref_ticks, &heap);
        term reply = port_heap_create_reply(&heap, ref,
            port_heap_create_error_tuple(&heap, globalcontext_make_atom(glb, closed_a)));
        port_send_message_nolock(glb, reply_pid, reply);
        END_WITH_STACK_HEAP(heap, glb);
        if (ctx != NULL) {
            mailbox_send(ctx, globalcontext_make_atom(glb, close_internal));
            globalcontext_get_process_unlock(glb, ctx);
        }
        win32_iocp_op_free(op);
        return;
    }

    /*
     * Passive TCP exact-length: accumulate short WSARecv completions until
     * req_length (MSG_WAITALL-like). UDP always completes one datagram.
     */
    if (!is_recvfrom && op->req_length > 0) {
        op->bytes_got += transferred;
        if (op->bytes_got < op->req_length) {
            if (ctx == NULL || socket_data == NULL || socket_data->sockfd < 0) {
                win32_iocp_op_free(op);
                if (ctx != NULL) {
                    globalcontext_get_process_unlock(glb, ctx);
                }
                return;
            }
            memset(&op->overlapped, 0, sizeof(op->overlapped));
            WSABUF wsabuf;
            wsabuf.buf = op->buf + op->bytes_got;
            wsabuf.len = (DWORD) (op->req_length - op->bytes_got);
            DWORD flags = 0;
            DWORD xfer = 0;
            int rc = WSARecv(op->socket, &wsabuf, 1, &xfer, &flags, &op->overlapped, NULL);
            if (rc == SOCKET_ERROR) {
                int wsa = WSAGetLastError();
                if (wsa != WSA_IO_PENDING) {
                    win32_sock_error();
                    BEGIN_WITH_STACK_HEAP(16, heap);
                    term ref = term_from_ref_ticks(op->ref_ticks, &heap);
                    term reply = port_heap_create_reply(&heap, ref,
                        port_heap_create_sys_error_tuple(&heap, RECV_ATOM, errno));
                    port_send_message_nolock(glb, reply_pid, reply);
                    END_WITH_STACK_HEAP(heap, glb);
                    globalcontext_get_process_unlock(glb, ctx);
                    win32_iocp_op_free(op);
                    return;
                }
            }
            win32_iocp_op_track(glb, op);
            socket_data->passive_op = op;
            globalcontext_get_process_unlock(glb, ctx);
            return;
        }
        transferred = op->bytes_got;
    }

    TRACE("socket_driver_iocp_complete: passive %s received %lu bytes\n",
        is_recvfrom ? "UDP" : "TCP", (unsigned long) transferred);

    bool binary = op->binary;
    if (socket_data != NULL) {
        binary = socket_data->binary;
    }

    int ensure_packet_avail;
    if (binary) {
        ensure_packet_avail = term_binary_heap_size(transferred);
    } else {
        ensure_packet_avail = (int) transferred * 2;
    }
    size_t heap_need = 20 + (size_t) ensure_packet_avail;
    if (is_recvfrom) {
        heap_need += INET_ADDR6_TUPLE_SIZE + TUPLE_SIZE(3);
    }
    Heap heap;
    if (UNLIKELY(memory_init_heap(&heap, heap_need) != MEMORY_GC_OK)) {
        fprintf(stderr, "Failed to allocate memory: %s:%i.\n", __FILE__, __LINE__);
        AVM_ABORT();
    }
    term ref = term_from_ref_ticks(op->ref_ticks, &heap);
    term packet = socket_create_packet_term(op->buf, (ssize_t) transferred, binary ? 1 : 0, &heap, glb);
    term payload;
    if (is_recvfrom) {
        term addr;
        term port;
        socket_peer_from_sockaddr(&op->addr, op->addr_len, &heap, &addr, &port);
        term addr_port_packet = port_heap_create_tuple3(&heap, addr, port, packet);
        payload = port_heap_create_ok_tuple(&heap, addr_port_packet);
    } else {
        payload = port_heap_create_ok_tuple(&heap, packet);
    }
    term reply = port_heap_create_reply(&heap, ref, payload);
    port_send_message_nolock(glb, reply_pid, reply);
    memory_destroy_heap(&heap, glb);

    if (ctx != NULL) {
        globalcontext_get_process_unlock(glb, ctx);
    }
    win32_iocp_op_free(op);
}
