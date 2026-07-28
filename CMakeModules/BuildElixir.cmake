#
# This file is part of AtomVM.
#
# Copyright 2019-2020 Riccardo Binetti <rbino@gmx.com>
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#    http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.
#
# SPDX-License-Identifier: Apache-2.0 OR LGPL-2.1-or-later
#

# Path to packbeam launcher (escript or .cmd on Windows). Set by tools/packbeam.
if(NOT DEFINED AVM_PACKBEAM OR AVM_PACKBEAM STREQUAL "")
    set(AVM_PACKBEAM ${CMAKE_BINARY_DIR}/tools/packbeam/packbeam)
endif()

# Build a custom_command COMMAND list that:
#   1) creates beams + temp dirs (cmake -E make_directory)
#   2) runs elixirc into the temp dir
#   3) copies each known Elixir.<Module>.beam into beams/
#   4) removes the temp dir (cmake -E remove_directory)
#
# No shell, no PowerShell, no glob — module names must be listed explicitly.
macro(_elixir_compile_cmds _src_ex _tmp_dir _beams_dir)
    set(_elixir_cmds
        COMMAND ${CMAKE_COMMAND} -E make_directory ${_beams_dir} ${_tmp_dir}
        COMMAND ${ELIXIRC_PATH}
            --no-docs --no-debug-info --ignore-module-conflict
            -o ${_tmp_dir}/
            ${_src_ex}
    )
    foreach(_mod ${ARGN})
        list(APPEND _elixir_cmds
            COMMAND ${CMAKE_COMMAND} -E copy
                ${_tmp_dir}/Elixir.${_mod}.beam
                ${_beams_dir}/Elixir.${_mod}.beam
        )
    endforeach()
    list(APPEND _elixir_cmds
        COMMAND ${CMAKE_COMMAND} -E remove_directory ${_tmp_dir}
    )
endmacro()

# Compile a single .ex source that defines multiple modules.
# All module names must be listed, and OUTPUT names the variable
# that receives the beam paths (for passing to pack_archive).
#
# Usage:
#     compile_multi(json.ex
#         JSON
#         JSON.Encoder
#         JSON.Encoder.Atom
#         OUTPUT JSON_BEAMS
#     )
#     pack_archive(mylib ${MODULES} EXTRA_BEAMS ${JSON_BEAMS})
#
macro(compile_multi source_file)
    find_package(Elixir REQUIRED)
    set(_cm_modules "")
    set(_cm_outputs "")
    set(_cm_outvar "")
    set(_cm_in_output FALSE)
    foreach(_arg ${ARGN})
        if(_arg STREQUAL "OUTPUT")
            set(_cm_in_output TRUE)
        elseif(_cm_in_output)
            set(_cm_outvar "${_arg}")
        else()
            list(APPEND _cm_modules "${_arg}")
            list(APPEND _cm_outputs
                "${CMAKE_CURRENT_BINARY_DIR}/beams/Elixir.${_arg}.beam"
            )
        endif()
    endforeach()

    set(_cm_tmp "${CMAKE_CURRENT_BINARY_DIR}/beams.tmp.multi.${_cm_outvar}")
    set(_cm_beams "${CMAKE_CURRENT_BINARY_DIR}/beams")
    _elixir_compile_cmds(
        ${CMAKE_CURRENT_SOURCE_DIR}/${source_file}
        ${_cm_tmp}
        ${_cm_beams}
        ${_cm_modules}
    )

    add_custom_command(
        OUTPUT ${_cm_outputs}
        ${_elixir_cmds}
        DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/${source_file}
        COMMENT "Compiling ${source_file}"
        VERBATIM
    )
    set(${_cm_outvar} ${_cm_outputs})
endmacro()

