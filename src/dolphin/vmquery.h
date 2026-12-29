// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <QByteArray>
#include <QDateTime>
#include <QList>
#include <QString>
#include <QStringList>

#include <functional>
#include <optional>

class QObject;
class QWidget;

/// What the plugins ask of `plasma-vm`, and how they start the application. Nothing here waits, and nothing
/// reads a file: Dolphin goes on whatever happens (DOL-20, DOL-21).
namespace PlasmaVm::Query
{

struct Drive {
    QString id;
    QString file;
};

struct Vm {
    QString uuid;
    QString name;
    QString group;
    /// As `plasma-vm list --json` has it: "stopped", "running" and so on.
    QString state;
    bool isTemplate = false;
    QList<Drive> drives;
};

struct User {
    QString uuid;
    QString name;
    /// Its disk builds on the image.
    bool asBase = false;
};

struct Image {
    QStringList paths;
    QList<User> users;
};

struct Images {
    QList<Image> images;
    QStringList vmFolders;
    QStringList watch;
    bool marks = true;

    [[nodiscard]] const Image *find(const QString &path) const;
};

struct SnapshotLine {
    QString name;
    QDateTime created;
};

struct Properties {
    QString format;
    std::optional<qint64> virtualSizeBytes;
    qint64 actualSizeBytes = 0;
    bool encrypted = false;
    QString backingFile;
    QList<SnapshotLine> snapshots;
    QList<User> users;
};

/// The answers. Nothing for one that makes no sense; a part that makes no sense is left out.
[[nodiscard]] std::optional<QList<Vm>> parseVms(const QByteArray &answer);
[[nodiscard]] std::optional<Images> parseImages(const QByteArray &answer);
[[nodiscard]] std::optional<Properties> parseProperties(const QByteArray &answer);

/// Largest answer that is read.
inline constexpr qint64 MaxAnswerBytes = 8LL * 1024 * 1024;
inline constexpr qsizetype MaxEntries = 10000;

/// Empty when it is not installed.
[[nodiscard]] QString tool();
[[nodiscard]] QString application();

struct Answer {
    bool ok = false;
    QByteArray output;
    /// The first line of what went wrong.
    QString problem;
};
/// Starts `plasma-vm` and calls @p done once, unless @p context is gone by then. The program ends with @p context.
void ask(QObject *context, const QStringList &arguments, std::function<void(const Answer &)> done, int timeoutMs = 10000);

/// Starts the application, or lets the one that runs do it. @p arguments are passed as they are, without a shell.
void openApplication(QWidget *window, const QStringList &arguments);

} // namespace PlasmaVm::Query
