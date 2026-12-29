// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

// Part of every unit test, and done before main(), so that also a test that is started by hand leaves the computer and
// the settings of its user alone.

#include <QDir>
#include <QTemporaryDir>

namespace
{

class OwnSurroundings
{
public:
    OwnSurroundings()
    {
        // Nobody opens /dev/kvm (TST-43), and nobody talks to the services of the desktop.
        qputenv("PLASMA_VM_NO_KVM_PROBE", "1");
        qputenv("PLASMA_VM_SYSTEMCTL", "/bin/true");
        for (const char *name : {"XDG_CONFIG_HOME", "XDG_CACHE_HOME", "XDG_DATA_HOME", "XDG_STATE_HOME"}) {
            const QString folder = m_folder.filePath(QString::fromLatin1(name).toLower());
            QDir().mkpath(folder);
            qputenv(name, folder.toUtf8());
        }
    }

private:
    const QTemporaryDir m_folder;
};

const OwnSurroundings surroundings;

} // namespace
