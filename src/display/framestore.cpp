// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "display/framestore.h"

#include <cerrno>
#include <cstring>
#include <utility>

#include <unistd.h>

namespace PlasmaVm
{

namespace
{

// Pixman format codes: bits per pixel, kind, and the bits of alpha, red, green and blue.
constexpr uint PixmanX8R8G8B8 = 0x20020888;
constexpr uint PixmanA8R8G8B8 = 0x20028888;
constexpr uint PixmanR8G8B8 = 0x18020888;
constexpr uint PixmanR5G6B5 = 0x10020565;
constexpr uint PixmanX1R5G5B5 = 0x10020555;

qint64 bytesPerPixel(uint pixmanFormat)
{
    return (pixmanFormat >> 24U) / 8;
}

bool saneGeometry(uint width, uint height, uint stride, uint pixmanFormat)
{
    return width > 0 && height > 0 && width <= FrameStore::MaxDimension && height <= FrameStore::MaxDimension && stride >= width * bytesPerPixel(pixmanFormat)
        && static_cast<qint64>(stride) * height <= FrameStore::MaxBytes;
}

/// Reads exactly @p size bytes, or fails.
bool readFully(int descriptor, uchar *target, qint64 size, qint64 offset)
{
    while (size > 0) {
        const ssize_t got = ::pread(descriptor, target, static_cast<std::size_t>(size), static_cast<off_t>(offset));
        if (got < 0 && errno == EINTR) {
            continue;
        }
        if (got <= 0) {
            return false;
        }
        target += got;
        offset += got;
        size -= got;
    }
    return true;
}

} // namespace

QImage::Format FrameStore::imageFormat(uint pixmanFormat)
{
    switch (pixmanFormat) {
    case PixmanX8R8G8B8:
    case PixmanA8R8G8B8:
        // A screen is opaque, whatever the guest leaves in the alpha bits.
        return QImage::Format_RGB32;
    case PixmanR8G8B8:
        return QImage::Format_BGR888;
    case PixmanR5G6B5:
        return QImage::Format_RGB16;
    case PixmanX1R5G5B5:
        return QImage::Format_RGB555;
    default:
        return QImage::Format_Invalid;
    }
}

void FrameStore::clear()
{
    m_image = QImage();
    m_shared = false;
    m_memory = QDBusUnixFileDescriptor();
}

QImage *FrameStore::own(const QSize &size)
{
    if (m_shared || m_image.size() != size || m_image.format() != QImage::Format_RGB32) {
        clear();
        m_image = QImage(size, QImage::Format_RGB32);
    }
    return m_image.isNull() ? nullptr : &m_image;
}

bool FrameStore::contains(int x, int y, int width, int height) const
{
    // Written so that no sum can overflow.
    return x >= 0 && y >= 0 && width > 0 && height > 0 && x < m_image.width() && y < m_image.height() && width <= m_image.width() - x
        && height <= m_image.height() - y;
}

FrameStore::Outcome FrameStore::scanout(uint width, uint height, uint stride, uint pixmanFormat, const QByteArray &data)
{
    const QImage::Format format = imageFormat(pixmanFormat);
    if (format == QImage::Format_Invalid || !saneGeometry(width, height, stride, pixmanFormat)) {
        return Outcome::Rejected;
    }
    // The last row may end where its pixels end.
    const qint64 rowBytes = width * bytesPerPixel(pixmanFormat);
    if (data.size() < static_cast<qint64>(stride) * (height - 1) + rowBytes) {
        return Outcome::Rejected;
    }
    QImage image(static_cast<int>(width), static_cast<int>(height), format);
    if (image.isNull()) {
        return Outcome::Rejected;
    }
    for (int row = 0; row < image.height(); ++row) {
        std::memcpy(image.scanLine(row), data.constData() + static_cast<qint64>(row) * stride, static_cast<std::size_t>(rowBytes));
    }
    clear();
    m_image = std::move(image);
    return Outcome::Replaced;
}

FrameStore::Outcome FrameStore::update(int x, int y, int width, int height, uint stride, uint pixmanFormat, const QByteArray &data)
{
    if (m_image.isNull() || imageFormat(pixmanFormat) != m_image.format() || !contains(x, y, width, height)) {
        return Outcome::Rejected;
    }
    const qint64 pixel = bytesPerPixel(pixmanFormat);
    const qint64 rowBytes = width * pixel;
    if (std::cmp_less(stride, rowBytes) || static_cast<qint64>(stride) * height > MaxBytes
        || data.size() < static_cast<qint64>(stride) * (height - 1) + rowBytes) {
        return Outcome::Rejected;
    }
    for (int row = 0; row < height; ++row) {
        std::memcpy(m_image.scanLine(y + row) + x * pixel, data.constData() + static_cast<qint64>(row) * stride, static_cast<std::size_t>(rowBytes));
    }
    return Outcome::Updated;
}

FrameStore::Outcome FrameStore::scanoutMap(const QDBusUnixFileDescriptor &memory, uint offset, uint width, uint height, uint stride, uint pixmanFormat)
{
    const QImage::Format format = imageFormat(pixmanFormat);
    if (!memory.isValid() || format == QImage::Format_Invalid || !saneGeometry(width, height, stride, pixmanFormat)) {
        return Outcome::Rejected;
    }
    const QImage image(static_cast<int>(width), static_cast<int>(height), format);
    if (image.isNull()) {
        return Outcome::Rejected;
    }
    m_image = image;
    m_shared = true;
    m_memory = memory;
    m_offset = offset;
    m_stride = stride;
    if (!readRows(0, m_image.height())) {
        clear();
        return Outcome::Rejected;
    }
    return Outcome::Replaced;
}

bool FrameStore::canUpdateMap(int x, int y, int width, int height) const
{
    return m_shared && contains(x, y, width, height);
}

FrameStore::Outcome FrameStore::updateMap(int x, int y, int width, int height)
{
    if (!canUpdateMap(x, y, width, height)) {
        return Outcome::Rejected;
    }
    // The picture mirrors the shared memory, so reading whole rows is always right, and it
    // needs far fewer calls than reading the rectangle row by row.
    return readRows(y, height) ? Outcome::Updated : Outcome::Rejected;
}

bool FrameStore::readRows(int first, int count)
{
    const int descriptor = m_memory.fileDescriptor();
    const qint64 rowBytes = (static_cast<qint64>(m_image.width()) * m_image.depth() + 7) / 8;
    const qint64 start = m_offset + first * m_stride;
    if (m_image.bytesPerLine() == m_stride) {
        return readFully(descriptor, m_image.scanLine(first), (count - 1) * m_stride + rowBytes, start);
    }
    for (int row = 0; row < count; ++row) {
        if (!readFully(descriptor, m_image.scanLine(first + row), rowBytes, start + row * m_stride)) {
            return false;
        }
    }
    return true;
}

} // namespace PlasmaVm
