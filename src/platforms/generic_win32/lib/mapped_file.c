/*
 * This file is part of AtomVM.
 *
 * Copyright 2026 AtomVM contributors
 *
 * SPDX-License-Identifier: Apache-2.0 OR LGPL-2.1-or-later
 */

#include "mapped_file.h"

#include "utils.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

MappedFile *mapped_file_open_beam(const char *file_name)
{
    MappedFile *mf = malloc(sizeof(MappedFile));
    if (IS_NULL_PTR(mf)) {
        fprintf(stderr, "Unable to allocate MappedFile struct\n");
        return NULL;
    }
    mf->fd = -1;
    mf->mapped = NULL;
    mf->size = 0;

    FILE *f = fopen(file_name, "rb");
    if (IS_NULL_PTR(f)) {
        free(mf);
        fprintf(stderr, "Unable to open %s\n", file_name);
        return NULL;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        free(mf);
        return NULL;
    }
    long sz = ftell(f);
    if (sz < 0) {
        fclose(f);
        free(mf);
        return NULL;
    }
    if (fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        free(mf);
        return NULL;
    }

    void *buf = malloc((size_t) sz);
    if (IS_NULL_PTR(buf)) {
        fclose(f);
        free(mf);
        return NULL;
    }
    if (fread(buf, 1, (size_t) sz, f) != (size_t) sz) {
        free(buf);
        fclose(f);
        free(mf);
        fprintf(stderr, "Cannot read %s\n", file_name);
        return NULL;
    }
    fclose(f);

    mf->mapped = buf;
    mf->size = (unsigned long) sz;
    return mf;
}

void mapped_file_close(MappedFile *mf)
{
    free(mf->mapped);
    free(mf);
}
