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

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "atom.h"
#include "avm_version.h"
#include "avmpack.h"
#include "bif.h"
#include "context.h"
#include "defaultatoms.h"
#include "globalcontext.h"
#include "iff.h"
#include "module.h"
#include "sys.h"
#include "term.h"
#include "utils.h"

#define AVMPACK_TRAILER_MAGIC "AVMPACK!"
#define AVMPACK_TRAILER_MAGIC_LEN 8
#define AVMPACK_TRAILER_SIZE 16

struct Win32EmbeddedAVMPack
{
    struct AVMPackData base;
    HANDLE file_handle;
    HANDLE mapping_handle;
    const void *view_base;
};

static void win32_embedded_avm_pack_destructor(struct AVMPackData *obj, GlobalContext *global)
{
    UNUSED(global);
    struct Win32EmbeddedAVMPack *pack = CONTAINER_OF(obj, struct Win32EmbeddedAVMPack, base);
    if (pack->view_base) {
        UnmapViewOfFile(pack->view_base);
    }
    if (pack->mapping_handle) {
        CloseHandle(pack->mapping_handle);
    }
    if (pack->file_handle && pack->file_handle != INVALID_HANDLE_VALUE) {
        CloseHandle(pack->file_handle);
    }
    free(pack);
}

static const struct AVMPackInfo win32_embedded_avm_pack_info = {
    .destructor = win32_embedded_avm_pack_destructor
};

static uint64_t read_u64_le(const uint8_t *p)
{
    uint64_t val = 0;
    for (int i = 0; i < 8; ++i) {
        val |= ((uint64_t) p[i]) << (i * 8);
    }
    return val;
}

static struct Win32EmbeddedAVMPack *open_embedded_avm_trailer(void)
{
    wchar_t exe_path[4096];
    DWORD path_len = GetModuleFileNameW(NULL, exe_path, (DWORD) (sizeof(exe_path) / sizeof(exe_path[0])));
    if (path_len == 0 || path_len >= (DWORD) (sizeof(exe_path) / sizeof(exe_path[0]))) {
        return NULL;
    }

    HANDLE file_handle = CreateFileW(
        exe_path,
        GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_DELETE,
        NULL,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        NULL);
    if (file_handle == INVALID_HANDLE_VALUE) {
        return NULL;
    }

    LARGE_INTEGER file_size_li;
    if (!GetFileSizeEx(file_handle, &file_size_li) || file_size_li.QuadPart <= AVMPACK_TRAILER_SIZE) {
        CloseHandle(file_handle);
        return NULL;
    }
    uint64_t file_size = (uint64_t) file_size_li.QuadPart;

    HANDLE mapping_handle = CreateFileMappingW(file_handle, NULL, PAGE_READONLY, 0, 0, NULL);
    if (!mapping_handle) {
        CloseHandle(file_handle);
        return NULL;
    }

    const uint8_t *view = (const uint8_t *) MapViewOfFile(mapping_handle, FILE_MAP_READ, 0, 0, 0);
    if (!view) {
        CloseHandle(mapping_handle);
        CloseHandle(file_handle);
        return NULL;
    }

    const uint8_t *trailer = view + (file_size - AVMPACK_TRAILER_SIZE);
    if (memcmp(trailer + 8, AVMPACK_TRAILER_MAGIC, AVMPACK_TRAILER_MAGIC_LEN) != 0) {
        UnmapViewOfFile(view);
        CloseHandle(mapping_handle);
        CloseHandle(file_handle);
        return NULL;
    }

    uint64_t payload_size = read_u64_le(trailer);
    if (payload_size == 0 || payload_size > UINT32_MAX || payload_size > file_size - AVMPACK_TRAILER_SIZE) {
        UnmapViewOfFile(view);
        CloseHandle(mapping_handle);
        CloseHandle(file_handle);
        return NULL;
    }

    uint64_t payload_offset = file_size - AVMPACK_TRAILER_SIZE - payload_size;
    const void *payload_ptr = view + payload_offset;
    if (!avmpack_is_valid(payload_ptr, (uint32_t) payload_size)) {
        UnmapViewOfFile(view);
        CloseHandle(mapping_handle);
        CloseHandle(file_handle);
        return NULL;
    }

    struct Win32EmbeddedAVMPack *pack = malloc(sizeof(struct Win32EmbeddedAVMPack));
    if (IS_NULL_PTR(pack)) {
        UnmapViewOfFile(view);
        CloseHandle(mapping_handle);
        CloseHandle(file_handle);
        return NULL;
    }

    avmpack_data_init(&pack->base, &win32_embedded_avm_pack_info);
    pack->base.data = payload_ptr;
    pack->file_handle = file_handle;
    pack->mapping_handle = mapping_handle;
    pack->view_base = view;
    return pack;
}

static void print_help(const char *program_name)
{
    printf(
        "\n"
        "Syntax:\n"
        "\n"
        "    %s [-h] [-v] <path-to-avm-or-beam-file>+\n"
        "\n"
        "Options:\n"
        "\n"
        "    -h         Print this help and exit.\n"
        "    -v         Print the AtomVM version and exit.\n"
        "\n"
        "Example:\n"
        "\n"
        "    %s path\\to\\application.avm path\\to\\atomvmlib.avm\n"
        "\n",
        program_name, program_name);
}

