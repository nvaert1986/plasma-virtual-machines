// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "config/vmconfig.h"
#include "registry/registry.h"
#include "util/result.h"
#include "util/taskcontrol.h"

#include <QList>
#include <QString>
#include <QStringList>

#include <functional>

class QIODevice;

/// A virtual machine in one file, to keep it or to take it to another computer (COPY-8, COPY-9).
///
/// The file is a tar archive, compressed with zstd: a list of its files, `vm.json`, the disks, the UEFI
/// variables, the TPM and the media from the folder of the VM, and at the end the checksums. The disks
/// are plain qcow2 images without snapshots. An archive that comes from elsewhere is untrusted.
namespace PlasmaVm::VmExport
{

inline constexpr QLatin1StringView FileSuffix(".pvm");

/// What the file does not have, for the user to know. Snapshots, physical disks and files elsewhere.
[[nodiscard]] QStringList leftOut(const KnownVm &vm);

/// Writes a VM that is off to @p file. An existing file is replaced only when all went well.
[[nodiscard]] Status exportTo(const KnownVm &vm, const QString &file, const TaskControl &control = {});

/// What an exported file says about itself.
struct Contents {
    struct File {
        QString name;
        qint64 size = 0;

        friend bool operator==(const File &, const File &) = default;
    };
    VmConfig config;
    QList<File> files;
    qint64 totalBytes = 0;
};
/// Reads the start of the file. Its disks are not checked here.
[[nodiscard]] Result<Contents> inspect(const QString &file);

struct ImportRequest {
    QString file;
    /// Empty for the name in the file.
    QString name;
    /// Folder to create the folder of the VM in; empty for the default location.
    QString location;
    /// Changes the settings before the VM is made, and then also decides whether it gets a new number.
    std::function<Status(VmConfig &)> adapt = {};
};
/// Makes a VM from an exported file and returns its folder. When this computer knows the VM already, the
/// new one gets a number and addresses of its own. What its settings name of this computer is asked about
/// at its first start (CFG-36).
[[nodiscard]] Result<QString> importFrom(const ImportRequest &request, const TaskControl &control = {});
/// The same from @p source, which has the content of such a file.
[[nodiscard]] Result<QString> importFrom(QIODevice &source, const ImportRequest &request, const TaskControl &control);

/// The list of files at the start of an archive.
[[nodiscard]] QByteArray listToJson(const QList<Contents::File> &files);
[[nodiscard]] Result<QList<Contents::File>> listFromJson(const QByteArray &data);

} // namespace PlasmaVm::VmExport
