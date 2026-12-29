// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "storage/tararchive.h"

#include <KLocalizedString>

#include <QIODevice>

#include <algorithm>
#include <limits>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

// Places in the header of a file.
constexpr qsizetype NameBytes = 100;
constexpr qsizetype ModeAt = 100;
constexpr qsizetype OwnerAt = 108;
constexpr qsizetype GroupAt = 116;
constexpr qsizetype SizeAt = 124;
constexpr qsizetype SizeBytes = 12;
constexpr qsizetype TimeAt = 136;
constexpr qsizetype ChecksumAt = 148;
constexpr qsizetype ChecksumBytes = 8;
constexpr qsizetype TypeAt = 156;
constexpr qsizetype MagicAt = 257;
constexpr qsizetype PrefixAt = 345;
constexpr qsizetype PrefixBytes = 155;
/// The largest number that fits in the eleven octal digits of a size.
constexpr qint64 MaxOctalSize = 077777777777LL;

QByteArray textAt(const QByteArray &header, qsizetype at, qsizetype bytes)
{
    const QByteArray field = header.sliced(at, bytes);
    const qsizetype end = field.indexOf('\0');
    return end < 0 ? field : field.first(end);
}

std::optional<qint64> octal(const QByteArray &header, qsizetype at, qsizetype bytes)
{
    const QByteArray digits = textAt(header, at, bytes).trimmed();
    qint64 value = 0;
    for (const char digit : digits) {
        if (digit < '0' || digit > '7' || value > std::numeric_limits<qint64>::max() / 8) {
            return std::nullopt;
        }
        value = value * 8 + (digit - '0');
    }
    return digits.isEmpty() ? std::nullopt : std::optional(value);
}

/// A size of 8 GiB or more is a binary number, marked by its first bit.
std::optional<qint64> sizeOf(const QByteArray &header)
{
    const auto first = static_cast<unsigned char>(header.at(SizeAt));
    if ((first & 0x80U) == 0) {
        return octal(header, SizeAt, SizeBytes);
    }
    if (first != 0x80U) {
        return std::nullopt;
    }
    quint64 value = 0;
    for (qsizetype i = 1; i < SizeBytes; ++i) {
        if (value > std::numeric_limits<quint64>::max() / 512) {
            return std::nullopt;
        }
        value = value * 256 + static_cast<unsigned char>(header.at(SizeAt + i));
    }
    return static_cast<qint64>(value);
}

/// The sum of all bytes, with spaces in the place of the sum itself.
qint64 checksum(const QByteArray &header)
{
    qint64 sum = 0;
    for (qsizetype i = 0; i < header.size(); ++i) {
        const bool own = i >= ChecksumAt && i < ChecksumAt + ChecksumBytes;
        sum += own ? ' ' : static_cast<unsigned char>(header.at(i));
    }
    return sum;
}

qint64 paddingFor(qint64 size)
{
    return (TarReader::BlockBytes - size % TarReader::BlockBytes) % TarReader::BlockBytes;
}

Error damaged()
{
    return Error{ErrorCode::InvalidConfig, i18n("The archive is damaged or is not an archive."), {}};
}

} // namespace

TarReader::TarReader(QIODevice &device)
    : m_device(device)
{
}

Result<QByteArray> TarReader::readExactly(qint64 bytes)
{
    QByteArray data;
    while (data.size() < bytes) {
        const QByteArray part = m_device.read(bytes - data.size());
        if (part.isEmpty()) {
            return fail(damaged());
        }
        data += part;
    }
    return data;
}

