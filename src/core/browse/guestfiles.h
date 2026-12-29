// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "util/result.h"

#include <QByteArray>
#include <QList>
#include <QString>

#include <memory>

/// Reads what a guest wrote, below the place where one of its partitions is mounted. Nothing outside it can be reached,
/// whatever the names and links in it say. Links nothing but Qt and KI18n, because the worker of Dolphin has it too.
namespace PlasmaVm::GuestFiles
{

struct Entry {
    /// As it is on the disk; any bytes but "/" and 0.
    QByteArray name;
    /// Type and rights, as stat() gives them.
    quint32 mode = 0;
    qint64 size = 0;
    qint64 modified = 0;
    qint64 accessed = 0;
    quint32 user = 0;
    quint32 group = 0;
    /// Where a link points, as the guest wrote it.
    QByteArray target;
    /// The mode of what a link leads to inside the partition; 0 when there is nothing.
    quint32 targetMode = 0;

    [[nodiscard]] bool isFolder() const;
    [[nodiscard]] bool isFile() const;
    [[nodiscard]] bool isLink() const;
};

/// A name that can be shown and turned back into the same bytes (BRW-11). What is no text, or could hide something,
/// becomes "\x" and two digits.
[[nodiscard]] QString shownName(const QByteArray &name);
[[nodiscard]] QByteArray nameFromShown(const QString &shown);

/// Whoever looks at the files of a guest holds this. While it exists, nothing ends (BRW-19).
class Use
{
public:
    explicit Use(const QString &lockFile);
    ~Use();
    Use(const Use &) = delete;
    Use &operator=(const Use &) = delete;

private:
    int m_file = -1;
};

/// An open file; closes it at the end.
class OpenFile
{
public:
    explicit OpenFile(int descriptor = -1);
    ~OpenFile();
    OpenFile(OpenFile &&other) noexcept;
    OpenFile &operator=(OpenFile &&other) noexcept;
    OpenFile(const OpenFile &) = delete;
    OpenFile &operator=(const OpenFile &) = delete;

    [[nodiscard]] int descriptor() const;
    /// Empty at the end.
    [[nodiscard]] Result<QByteArray> read(qint64 most) const;
    [[nodiscard]] Status seek(qint64 to) const;

private:
    int m_descriptor;
};

/// One mounted partition.
class Root
{
public:
    [[nodiscard]] static Result<Root> open(const QString &mountPoint);

    /// Paths begin at the partition, with or without a slash. A link in them is followed inside the partition.
    [[nodiscard]] Result<QList<Entry>> list(const QByteArray &path) const;
    /// The entry itself, also when it is a link.
    [[nodiscard]] Result<Entry> look(const QByteArray &path) const;
    /// Only an ordinary file can be opened (BRW-10).
    [[nodiscard]] Result<OpenFile> openFile(const QByteArray &path) const;

    static constexpr qsizetype MaxEntries = 1000000;

private:
    explicit Root(OpenFile folder);

    [[nodiscard]] Result<OpenFile> reach(const QByteArray &path, int flags) const;

    OpenFile m_folder;
};

} // namespace PlasmaVm::GuestFiles