macro(pack_archive avm_name)
    find_package(Elixir REQUIRED)

    # Parse EXTRA_BEAMS keyword from arguments
    set(_pa_modules "")
    set(_pa_extra "")
    set(_pa_in_extra FALSE)
    foreach(_arg ${ARGN})
        if(_arg STREQUAL "EXTRA_BEAMS")
            set(_pa_in_extra TRUE)
        elseif(_pa_in_extra)
            list(APPEND _pa_extra "${_arg}")
        else()
            list(APPEND _pa_modules "${_arg}")
        endif()
    endforeach()

    set(_pa_beams_dir ${CMAKE_CURRENT_BINARY_DIR}/beams)
    foreach(module_name ${_pa_modules})
        set(_pa_tmp ${CMAKE_CURRENT_BINARY_DIR}/beams.tmp.${module_name})
        _elixir_compile_cmds(
            ${CMAKE_CURRENT_SOURCE_DIR}/${module_name}.ex
            ${_pa_tmp}
            ${_pa_beams_dir}
            ${module_name}
        )
        add_custom_command(
            OUTPUT ${_pa_beams_dir}/Elixir.${module_name}.beam
            ${_elixir_cmds}
            DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/${module_name}.ex
            COMMENT "Compiling ${module_name}.ex"
            VERBATIM
        )
        set(BEAMS ${BEAMS} ${_pa_beams_dir}/Elixir.${module_name}.beam)
    endforeach()

    set(BEAMS ${BEAMS} ${_pa_extra})

    add_custom_target(
        ${avm_name}_beams ALL
        DEPENDS ${BEAMS}
    )

    if(AVM_RELEASE)
        set(INCLUDE_LINES "--remove_lines")
    else()
        set(INCLUDE_LINES "")
    endif()

    add_custom_command(
        OUTPUT ${avm_name}.avm
        DEPENDS ${avm_name}_beams PackBEAM ${BEAMS}
        COMMAND ${AVM_PACKBEAM} create ${INCLUDE_LINES} ${avm_name}.avm ${BEAMS}
        COMMENT "Packing archive ${avm_name}.avm"
        VERBATIM
    )

    add_custom_target(
        ${avm_name} ALL
        DEPENDS ${avm_name}.avm
    )
endmacro()

macro(pack_runnable avm_name main)
    find_package(Elixir REQUIRED)

    set(_pr_out ${CMAKE_CURRENT_BINARY_DIR}/Elixir.${main}.beam)
    set(_pr_tmp ${CMAKE_CURRENT_BINARY_DIR}/elixirc.tmp.${main})
    _elixir_compile_cmds(
        ${CMAKE_CURRENT_SOURCE_DIR}/${main}.ex
        ${_pr_tmp}
        ${CMAKE_CURRENT_BINARY_DIR}
        ${main}
    )
    # _elixir_compile_cmds copies into binary dir as Elixir.<main>.beam
    add_custom_command(
        OUTPUT ${_pr_out}
        ${_elixir_cmds}
        DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/${main}.ex
        COMMENT "Compiling ${main}.ex"
        VERBATIM
    )

    add_custom_target(
        ${avm_name}_main
        DEPENDS ${_pr_out}
    )

    if(AVM_RELEASE)
        set(INCLUDE_LINES "--remove_lines")
    else()
        set(INCLUDE_LINES "")
    endif()
    set(PACKBEAM_PRUNE_ARGS "")
    if(AVM_PRUNE_RUNNABLES)
        set(PACKBEAM_PRUNE_ARGS "-p")
    endif()

    foreach(archive_name ${ARGN})
        if(${archive_name} STREQUAL "exavmlib")
            set(ARCHIVES ${ARCHIVES} ${CMAKE_BINARY_DIR}/libs/${archive_name}/lib/${archive_name}.avm)
        else()
            set(ARCHIVES ${ARCHIVES} ${CMAKE_BINARY_DIR}/libs/${archive_name}/src/${archive_name}.avm)
        endif()
        set(ARCHIVE_TARGETS ${ARCHIVE_TARGETS} ${archive_name})
    endforeach()

    add_custom_command(
        OUTPUT ${avm_name}.avm
        DEPENDS ${avm_name}_main ${ARCHIVE_TARGETS} PackBEAM ${_pr_out} ${ARCHIVES}
        COMMAND ${AVM_PACKBEAM} create ${PACKBEAM_PRUNE_ARGS} -s Elixir.${main} ${INCLUDE_LINES} ${avm_name}.avm ${_pr_out} ${ARCHIVES}
        COMMENT "Packing runnable ${avm_name}.avm"
        VERBATIM
    )

    add_custom_target(
        ${avm_name} ALL
        DEPENDS ${avm_name}.avm
    )