int main(int argc, char **argv)
{
    struct Win32EmbeddedAVMPack *embedded_pack = open_embedded_avm_trailer();
    bool has_embedded_avm = (embedded_pack != NULL);

    int file_argc = 0;
    char **file_argv = NULL;

    if (!has_embedded_avm) {
        for (int i = 1; i < argc; ++i) {
            if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
                print_help(argv[0]);
                return EXIT_SUCCESS;
            }
            if (strcmp(argv[i], "-v") == 0 || strcmp(argv[i], "--version") == 0) {
                printf(ATOMVM_VERSION "\n");
                return EXIT_SUCCESS;
            }
            if (argv[i][0] == '-') {
                fprintf(stderr, "Unknown option: %s\n", argv[i]);
                print_help(argv[0]);
                return EXIT_FAILURE;
            }
            /* First non-option starts the file list (preserve order). */
            file_argc = argc - i;
            file_argv = &argv[i];
            break;
        }

        if (file_argc <= 0) {
            fprintf(stderr, "Syntax Error!  Missing .beam or .avm files.\n");
            print_help(argv[0]);
            return EXIT_FAILURE;
        }
    }

    GlobalContext *glb = globalcontext_new();
    if (IS_NULL_PTR(glb)) {
        if (embedded_pack) {
            win32_embedded_avm_pack_destructor(&embedded_pack->base, NULL);
        }
        fprintf(stderr, "Failed to create GlobalContext.\n");
        return EXIT_FAILURE;
    }

    Module *startup_module = NULL;

    if (has_embedded_avm) {
        term escript_atom = globalcontext_make_atom(glb, ATOM_STR("\x7", "escript"));
        embedded_pack->base.name_atom_id = term_to_atom_index(escript_atom);
        synclist_append(&glb->avmpack_data, &embedded_pack->base.avmpack_head);

        const void *startup_beam = NULL;
        const char *startup_module_name = NULL;
        uint32_t startup_beam_size = 0;
        avmpack_find_section_by_flag(embedded_pack->base.data, BEAM_START_FLAG, BEAM_START_FLAG,
            &startup_beam, &startup_beam_size, &startup_module_name);
        if (startup_beam) {
            embedded_pack->base.in_use = true;
            startup_module = module_new_from_iff_binary(glb, startup_beam, startup_beam_size);
            if (IS_NULL_PTR(startup_module)) {
                fprintf(stderr, "Cannot load startup module: %s\n",
                    startup_module_name ? startup_module_name : "(unknown)");
                globalcontext_destroy(glb);
                return EXIT_FAILURE;
            }
            globalcontext_insert_module(glb, startup_module);
            startup_module->module_platform_data = NULL;
        }
    } else {
        for (int i = 0; i < file_argc; ++i) {
            const char *path = file_argv[i];
            const char *ext = strrchr(path, '.');
            if (ext && _stricmp(ext, ".avm") == 0) {
                struct AVMPackData *avmpack_data;
                if (UNLIKELY(sys_open_avm_from_file(glb, path, &avmpack_data) != AVM_OPEN_OK)) {
                    fprintf(stderr, "Failed opening %s.\n", path);
                    globalcontext_destroy(glb);
                    return EXIT_FAILURE;
                }
                synclist_append(&glb->avmpack_data, &avmpack_data->avmpack_head);

                if (IS_NULL_PTR(startup_module)) {
                    const void *startup_beam = NULL;
                    const char *startup_module_name = NULL;
                    uint32_t startup_beam_size = 0;
                    avmpack_find_section_by_flag(avmpack_data->data, BEAM_START_FLAG, BEAM_START_FLAG,
                        &startup_beam, &startup_beam_size, &startup_module_name);

                    if (startup_beam) {
                        avmpack_data->in_use = true;
                        startup_module = module_new_from_iff_binary(glb, startup_beam, startup_beam_size);
                        if (IS_NULL_PTR(startup_module)) {
                            fprintf(stderr, "Cannot load startup module: %s\n",
                                startup_module_name ? startup_module_name : "(unknown)");
                            globalcontext_destroy(glb);
                            return EXIT_FAILURE;
                        }
                        globalcontext_insert_module(glb, startup_module);
                        startup_module->module_platform_data = NULL;
                    }
                }
            } else if (ext && _stricmp(ext, ".beam") == 0) {
                Module *mod = sys_load_module_from_file(glb, path);
                if (IS_NULL_PTR(mod)) {
                    fprintf(stderr, "Cannot load module: %s\n", path);
                    globalcontext_destroy(glb);
                    return EXIT_FAILURE;
                }
                globalcontext_insert_module(glb, mod);
                if (IS_NULL_PTR(startup_module) && module_search_exported_function(mod, START_ATOM_INDEX, 0) != 0) {
                    startup_module = mod;
                }
            } else {
                fprintf(stderr, "%s is not an AVM or a BEAM file.\n", path);
                globalcontext_destroy(glb);
                return EXIT_FAILURE;
            }
        }
    }

    run_result_t result;
    if (has_embedded_avm) {
        result = globalcontext_run(glb, startup_module, NULL, argc, argv);
    } else {
        result = globalcontext_run(glb, startup_module, stderr, 0, NULL);
    }

    int status = (result == RUN_SUCCESS) ? EXIT_SUCCESS : EXIT_FAILURE;
    globalcontext_destroy(glb);
    return status;
}
