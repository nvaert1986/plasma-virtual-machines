# SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
# SPDX-License-Identifier: GPL-2.0-or-later

add_library(plasmavmdisplay STATIC
    agentprotocol.cpp
    displayclient.cpp
    dmabufreader.cpp
    filetransfer.cpp
    framestore.cpp
    guestagent.cpp
    listener.cpp
)
set_target_properties(plasmavmdisplay PROPERTIES AUTOMOC ON POSITION_INDEPENDENT_CODE ON)
target_include_directories(plasmavmdisplay PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_link_libraries(plasmavmdisplay PUBLIC plasmavmcore Qt6::Gui)
target_link_libraries(plasmavmdisplay PUBLIC PkgConfig::Egl)