Result<std::optional<TarEntry>> TarReader::next()
{
    while (m_left > 0) {
        if (const Result<QByteArray> skipped = read(1024LL * 1024); !skipped) {
            return fail(skipped.error());
        }
    }
    if (const Result<QByteArray> padding = readExactly(m_padding); !padding) {
        return fail(padding.error());
    }
    m_padding = 0;
    const Result<QByteArray> header = readExactly(BlockBytes);
    if (!header) {
        return fail(header.error());
    }
    if (std::ranges::all_of(*header, [](char byte) {
            return byte == '\0';
        })) {
        return std::optional<TarEntry>();
    }
    if (octal(*header, ChecksumAt, ChecksumBytes) != checksum(*header)) {
        return fail(damaged());
    }
    // A link, a device or a folder has no place in what we read.
    const char type = header->at(TypeAt);
    const std::optional<qint64> size = sizeOf(*header);
    if ((type != '0' && type != '\0') || !size || *size < 0 || *size > std::numeric_limits<qint64>::max() - BlockBytes) {
        return fail(damaged());
    }
    QByteArray name = textAt(*header, 0, NameBytes);
    if (textAt(*header, MagicAt, 6) == "ustar" && header->at(MagicAt + 5) == '\0') {
        if (const QByteArray prefix = textAt(*header, PrefixAt, PrefixBytes); !prefix.isEmpty()) {
            name = prefix + '/' + name;
        }
    }
    m_left = *size;
    m_padding = paddingFor(*size);
    return std::optional(TarEntry{QString::fromUtf8(name), *size});
}

Result<QByteArray> TarReader::read(qint64 maxBytes)
{
    if (m_left == 0 || maxBytes <= 0) {
        return QByteArray();
    }
    QByteArray data = m_device.read(std::min(maxBytes, m_left));
    if (data.isEmpty()) {
        return fail(damaged());
    }
    m_left -= data.size();
    return data;
}

TarWriter::TarWriter(QIODevice &device)
    : m_device(device)
{
}

Status TarWriter::put(const QByteArray &data)
{
    if (!data.isEmpty() && m_device.write(data) != data.size()) {
        return fail(ErrorCode::Io, i18n("The archive could not be written: %1", m_device.errorString()));
    }
    return {};
}

Status TarWriter::begin(const TarEntry &entry)
{
    const QByteArray name = entry.name.toUtf8();
    if (name.isEmpty() || name.size() >= NameBytes || entry.size < 0) {
        return fail(ErrorCode::Failure, i18n("Internal error: \"%1\" cannot be in an archive.", entry.name));
    }
    QByteArray header(TarReader::BlockBytes, '\0');
    const auto set = [&header](qsizetype at, const QByteArray &text) {
        header.replace(at, text.size(), text);
    };
    const auto number = [](qint64 value, int digits) {
        return QByteArray::number(value, 8).rightJustified(digits, '0');
    };
    set(0, name);
    set(ModeAt, number(0600, 7));
    set(OwnerAt, number(0, 7));
    set(GroupAt, number(0, 7));
    if (entry.size <= MaxOctalSize) {
        set(SizeAt, number(entry.size, 11));
    } else {
        QByteArray binary(SizeBytes, '\0');
        binary[0] = static_cast<char>(0x80);
        auto rest = static_cast<quint64>(entry.size);
        for (qsizetype i = SizeBytes - 1; rest > 0; --i) {
            binary[i] = static_cast<char>(rest & 0xffU);
            rest >>= 8U;
        }
        set(SizeAt, binary);
    }
    set(TimeAt, number(0, 11));
    header[TypeAt] = '0';
    set(MagicAt, QByteArray("ustar\00000", 8));
    set(ChecksumAt, number(checksum(header), 6) + QByteArray("\0 ", 2));
    m_size = entry.size;
    m_left = entry.size;
    return put(header);
}

Status TarWriter::write(const QByteArray &data)
{
    if (data.size() > m_left) {
        return fail(ErrorCode::Io, i18n("A file changed while it was being copied."));
    }
    m_left -= data.size();
    return put(data);
}

Status TarWriter::end()
{
    if (m_left != 0) {
        return fail(ErrorCode::Io, i18n("A file changed while it was being copied."));
    }
    return put(QByteArray(paddingFor(m_size), '\0'));
}

Status TarWriter::finish()
{
    return put(QByteArray(2 * TarReader::BlockBytes, '\0'));
}

} // namespace PlasmaVm
