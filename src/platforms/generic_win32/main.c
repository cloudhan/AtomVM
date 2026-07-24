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

#include <stdbool.h>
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
        "Windows MVP notes:\n"
        "  - Build with CMake + Ninja + MSVC only.\n"
        "  - Single scheduler; IOCP hub (wake + driver completions); NIF/select +\n"
        "    socket_driver accept/active via WSAPoll; passive IOCP arming next.\n"
        "\n"
        "Example:\n"
        "\n"
        "    %s path\\to\\application.avm path\\to\\atomvmlib.avm\n"
        "\n",
        program_name, program_name);
}

int main(int argc, char **argv)
{
    int file_argc = 0;
    char **file_argv = NULL;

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

    GlobalContext *glb = globalcontext_new();
    if (IS_NULL_PTR(glb)) {
        fprintf(stderr, "Failed to create GlobalContext.\n");
        return EXIT_FAILURE;
    }

    Module *startup_module = NULL;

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

    run_result_t result = globalcontext_run(glb, startup_module, stderr, 0, NULL);

    int status = (result == RUN_SUCCESS) ? EXIT_SUCCESS : EXIT_FAILURE;
    globalcontext_destroy(glb);
    return status;
}
