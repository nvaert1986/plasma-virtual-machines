// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "display/listener.h"

#include <QDBusMetaType>

#include <algorithm>
#include <cstring>
#include <utility>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

constexpr int MaxCursorSize = 512;
/// Time between two reads of the shared memory, for 60 pictures in a second.
constexpr int ReadIntervalMs = 16;

} // namespace

DisplayListener::DisplayListener(bool offerSharedMemory, const QString &renderNode, QObject *parent)
    : QObject(parent)
    , m_offerSharedMemory(offerSharedMemory)
    , m_reader(renderNode)
{
    qDBusRegisterMetaType<QList<QDBusUnixFileDescriptor>>();
    qDBusRegisterMetaType<QList<uint>>();
    new ListenerAdaptor(this);
    new DmabufAdaptor(this);
    if (offerSharedMemory) {
        new MapAdaptor(this);
    }
    m_readTimer.setSingleShot(true);
    m_readTimer.setTimerType(Qt::PreciseTimer);
    m_readTimer.setInterval(ReadIntervalMs);
    connect(&m_readTimer, &QTimer::timeout, this, &DisplayListener::readShared);
}

void DisplayListener::updateShared(int x, int y, int width, int height)
{
    if (!m_frames.canUpdateMap(x, y, width, height)) {
        handle(FrameStore::Outcome::Rejected, {});
        return;
    }
    scheduleRead(QRect(x, y, width, height));
}

void DisplayListener::scheduleRead(const QRect &area)
{
    m_changed |= area;
    // The first change after a quiet moment is shown at once, so typing feels immediate.
    if (!m_readTimer.isActive()) {
        readShared();
    }
}

void DisplayListener::readShared()
{
    if (m_changed.isEmpty()) {
        return;
    }
    const QRect area = std::exchange(m_changed, {});
    m_readTimer.start();
    if (m_fromCard) {
        readDmabuf(area);
        return;
    }
    handle(m_frames.updateMap(area.x(), area.y(), area.width(), area.height()), area);
}

void DisplayListener::takeDmabuf(const DmabufPicture &picture)
{
    if (!picture.isSane()) {
        handle(FrameStore::Outcome::Rejected, {});
        return;
    }
    if (!m_reader.take(picture)) {
        m_fromCard = false;
        Q_EMIT cardUnusable();
        return;
    }
    // A guest often shows two pictures in turn, so this comes for every change of the screen.
    m_fromCard = true;
    m_cardSize = picture.screen.size();
    scheduleRead(QRect(QPoint(0, 0), m_cardSize));
}

void DisplayListener::updateDmabuf(int x, int y, int width, int height)
{
    if (!m_fromCard || x < 0 || y < 0 || width <= 0 || height <= 0 || x >= m_cardSize.width() || y >= m_cardSize.height()) {
        return;
    }
    // Just after the guest took another size, this can still speak of the whole old one.
    scheduleRead(QRect(x, y, std::min(width, m_cardSize.width() - x), std::min(height, m_cardSize.height() - y)));
}

void DisplayListener::readDmabuf(const QRect &area)
{
    const bool isNew = m_frames.image().size() != m_cardSize || m_frames.image().format() != QImage::Format_RGB32 || m_frames.isShared();
    QImage *const image = m_frames.own(m_cardSize);
    const QRect wanted = isNew ? QRect(QPoint(0, 0), m_cardSize) : area;
    if (image == nullptr || !m_reader.read(wanted, image)) {
        m_fromCard = false;
        Q_EMIT cardUnusable();
        return;
    }
    if (isNew) {
        Q_EMIT frameReplaced();
    } else {
        Q_EMIT frameUpdated(wanted);
    }
}

void DisplayListener::handle(FrameStore::Outcome outcome, const QRect &area)
{
    switch (outcome) {
    case FrameStore::Outcome::Replaced:
        m_changed = {};
        m_fromCard = false;
        m_reader.clear();
        Q_EMIT frameReplaced();
        break;
    case FrameStore::Outcome::Updated:
        Q_EMIT frameUpdated(area);
        break;
    case FrameStore::Outcome::Rejected:
        Q_EMIT frameRejected();
        break;
    }
}

void DisplayListener::defineCursor(int width, int height, int hotX, int hotY, const QByteArray &data)
{
    if (width <= 0 || height <= 0 || width > MaxCursorSize || height > MaxCursorSize || data.size() < static_cast<qsizetype>(width) * height * 4) {
        return;
    }
    QImage cursor(width, height, QImage::Format_ARGB32_Premultiplied);
    if (cursor.isNull()) {
        return;
    }
    std::memcpy(cursor.bits(), data.constData(), static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4);
    m_cursor = std::move(cursor);
    m_hotSpot = QPoint(qBound(0, hotX, width - 1), qBound(0, hotY, height - 1));
    if (m_cursorVisible) {
        Q_EMIT cursorChanged(m_cursor, m_hotSpot);
    }
}

