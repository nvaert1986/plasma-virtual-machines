# SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
# SPDX-License-Identifier: GPL-2.0-or-later

configure_file(pvm_buildconfig.h.in ${CMAKE_CURRENT_BINARY_DIR}/pvm_buildconfig.h @ONLY)

add_library(plasmavmcore STATIC
    ${PROJECT_SOURCE_DIR}/src/setup/cards.cpp
    browse/browsing.cpp
    browse/guestfiles.cpp
    browse/partitiontable.cpp
    browse/udisks.cpp
    config/allocator.cpp
    config/forwardspec.cpp
    config/hardware.cpp
    config/jsonreader.cpp
    config/vmconfig.cpp
    config/vmstore.cpp
    firmware/uefiimages.cpp
    host/bridgeattach.cpp
    host/hostcards.cpp
    host/hostcheck.cpp
    host/hostnetwork.cpp
    host/hostsetup.cpp
    host/diskaccess.cpp
    host/hostuse.cpp
    host/processor.cpp
    host/physicaldisks.cpp
    host/qemuprobe.cpp
    host/usbdevices.cpp
    keyboard/keyboardlayouts.cpp
    keyboard/keycodes.cpp
    keyboard/texttyper.cpp
    lifecycle/autostart.cpp
    lifecycle/capture.cpp
    lifecycle/lastexit.cpp
    lifecycle/grouporder.cpp
    lifecycle/memoryblocks.cpp
    lifecycle/otherviewer.cpp
    lifecycle/krunner.cpp
    lifecycle/sleepguard.cpp
    lifecycle/throwaway.cpp
    lifecycle/guestcommand.cpp
    lifecycle/guestcontrol.cpp
    lifecycle/hotplug.cpp
    lifecycle/launchplan.cpp
    lifecycle/runningconfig.cpp
    lifecycle/systemd.cpp
    lifecycle/usage.cpp
    lifecycle/usbcontrol.cpp
    lifecycle/userunits.cpp
    lifecycle/systemd_p.h
    lifecycle/vmcontrol.cpp
    lifecycle/vmmonitor.cpp
    manage/groupexport.cpp
    manage/inventory.cpp
    manage/networkmap.cpp
    manage/imageuse.cpp
    manage/sharedfolders.cpp
    manage/copytools.cpp
    manage/diskfiles.cpp
    manage/encrypteddisks.cpp
    manage/foreignhyperv.cpp
    manage/foreignvm.cpp
    manage/foreignvmware.cpp
    manage/hypervtree.cpp
    manage/sharedimages.cpp
    manage/templates.cpp
    manage/vmcopy.cpp
    manage/vmexport.cpp
    manage/vmimport.cpp
    manage/vmmanager.cpp
    notify/desktopnotice.cpp
    notify/notifications.cpp
    osinfo/osgroups.cpp
    osinfo/oslist.cpp
    profile/appliances.cpp
    profile/profile.cpp
    qemu/commandline.cpp
    qemu/plugcommands.cpp
    qemu/qemuimg.cpp
    qemu/qemuoption.cpp
    qmp/qemuguestagent.cpp
    qmp/qmpclient.cpp
    qmp/qmpprotocol.cpp
    qmp/qmpsession.cpp
    registry/groups.cpp
    registry/localaccess.cpp
    registry/registry.cpp
    snapshot/autosnapshots.cpp
    snapshot/snapshotindex.cpp
    snapshot/snapshots.cpp
    storage/diskimport.cpp
    storage/diskkey.cpp
    storage/tararchive.cpp
    storage/wallet.cpp
    unattended/answerfile.cpp
    unattended/cloudinit.cpp
    unattended/firststart.cpp
    unattended/isowriter.cpp
    unattended/linuxanswers.cpp
    unattended/linuxmedia.cpp
    unattended/passwordhash.cpp
    unattended/udfimage.cpp
    unattended/unattendedinstall.cpp
    unattended/windowsmedia.cpp
    unattended/windowsregional.cpp
    util/background.cpp
    util/fileio.cpp
    util/paths.cpp
    util/process.cpp
    util/result.cpp
    util/secretfile.cpp
    util/unixsocket.cpp
)

set_target_properties(plasmavmcore PROPERTIES AUTOMOC ON POSITION_INDEPENDENT_CODE ON)

target_compile_definitions(plasmavmcore PUBLIC TRANSLATION_DOMAIN="plasma-virtual-machines")

target_include_directories(plasmavmcore PRIVATE ${PROJECT_SOURCE_DIR}/src)
target_include_directories(plasmavmcore PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_BINARY_DIR}
    ${PROJECT_BINARY_DIR}
)

target_link_libraries(plasmavmcore PUBLIC
    Qt6::Core
    Qt6::Network
    Qt6::DBus
    KF6::Archive
    KF6::I18n
    KF6::ConfigCore
    KF6::CoreAddons
    PkgConfig::Udev
    plasmavmswitch
)
target_link_libraries(plasmavmcore PRIVATE PkgConfig::XkbCommon PkgConfig::Crypt)
if(TARGET PkgConfig::Libosinfo)
    target_link_libraries(plasmavmcore PRIVATE PkgConfig::Libosinfo)
endif()
