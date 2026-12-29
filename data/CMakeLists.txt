# SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
# SPDX-License-Identifier: GPL-2.0-or-later

include(ECMInstallIcons)

install(PROGRAMS io.github.nvaert1986.plasmavirtualmachines.desktop DESTINATION ${KDE_INSTALL_APPDIR})
install(FILES plasma-virtual-machines.notifyrc DESTINATION ${KDE_INSTALL_KNOTIFYRCDIR})
install(FILES io.github.nvaert1986.plasmavirtualmachines.metainfo.xml DESTINATION ${KDE_INSTALL_METAINFODIR})
install(FILES plasma-virtual-machines.xml DESTINATION ${KDE_INSTALL_MIMEDIR})
ecm_install_icons(ICONS sc-apps-io.github.nvaert1986.plasmavirtualmachines.svg DESTINATION ${KDE_INSTALL_ICONDIR} THEME hicolor)

# KRunner asks over D-Bus, and the bus starts the answering service (KRU-2).
configure_file(io.github.nvaert1986.plasmavirtualmachines.runner.service.in io.github.nvaert1986.plasmavirtualmachines.runner.service @ONLY)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/io.github.nvaert1986.plasmavirtualmachines.runner.service DESTINATION ${KDE_INSTALL_DBUSSERVICEDIR})
install(FILES plasma-runner-plasmavirtualmachines.desktop DESTINATION ${KDE_INSTALL_DATAROOTDIR}/krunner/dbusplugins)
