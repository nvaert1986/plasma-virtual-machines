// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "util/result.h"

#include <QByteArray>
#include <QString>

#include <optional>

class QIODevice;

namespace PlasmaVm
{

/// A file in a tar archive.
struct TarEntry {
    QString name;
    qint64 size = 0;

    friend bool operator==(const TarEntry &, const TarEntry &) = default;
};

/// Reads a tar archive from start to end, without keeping it in memory. The archive is untrusted: only
/// plain files are accepted, and names are returned as they are, for the caller to judge.
class TarReader
{
public:
    static constexpr qsizetype BlockBytes = 512;

    /// @p device must outlive this object.
    explicit TarReader(QIODevice &device);

    /// The next file, or nothing at the end. What was not read of the present one is skipped.
    [[nodiscard]] Result<std::optional<TarEntry>> next();
    /// The next part of the present file, at most @p maxBytes; empty at its end.
    [[nodiscard]] Result<QByteArray> read(qint64 maxBytes);

private:
    [[nodiscard]] Result<QByteArray> readExactly(qint64 bytes);

    QIODevice &m_device;
    /// Of the present file.
    qint64 m_left = 0;
    qint64 m_padding = 0;
};

/// Writes a tar archive.
class TarWriter
{
public:
    explicit TarWriter(QIODevice &device);

    /// Begins a file. Its name has at most 99 bytes.
    [[nodiscard]] Status begin(const TarEntry &entry);
    /// Exactly as many bytes in total as the entry said.
    [[nodiscard]] Status write(const QByteArray &data);
    /// Ends the present file.
    [[nodiscard]] Status end();
    /// Ends the archive.
    [[nodiscard]] Status finish();

private:
    [[nodiscard]] Status put(const QByteArray &data);

    QIODevice &m_device;
    qint64 m_size = 0;
    qint64 m_left = 0;
};

} // namespace PlasmaVm
