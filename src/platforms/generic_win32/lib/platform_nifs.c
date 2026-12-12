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

#include "platform_nifs.h"

#include "atom.h"
#include "context.h"
#include "defaultatoms.h"
#include "globalcontext.h"
#include "nifs.h"
#include "term.h"
#include "utils.h"

#include <string.h>

#if ATOMVM_HAS_MBEDTLS
#include "memory.h"
#include "otp_crypto.h"
#include "otp_ssl.h"
#endif
#include "otp_net.h"
#include "otp_socket.h"

// #define ENABLE_TRACE
#include "trace.h"

#if ATOMVM_HAS_MBEDTLS
term nif_crypto_strong_rand_bytes(Context *ctx, int argc, term argv[]);

static term nif_atomvm_rand_bytes(Context *ctx, int argc, term argv[])
{
    return nif_crypto_strong_rand_bytes(ctx, argc, argv);
}

static term nif_atomvm_random(Context *ctx, int argc, term argv[])
{
    UNUSED(argc);
    UNUSED(argv);
    term ra[1] = { term_from_int(4) };
    term t = nif_atomvm_rand_bytes(ctx, 1, ra);
    if (term_is_invalid_term(t)) {
        return t;
    }
    uint32_t *r = (uint32_t *) term_binary_data(t);
    avm_int_t value = *r;
    if (UNLIKELY(memory_ensure_free(ctx, BOXED_INT_SIZE) != MEMORY_GC_OK)) {
        RAISE_ERROR(OUT_OF_MEMORY_ATOM);
    }
    return term_make_boxed_int(value, &ctx->heap);
}

static const struct Nif atomvm_rand_bytes_nif = {
    .base.type = NIFFunctionType,
    .nif_ptr = nif_atomvm_rand_bytes
};
static const struct Nif atomvm_random_nif = {
    .base.type = NIFFunctionType,
    .nif_ptr = nif_atomvm_random
};
#endif

static term nif_atomvm_platform(Context *ctx, int argc, term argv[])
{
    UNUSED(argc);
    UNUSED(argv);
    return globalcontext_make_atom(ctx->global, ATOM_STR("\xD", "generic_win32"));
}

static const struct Nif atomvm_platform_nif = {
    .base.type = NIFFunctionType,
    .nif_ptr = nif_atomvm_platform
};

const struct Nif *platform_nifs_get_nif(const char *nifname)
{
#if ATOMVM_HAS_MBEDTLS
    if (strcmp("atomvm:rand_bytes/1", nifname) == 0) {
        TRACE("Resolved platform nif %s ...\n", nifname);
        return &atomvm_rand_bytes_nif;
    }
    if (strcmp("atomvm:random/0", nifname) == 0) {
        TRACE("Resolved platform nif %s ...\n", nifname);
        return &atomvm_random_nif;
    }
#endif
    if (strcmp("atomvm:platform/0", nifname) == 0) {
        TRACE("Resolved platform nif %s ...\n", nifname);
        return &atomvm_platform_nif;
    }
#if ATOMVM_HAS_MBEDTLS
    {
        const struct Nif *nif = otp_crypto_nif_get_nif(nifname);
        if (nif) {
            return nif;
        }
    }
    {
        const struct Nif *nif = otp_ssl_nif_get_nif(nifname);
        if (nif) {
            return nif;
        }
    }
#endif
    {
        const struct Nif *nif = otp_net_nif_get_nif(nifname);
        if (nif) {
            return nif;
        }
    }
    {
        const struct Nif *nif = otp_socket_nif_get_nif(nifname);
        if (nif) {
            return nif;
        }
    }
    return NULL;
}
