// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "browse/guestfiles.h"
#include "filesaddress.h"

#include <KIO/WorkerBase>

#include <QHash>
#include <QUrl>

#include <optional>

namespace PlasmaVm
{

/// `vmfiles:/<disk>/<partition>/<path>`: the files in the disk of a VM that is off, only to read (BRW-9).
///
/// `plasma-vm` opens the disk and mounts the partitions; this reads them there. The class of the protocol is
/// ":internet", because then no program makes pictures of the content by itself (BRW-12).
class FilesWorker : public KIO::WorkerBase
{
public:
    FilesWorker(const QByteArray &pool, const QByteArray &app);

    [[nodiscard]] KIO::WorkerResult listDir(const QUrl &url) override;
    [[nodiscard]] KIO::WorkerResult stat(const QUrl &url) override;
    [[nodiscard]] KIO::WorkerResult get(const QUrl &url) override;
    [[nodiscard]] KIO::WorkerResult mimetype(const QUrl &url) override;
    [[nodiscard]] KIO::WorkerResult open(const QUrl &url, QIODevice::OpenMode mode) override;
    [[nodiscard]] KIO::WorkerResult read(KIO::filesize_t size) override;
    [[nodiscard]] KIO::WorkerResult seek(KIO::filesize_t offset) override;
    [[nodiscard]] KIO::WorkerResult close() override;

private:
    struct Partition {
        int number = 0;
        QString title;
        qint64 size = 0;
        bool encrypted = false;
        bool readable = false;
    };
    struct Disk {
        QString title;
        QString lockFile;
        /// It is another file as soon as something was opened or closed since.
        QString sessionFile;
        QByteArray stamp;
        QList<Partition> partitions;
        QHash<int, QString> folders;
    };
    template<typename T>
    using Answer = std::expected<T, KIO::WorkerResult>;

    struct Run {
        int code = -1;
        QByteArray output;
        QString problem;
    };
    [[nodiscard]] Run run(const QStringList &arguments, const QByteArray &input = {});
    /// Asks until it is right or the user has enough of it.
    [[nodiscard]] Answer<Run> runWithKey(const QStringList &arguments, const QString &option, const QString &question, const QUrl &url, bool hasEmptyKey);

    [[nodiscard]] Answer<Disk *> diskFor(const QUrl &url, const FilesAddress &place);
    [[nodiscard]] Answer<GuestFiles::Root> rootFor(const QUrl &url, const FilesAddress &place);
    [[nodiscard]] static QByteArray stampOf(const Disk &disk);

    QHash<QString, Disk> m_disks;
    /// Held during each call, and longer for an open file.
    std::optional<GuestFiles::Use> m_use;
    GuestFiles::OpenFile m_open;
    qint64 m_openSize = 0;
};

} // namespace PlasmaVm
