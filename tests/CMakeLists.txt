# SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
# SPDX-License-Identifier: GPL-2.0-or-later

add_subdirectory(unit)

if(PVM_BUILD_FUZZERS)
    add_subdirectory(fuzz)
endif()

add_subdirectory(itests)
