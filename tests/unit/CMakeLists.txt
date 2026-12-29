# SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
# SPDX-License-Identifier: GPL-2.0-or-later

include(ECMAddTests)

add_library(pvmtestsupport STATIC testsupport.cpp inventedmedia.h inventedudisks.h inventedwallet.h)
# In each test itself, because the linker leaves out what nobody calls.
target_sources(pvmtestsupport INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/ownsurroundings.cpp)
target_link_libraries(pvmtestsupport PUBLIC plasmavmcore plasmavmdisplay plasmavmswitch plasmavmrelay Qt6::Test)
target_include_directories(pvmtestsupport PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(pvmtestsupport PUBLIC
    PVM_TEST_OSINFO_DIR="${CMAKE_CURRENT_SOURCE_DIR}/osinfo"
    PVM_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../golden"
    PVM_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../data"
    PVM_CLI_BINARY="$<TARGET_FILE:plasma-vm>"
    PVM_LAUNCHER_BINARY="$<TARGET_FILE:plasma-vm-launch>"
    PVM_SWITCH_BINARY="$<TARGET_FILE:plasma-vm-switch>"
    PVM_SETUP_BINARY="$<TARGET_FILE:plasma-vm-setup>"
)

ecm_add_tests(
    vmconfigtest.cpp
    allocatortest.cpp
    vmstoretest.cpp
    registrytest.cpp
    qemuoptiontest.cpp
    commandlinetest.cpp
    qemuimgtest.cpp
    diskimporttest.cpp
    oslisttest.cpp
    uefiimagestest.cpp
    profiletest.cpp
    firststarttest.cpp
    importtest.cpp
    managetest.cpp
    guestcontroltest.cpp
    keyboardtest.cpp
    displaytest.cpp
    agenttest.cpp
    qmpprotocoltest.cpp
    qmpclienttest.cpp
    qmpsessiontest.cpp
    launchplantest.cpp
    linkstest.cpp
    usagetest.cpp
    unattendedtest.cpp
    utiltest.cpp
    hostchecktest.cpp
    hostliststest.cpp
    switchtest.cpp
    hotplugtest.cpp
    usbcontroltest.cpp
    snapshottest.cpp
    relaytest.cpp
    browsetest.cpp
    browsingtest.cpp
    cardstest.cpp
    dmabuftest.cpp
    imageusetest.cpp
    LINK_LIBRARIES pvmtestsupport
    TEST_NAMES_VAR unit_test_names
)

# It starts the tool hundreds of times, so what can run apart does.
add_executable(clitest clitest.cpp)
target_link_libraries(clitest PRIVATE pvmtestsupport)
target_compile_definitions(clitest PRIVATE PVM_DATA_DIRS="${CMAKE_BINARY_DIR}")
foreach(part others hardware encryptedDisks unattendedInstallation templates)
    add_test(NAME clitest-${part} COMMAND clitest)
    list(APPEND unit_test_names clitest-${part})
    list(APPEND cli_test_names clitest-${part})
endforeach()

# Each use of a password costs about a second of processor time, on purpose. So its parts run next to each other.
add_executable(encryptiontest encryptiontest.cpp)
target_link_libraries(encryptiontest PRIVATE pvmtestsupport)
foreach(part "secretFile;keyOfAThread;wallet" question content changePassword interruptedChange foreignImage manyPasswords copies)
    list(GET part 0 name)
    add_test(NAME encryptiontest-${name} COMMAND encryptiontest ${part})
    list(APPEND unit_test_names encryptiontest-${name})
    list(APPEND encryption_test_names encryptiontest-${name})
endforeach()

# On a bus of its own, where nobody but the test is the system tray (TST-40).
add_executable(traytest traytest.cpp)
target_link_libraries(traytest PRIVATE pvmtestsupport plasmavmapp)
add_test(NAME traytest COMMAND dbus-run-session -- $<TARGET_FILE:traytest>)
list(APPEND unit_test_names traytest)

# It never takes the name that KRunner of the desktop asks (TST-48).
add_executable(krunnertest krunnertest.cpp)
target_link_libraries(krunnertest PRIVATE pvmtestsupport)
target_compile_definitions(krunnertest PRIVATE PVM_DATA_DIR="${PROJECT_SOURCE_DIR}/data")
add_test(NAME krunnertest COMMAND krunnertest)
list(APPEND unit_test_names krunnertest)

add_executable(requesttest requesttest.cpp)
target_link_libraries(requesttest PRIVATE pvmtestsupport plasmavmapp)
add_test(NAME requesttest COMMAND requesttest)
list(APPEND unit_test_names requesttest)
add_dependencies(requesttest plasma-vm plasma-vm-launch)

if(PVM_BUILD_DOLPHIN_INTEGRATIONS)
    add_executable(dolphintest dolphintest.cpp ${PROJECT_SOURCE_DIR}/src/dolphin/filesaddress.cpp)
    target_link_libraries(dolphintest PRIVATE pvmtestsupport plasmavmdolphin)
    target_compile_definitions(dolphintest PRIVATE
        PVM_MENU_PLUGIN="$<TARGET_FILE:plasmavirtualmachinesmenu>"
        PVM_PROPERTIES_PLUGIN="$<TARGET_FILE:plasmavirtualmachinesproperties>"
        PVM_OVERLAY_PLUGIN="$<TARGET_FILE:plasmavirtualmachinesoverlay>"
        PVM_WORKER_PLUGIN="$<TARGET_FILE:kio_vmfiles>")
    add_executable(testkioworker kioworker.cpp)
    target_link_libraries(testkioworker PRIVATE ${CMAKE_DL_LIBS} Qt6::Core)
    # Apart, so that only this test finds that program.
    set_target_properties(testkioworker PROPERTIES OUTPUT_NAME kioworker)
    set_target_properties(dolphintest testkioworker PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/dolphintest.d)
    # Marks wait most of the time, so parts of it run next to each other.
    foreach(part RANGE 1 4)
        add_test(NAME dolphintest-${part} COMMAND dolphintest)
        list(APPEND dolphin_test_names dolphintest-${part})
    endforeach()
    list(APPEND unit_test_names ${dolphin_test_names})
    list(APPEND window_like_tests ${dolphin_test_names})
    add_dependencies(dolphintest plasma-vm plasma-vm-launch plasmavirtualmachinesmenu plasmavirtualmachinesproperties plasmavirtualmachinesoverlay kio_vmfiles testkioworker)
endif()

# It never shows anything on the desktop: the test takes the place of it (TST-42).
add_executable(notifytest notifytest.cpp)
target_link_libraries(notifytest PRIVATE pvmtestsupport plasmavmapp)
target_compile_definitions(notifytest PRIVATE PVM_NOTIFYRC="${PROJECT_SOURCE_DIR}/data/plasma-virtual-machines.notifyrc")
add_test(NAME notifytest COMMAND notifytest)
list(APPEND unit_test_names notifytest)

add_dependencies(launchplantest plasma-vm-launch)
add_test(NAME textstest COMMAND ${PROJECT_SOURCE_DIR}/tests/texts.sh ${PROJECT_SOURCE_DIR})
# Every text has a translation (LNG-2).
add_test(NAME translationtest COMMAND ${PROJECT_SOURCE_DIR}/po/update.sh --check)

# Its functions wait for windows most of the time, so parts of it run next to each other.
add_executable(windowtest windowtest.cpp)
target_link_libraries(windowtest PRIVATE pvmtestsupport plasmavmapp)
foreach(part RANGE 1 8)
    add_test(NAME windowtest-${part} COMMAND windowtest)
    list(APPEND window_test_names windowtest-${part})
endforeach()
list(APPEND unit_test_names ${window_test_names})
add_dependencies(windowtest plasma-vm plasma-vm-launch pofiles)
target_compile_definitions(windowtest PRIVATE PVM_LOCALE_DIR="${CMAKE_BINARY_DIR}/locale")
if(ECM_ENABLE_SANITIZERS MATCHES "address")
    set_tests_properties(${window_test_names} traytest requesttest ${window_like_tests} PROPERTIES ENVIRONMENT
        "LSAN_OPTIONS=suppressions=${PROJECT_SOURCE_DIR}/tests/lsan-window.supp:print_suppressions=0;ASAN_OPTIONS=fast_unwind_on_malloc=0")
    # What the driver of a graphics card keeps for as long as a program runs.
    set_tests_properties(dmabuftest PROPERTIES ENVIRONMENT "LSAN_OPTIONS=suppressions=${PROJECT_SOURCE_DIR}/tests/lsan-graphics.supp:print_suppressions=0")
    # The checksums of an exported VM come from OpenSSL, which keeps what it loaded.
    set_tests_properties(managetest importtest browsingtest ${cli_test_names} PROPERTIES ENVIRONMENT
        "LSAN_OPTIONS=suppressions=${PROJECT_SOURCE_DIR}/tests/lsan-openssl.supp:print_suppressions=0")
endif()

add_dependencies(clitest plasma-vm plasma-vm-launch pofiles)
add_dependencies(switchtest plasma-vm-switch)
add_dependencies(hostchecktest plasma-vm-setup)

if(ECM_ENABLE_SANITIZERS MATCHES "thread")
    set(unit_test_targets ${unit_test_names} clitest encryptiontest windowtest)
    if(PVM_BUILD_DOLPHIN_INTEGRATIONS)
        list(APPEND unit_test_targets dolphintest)
    endif()
    list(FILTER unit_test_targets EXCLUDE REGEX "-")
    foreach(unit_test IN LISTS unit_test_targets)
        target_sources(${unit_test} PRIVATE ${PROJECT_SOURCE_DIR}/tests/tsanjoin.cpp)
    endforeach()
    # Qt Test's watchdog thread is never joined, hence no thread leak reports.
    set_tests_properties(${unit_test_names} PROPERTIES ENVIRONMENT "TSAN_OPTIONS=report_thread_leaks=0")
    # Tests that use D-Bus, KIO or several windows. The others go without: see the file.
    set(library_tests browsingtest dmabuftest hostchecktest hostliststest importtest krunnertest linkstest managetest notifytest oslisttest profiletest requesttest snapshottest traytest usagetest usbcontroltest
        ${cli_test_names} ${encryption_test_names} ${window_like_tests} ${window_test_names})
    set_tests_properties(${library_tests} PROPERTIES ENVIRONMENT
        "TSAN_OPTIONS=report_thread_leaks=0:suppressions=${PROJECT_SOURCE_DIR}/tests/tsan-dbus.supp")
endif()
add_dependencies(utiltest plasma-vm-launch)

if(PVM_BUILD_DOLPHIN_INTEGRATIONS)
    foreach(part RANGE 1 4)
        set_property(TEST dolphintest-${part} APPEND PROPERTY ENVIRONMENT "PVM_TEST_PART=${part}/4")
    endforeach()
endif()
foreach(part RANGE 1 8)
    set_property(TEST windowtest-${part} APPEND PROPERTY ENVIRONMENT "PVM_TEST_PART=${part}/8")
endforeach()
foreach(part others hardware encryptedDisks unattendedInstallation templates)
    set_property(TEST clitest-${part} APPEND PROPERTY ENVIRONMENT "PVM_TEST_PART=${part}")
endforeach()
set_property(TEST traytest APPEND PROPERTY ENVIRONMENT "PVM_PRIVATE_BUS=1;QT_QPA_PLATFORM=offscreen")

# No unit test opens /dev/kvm (TST-43). TestSupport does the same for a test that is started by hand.
set_property(TEST ${unit_test_names} APPEND PROPERTY ENVIRONMENT "PLASMA_VM_NO_KVM_PROBE=1")
# No test asks the wallet of the desktop (TST-40).
set_property(TEST ${unit_test_names} APPEND PROPERTY ENVIRONMENT "PLASMA_VM_WALLET_BUS=unix:path=/nonexistent")
