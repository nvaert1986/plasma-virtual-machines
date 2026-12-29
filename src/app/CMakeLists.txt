# SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
# SPDX-License-Identifier: GPL-2.0-or-later

# Taking the keyboard and the mouse (inputcapture.cpp). A library of its own, because the generated
# code does not pass our own warnings.
add_library(plasmavmprotocols STATIC)
qt_generate_wayland_protocol_client_sources(plasmavmprotocols FILES
    ${WaylandProtocols_DATADIR}/unstable/keyboard-shortcuts-inhibit/keyboard-shortcuts-inhibit-unstable-v1.xml
    ${WaylandProtocols_DATADIR}/unstable/pointer-constraints/pointer-constraints-unstable-v1.xml
    ${WaylandProtocols_DATADIR}/unstable/relative-pointer/relative-pointer-unstable-v1.xml
)
target_link_libraries(plasmavmprotocols PUBLIC Qt6::GuiPrivate Qt6::WaylandClient Wayland::Client)
target_compile_options(plasmavmprotocols PRIVATE -w)
set_target_properties(plasmavmprotocols PROPERTIES AUTOMOC OFF CXX_CLANG_TIDY "")
target_include_directories(plasmavmprotocols SYSTEM INTERFACE ${CMAKE_CURRENT_BINARY_DIR})

# A library of its own, so that the window tests can use it.
add_library(plasmavmapp STATIC
    clipboardbridge.cpp
    dropdown.cpp
    formgroups.cpp
    grouporderdialog.cpp
    firststartedit.cpp
    fortigatestartdialog.cpp
    linuxinstalledit.cpp
    guestcommanddialog.cpp
    guestsound.cpp
    hints.cpp
    hostcheckdialog.cpp
    browsedialog.cpp
    capturedialog.cpp
    cardsedit.cpp
    clonedialog.cpp
    diskfilesdialog.cpp
    importdialog.cpp
    newvmname.cpp
    openrequest.cpp
    windowbrowse.cpp
    windowgroups.cpp
    windowrequests.cpp
    linkqualitydialog.cpp
    wrappedlabel.cpp
    inputcapture.cpp
    mainwindow.cpp
    manualwindow.cpp
    messages.cpp
    networklinkedit.cpp
    networkmapview.cpp
    networkmapwindow.cpp
    notifier.cpp
    newvmwizard.cpp
    osselector.cpp
    overviewpage.cpp
    physicaldiskdialog.cpp
    processorfields.cpp
    diskoptionsedit.cpp
    diskpassword.cpp
    serialportsedit.cpp
    screenbar.cpp
    screenfollower.cpp
    screenpreferences.cpp
    screentab.cpp
    screenwidget.cpp
    screenwindow.cpp
    serialtab.cpp
    sharedfoldersedit.cpp
    stepspages.cpp
    settingsdialog.cpp
    advancedpage.cpp
    linkspage.cpp
    sizeedit.cpp
    snapshotstab.cpp
    taskhandle.h
    trayicon.cpp
    typetextdialog.cpp
    unattendededit.cpp
    usageview.cpp
    usbdevicesedit.cpp
    vmlistmodel.cpp
)
qt_add_resources(plasmavmapp "appresources"
    PREFIX "/kxmlgui5/plasma-virtual-machines"
    FILES plasma-virtual-machinesui.rc
)
qt_add_resources(plasmavmapp "ownicons"
    PREFIX "/plasma-virtual-machines"
    BASE icons
    FILES icons/microsoft-windows.svg
)
# Found as if the theme had it, also when nothing is installed.
set(logo ${PROJECT_SOURCE_DIR}/data/sc-apps-io.github.nvaert1986.plasmavirtualmachines.svg)
set_source_files_properties(${logo} PROPERTIES QT_RESOURCE_ALIAS io.github.nvaert1986.plasmavirtualmachines.svg)
qt_add_resources(plasmavmapp "logo"
    PREFIX "/icons/hicolor/scalable/apps"
    FILES ${logo}
)
file(GLOB manual_pages CONFIGURE_DEPENDS ${PROJECT_SOURCE_DIR}/docs/manual/*.md ${PROJECT_SOURCE_DIR}/docs/manual/*/*.md)
qt_add_resources(plasmavmapp "manual"
    PREFIX "/manual"
    BASE ${PROJECT_SOURCE_DIR}/docs/manual
    FILES ${manual_pages}
)
set_target_properties(plasmavmapp PROPERTIES AUTOMOC ON)
target_include_directories(plasmavmapp PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(plasmavmapp PUBLIC
    plasmavmcore
    plasmavmdisplay
    Qt6::Widgets
    plasmavmprotocols
    KF6::ConfigCore
    KF6::ConfigWidgets
    KF6::CoreAddons
    KF6::GuiAddons
    KF6::I18n
    PkgConfig::PipeWire
    KF6::KIOGui
    KF6::KIOWidgets
    KF6::Notifications
    KF6::Parts
    KF6::StatusNotifierItem
    KF6::WidgetsAddons
    KF6::WindowSystem
    KF6::XmlGui
)

add_executable(plasma-virtual-machines main.cpp)
target_link_libraries(plasma-virtual-machines PRIVATE plasmavmapp KF6::Crash KF6::DBusAddons KF6::WindowSystem)
install(TARGETS plasma-virtual-machines ${KDE_INSTALL_TARGETS_DEFAULT_ARGS})
