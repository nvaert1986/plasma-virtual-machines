# SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
# SPDX-License-Identifier: GPL-2.0-or-later

# Guest boot tests (TST-5). They start real virtual machines, so they carry the label
# "itest" and are left out of "make check"; run them with "make itests".

include(ECMAddTests)

add_library(pvmitestsupport STATIC ${PROJECT_SOURCE_DIR}/tests/unit/inventedlogind.h ${PROJECT_SOURCE_DIR}/tests/unit/inventedudisks.h itestsupport.cpp)
target_link_libraries(pvmitestsupport PUBLIC plasmavmcore plasmavmdisplay Qt6::Gui Qt6::Test)
target_include_directories(pvmitestsupport PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/tests/unit)
target_compile_definitions(pvmitestsupport PUBLIC
    PVM_CLI_BINARY="$<TARGET_FILE:plasma-vm>"
    PVM_LAUNCHER_BINARY="$<TARGET_FILE:plasma-vm-launch>"
    PVM_SWITCH_BINARY="$<TARGET_FILE:plasma-vm-switch>"
    PVM_SETUP_BINARY="$<TARGET_FILE:plasma-vm-setup>"
    PVM_TEST_OSINFO_DIR="${PROJECT_SOURCE_DIR}/tests/unit/osinfo"
)

foreach(name lifecycle quick unattended firststart appliance copies snapshot encryption hotplug computer specialist network bridge devices media display hardware firmware dos sound window desktop)
    ecm_add_test(${name}itest.cpp TEST_NAME itest-${name} LINK_LIBRARIES pvmitestsupport)
    add_dependencies(itest-${name} plasma-vm plasma-vm-launch plasma-vm-switch plasma-vm-setup)
    set_tests_properties(itest-${name} PROPERTIES LABELS itest TIMEOUT 3600 RUN_SERIAL TRUE)
endforeach()
target_link_libraries(itest-window plasmavmapp)
target_link_libraries(itest-desktop plasmavmapp)
target_link_libraries(itest-sound plasmavmapp)
if(ECM_ENABLE_SANITIZERS MATCHES "address")
    set_tests_properties(itest-window itest-desktop itest-sound PROPERTIES ENVIRONMENT
        "LSAN_OPTIONS=suppressions=${PROJECT_SOURCE_DIR}/tests/lsan-window.supp:print_suppressions=0;ASAN_OPTIONS=fast_unwind_on_malloc=0")
endif()

# Makes the guest image with a desktop; see make-desktop-image.sh.
add_executable(itest-desktop-image desktopimage.cpp)
target_link_libraries(itest-desktop-image PRIVATE pvmitestsupport)
add_dependencies(itest-desktop-image plasma-vm plasma-vm-launch plasma-vm-switch plasma-vm-setup)

# Keyboard, mouse and full screen on a KWin of its own (TST-21). Its fake input protocol is only
# needed here.
find_package(PlasmaWaylandProtocols)
if(PlasmaWaylandProtocols_FOUND)
    add_library(pvmfakeinput STATIC)
    qt_generate_wayland_protocol_client_sources(pvmfakeinput FILES ${PLASMA_WAYLAND_PROTOCOLS_DIR}/fake-input.xml)
    target_link_libraries(pvmfakeinput PUBLIC Qt6::GuiPrivate Qt6::WaylandClient Wayland::Client)
    target_compile_options(pvmfakeinput PRIVATE -w)
    set_target_properties(pvmfakeinput PROPERTIES AUTOMOC OFF CXX_CLANG_TIDY "")
    target_include_directories(pvmfakeinput SYSTEM INTERFACE ${CMAKE_CURRENT_BINARY_DIR})

    ecm_add_test(captureitest.cpp TEST_NAME itest-capture LINK_LIBRARIES pvmitestsupport plasmavmapp pvmfakeinput)
    add_dependencies(itest-capture plasma-vm plasma-vm-launch plasma-vm-switch plasma-vm-setup)
    set_tests_properties(itest-capture PROPERTIES LABELS itest TIMEOUT 600 RUN_SERIAL TRUE)
    if(ECM_ENABLE_SANITIZERS MATCHES "address")
        set_tests_properties(itest-capture PROPERTIES ENVIRONMENT
            "LSAN_OPTIONS=suppressions=${PROJECT_SOURCE_DIR}/tests/lsan-capture.supp:print_suppressions=0;ASAN_OPTIONS=fast_unwind_on_malloc=0")
    endif()

    ecm_add_test(linksitest.cpp TEST_NAME itest-links LINK_LIBRARIES pvmitestsupport pvmfakeinput Qt6::Widgets)
    add_dependencies(itest-links plasma-vm plasma-vm-launch plasma-vm-switch plasma-vm-setup)
    set_tests_properties(itest-links PROPERTIES LABELS itest TIMEOUT 1200 RUN_SERIAL TRUE)

    if(PVM_BUILD_DOLPHIN_INTEGRATIONS)
        ecm_add_test(activationitest.cpp TEST_NAME itest-activation LINK_LIBRARIES pvmitestsupport plasmavmdolphin pvmfakeinput)
        target_compile_definitions(itest-activation PRIVATE PVM_APPLICATION_BINARY="$<TARGET_FILE:plasma-virtual-machines>")
        add_dependencies(itest-activation plasma-virtual-machines plasma-vm plasma-vm-launch)
        set_tests_properties(itest-activation PROPERTIES LABELS itest TIMEOUT 120 RUN_SERIAL TRUE)
        if(ECM_ENABLE_SANITIZERS MATCHES "address")
            set_tests_properties(itest-activation PROPERTIES ENVIRONMENT
                "LSAN_OPTIONS=suppressions=${PROJECT_SOURCE_DIR}/tests/lsan-capture.supp:print_suppressions=0;ASAN_OPTIONS=fast_unwind_on_malloc=0")
        endif()
    endif()
endif()
