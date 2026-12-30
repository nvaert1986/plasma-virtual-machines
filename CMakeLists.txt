# SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
# SPDX-License-Identifier: GPL-2.0-or-later

cmake_minimum_required(VERSION 3.25)

project(plasma-virtual-machines VERSION 1.0.0 LANGUAGES C CXX)
# Empty for a real release. CMake itself knows only numbers.
set(PVM_PRERELEASE "beta2")

set(QT_MIN_VERSION "6.8.0")
set(KF_MIN_VERSION "6.13.0")

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(ECM ${KF_MIN_VERSION} REQUIRED NO_MODULE)
set(CMAKE_MODULE_PATH ${ECM_MODULE_PATH})

include(KDEInstallDirs6)
include(KDECMakeSettings)
include(KDECompilerSettings NO_POLICY_SCOPE)
include(KDEClangFormat)

include(ECMEnableSanitizers)
include(FeatureSummary)

option(PVM_WERROR "Treat compiler warnings as errors (development builds)" OFF)
option(PVM_RUN_FROM_BUILD "Programs in the build folder use the helpers beside them (development builds)" OFF)
if(PVM_RUN_FROM_BUILD)
    set(PVM_BUILD_BIN_DIR "${PROJECT_BINARY_DIR}/bin")
endif()
option(PVM_BUILD_DOLPHIN_INTEGRATIONS "Build the menus, properties and marks for Dolphin" ON)
option(PVM_BUILD_FUZZERS "Build the libFuzzer targets (needs clang)" OFF)
option(PVM_BUILD_PROTOTYPES "Build the throwaway prototypes" OFF)
option(PVM_COVERAGE "Instrument for source based coverage (needs clang)" OFF)

option(PVM_ONLY_DOLPHIN_INTEGRATIONS "Build nothing but those, for a package of their own" OFF)
if(PVM_ONLY_DOLPHIN_INTEGRATIONS)
    find_package(Qt6 ${QT_MIN_VERSION} REQUIRED COMPONENTS Core Gui Widgets)
    find_package(KF6 ${KF_MIN_VERSION} REQUIRED COMPONENTS CoreAddons I18n KIO)
    add_compile_definitions(QT_NO_CAST_FROM_ASCII QT_NO_CAST_TO_ASCII QT_NO_KEYWORDS)
    add_subdirectory(src/dolphin)
    feature_summary(WHAT ALL INCLUDE_QUIET_PACKAGES FATAL_ON_MISSING_REQUIRED_PACKAGES)
    return()
endif()

find_package(Qt6 ${QT_MIN_VERSION} REQUIRED COMPONENTS Core Network DBus Gui WaylandClient Widgets)
if(Qt6_VERSION VERSION_GREATER_EQUAL 6.10)
    # Before that it came with Gui.
    find_package(Qt6 ${QT_MIN_VERSION} REQUIRED COMPONENTS GuiPrivate)
endif()
if(Qt6_VERSION VERSION_GREATER_EQUAL 6.12)
    # The tables of a Wayland protocol stay inside the library that uses them.
    qt_policy(SET QTP0006 NEW)
endif()
find_package(Wayland REQUIRED COMPONENTS Client)
find_package(WaylandProtocols REQUIRED)
find_package(KF6 ${KF_MIN_VERSION} REQUIRED COMPONENTS
    Archive Config ConfigWidgets CoreAddons Crash DBusAddons GuiAddons I18n KIO Notifications Parts StatusNotifierItem WidgetsAddons WindowSystem XmlGui
)

find_package(PkgConfig REQUIRED)
# To follow which USB devices are plugged in, and what is known about disks.
pkg_check_modules(Udev REQUIRED IMPORTED_TARGET libudev>=250)
# To type a text into a guest with another keyboard layout.
pkg_check_modules(XkbCommon REQUIRED IMPORTED_TARGET xkbcommon>=1.5)
# For the hash of a password for a new guest.
pkg_check_modules(Crypt REQUIRED IMPORTED_TARGET libxcrypt>=4.4)
# To show what a guest with 3D acceleration draws on the graphics card.
pkg_check_modules(Egl REQUIRED IMPORTED_TARGET egl)
# To mute a virtual machine. QEMU itself plays the sound.
pkg_check_modules(PipeWire REQUIRED IMPORTED_TARGET libpipewire-0.3>=1.0)

option(PVM_WITH_LIBOSINFO "Use libosinfo for the list of operating systems" ON)
if(PVM_WITH_LIBOSINFO)
    pkg_check_modules(Libosinfo IMPORTED_TARGET libosinfo-1.0)
endif()
if(TARGET PkgConfig::Libosinfo)
    set(PVM_HAVE_LIBOSINFO 1)
else()
    set(PVM_HAVE_LIBOSINFO 0)
endif()
add_feature_info(Libosinfo PVM_HAVE_LIBOSINFO "names, defaults and ISO detection for operating systems")

set(PVM_VERSION_TEXT "${PROJECT_VERSION}")
if(PVM_PRERELEASE)
    string(APPEND PVM_VERSION_TEXT "-${PVM_PRERELEASE}")
endif()
configure_file(src/core/pvm_version.h.in "${CMAKE_CURRENT_BINARY_DIR}/pvm_version.h" @ONLY)

add_compile_options(-Wall -Wextra -Wshadow -Wconversion -Wnon-virtual-dtor -Wold-style-cast -Woverloaded-virtual -Wformat=2)
if(PVM_WERROR)
    add_compile_options(-Werror)
endif()
if(CMAKE_BUILD_TYPE STREQUAL "Debug")
    add_compile_definitions(_GLIBCXX_ASSERTIONS)
endif()
if(ECM_ENABLE_SANITIZERS MATCHES "undefined")
    add_compile_options(-fno-sanitize-recover=undefined)
endif()
if(PVM_BUILD_FUZZERS)
    # Coverage feedback for libFuzzer in every target, not only the fuzz entry points.
    add_compile_options(-fsanitize=fuzzer-no-link)
endif()
if(PVM_COVERAGE)
    add_compile_options(-fprofile-instr-generate -fcoverage-mapping)
    add_link_options(-fprofile-instr-generate)
endif()

add_subdirectory(src)

add_subdirectory(data)

if(BUILD_TESTING)
    find_package(Qt6 ${QT_MIN_VERSION} REQUIRED COMPONENTS Test)
    add_subdirectory(tests)
endif()

if(PVM_BUILD_PROTOTYPES)
    add_subdirectory(prototypes/dbus-display)
endif()

if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/po)
    ki18n_install(po)
endif()

file(GLOB_RECURSE PVM_CLANG_FORMAT_SOURCES src/*.cpp src/*.h tests/*.cpp tests/*.h)
kde_clang_format(${PVM_CLANG_FORMAT_SOURCES})

feature_summary(WHAT ALL INCLUDE_QUIET_PACKAGES FATAL_ON_MISSING_REQUIRED_PACKAGES)
