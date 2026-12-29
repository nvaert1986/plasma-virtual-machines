// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "hints.h"

#include <KLocalizedString>

namespace PlasmaVm::Hints
{

QString chipset()
{
    return i18nc("@info:tooltip", "The main board. Q35 has PCI Express and suits everything from about 2009 on. i440FX is for older systems.");
}

QString firmware()
{
    return i18nc("@info:tooltip", "What starts the system. An installed system usually does not start with the other kind.");
}

QString secureBoot()
{
    return i18nc("@info:tooltip", "Microsoft Windows 11 asks for it. Needs UEFI. The keys of Microsoft are present, which most Linux systems use too.");
}

QString tpm()
{
    return i18nc("@info:tooltip", "Microsoft Windows 11 asks for it. The chip is a program; what it stores is in the folder of the virtual machine.");
}

QString diskConnection()
{
    return i18nc("@info:tooltip",
                 "VirtIO is the fastest, but the system needs a driver for it. Linux has one; Microsoft Windows gets it from the CD with drivers.");
}

QString nicModel()
{
    return i18nc("@info:tooltip",
                 "VirtIO is the fastest. Intel E1000 works in almost every system without another driver, and Intel 82576 (igb) in current server systems. The "
                 "PRO/100, Tulip, PCnet and NE2000 are for old ones.");
}

QString displayAdapter()
{
    return i18nc("@info:tooltip",
                 "VirtIO suits current Linux systems, and Microsoft Windows 8 and later with the VirtIO drivers, where it is called Red Hat VirtIO GPU. "
                 "Standard VGA works in every system without a driver, also in old ones. Those drivers are not for Standard VGA: Microsoft Windows then keeps "
                 "its Microsoft Basic Display Adapter. QXL suits Microsoft Windows XP and 7, with the driver from the VirtIO disc or from SPICE.");
}

QString soundCard()
{
    return i18nc("@info:tooltip",
                 "Intel HD Audio suits every system since Microsoft Windows Vista. The others are for older ones: Sound Blaster 16, AdLib "
                 "and Gravis Ultrasound for MS-DOS.");
}

QString hyperV()
{
    return i18nc("@info:tooltip",
                 "Microsoft Windows then notices that it runs in a virtual machine and works together with it, as it does on Hyper-V. It uses less of the "
                 "processor, most of all when it has "
                 "nothing to do, and its clock stays correct. This does not install Hyper-V. Linux has no use for it.");
}

QString microphone()
{
    return i18nc("@info:tooltip", "The virtual machine can listen to the microphone of this computer for as long as it runs");
}

QString acceleration()
{
    return i18nc("@info:tooltip",
                 "A Linux guest draws with the graphics card of this computer, which is much faster. Its commands then reach the graphics driver of this computer, so "
                 "only use this for a guest that you trust. Microsoft Windows has no driver for it. Needs the VirtIO display adapter.");
}

QString spiceAgent()
{
    return i18nc("@info:tooltip",
                 "For a shared clipboard, and for a guest that follows the size of the window. The guest needs the package spice-vdagent, or in Microsoft "
                 "Windows the guest tools of virtio-win or SPICE.");
}

QString qemuAgent()
{
    return i18nc("@info:tooltip",
                 "Shuts the guest down in an orderly way, and tells its name and addresses. The guest needs the package qemu-guest-agent, or in Microsoft "
                 "Windows the guest tools of virtio-win.");
}

QString noAgentChannel()
{
    return i18n(
        "This virtual machine was started without a channel for the desktop agent. Switch it on in the settings, on the page Screen, Sound and Input, and "
        "start the virtual machine again.");
}

QString agentIsSilent()
{
    return i18n(
        "The desktop agent of the guest does not answer yet. It starts when somebody logs in. Linux needs the package spice-vdagent for it, and Microsoft "
        "Windows the guest tools of virtio-win or SPICE.");
}

} // namespace PlasmaVm::Hints
