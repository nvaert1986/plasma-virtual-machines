# SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
# SPDX-License-Identifier: GPL-2.0-or-later
#
# rpmbuild -ba --define "_sourcedir $PWD" plasma-virtual-machines.spec

%global kf_min 6.13.0
%global qt_min 6.8.0
# The version as the project writes it. rpm needs "~" to sort a beta below the real release.
%global upver 1.0.0-beta2

Name:           plasma-virtual-machines
Version:        1.0.0~beta2
Release:        1%{?dist}
Summary:        Virtual machines for one computer, directly on QEMU and KVM
License:        GPL-2.0-or-later AND CC0-1.0
URL:            https://github.com/nvaert1986/plasma-virtual-machines
# "make dist VERSION=<version>" in a copy of the repository makes this file.
Source0:        %{name}-%{upver}.tar.gz
ExclusiveArch:  x86_64

BuildRequires:  cmake >= 3.25
BuildRequires:  gcc-c++
BuildRequires:  gettext
BuildRequires:  ninja-build
BuildRequires:  extra-cmake-modules >= %{kf_min}
BuildRequires:  kf6-rpm-macros
BuildRequires:  desktop-file-utils
BuildRequires:  libappstream-glib
BuildRequires:  cmake(KF6Archive) >= %{kf_min}
BuildRequires:  cmake(KF6Completion) >= %{kf_min}
BuildRequires:  cmake(KF6Config) >= %{kf_min}
BuildRequires:  cmake(KF6ConfigWidgets) >= %{kf_min}
BuildRequires:  cmake(KF6CoreAddons) >= %{kf_min}
BuildRequires:  cmake(KF6Crash) >= %{kf_min}
BuildRequires:  cmake(KF6DBusAddons) >= %{kf_min}
BuildRequires:  cmake(KF6GuiAddons) >= %{kf_min}
BuildRequires:  cmake(KF6I18n) >= %{kf_min}
BuildRequires:  cmake(KF6KIO) >= %{kf_min}
BuildRequires:  cmake(KF6Notifications) >= %{kf_min}
BuildRequires:  cmake(KF6Parts) >= %{kf_min}
BuildRequires:  cmake(KF6StatusNotifierItem) >= %{kf_min}
BuildRequires:  cmake(KF6WidgetsAddons) >= %{kf_min}
BuildRequires:  cmake(KF6WindowSystem) >= %{kf_min}
BuildRequires:  cmake(KF6XmlGui) >= %{kf_min}
BuildRequires:  cmake(Qt6Core) >= %{qt_min}
BuildRequires:  cmake(Qt6WaylandClient) >= %{qt_min}
# The Wayland code uses private headers of Qt. rpm then asks for the same version of Qt by itself.
BuildRequires:  qt6-qtbase-private-devel
BuildRequires:  pkgconfig(egl)
BuildRequires:  pkgconfig(glesv2)
BuildRequires:  pkgconfig(libosinfo-1.0)
BuildRequires:  pkgconfig(libpipewire-0.3) >= 1.0
BuildRequires:  pkgconfig(libudev)
BuildRequires:  pkgconfig(libxcrypt) >= 4.4
BuildRequires:  pkgconfig(wayland-client) >= 1.22
BuildRequires:  pkgconfig(wayland-protocols) >= 1.32
BuildRequires:  pkgconfig(xkbcommon) >= 1.5