void DisplayListener::setCursorVisible(bool visible)
{
    if (visible == m_cursorVisible) {
        return;
    }
    m_cursorVisible = visible;
    Q_EMIT cursorChanged(visible ? m_cursor : QImage(), m_hotSpot);
}

void DisplayListener::disable()
{
    m_frames.clear();
    m_reader.clear();
    m_fromCard = false;
    m_changed = {};
    Q_EMIT frameReplaced();
}

ListenerAdaptor::ListenerAdaptor(DisplayListener *listener)
    : QDBusAbstractAdaptor(listener)
    , m_listener(listener)
{
}

QStringList ListenerAdaptor::interfaces() const
{
    // QEMU reads this to learn which optional interfaces the listener has.
    QStringList names{u"org.qemu.Display1.Listener.Unix.ScanoutDMABUF2"_s};
    if (m_listener->offersSharedMemory()) {
        names.append(u"org.qemu.Display1.Listener.Unix.Map"_s);
    }
    return names;
}

void ListenerAdaptor::Scanout(uint width, uint height, uint stride, uint pixman_format, const QByteArray &data)
{
    m_listener->handle(m_listener->frames().scanout(width, height, stride, pixman_format, data), {});
}

void ListenerAdaptor::Update(int x, int y, int width, int height, uint stride, uint pixman_format, const QByteArray &data)
{
    const FrameStore::Outcome outcome = m_listener->frames().update(x, y, width, height, stride, pixman_format, data);
    // Only an accepted area is known to be free of overflows.
    m_listener->handle(outcome, outcome == FrameStore::Outcome::Updated ? QRect(x, y, width, height) : QRect());
}

void ListenerAdaptor::ScanoutDMABUF(const QDBusUnixFileDescriptor &dmabuf, uint width, uint height, uint stride, uint fourcc, qulonglong modifier, bool y0_top)
{
    // A QEMU that does not know the interface for several parts.
    m_listener->takeDmabuf(
        {.planes = {{.memory = dmabuf, .offset = 0, .stride = stride}},
         .backingWidth = width,
         .backingHeight = height,
         .screen = QRect(0, 0, static_cast<int>(std::min(width, FrameStore::MaxDimension)), static_cast<int>(std::min(height, FrameStore::MaxDimension))),
         .fourcc = fourcc,
         .modifier = modifier,
         .topFirst = !y0_top});
}

void ListenerAdaptor::UpdateDMABUF(int x, int y, int width, int height)
{
    m_listener->updateDmabuf(x, y, width, height);
}

void ListenerAdaptor::Disable()
{
    m_listener->disable();
}

void ListenerAdaptor::MouseSet(int x, int y, int on)
{
    // The position is where the user's own pointer already is.
    Q_UNUSED(x)
    Q_UNUSED(y)
    m_listener->setCursorVisible(on != 0);
}

void ListenerAdaptor::CursorDefine(int width, int height, int hot_x, int hot_y, const QByteArray &data)
{
    m_listener->defineCursor(width, height, hot_x, hot_y, data);
}

DmabufAdaptor::DmabufAdaptor(DisplayListener *listener)
    : QDBusAbstractAdaptor(listener)
    , m_listener(listener)
{
}

void DmabufAdaptor::ScanoutDMABUF2(const QList<QDBusUnixFileDescriptor> &dmabuf,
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
                                   bool y0_top)
{
    constexpr uint Largest = FrameStore::MaxDimension;
    if (dmabuf.size() != offset.size() || dmabuf.size() != stride.size() || std::cmp_not_equal(dmabuf.size(), num_planes) || x > Largest || y > Largest
        || width > Largest || height > Largest) {
        m_listener->handle(FrameStore::Outcome::Rejected, {});
        return;
    }
    DmabufPicture picture{.planes = {},
                          .backingWidth = backing_width,
                          .backingHeight = backing_height,
                          .screen = QRect(static_cast<int>(x), static_cast<int>(y), static_cast<int>(width), static_cast<int>(height)),
                          .fourcc = fourcc,
                          .modifier = modifier,
                          .topFirst = !y0_top};
    for (qsizetype i = 0; i < dmabuf.size(); ++i) {
        picture.planes.append({.memory = dmabuf.at(i), .offset = offset.at(i), .stride = stride.at(i)});
    }
    m_listener->takeDmabuf(picture);
}

MapAdaptor::MapAdaptor(DisplayListener *listener)
    : QDBusAbstractAdaptor(listener)
    , m_listener(listener)
{
}

void MapAdaptor::ScanoutMap(const QDBusUnixFileDescriptor &handle, uint offset, uint width, uint height, uint stride, uint pixman_format)
{
    m_listener->handle(m_listener->frames().scanoutMap(handle, offset, width, height, stride, pixman_format), {});
}

void MapAdaptor::UpdateMap(int x, int y, int width, int height)
{
    m_listener->updateShared(x, y, width, height);
}

} // namespace PlasmaVm
