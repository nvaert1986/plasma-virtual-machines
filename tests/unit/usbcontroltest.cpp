// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "lifecycle/usbcontrol.h"
#include "config/vmstore.h"
#include "inventedhost.h"
#include "lifecycle/runningconfig.h"
#include "qemu/commandline.h"
#include "registry/localaccess.h"
#include "testsupport.h"
#include "util/fileio.h"
#include "util/paths.h"

#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>
#include <QTemporaryDir>
#include <QTest>

#include <atomic>
#include <memory>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <thread>
#include <unistd.h>

using namespace PlasmaVm;
using namespace Qt::StringLiterals;

namespace
{

/// The control channel of a QEMU that only knows which devices it has.
class DeviceQemu
{
public:
    explicit DeviceQemu(const QString &path)
        : m_listener(::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0))
    {
        sockaddr_un address{};
        address.sun_family = AF_UNIX;
        const QByteArray name = path.toUtf8();
        std::copy_n(name.constData(), std::min<qsizetype>(name.size(), sizeof(address.sun_path) - 1), static_cast<char *>(address.sun_path));
        works = ::bind(m_listener, reinterpret_cast<const sockaddr *>(&address), sizeof(address)) == 0 && ::listen(m_listener, 4) == 0;
        m_thread = std::thread([this] {
            while (!m_stop) {
                if (!isReadable(m_listener)) {
                    continue;
                }
                const int client = ::accept4(m_listener, nullptr, nullptr, SOCK_CLOEXEC);
                serve(client);
                ::close(client);
            }
        });
    }
    ~DeviceQemu()
    {
        m_stop = true;
        m_thread.join();
        ::close(m_listener);
    }
    DeviceQemu(const DeviceQemu &) = delete;
    DeviceQemu &operator=(const DeviceQemu &) = delete;

    QStringList devices()
    {
        const QMutexLocker lock(&m_mutex);
        return m_devices;
    }
    void setDevices(const QStringList &devices)
    {
        const QMutexLocker lock(&m_mutex);
        m_devices = devices;
    }

    /// The file that the last device came with, and the files that QEMU was not told to forget.
    std::pair<QString, qsizetype> files()
    {
        const QMutexLocker lock(&m_mutex);
        return {m_lastFile, m_sets.size()};
    }

    bool works = false;

private:
    static bool isReadable(int descriptor)
    {
        pollfd wait{descriptor, POLLIN, 0};
        return ::poll(&wait, 1, 50) > 0;
    }

    void serve(int client)
    {
        send(client, R"({"QMP": {"version": {"qemu": {"major": 10, "minor": 2, "micro": 3}, "package": ""}, "capabilities": []}})");
        QByteArray buffer;
        while (!m_stop) {
            if (!isReadable(client)) {
                continue;
            }
            QByteArray part(4096, Qt::Uninitialized);
            const ssize_t count = ::read(client, part.data(), static_cast<std::size_t>(part.size()));
            if (count <= 0) {
                return;
            }
            buffer += part.first(count);
            for (qsizetype end = buffer.indexOf('\n'); end >= 0; end = buffer.indexOf('\n')) {
                answer(client, QJsonDocument::fromJson(buffer.first(end)).object());
                buffer.remove(0, end + 1);
            }
        }
    }

    void answer(int client, const QJsonObject &command)
    {
        const QMutexLocker lock(&m_mutex);
        const QString name = command.value("execute"_L1).toString();
        const QString id = command.value("arguments"_L1).toObject().value("id"_L1).toString();
        QJsonValue result = QJsonObject();
        if (name == "qom-list"_L1) {
            QJsonArray list{QJsonObject{{u"name"_s, u"type"_s}, {u"type"_s, u"string"_s}}, QJsonObject{{u"name"_s, u"disk0-dev"_s}, {u"type"_s, u"child"_s}}};
            for (const QString &device : std::as_const(m_devices)) {
                list.append(QJsonObject{{u"name"_s, device}, {u"type"_s, u"child<usb-host>"_s}});
            }
            result = list;
        } else if (name == "add-fd"_L1) {
            result = QJsonObject{{u"fdset-id"_s, ++m_lastSet}, {u"fd"_s, 9}};
            m_sets.append(m_lastSet);
        } else if (name == "remove-fd"_L1) {
            m_sets.removeAll(command.value("arguments"_L1).toObject().value("fdset-id"_L1).toInt());
        } else if (name == "device_add"_L1) {
            m_devices.append(id);
            m_lastFile = command.value("arguments"_L1).toObject().value("hostdevice"_L1).toString();
        } else if (name == "device_del"_L1) {
            m_devices.removeAll(id);
        }
        send(client, QJsonDocument(QJsonObject{{u"return"_s, result}, {u"id"_s, command.value("id"_L1)}}).toJson(QJsonDocument::Compact));
    }

