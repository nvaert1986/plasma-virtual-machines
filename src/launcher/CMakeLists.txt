# SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
# SPDX-License-Identifier: GPL-2.0-or-later

# Without Qt: it runs as long as the VM does, and only moves bytes.
add_library(plasmavmrelay STATIC agentrelay.cpp agentstream.cpp)
target_include_directories(plasmavmrelay PUBLIC ${CMAKE_SOURCE_DIR}/src)

add_executable(plasma-vm-launch main.cpp)
target_link_libraries(plasma-vm-launch PRIVATE plasmavmcore plasmavmrelay)
install(TARGETS plasma-vm-launch DESTINATION ${KDE_INSTALL_LIBEXECDIR})