endmacro()


macro(pack_test avm_name main)
    find_package(Elixir REQUIRED)

    if(AVM_DISABLE_JIT)
        set(precompiled_suffix "")
    else()
        set(precompiled_suffix "-${AVM_JIT_TARGET_ARCH}")
        set(ARCHIVES_TARGETS jit)
    endif()

    set(_pt_main_out ${CMAKE_CURRENT_BINARY_DIR}/Elixir.${main}.beam)
    set(_pt_main_tmp ${CMAKE_CURRENT_BINARY_DIR}/elixirc.tmp.${main})
    _elixir_compile_cmds(
        ${CMAKE_CURRENT_SOURCE_DIR}/${main}.ex
        ${_pt_main_tmp}
        ${CMAKE_CURRENT_BINARY_DIR}
        ${main}
    )
    add_custom_command(
        OUTPUT ${_pt_main_out}
        ${_elixir_cmds}
        DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/${main}.ex
        COMMENT "Compiling ${main}.ex"
        VERBATIM
    )

    add_custom_target(
        ${avm_name}_main
        DEPENDS ${_pt_main_out}
    )

    # Compile test modules
    foreach(module_name ${ARGN})
        set(_pt_mod_out ${CMAKE_CURRENT_BINARY_DIR}/Elixir.${module_name}.beam)
        set(_pt_mod_tmp ${CMAKE_CURRENT_BINARY_DIR}/elixirc.tmp.${module_name})
        _elixir_compile_cmds(
            ${CMAKE_CURRENT_SOURCE_DIR}/${module_name}.ex
            ${_pt_mod_tmp}
            ${CMAKE_CURRENT_BINARY_DIR}
            ${module_name}
        )
        add_custom_command(
            OUTPUT ${_pt_mod_out}
            ${_elixir_cmds}
            DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/${module_name}.ex
            COMMENT "Compiling ${module_name}.ex"
            VERBATIM
        )
        set(TEST_BEAMS ${TEST_BEAMS} ${_pt_mod_out})
    endforeach()

    add_custom_target(
        ${avm_name}_tests
        DEPENDS ${TEST_BEAMS}
    )

    if(AVM_RELEASE)
        set(INCLUDE_LINES "--remove_lines")
    else()
        set(INCLUDE_LINES "")
    endif()

    # Set up standard libraries
    set(ARCHIVE_TARGETS ${ARCHIVES_TARGETS} estdlib eavmlib exavmlib etest)
    foreach(archive_name ${ARCHIVE_TARGETS})
        if(${archive_name} STREQUAL "exavmlib")
            set(ARCHIVES ${ARCHIVES} ${CMAKE_BINARY_DIR}/libs/${archive_name}/lib/${archive_name}.avm)
        elseif(${archive_name} MATCHES "^estdlib$")
            set(ARCHIVES ${ARCHIVES} ${CMAKE_BINARY_DIR}/libs/${archive_name}/src/${archive_name}${precompiled_suffix}.avm)
        elseif(${archive_name} MATCHES "^jit$")
            set(ARCHIVES ${ARCHIVES} ${CMAKE_BINARY_DIR}/libs/jit/src/jit${precompiled_suffix}.avm)
        else()
            set(ARCHIVES ${ARCHIVES} ${CMAKE_BINARY_DIR}/libs/${archive_name}/src/${archive_name}.avm)
        endif()
    endforeach()

    add_custom_command(
        OUTPUT ${avm_name}.avm
        DEPENDS ${avm_name}_main ${avm_name}_tests ${ARCHIVE_TARGETS} PackBEAM ${_pt_main_out} ${TEST_BEAMS} ${ARCHIVES}
        COMMAND ${AVM_PACKBEAM} create ${INCLUDE_LINES} ${avm_name}.avm ${_pt_main_out} ${TEST_BEAMS} ${ARCHIVES}
        COMMENT "Packing test ${avm_name}.avm"
        VERBATIM
    )

    add_custom_target(
        ${avm_name} ALL
        DEPENDS ${avm_name}.avm
    )
endmacro()
