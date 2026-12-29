// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <QByteArray>
#include <QDBusUnixFileDescriptor>
#include <QImage>

namespace PlasmaVm
{

/// The guest's screen as QEMU sends it, kept as one complete picture.
///
/// Everything QEMU says about sizes is checked against what it really sent (SCR-8). Shared
/// memory is read with pread() instead of being mapped: when the memory turns out shorter
/// than announced, or shrinks meanwhile, a read comes back short instead of crashing.
class FrameStore
{
public:
    /// What became of one message.
    enum class Outcome {
        /// The picture has a new size or was replaced.
        Replaced,
        /// Part of the picture changed.
        Updated,
        /// The message did not fit and was ignored.
        Rejected,
    };

    /// Largest width and height that is accepted.
    static constexpr uint MaxDimension = 16384;
    /// Largest number of bytes one picture may take.
    static constexpr qint64 MaxBytes = 512LL * 1024 * 1024;

    /// The latest picture; null before the first one.
    [[nodiscard]] const QImage &image() const
    {
        return m_image;
    }

    /// True when the picture comes from shared memory.
    [[nodiscard]] bool isShared() const
    {
        return m_shared;
    }

    /// A complete picture with its pixels in the message.
    Outcome scanout(uint width, uint height, uint stride, uint pixmanFormat, const QByteArray &data);
    /// A changed rectangle with its pixels in the message.
    Outcome update(int x, int y, int width, int height, uint stride, uint pixmanFormat, const QByteArray &data);

    /// A complete picture in shared memory, which later updates refer to.
    /// Whether updateMap() accepts this area of the current picture.
    [[nodiscard]] bool canUpdateMap(int x, int y, int width, int height) const;
    Outcome scanoutMap(const QDBusUnixFileDescriptor &memory, uint offset, uint width, uint height, uint stride, uint pixmanFormat);
    /// A changed rectangle in the shared memory.
    Outcome updateMap(int x, int y, int width, int height);

    /// A picture of this size that somebody else fills, kept when it has the size already. Null when there is no memory.
    [[nodiscard]] QImage *own(const QSize &size);

    /// Forgets the picture, for example when the guest switches its screen off.
    void clear();

    /// The Qt format for a pixman format code, or Format_Invalid.
    [[nodiscard]] static QImage::Format imageFormat(uint pixmanFormat);

private:
    [[nodiscard]] bool contains(int x, int y, int width, int height) const;
    /// Copies the rows [first, first + count) from the shared memory.
    [[nodiscard]] bool readRows(int first, int count);

    QImage m_image;
    bool m_shared = false;
    QDBusUnixFileDescriptor m_memory;
    qint64 m_offset = 0;
    qint64 m_stride = 0;
};

} // namespace PlasmaVm
