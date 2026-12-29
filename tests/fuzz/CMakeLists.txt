# SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
# SPDX-License-Identifier: GPL-2.0-or-later

if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    message(FATAL_ERROR "The fuzz targets need clang (libFuzzer).")
endif()

# TST-4: one target per parser of outside data, plus the option escaping property.
set(targets vmconfig registry launchplan qmp qemuimg qemuoption display firmware switch agent relay snapshots hostlists archive media foreign cloudinit browse)
if(PVM_BUILD_DOLPHIN_INTEGRATIONS)
    list(APPEND targets dolphin)
endif()
foreach(target IN LISTS targets)
    add_executable(fuzz_${target} fuzz_${target}.cpp)
    target_link_libraries(fuzz_${target} PRIVATE plasmavmcore plasmavmdisplay plasmavmswitch plasmavmrelay)
    target_include_directories(fuzz_${target} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/../unit)
    target_compile_options(fuzz_${target} PRIVATE -fsanitize=fuzzer)
    target_link_options(fuzz_${target} PRIVATE -fsanitize=fuzzer)
endforeach()
if(PVM_BUILD_DOLPHIN_INTEGRATIONS)
    target_link_libraries(fuzz_dolphin PRIVATE plasmavmdolphin)
endif()
