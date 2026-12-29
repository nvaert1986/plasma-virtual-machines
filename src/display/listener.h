// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "display/dmabufreader.h"
#include "display/framestore.h"

#include <QDBusAbstractAdaptor>
#include <QDBusUnixFileDescriptor>
#include <QImage>
#include <QObject>
#include <QPoint>
#include <QRect>
#include <QStringList>
#include <QTimer>

namespace PlasmaVm
{

/// The object QEMU sends the guest's screen and mouse pointer to.
class DisplayListener : public QObject
{
    Q_OBJECT

public:
    /// @p offerSharedMemory false makes QEMU send all pixels in messages.
    /// @p renderNode is the graphics card on which QEMU draws with 3D acceleration, such as /dev/dri/renderD128.
    explicit DisplayListener(bool offerSharedMemory, const QString &renderNode = {}, QObject *parent = nullptr);

    [[nodiscard]] bool offersSharedMemory() const
    {
        return m_offerSharedMemory;
    }
    [[nodiscard]] FrameStore &frames()
    {
        return m_frames;
    }

    /// Emits what a message to the store led to.
    void handle(FrameStore::Outcome outcome, const QRect &area);
    /// The guest changed this area of the shared memory. The changes are read at most once per
    /// refresh of a usual monitor, because QEMU can report them far more often than that.
    void updateShared(int x, int y, int width, int height);
    /// A picture in the memory of the graphics card (GL-4). It is read when the guest says what changed.
    void takeDmabuf(const DmabufPicture &picture);
    void updateDmabuf(int x, int y, int width, int height);
    void defineCursor(int width, int height, int hotX, int hotY, const QByteArray &data);
    void setCursorVisible(bool visible);
    void disable();

Q_SIGNALS:
    /// The picture was replaced, or removed when it is null now.
    void frameReplaced();
    void frameUpdated(const QRect &area);
    /// A message did not fit the picture.
    void frameRejected();
    /// This computer cannot use pictures from the graphics card (GL-6).
    void cardUnusable();
    /// A null picture means that the guest hides its pointer.
    void cursorChanged(const QImage &cursor, const QPoint &hotSpot);

private:
    void readShared();
    void scheduleRead(const QRect &area);
    void readDmabuf(const QRect &area);

    bool m_offerSharedMemory;
    FrameStore m_frames;
    DmabufReader m_reader;
    /// The present picture comes from the graphics card.
    bool m_fromCard = false;
    QSize m_cardSize;
    /// Changed and not yet read.
    QRect m_changed;
    /// Runs for a moment after each read.
    QTimer m_readTimer;
    QImage m_cursor;
    QPoint m_hotSpot;
    bool m_cursorVisible = true;
};

/// org.qemu.Display1.Listener. The method names are given by QEMU.
class ListenerAdaptor : public QDBusAbstractAdaptor
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.qemu.Display1.Listener")
    Q_PROPERTY(QStringList Interfaces READ interfaces CONSTANT)

public:
    explicit ListenerAdaptor(DisplayListener *listener);

    [[nodiscard]] QStringList interfaces() const;

public Q_SLOTS:
    void Scanout(uint width, uint height, uint stride, uint pixman_format, const QByteArray &data);
    void Update(int x, int y, int width, int height, uint stride, uint pixman_format, const QByteArray &data);
    void ScanoutDMABUF(const QDBusUnixFileDescriptor &dmabuf, uint width, uint height, uint stride, uint fourcc, qulonglong modifier, bool y0_top);
    void UpdateDMABUF(int x, int y, int width, int height);
    void Disable();
    void MouseSet(int x, int y, int on);
    void CursorDefine(int width, int height, int hot_x, int hot_y, const QByteArray &data);

private:
    DisplayListener *m_listener;
};

/// org.qemu.Display1.Listener.Unix.ScanoutDMABUF2: pictures from the graphics card in several parts.
class DmabufAdaptor : public QDBusAbstractAdaptor
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.qemu.Display1.Listener.Unix.ScanoutDMABUF2")

public:
    explicit DmabufAdaptor(DisplayListener *listener);

public Q_SLOTS:
    void ScanoutDMABUF2(const QList<QDBusUnixFileDescriptor> &dmabuf,
                        uint x,
                        uint y,
                        uint width,
                        uint height,
                        const QList<uint> &offset,
                        const QList<uint> &stride,
                        uint num_planes,
                        uint fourcc,
                        uint backing_width,
                        uint backing_height,
                        qulonglong modifier,
                        bool y0_top);

private:
    DisplayListener *m_listener;
};

/// org.qemu.Display1.Listener.Unix.Map: pictures through shared memory.
class MapAdaptor : public QDBusAbstractAdaptor
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.qemu.Display1.Listener.Unix.Map")

public:
    explicit MapAdaptor(DisplayListener *listener);

public Q_SLOTS:
    void ScanoutMap(const QDBusUnixFileDescriptor &handle, uint offset, uint width, uint height, uint stride, uint pixman_format);
    void UpdateMap(int x, int y, int width, int height);

private:
    DisplayListener *m_listener;
};

} // namespace PlasmaVm
