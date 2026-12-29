# SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
# SPDX-License-Identifier: GPL-2.0-or-later

add_subdirectory(core)
add_subdirectory(launcher)
add_subdirectory(setup)
add_subdirectory(switch)
add_subdirectory(cli)
add_subdirectory(display)
add_subdirectory(app)
if(PVM_BUILD_DOLPHIN_INTEGRATIONS)
    add_subdirectory(dolphin)
endif()
