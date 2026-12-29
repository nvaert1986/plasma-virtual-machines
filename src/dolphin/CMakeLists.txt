# SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
# SPDX-License-Identifier: GPL-2.0-or-later

# For Dolphin and every other program that uses the plugins of KIO. A package of its own (DOL-26), that links
# nothing of the application.

include(ECMInstallIcons)

# What is installed here can be installed apart: cmake --install <folder> --component dolphin
set(CMAKE_INSTALL_DEFAULT_COMPONENT_NAME dolphin)

add_library(plasmavmdolphin STATIC
    filekinds.cpp
    menufiller.cpp
    vmquery.cpp
)
set_target_properties(plasmavmdolphin PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(plasmavmdolphin PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(plasmavmdolphin PUBLIC KF6::I18n KF6::KIOCore KF6::KIOGui KF6::KIOWidgets Qt6::Widgets)
target_compile_definitions(plasmavmdolphin PUBLIC TRANSLATION_DOMAIN="plasma-virtual-machines" PRIVATE PVM_INSTALL_BINDIR="${KDE_INSTALL_FULL_BINDIR}")

kcoreaddons_add_plugin(plasmavirtualmachinesmenu SOURCES menuplugin.cpp INSTALL_NAMESPACE "kf6/kfileitemaction")
target_link_libraries(plasmavirtualmachinesmenu PRIVATE plasmavmdolphin)

kcoreaddons_add_plugin(plasmavirtualmachinesproperties SOURCES propertiesplugin.cpp INSTALL_NAMESPACE "kf6/propertiesdialog")
target_link_libraries(plasmavirtualmachinesproperties PRIVATE plasmavmdolphin)

kcoreaddons_add_plugin(plasmavirtualmachinesoverlay SOURCES overlayplugin.cpp INSTALL_NAMESPACE "kf6/overlayicon")
target_link_libraries(plasmavirtualmachinesoverlay PRIVATE plasmavmdolphin)

# The files in the disk of a guest: vmfiles:/ (BRW-9). The part that reads them is compiled into it.
kcoreaddons_add_plugin(kio_vmfiles
    SOURCES filesworker.cpp filesaddress.cpp ${PROJECT_SOURCE_DIR}/src/core/browse/guestfiles.cpp ${PROJECT_SOURCE_DIR}/src/core/util/result.cpp
    INSTALL_NAMESPACE "kf6/kio"
)
target_include_directories(kio_vmfiles PRIVATE ${PROJECT_SOURCE_DIR}/src/core)
target_link_libraries(kio_vmfiles PRIVATE plasmavmdolphin)

ecm_install_icons(ICONS sc-emblems-emblem-plasma-virtual-machines.svg DESTINATION ${KDE_INSTALL_ICONDIR} THEME hicolor)