    static void send(int client, const QByteArray &line)
    {
        const QByteArray text = line + "\r\n";
        (void)!::write(client, text.constData(), static_cast<std::size_t>(text.size()));
    }

    QMutex m_mutex;
    QStringList m_devices;
    QList<int> m_sets;
    int m_lastSet = 0;
    QString m_lastFile;
    int m_listener;
    std::atomic<bool> m_stop = false;
    std::thread m_thread;
};

} // namespace

/// USB-3 to USB-8 with an invented computer and a replacement for QEMU (TST-31).
class UsbControlTest : public QObject
{
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<TestSupport::InventedHost> m_host;
    std::unique_ptr<DeviceQemu> m_qemu;
    VmConfig m_config;
    QString m_folder;
    QString m_runtimeDir;

    UsbDevices::Device plug(const QString &port, int number)
    {
        m_host->addUsb(port, {{u"product"_s, "Stick"}, {u"devnum"_s, QByteArray::number(number)}});
        m_host->write(u"dev/bus/usb/001/%1"_s.arg(number, 3, 10, u'0'), {});
        return *UsbDevices::find(UsbDevices::read(HostUse::thisComputer()), port);
    }

    UsbControl::State state() const
    {
        return *UsbControl::State::load(m_runtimeDir);
    }

    void saveSettings()
    {
        VmConfig present = *VmStore::load(m_folder);
        present.usbDevices = m_config.usbDevices;
        QVERIFY(VmStore::save(m_folder, present).has_value());
        QVERIFY(LocalAccess::agree(m_folder, present).has_value());
        m_config = present;
    }

    static UsbDeviceConfig portChoice(const QString &id, const QString &port)
    {
        return UsbDeviceConfig{id, UsbMatch::Port, {}, {}, {}, port, {}};
    }

private Q_SLOTS:
    static void initTestCase()
    {
        // Nothing here may start a unit of the real session.
        qputenv("DBUS_SESSION_BUS_ADDRESS", "unix:path=/nonexistent");
    }

    void init()
    {
        m_dir = std::make_unique<QTemporaryDir>();
        QVERIFY(m_dir->isValid());
        qputenv("XDG_CONFIG_HOME", m_dir->filePath(u"config"_s).toUtf8());
        qputenv("XDG_RUNTIME_DIR", m_dir->path().toUtf8());
        qputenv("PLASMA_VM_HOST_ROOT", m_dir->filePath(u"computer"_s).toUtf8());
        m_host = std::make_unique<TestSupport::InventedHost>(m_dir->filePath(u"computer"_s));
        m_config = TestSupport::sampleConfig();
        m_config.input.tablet = true;
        m_folder = m_dir->filePath(u"vm"_s);
        const Status created = VmStore::create(m_folder, m_config);
        QVERIFY2(created.has_value(), qPrintable(created ? QString() : created.error().fullText()));
        m_runtimeDir = *Paths::runtimeDir(m_config.uuid);
        QVERIFY(QDir().mkpath(m_runtimeDir));
        QVERIFY(RunningConfig({m_config, {}, false}).save(m_runtimeDir).has_value());
        m_qemu = std::make_unique<DeviceQemu>(CommandLine::controlMonitorSocket(m_runtimeDir));
        QVERIFY(m_qemu->works);
    }

    void cleanup()
    {
        m_qemu.reset();
        m_host.reset();
        m_dir.reset();
    }

    // USB-4: pulled out and plugged in again in the same port, all by hand.
    void samePortTwice()
    {
        const Status attached = UsbControl::attach(m_config, plug(u"1-4"_s, 5));
        QVERIFY2(attached.has_value(), qPrintable(attached ? QString() : attached.error().fullText()));
        QCOMPARE(m_qemu->devices(), QStringList{u"usbhost0"_s});
        // USB-11: as an open file, which nobody keeps longer than the device.
        QCOMPARE(m_qemu->files(), (std::pair<QString, qsizetype>{u"/dev/fdset/1"_s, 0}));
        QCOMPARE(state().devices.size(), 1);
        m_host->removeUsb(u"1-4"_s);
        const UsbDevices::Device again = plug(u"1-4"_s, 6);
        QVERIFY(UsbControl::attach(m_config, again).has_value());
        QCOMPARE(state().devices.size(), 1);
        QCOMPARE(state().devices.constFirst().node, again.node);
        QCOMPARE(m_qemu->devices().size(), 1);
        QVERIFY(UsbControl::release(m_config, u"1-4"_s).has_value());
        QVERIFY(m_qemu->devices().isEmpty() && state().devices.isEmpty());
        QCOMPARE(UsbControl::release(m_config, u"1-4"_s).error().code, ErrorCode::NotFound);
        // Gone from this computer: giving it back is no error.
        QVERIFY(UsbControl::attach(m_config, again).has_value());
        m_host->removeUsb(u"1-4"_s);
        QVERIFY(UsbControl::release(m_config, u"1-4"_s).has_value());
        QVERIFY(m_qemu->devices().isEmpty());
    }

