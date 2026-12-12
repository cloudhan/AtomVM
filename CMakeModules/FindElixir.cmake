#
# This file is part of AtomVM.
#
# Copyright 2019 Riccardo Binetti <rbino@gmx.com>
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

if(NOT DEFINED Elixir_FOUND)
    # Prefer the Windows launcher; the extensionless elixirc is a POSIX sh script.
    if(WIN32)
        find_program(ELIXIRC_PATH NAMES elixirc.bat elixirc)
    else()
        find_program(ELIXIRC_PATH NAMES elixirc)
    endif()

    if(ELIXIRC_PATH)
        message(STATUS "Found Elixir: ${ELIXIRC_PATH}")
        set(Elixir_FOUND TRUE)
    else()
        set(Elixir_FOUND FALSE)
        if(Elixir_FIND_REQUIRED)
            message(FATAL_ERROR "Elixir compiler (elixirc) not found")
        endif()
    endif()
endif()
