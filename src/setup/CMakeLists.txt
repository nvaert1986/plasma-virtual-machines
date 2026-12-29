# SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
# SPDX-License-Identifier: GPL-2.0-or-later

# Without Qt: it runs as root for a moment.
add_executable(plasma-vm-setup main.cpp cards.cpp takecards.cpp)
install(TARGETS plasma-vm-setup DESTINATION ${KDE_INSTALL_LIBEXECDIR})

configure_file(io.github.nvaert1986.plasmavirtualmachines.policy.in io.github.nvaert1986.plasmavirtualmachines.policy @ONLY)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/io.github.nvaert1986.plasmavirtualmachines.policy DESTINATION ${KDE_INSTALL_DATADIR}/polkit-1/actions)
