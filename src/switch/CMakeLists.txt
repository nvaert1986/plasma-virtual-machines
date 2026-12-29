# SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
# SPDX-License-Identifier: GPL-2.0-or-later

# Without Qt: a small program that only moves frames. The application uses its text for the settings of a port.
add_library(plasmavmswitch STATIC frameswitch.cpp linksimulator.cpp portsettings.cpp)
set_target_properties(plasmavmswitch PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(plasmavmswitch PUBLIC ${CMAKE_SOURCE_DIR}/src)

add_executable(plasma-vm-switch main.cpp)
target_link_libraries(plasma-vm-switch PRIVATE plasmavmswitch)
install(TARGETS plasma-vm-switch DESTINATION ${KDE_INSTALL_LIBEXECDIR})
