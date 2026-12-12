/*
 * This file is part of AtomVM.
 *
 * Copyright 2023 by Paul Guyot <pguyot@kallisys.net>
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

#ifndef _INET_COMMON_H_
#define _INET_COMMON_H_

#include <interop.h>
#include <memory.h>
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define INET_ADDR4_TUPLE_SIZE TUPLE_SIZE(4)
#define INET_ADDR6_TUPLE_SIZE TUPLE_SIZE(8)

enum inet_domain
{
    InetInvalidDomain = 0,
    InetDomain,
    Inet6Domain
};

/**
 * @brief Parse an inet domain atom
 * @param domain the inet domain atom
 * @param global the global context
 * @returns InetDomain, Inet6Domain, or InetInvalidDomain
 */
enum inet_domain inet_atom_to_domain(term domain, GlobalContext *global);

/**
 * @brief Convert an inet domain enum to the matching atom
 */
term inet_domain_to_atom(enum inet_domain domain, GlobalContext *global);

enum inet_type
{
    InetInvalidType = 0,
    InetStreamType,
    InetDgramType
};

/**
 * @brief Parse an inet type
 * @param type the inet type atom
 * @param global the global context
 * @returns the parsed type
 */
enum inet_type inet_atom_to_type(term type, GlobalContext *global);

/**
 * @brief Convert an inet type to an atom
 * @param type the inet type
 * @param global the global context
 * @returns an atom representing the inet type
 */
term inet_type_to_atom(enum inet_type type, GlobalContext *global);

enum inet_protocol
{
    InetInvalidProtocol = 0,
    InetIpProtocol,
    InetTcpProtocol,
    InetUdpProtocol
};

/**
 * @brief Parse an inet protocol
 * @param protocol the inet protocol atom
 * @param global the global context
 * @returns the parsed protocol
 */
enum inet_protocol inet_atom_to_protocol(term protocol, GlobalContext *global);

/**
 * @brief Parse an inet IPv4 address tuple
 * @param addr_tuple    the tuple to parse
 * @returns the address as a uint32_t, in host order
 */
uint32_t inet_addr4_to_uint32(term addr_tuple);

/**
 * @brief Make an inet IPv4 address tuple
 * @param addr  the address to make as a tuple, as a uint32_t in host order
 * @param heap  the heap to build the tuple in
 * @returns the tuple
 * @details this function requires that at least INET_ADDR4_TUPLE_SIZE terms
 * are free on the heap.
 */
term inet_make_addr4(uint32_t addr, Heap *heap);

/**
 * @brief Make an inet IPv6 address tuple from 16 network-order bytes
 * @param addr  16-byte IPv6 address in network byte order
 * @param heap  the heap to build the tuple in
 * @returns 8-tuple of 0..65535 (OTP ip6_address())
 * @details Requires INET_ADDR6_TUPLE_SIZE free terms on the heap.
 */
term inet_make_addr6(const uint8_t addr[16], Heap *heap);

/**
 * @brief Parse an IPv6 8-tuple into 16 network-order bytes
 * @param addr_tuple 8-tuple of integers 0..65535
 * @param out        output buffer (16 bytes)
 * @returns true if the term is a valid IPv6 address tuple
 */
bool inet_addr6_to_bytes(term addr_tuple, uint8_t out[16]);

/**
 * @brief Classify a term as IPv4 or IPv6 address tuple
 * @param addr address term (4- or 8-tuple)
 * @returns InetDomain, Inet6Domain, or InetInvalidDomain
 */
enum inet_domain inet_addr_term_to_domain(term addr);

#ifdef __cplusplus
}
#endif

#endif
