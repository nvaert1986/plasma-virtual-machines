// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "host/hostuse.h"
#include "setup/cards.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QTest>

namespace PlasmaVm
{

using namespace Qt::StringLiterals;

/// A computer with cards that does not exist (TST-50).
class InventedCards
{
public:
    explicit InventedCards(bool iommu = true)
        : m_iommu(iommu)
    {
        write(u"usr/share/hwdata/pci.ids"_s,
              "# A list\n"
              "1111  Example Maker\n\t0001  Graphics One\n\t\t1111 0009  Not this one\n\t0002  Sound of it\n"
              "2222  Other Maker\n\t0001  Double Port Network Card\n\t0002  Part of it\n\t0003  Drive Controller\n"
              "C 03  Display controller\n\t00  VGA compatible controller\n");
        write(u"proc/sys/kernel/osrelease"_s, "6.0-test\n");
        write(u"proc/self/mountinfo"_s, "");
        write(u"proc/swaps"_s, "");
    }

    [[nodiscard]] QString root() const
    {
        return m_folder.path();
    }
    [[nodiscard]] HostUse::Source source() const
    {
        return {root(), [](const QString &) {
                    return QHash<QString, QString>();
                }};
    }
    [[nodiscard]] Cards::Computer computer() const
    {
        return Cards::Computer(root().toStdString());
    }

    void write(const QString &path, const QByteArray &content) const
    {
        const QString file = m_folder.filePath(path);
        QVERIFY(QDir().mkpath(QFileInfo(file).path()));
        QFile target(file);
        QVERIFY(target.open(QIODevice::WriteOnly));
        QCOMPARE(target.write(content), content.size());
    }
    void link(const QString &path, const QString &target) const
    {
        const QString file = m_folder.filePath(path);
        QVERIFY(QDir().mkpath(QFileInfo(file).path()));
        QFile::remove(file);
        QVERIFY(QFile::link(target, file));
    }
    static QString place(const QString &address)
    {
        return u"sys/bus/pci/devices/"_s + address + u'/';
    }

    void add(const QString &address, const QByteArray &vendor, const QByteArray &device, const QByteArray &type, int group, const QString &driver = {}) const
    {
        write(place(address) + u"vendor"_s, "0x" + vendor + "\n");
        write(place(address) + u"device"_s, "0x" + device + "\n");
        write(place(address) + u"class"_s, "0x" + type + "\n");
        if (m_iommu) {
            QVERIFY(QDir(root()).mkpath(u"sys/kernel/iommu_groups/%1"_s.arg(group)));
            link(place(address) + u"iommu_group"_s, u"../../../../kernel/iommu_groups/%1"_s.arg(group));
        }
        if (!driver.isEmpty()) {
            link(place(address) + u"driver"_s, u"../../../../bus/pci/drivers/"_s + driver);
        }
    }
    void addInterface(const QString &address, const QString &name, bool up) const
    {
        write(place(address) + u"net/%1/flags"_s.arg(name), up ? "0x1003\n" : "0x1002\n");
        write(u"sys/class/net/%1/flags"_s.arg(name), up ? "0x1003\n" : "0x1002\n");
    }
    void addProcess(const QString &number, const QByteArray &name, const QString &openFile) const
    {
        write(u"proc/%1/comm"_s.arg(number), name + '\n');
        link(u"proc/%1/fd/7"_s.arg(number), openFile);
    }

private:
    QTemporaryDir m_folder;
    bool m_iommu;
};

inline void addGraphics(const InventedCards &cards)
{
    cards.add(u"0000:01:00.0"_s, "1111", "0001", "030000", 10, u"nouveau"_s);
    cards.add(u"0000:01:00.1"_s, "1111", "0002", "040300", 10, u"snd_hda_intel"_s);
    cards.write(InventedCards::place(u"0000:01:00.0"_s) + u"boot_vga"_s, "0\n");
    cards.write(InventedCards::place(u"0000:01:00.0"_s) + u"drm/card1/card1-DP-1/status"_s, "disconnected\n");
    cards.write(InventedCards::place(u"0000:01:00.0"_s) + u"drm/renderD129/dev"_s, "226:129\n");
}

inline void addDividable(const InventedCards &cards, int parts)
{
    cards.add(u"0000:02:00.0"_s, "2222", "0001", "020000", 11, u"igb"_s);
    cards.write(InventedCards::place(u"0000:02:00.0"_s) + u"sriov_totalvfs"_s, "7\n");
    cards.write(InventedCards::place(u"0000:02:00.0"_s) + u"sriov_numvfs"_s, QByteArray::number(parts) + '\n');
    cards.addInterface(u"0000:02:00.0"_s, u"lan9"_s, true);
    for (int i = 0; i < parts; ++i) {
        const QString address = u"0000:02:10.%1"_s.arg(i);
        cards.add(address, "2222", "0002", "020000", 20 + i);
        cards.link(InventedCards::place(address) + u"physfn"_s, u"../0000:02:00.0"_s);
        cards.link(InventedCards::place(u"0000:02:00.0"_s) + u"virtfn%1"_s.arg(i), u"../"_s + address);
    }
}

} // namespace PlasmaVm
