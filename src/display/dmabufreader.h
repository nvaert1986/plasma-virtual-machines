// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <QDBusUnixFileDescriptor>
#include <QImage>
#include <QList>
#include <QRect>

#include <memory>

namespace PlasmaVm
{

/// A picture in the memory of a graphics card, as QEMU describes it with 3D acceleration (GL-4).
struct DmabufPicture {
    struct Plane {
        QDBusUnixFileDescriptor memory;
        uint offset = 0;
        uint stride = 0;
    };
    QList<Plane> planes;
    /// The whole picture in memory, of which the screen can be a part.
    uint backingWidth = 0;
    uint backingHeight = 0;
    QRect screen;
    /// The order of the colours and how the memory is laid out, as the Linux kernel numbers them.
    uint fourcc = 0;
    quint64 modifier = 0;
    /// Whether the first row in memory is the top one. The "y0_top" of QEMU means the opposite: it is how OpenGL counts.
    bool topFirst = true;

    /// Whether the numbers fit each other (SCR-8). What the graphics card does with them it checks itself.
    [[nodiscard]] bool isSane() const;
};

/// Reads such pictures back into ordinary memory with OpenGL ES, on whichever graphics card can use them. It needs no window.
class DmabufReader
{
public:
    /// @p node is the graphics card that draws, such as /dev/dri/renderD128. Another one often takes a picture as well, and then reads black.
    explicit DmabufReader(QString node = {});
    ~DmabufReader();
    DmabufReader(const DmabufReader &) = delete;
    DmabufReader &operator=(const DmabufReader &) = delete;
    DmabufReader(DmabufReader &&) = delete;
    DmabufReader &operator=(DmabufReader &&) = delete;

    /// Takes over a picture, without reading it yet. False when no graphics card here can use it.
    [[nodiscard]] bool take(const DmabufPicture &picture);
    /// Copies a part of it into @p image, which has the size of the screen and the format Format_RGB32.
    [[nodiscard]] bool read(const QRect &area, QImage *image);
    void clear();

private:
    class Card;
    std::vector<std::unique_ptr<Card>> m_cards;
    QString m_node;
    bool m_looked = false;
    /// The one that has the present picture.
    Card *m_card = nullptr;
    QRect m_screen;
    int m_rows = 0;
    bool m_topFirst = true;
};

} // namespace PlasmaVm
