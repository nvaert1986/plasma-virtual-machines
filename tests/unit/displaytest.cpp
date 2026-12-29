// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "display/framestore.h"
#include "display/listener.h"
#include "keyboard/keycodes.h"

#include <QSignalSpy>
#include <QTest>

#include <limits>

#include <sys/mman.h>
#include <unistd.h>

using namespace PlasmaVm;
using Outcome = FrameStore::Outcome;

namespace
{

constexpr uint X8R8G8B8 = 0x20020888;
constexpr uint R5G6B5 = 0x10020565;

QByteArray pixels(int count, quint32 colour)
{
    QByteArray data(count * 4, Qt::Uninitialized);
    for (int i = 0; i < count; ++i) {
        std::memcpy(data.data() + i * 4, &colour, 4);
    }
    return data;
}

/// Shared memory as QEMU would pass it.
class Memory
{
public:
    explicit Memory(const QByteArray &content)
        : m_descriptor(::memfd_create("frame", MFD_CLOEXEC))
    {
        write(0, content);
    }
    ~Memory()
    {
        ::close(m_descriptor);
    }
    Memory(const Memory &) = delete;
    Memory &operator=(const Memory &) = delete;

    void write(qint64 offset, const QByteArray &content) const
    {
        QCOMPARE(::pwrite(m_descriptor, content.constData(), static_cast<std::size_t>(content.size()), offset), content.size());
    }
    void truncate(qint64 size) const
    {
        QCOMPARE(::ftruncate(m_descriptor, size), 0);
    }
    [[nodiscard]] QDBusUnixFileDescriptor handle() const
    {
        return QDBusUnixFileDescriptor(m_descriptor);
    }

private:
    int m_descriptor;
};

} // namespace

class DisplayTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void messages()
    {
        FrameStore store;
        // Nothing to update yet.
        QVERIFY(store.update(0, 0, 1, 1, 4, X8R8G8B8, pixels(1, 0)) == Outcome::Rejected);
        QVERIFY(store.scanout(4, 2, 16, X8R8G8B8, pixels(8, 0x00112233)) == Outcome::Replaced);
        QCOMPARE(store.image().size(), QSize(4, 2));
        QCOMPARE(store.image().pixel(3, 1), 0xff112233U);
        QVERIFY(!store.isShared());
        QVERIFY(store.update(1, 1, 2, 1, 8, X8R8G8B8, pixels(2, 0x00ff0000)) == Outcome::Updated);
        QCOMPARE(store.image().pixel(1, 1), 0xffff0000U);
        QCOMPARE(store.image().pixel(3, 1), 0xff112233U);
        store.clear();
        QVERIFY(store.image().isNull());
    }

    // SCR-8: the last row may be short, nothing else may.
    void messageSizes()
    {
        FrameStore store;
        QVERIFY(store.scanout(2, 2, 16, X8R8G8B8, pixels(6, 1)) == Outcome::Replaced);
        QVERIFY(store.scanout(2, 2, 16, X8R8G8B8, pixels(5, 1)) == Outcome::Rejected);
        QVERIFY(store.scanout(2, 2, 4, X8R8G8B8, pixels(6, 1)) == Outcome::Rejected);
        QVERIFY(store.scanout(0, 2, 16, X8R8G8B8, pixels(6, 1)) == Outcome::Rejected);
        QVERIFY(store.scanout(20000, 1, 80000, X8R8G8B8, pixels(20000, 1)) == Outcome::Rejected);
        QVERIFY(store.scanout(2, 2, 16, 0x12345678, pixels(6, 1)) == Outcome::Rejected);
        QVERIFY(store.scanout(16384, 16384, std::numeric_limits<uint>::max(), X8R8G8B8, pixels(6, 1)) == Outcome::Rejected);
        // A refused picture leaves the present one alone.
        QCOMPARE(store.image().size(), QSize(2, 2));
        constexpr int Max = std::numeric_limits<int>::max();
        constexpr int Min = std::numeric_limits<int>::min();
        QVERIFY(store.update(1, 0, 2, 1, 8, X8R8G8B8, pixels(2, 0)) == Outcome::Rejected);
        QVERIFY(store.update(-1, 0, 1, 1, 4, X8R8G8B8, pixels(1, 0)) == Outcome::Rejected);
        QVERIFY(store.update(Max, 0, Max, 1, 4, X8R8G8B8, pixels(1, 0)) == Outcome::Rejected);
        QVERIFY(store.update(0, Min, 1, Min, 4, X8R8G8B8, pixels(1, 0)) == Outcome::Rejected);
        QVERIFY(store.update(0, 0, 2, 2, 8, X8R8G8B8, pixels(3, 0)) == Outcome::Rejected);
        QVERIFY(store.update(0, 0, 1, 1, 2, R5G6B5, pixels(1, 0)) == Outcome::Rejected);
    }

    void sharedMemory_data()
    {
        QTest::addColumn<uint>("stride");
        QTest::addColumn<uint>("offset");
        QTest::newRow("tight") << 16U << 0U;
        QTest::newRow("padded rows") << 32U << 0U;
        QTest::newRow("offset") << 16U << 4096U;
    }

    void sharedMemory()
    {
        QFETCH(uint, stride);
        QFETCH(uint, offset);
        const int rowPixels = static_cast<int>(stride) / 4;
        const Memory memory(QByteArray(offset, '\0') + pixels(rowPixels * 3, 0x00000001));
        FrameStore store;
        QVERIFY(store.scanoutMap(memory.handle(), offset, 4, 3, stride, X8R8G8B8) == Outcome::Replaced);
        QVERIFY(store.isShared());
        QCOMPARE(store.image().pixel(3, 2), 0xff000001U);
        memory.write(offset + stride, pixels(rowPixels, 0x00000002));
        QVERIFY(store.updateMap(1, 1, 1, 1) == Outcome::Updated);
        QCOMPARE(store.image().pixel(1, 1), 0xff000002U);
        QCOMPARE(store.image().pixel(1, 2), 0xff000001U);
        QVERIFY(store.updateMap(1, 1, 4, 1) == Outcome::Rejected);

        // SCR-8: memory that shrinks while in use, and memory that was never long enough.
        memory.truncate(offset + stride);
        QVERIFY(store.updateMap(0, 1, 1, 1) == Outcome::Rejected);
        QVERIFY(store.scanoutMap(memory.handle(), offset, 4, 3, stride, X8R8G8B8) == Outcome::Rejected);
        QVERIFY(store.image().isNull());
        QVERIFY(store.scanoutMap(QDBusUnixFileDescriptor(), offset, 4, 3, stride, X8R8G8B8) == Outcome::Rejected);
    }

    // QEMU can report changes far more often than a monitor shows them.
    void sharedUpdatesAreCombined()
    {
        const Memory memory(pixels(4 * 4, 0x00000001));
        DisplayListener listener(true);
        listener.handle(listener.frames().scanoutMap(memory.handle(), 0, 4, 4, 16, X8R8G8B8), {});
        QSignalSpy updated(&listener, &DisplayListener::frameUpdated);
        QSignalSpy rejected(&listener, &DisplayListener::frameRejected);
        // The first one is shown at once.
        memory.write(0, pixels(1, 0x00000002));
        listener.updateShared(0, 0, 1, 1);
        QCOMPARE(updated.size(), 1);
        QCOMPARE(listener.frames().image().pixel(0, 0), 0xff000002U);
        // The others wait for each other, and none is lost.
        for (int i = 0; i < 1000; ++i) {
            listener.updateShared(1, 1, 1, 1);
        }
        memory.write(3 * 16 + 12, pixels(1, 0x00000003));
        listener.updateShared(3, 3, 1, 1);
        QCOMPARE(updated.size(), 1);
        QTRY_COMPARE(updated.size(), 2);
        QCOMPARE(updated.at(1).at(0).toRect(), QRect(1, 1, 3, 3));
        QCOMPARE(listener.frames().image().pixel(3, 3), 0xff000003U);
        QTest::qWait(100);
        QCOMPARE(updated.size(), 2);
        // What was waiting for a picture that is gone is dropped.
        listener.updateShared(0, 0, 1, 1);
        listener.updateShared(3, 3, 1, 1);
        listener.disable();
        QTest::qWait(100);
        QCOMPARE(updated.size(), 3);
        QCOMPARE(rejected.size(), 0);
        constexpr int Max = std::numeric_limits<int>::max();
        listener.updateShared(Max, Max, Max, Max);
        QCOMPARE(rejected.size(), 1);
    }

    void smallFormats()
    {
        FrameStore store;
        const QByteArray red = QByteArray::fromHex("00f8").repeated(4);
        QVERIFY(store.scanout(2, 2, 4, R5G6B5, red) == Outcome::Replaced);
        QCOMPARE(store.image().pixelColor(1, 1).red(), 255);
        QCOMPARE(store.image().pixelColor(1, 1).green(), 0);
        // 24 bits: blue, green, red in memory, and an odd row length.
        const Memory memory(QByteArray::fromHex("0000ff").repeated(3 * 2));
        QVERIFY(store.scanoutMap(memory.handle(), 0, 3, 2, 9, 0x18020888) == Outcome::Replaced);
        QCOMPARE(store.image().pixelColor(2, 1), QColor(255, 0, 0));
    }

    void cursor()
    {
        DisplayListener listener(true);
        QSignalSpy spy(&listener, &DisplayListener::cursorChanged);
        listener.defineCursor(2, 2, 9, -1, pixels(4, 0xffffffff));
        QCOMPARE(spy.size(), 1);
        QCOMPARE(spy.at(0).at(0).value<QImage>().size(), QSize(2, 2));
        QCOMPARE(spy.at(0).at(1).toPoint(), QPoint(1, 0));
        listener.defineCursor(2, 2, 0, 0, pixels(3, 0));
        listener.defineCursor(100000, 100000, 0, 0, pixels(3, 0));
        listener.defineCursor(-1, 2, 0, 0, pixels(3, 0));
        QCOMPARE(spy.size(), 1);
        listener.setCursorVisible(false);
        QVERIFY(spy.at(1).at(0).value<QImage>().isNull());
        listener.setCursorVisible(true);
        QCOMPARE(spy.at(2).at(0).value<QImage>().size(), QSize(2, 2));
    }

    // SCR-4: every position has its own code, inside the seven bits plus prefix QEMU uses.
    void keyCodes()
    {
        QSet<uint> seen;
        const QList<uint> supported = KeyCodes::supported();
        QVERIFY(supported.size() > 110);
        for (const uint code : supported) {
            const std::optional<uint> qemu = KeyCodes::qemuFromLinux(code);
            QVERIFY(qemu.has_value());
            QVERIFY(*qemu > 0 && *qemu < 0x100);
            QVERIFY2(!seen.contains(*qemu), qPrintable(QString::number(code)));
            seen.insert(*qemu);
        }
        QCOMPARE(KeyCodes::qemuFromLinux(1), std::optional(0x01U));
        QCOMPARE(KeyCodes::qemuFromLinux(125), std::optional(0xdbU));
        QVERIFY(!KeyCodes::qemuFromLinux(0).has_value());
        QVERIFY(!KeyCodes::qemuFromLinux(84).has_value());
        QVERIFY(!KeyCodes::qemuFromLinux(85).has_value());
        QVERIFY(!KeyCodes::qemuFromLinux(60000).has_value());
        QCOMPARE(KeyCodes::linuxFromNative(9), std::optional(1U));
        QVERIFY(!KeyCodes::linuxFromNative(0).has_value());
        QVERIFY(!KeyCodes::linuxFromNative(8).has_value());
        QVERIFY(!KeyCodes::linuxFromNative(4000000000U).has_value());
    }
};

QTEST_GUILESS_MAIN(DisplayTest)

#include "displaytest.moc"
