// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "fuzzcommon.h"

#include "profile/appliances.h"
#include "unattended/linuxmedia.h"
#include "unattended/windowsmedia.h"

#include <QBuffer>
#include <QtEndian>

using namespace PlasmaVm;

namespace
{

constexpr qsizetype Sector = 2048;
constexpr qsizetype FirstUsed = 256;
constexpr qsizetype FirstVolume = 16;

/// The sum in the tag of each structure is made right, because the fuzzer would hardly ever find it. The first
/// half megabyte of an image is empty and not part of the input.
QByteArray image(const QByteArray &input)
{
    QByteArray data(FirstUsed * Sector, '\0');
    data += input;
    for (qsizetype at = FirstUsed * Sector; at + 16 <= data.size(); at += Sector) {
        quint8 sum = 0;
        for (qsizetype i = 0; i < 16; ++i) {
            sum = static_cast<quint8>(sum + (i == 4 ? 0 : static_cast<quint8>(data.at(at + i))));
        }
        data[at + 4] = static_cast<char>(sum);
    }
    return data;
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size)
{
    const QByteArray input = fuzzInput(data, size);
    (void)WindowsMedia::parseDescription(input);
    QByteArray whole = image(input);
    QBuffer buffer(&whole);
    if (buffer.open(QIODevice::ReadOnly)) {
        (void)WindowsMedia::read(&buffer);
    }
    // The readers of other discs begin at the first volume.
    whole = QByteArray(FirstVolume * Sector, '\0') + input;
    QBuffer disc(&whole);
    if (disc.open(QIODevice::ReadOnly)) {
        (void)LinuxMedia::read(&disc);
        (void)Appliances::detect(&disc);
    }
    return 0;
}
