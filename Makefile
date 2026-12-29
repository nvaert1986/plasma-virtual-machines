# SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Entry points for the checks described in docs/design-goals.md section 5.
#
#   make check        build and run unit and golden tests under ASan and UBSan
#   make run          the application from the release build, without installing it
#   make run-dolphin  Dolphin with the plugins, without installing them
#   make tsan         the same tests under ThreadSanitizer
#   make quality      clang-tidy, clazy and cppcheck
#   make fuzz-short   every fuzz target for FUZZ_SECONDS seconds
#   make itests       guest boot tests (see tests/itests/README.md)
#   make dist VERSION=<x.y.z>  the source of a tagged version, for the packages in packaging/
#   make coverage     coverage report for the core library
#
# JOBS=<n> limits parallelism; CPUS=<list> pins everything with taskset.
# All heavy commands run at the lowest CPU and I/O priority.

JOBS ?= $(shell nproc)
CPUS ?=
FUZZ_SECONDS ?= 30
PVM_TEST_DIR ?= /mnt/vm2/plasma-virtual-machines

LOW := nice -n 19 ionice -c3
ifneq ($(CPUS),)
LOW += taskset -c $(CPUS)
endif

.PHONY: dist run run-dutch run-dolphin check tsan quality fuzz-short itests coverage build release clean

build/%/build.ninja:
	$(LOW) cmake --preset $*

build: build/dev/build.ninja
	$(LOW) cmake --build build/dev -j $(JOBS)

check: build
	@grep -q '^ECM_ENABLE_SANITIZERS:.*=address' build/dev/CMakeCache.txt || { echo 'build/dev was configured without AddressSanitizer; remove that folder' >&2; exit 1; }
	cd build/dev && $(LOW) ctest --output-on-failure -j $(JOBS) -LE itest

tsan: build/tsan/build.ninja
	@grep -q '^ECM_ENABLE_SANITIZERS:.*=thread$$' build/tsan/CMakeCache.txt || { echo 'build/tsan was configured without ThreadSanitizer; remove that folder' >&2; exit 1; }
	$(LOW) cmake --build build/tsan -j $(JOBS)
	cd build/tsan && $(LOW) ctest --output-on-failure -j $(JOBS) -LE itest

release: build/release/build.ninja
	$(LOW) cmake --build build/release -j $(JOBS)

run: release
	build/release/bin/plasma-virtual-machines

# In Dutch, whatever the language of the desktop is.
run-dutch: release
	LC_ALL=nl_NL.UTF-8 LANGUAGE=nl XDG_DATA_DIRS="$(CURDIR)/build/release:$${XDG_DATA_DIRS:-/usr/local/share:/usr/share}" \
	build/release/bin/plasma-virtual-machines

# Opens a window of Dolphin with the plugins of this folder, and installs nothing. Other windows do not have them.
run-dolphin: release
	cmake --install build/release --prefix "$(CURDIR)/build/dolphin" --component dolphin > /dev/null
	QT_PLUGIN_PATH="$(CURDIR)/build/dolphin/lib64/qt6/plugins:$(CURDIR)/build/dolphin/lib/qt6/plugins:$$QT_PLUGIN_PATH" \
	XDG_DATA_DIRS="$(CURDIR)/build/dolphin/share:$${XDG_DATA_DIRS:-/usr/local/share:/usr/share}" \
	PLASMA_VM_CLI="$(CURDIR)/build/release/bin/plasma-vm" \
	PLASMA_VM_APPLICATION="$(CURDIR)/build/release/bin/plasma-virtual-machines" \
	dolphin --new-window

quality: build
	$(LOW) tests/quality.sh build/dev $(JOBS)

fuzz-short: build/fuzz/build.ninja
	$(LOW) cmake --build build/fuzz -j $(JOBS)
	$(LOW) tests/fuzz/run-short.sh build/fuzz $(FUZZ_SECONDS) $(JOBS) "$(PVM_TEST_DIR)/fuzz"

itests: build
	PVM_TEST_DIR="$(PVM_TEST_DIR)" $(LOW) tests/itests/run.sh build/dev

coverage: build/coverage/build.ninja
	$(LOW) cmake --build build/coverage -j $(JOBS)
	$(LOW) tests/coverage.sh build/coverage $(JOBS)

# REF is only for trying a package before its version has a tag.
VERSION ?=
REF ?= v$(VERSION)
dist:
	@test -n "$(VERSION)" || { echo "Give the version: make dist VERSION=1.2.3"; exit 1; }
	mkdir -p build/dist
	git archive --format=tar.gz --prefix=plasma-virtual-machines-$(VERSION)/ -o build/dist/plasma-virtual-machines-$(VERSION).tar.gz $(REF)

clean:
	rm -rf build