# Programs that are started. The screen of the guests is in packages of its own.
Requires:       passt
Requires:       polkit
Requires:       qemu-img >= 2:10.0
Requires:       qemu-system-x86-core >= 2:10.0
Requires:       qemu-device-display-virtio-gpu
Requires:       qemu-device-display-virtio-vga
Requires:       qemu-ui-dbus
Requires:       qemu-ui-opengl
Requires:       systemd
Requires:       hicolor-icon-theme
Recommends:     edk2-ovmf
Recommends:     hwdata
Recommends:     qemu-audio-pipewire
Recommends:     qemu-device-usb-host
Recommends:     swtpm
Recommends:     swtpm-tools
Recommends:     udisks2
Recommends:     virtiofsd
Suggests:       %{name}-dolphin-integrations
Suggests:       NetworkManager
Suggests:       fuse3
Suggests:       qemu-device-display-qxl
Suggests:       qemu-device-display-virtio-gpu-gl
Suggests:       qemu-device-display-virtio-vga-gl
Suggests:       qemu-ui-egl-headless
Suggests:       virt-viewer

%description
A manager for virtual machines on a single laptop or desktop with KDE Plasma.
It starts QEMU itself, as units of the systemd of the user, so there is no
background service and no libvirt.

It has a window with the screen of the guests, and the program plasma-vm for
the command line. Guests go from MS-DOS to current Linux and Microsoft
Windows, with UEFI, Secure Boot, a TPM, snapshots, USB devices, shared
folders, networks with VLANs, and import from other programs.

%package dolphin-integrations
Summary:        Virtual machines in the menus and properties of Dolphin
Requires:       %{name}%{?_isa} = %{version}-%{release}
Requires:       dolphin
Requires:       hicolor-icon-theme
Recommends:     fuse3
Recommends:     udisks2

%description dolphin-integrations
Adds virtual machines to the file manager Dolphin: menus for disk images, ISO
files and folders, a page in the properties of a disk image, a mark on images
that a virtual machine uses, and the files on the disk of a virtual machine
that is off.

%prep
%autosetup -p1 -n %{name}-%{upver}

%build
%cmake_kf6 -G Ninja -DBUILD_TESTING=OFF
%cmake_build

%install
%cmake_install
%find_lang %{name} --all-name --with-man
# What belongs to the plug-ins for Dolphin: the list that CMake itself makes for that part.
DESTDIR=$PWD/dolphin-part cmake --install %{_vpath_builddir} --component dolphin > /dev/null
find dolphin-part \( -type f -o -type l \) -printf '/%%P\n' | sort > dolphin.files

%check
desktop-file-validate %{buildroot}%{_datadir}/applications/*.desktop
appstream-util validate-relax --nonet %{buildroot}%{_metainfodir}/*.metainfo.xml

%files -f %{name}.lang
%license LICENSES/*
%doc README.md
%{_bindir}/plasma-virtual-machines
%{_bindir}/plasma-vm
%{_libexecdir}/plasma-vm-launch
%{_libexecdir}/plasma-vm-setup
%{_libexecdir}/plasma-vm-switch
%{_mandir}/man1/plasma-vm.1*
%{_datadir}/applications/io.github.nvaert1986.plasmavirtualmachines.desktop
%{_datadir}/dbus-1/services/io.github.nvaert1986.plasmavirtualmachines.runner.service
%{_datadir}/icons/hicolor/scalable/apps/io.github.nvaert1986.plasmavirtualmachines.svg
%{_datadir}/knotifications6/plasma-virtual-machines.notifyrc
%{_datadir}/krunner/dbusplugins/plasma-runner-plasmavirtualmachines.desktop
%{_datadir}/mime/packages/plasma-virtual-machines.xml
%{_datadir}/polkit-1/actions/io.github.nvaert1986.plasmavirtualmachines.policy
%{_metainfodir}/io.github.nvaert1986.plasmavirtualmachines.metainfo.xml

%files dolphin-integrations -f dolphin.files
%license LICENSES/*

%changelog
* Wed Dec 30 2026 nvaert1986 <25772781+nvaert1986@users.noreply.github.com> - 1.0.0~beta2-1
- Second beta: repairs for existing disks, Microsoft Windows on new kernels, USB devices and PCI cards

* Tue Dec 29 2026 nvaert1986 <25772781+nvaert1986@users.noreply.github.com> - 1.0.0~beta1-1
- First package for Fedora
