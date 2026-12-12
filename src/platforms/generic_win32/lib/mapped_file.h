/*
 * This file is part of AtomVM.
 *
 * Copyright 2026 AtomVM contributors
 *
 * SPDX-License-Identifier: Apache-2.0 OR LGPL-2.1-or-later
 */

#ifndef _MAPPED_FILE_H_
#define _MAPPED_FILE_H_

typedef struct
{
    int fd; /* unused on Windows fread path; kept for API parity */
    void *mapped;
    unsigned long size;
} MappedFile;

extern MappedFile *mapped_file_open_beam(const char *file_name);
extern void mapped_file_close(MappedFile *mf);

#endif