    // USB-3: the devices of the settings, and one that came by hand first.
    void followsTheSettings()
    {
        (void)plug(u"1-1"_s, 5);
        QVERIFY(UsbControl::attach(m_config, plug(u"1-2"_s, 6)).has_value());
        m_config.usbDevices = {portChoice(u"usbdev0"_s, u"1-1"_s), portChoice(u"usbdev1"_s, u"1-2"_s)};
        saveSettings();
        QVERIFY(UsbControl::follow(m_config.uuid, m_folder).has_value());
        QCOMPARE(state().devices.size(), 2);
        QCOMPARE(state().devices.at(0).choice, u"usbdev1"_s);
        QCOMPARE(state().devices.at(1).choice, u"usbdev0"_s);
        // Given back: it stays here, also when the watcher looks again.
        QVERIFY(UsbControl::release(m_config, u"1-2"_s).has_value());
        QVERIFY(UsbControl::follow(m_config.uuid, m_folder).has_value());
        QCOMPARE(state().devices.size(), 1);
        QCOMPARE(state().released, QStringList{u"usbdev1"_s});
        m_host->removeUsb(u"1-2"_s);
        QVERIFY(UsbControl::follow(m_config.uuid, m_folder).has_value());
        (void)plug(u"1-2"_s, 7);
        QVERIFY(UsbControl::follow(m_config.uuid, m_folder).has_value());
        QCOMPARE(state().devices.size(), 2);

        // CFG-36: settings that nobody agreed to give nothing.
        m_config.usbDevices.append(portChoice(u"usbdev2"_s, u"1-3"_s));
        VmConfig present = *VmStore::load(m_folder);
        present.usbDevices = m_config.usbDevices;
        QVERIFY(VmStore::save(m_folder, present).has_value());
        (void)plug(u"1-3"_s, 8);
        QVERIFY(!UsbControl::follow(m_config.uuid, m_folder).has_value());
        QCOMPARE(m_qemu->devices().size(), 2);
    }

    // The list and QEMU differ after a late answer or a program that ended halfway.
    void differentList()
    {
        m_qemu->setDevices({u"usbhost0"_s, u"usbhost7"_s});
        const UsbDevices::Device device = plug(u"1-4"_s, 5);
        QVERIFY(UsbControl::attach(m_config, device).has_value());
        QCOMPARE(m_qemu->devices(), QStringList{u"usbhost0"_s});
        m_qemu->setDevices({});
        QVERIFY(UsbControl::attach(m_config, device).has_value());
        QCOMPARE(m_qemu->devices(), QStringList{u"usbhost0"_s});
        QCOMPARE(state().devices.size(), 1);
    }

    // USB-5, USB-7: another VM has the device, or its disk as a physical disk.
    void otherVm()
    {
        const UsbDevices::Device stick = plug(u"1-1"_s, 5);
        const QString below = TestSupport::InventedHost::usbFolder(u"1-1"_s).section(u'/', 2) + u"/1-1:1.0/host0/target0:0:0/0:0:0:0"_s;
        m_host->addDisk(u"sda"_s, "8:0", below, 1 << 30, "DEVLINKS=/dev/disk/by-path/x /dev/disk/by-id/usb-Example_1\n");
        QVERIFY(UsbControl::holder(stick).isEmpty());

        VmConfig other = m_config;
        other.uuid = QUuid::createUuid();
        other.name = u"other"_s;
        const QString otherDir = *Paths::runtimeDir(other.uuid);
        QVERIFY(QDir().mkpath(otherDir));
        UsbControl::State theirs;
        theirs.vmName = other.name;
        theirs.devices = {{u"usbhost0"_s, stick.port, stick.node, u"x"_s, 4, {}}};
        QVERIFY(writeFileAtomic(otherDir + u"/usb.json"_s, theirs.toJson()).has_value());
        QCOMPARE(UsbControl::holder(stick), u"other"_s);
        QCOMPARE(UsbControl::attach(m_config, stick).error().code, ErrorCode::Busy);
        QVERIFY(QFile::remove(otherDir + u"/usb.json"_s));
        QVERIFY(UsbControl::holder(stick).isEmpty());

        other.disks[0].file = u"/dev/disk/by-id/usb-Example_1"_s;
        other.disks[0].format = DiskFormat::Raw;
        other.disks[0].physical = PhysicalDiskIdentity{1 << 30, {}};
        QVERIFY(RunningConfig({other, {}, false}).save(otherDir).has_value());
        QCOMPARE(UsbControl::holder(stick), u"other"_s);
        const Status refused = UsbControl::attach(m_config, stick);
        QVERIFY(!refused && refused.error().message.contains(u"physical disk"_s));
        QVERIFY(m_qemu->devices().isEmpty());
    }
};

QTEST_GUILESS_MAIN(UsbControlTest)
#include "usbcontroltest.moc"
