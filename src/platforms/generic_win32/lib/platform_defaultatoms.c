/*
 * This file is part of AtomVM.
 *
 * Copyright 2019 Davide Bettio <davide@uninstall.it>
 * Copyright 2026 AtomVM contributors
 *
 * SPDX-License-Identifier: Apache-2.0 OR LGPL-2.1-or-later
 */

#include "platform_defaultatoms.h"

#include <stdlib.h>
#include <string.h>

void platform_defaultatoms_init(GlobalContext *glb)
{
#define X(name, lenstr, str) \
    lenstr str,

    static const char *const atoms[] = {
#include "platform_defaultatoms.def"

        NULL
    };
#undef X

    for (size_t i = 0; i < ATOM_FIRST_AVAIL_INDEX - PLATFORM_ATOMS_BASE_INDEX; i++) {
        if (UNLIKELY((size_t) atoms[i][0] != strlen(atoms[i] + 1))) {
            AVM_ABORT();
        }

        term atom_term = globalcontext_make_atom(glb, atoms[i]);
        if (UNLIKELY(term_to_atom_index(atom_term) != i + PLATFORM_ATOMS_BASE_INDEX)) {
            AVM_ABORT();
        }
    }
}
