// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "lifecycle/guestcontrol.h"

#include "config/vmstore.h"
#include "keyboard/keycodes.h"
#include "lifecycle/launchplan.h"
#include "lifecycle/runningconfig.h"
#include "lifecycle/vmcontrol.h"
#include "qemu/commandline.h"
#include "qmp/qmpclient.h"
#include "registry/localaccess.h"
#include "util/fileio.h"
#include "util/paths.h"

#include <KLocalizedString>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QThread>

#include <linux/input-event-codes.h>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace PlasmaVm::GuestControl
{

namespace
{

/// The largest floppy disk there was holds 2.88 MB.
constexpr qint64 MaxFloppyBytes = 2880LL * 1024;

constexpr qint64 MaxScreenshotBytes = 256LL * 1024 * 1024;

struct Session {
    QString runtimeDir;
    QmpClient client;
};

Result<Session> openRunning(const KnownVm &vm)
{
    if (!vm.config) {
        return fail(ErrorCode::InvalidConfig, i18n("The configuration of this virtual machine cannot be read."));
    }
    const Result<QString> runtimeDir = Paths::runtimeDir(vm.config->uuid);
    if (!runtimeDir) {
        return fail(runtimeDir.error());
    }
    const QString socket = CommandLine::controlMonitorSocket(*runtimeDir);
    if (!QFileInfo::exists(socket)) {
        return fail(ErrorCode::WrongState, i18n("The virtual machine %1 is not running.", vm.config->name));
    }
    Result<QmpClient> client = QmpClient::connectLocked(socket, 10000);
    if (!client) {
        return fail(client.error());
    }
    return Session{*runtimeDir, std::move(*client)};
}

/// The state of one drive as QEMU reports it.
struct Drive {
    bool found = false;
    bool trayOpen = false;
    bool hasMedium = false;
};

Result<Drive> queryDrive(QmpClient &client, const QString &deviceId)
{
    const Result<QJsonValue> reply = client.execute(u"query-block"_s);
    if (!reply) {
        return fail(reply.error());
    }
    Drive drive;
    const QJsonArray devices = reply->toArray();
    for (const auto &entry : devices) {
        const QJsonObject device = entry.toObject();
        const QString path = device.value("qdev"_L1).toString();
        if (path == deviceId || path.endsWith(u'/' + deviceId)) {
            drive.found = true;
            drive.trayOpen = device.value("tray_open"_L1).toBool();
            drive.hasMedium = device.contains("inserted"_L1);
        }
    }
    return drive;
}

Status run(QmpClient &client, const QString &command, const QJsonObject &arguments)
{
    const Result<QJsonValue> reply = client.execute(command, arguments);
    return reply ? Status{} : Status(fail(reply.error()));
}

/// Takes the image out of the drive @p id and closes the file.
Status removeMedium(QmpClient &client, const QString &id)
{
    if (const Status removed = run(client, u"blockdev-remove-medium"_s, QJsonObject{{u"id"_s, QString(id + u"-dev"_s)}}); !removed) {
        return removed;
    }
    for (const QString &node : {id, QString(id + u"-file"_s)}) {
        if (const Status deleted = run(client, u"blockdev-del"_s, QJsonObject{{u"node-name"_s, node}}); !deleted) {
            return deleted;
        }
    }
    return {};
}

/// Opens the tray and takes out what is in it.
Status emptyDrive(QmpClient &client, const CdromConfig &cdrom, bool force)
{
    const QString device = cdrom.id + u"-dev"_s;
    Result<Drive> drive = queryDrive(client, device);
    if (!drive) {
        return fail(drive.error());
    }
    if (!drive->found) {
        return fail(ErrorCode::WrongState, i18n("The running virtual machine does not have the drive %1 yet. It gets it at its next start.", cdrom.id));
    }
    if (!drive->trayOpen) {
        // With a locked tray this only passes the wish on to the guest, which may take a
        // moment to unlock it or may not do so at all.
        const Status opened = run(client, u"blockdev-open-tray"_s, {{u"id"_s, device}, {u"force"_s, force}});
        for (int attempt = 0; attempt < 10 && !drive->trayOpen; ++attempt) {
            if (attempt > 0) {
                QThread::msleep(200);
            }
            drive = queryDrive(client, device);
            if (!drive) {
                return fail(drive.error());
            }
        }
        if (!drive->trayOpen) {
            return fail(ErrorCode::Busy,
                        i18n("The guest is using the CD in %1 and does not release it.", cdrom.id),
                        opened ? QStringList{} : QStringList{opened.error().message});
        }
    }
    return drive->hasMedium ? removeMedium(client, cdrom.id) : Status{};
}

/// Puts an image in the empty drive @p id.
Status fillDrive(QmpClient &client, const QString &id, const QString &imagePath, bool readOnly)
{
    const QString device = id + u"-dev"_s;
    const QString fileNode = id + u"-file"_s;
    if (const Status added =
            run(client, u"blockdev-add"_s, {{u"driver"_s, u"file"_s}, {u"filename"_s, imagePath}, {u"node-name"_s, fileNode}, {u"read-only"_s, readOnly}});
        !added) {
        return added;
    }
    if (const Status added = run(client, u"blockdev-add"_s, {{u"driver"_s, u"raw"_s}, {u"file"_s, fileNode}, {u"node-name"_s, id}, {u"read-only"_s, readOnly}});
        !added) {
        return added;
    }
    return run(client, u"blockdev-insert-medium"_s, {{u"id"_s, device}, {u"node-name"_s, id}});
}

} // namespace

Status changeCd(const KnownVm &vm, const QString &cdromId, const QString &isoPath, bool force)
{
    if (!vm.config) {
        return fail(ErrorCode::InvalidConfig, i18n("The configuration of this virtual machine cannot be read."));
    }
    VmConfig config = *vm.config;
    const auto cdrom = std::ranges::find(config.cdroms, cdromId, &CdromConfig::id);
    if (cdrom == config.cdroms.end()) {
        return fail(ErrorCode::NotFound, i18n("%1 has no CD drive \"%2\".", config.name, cdromId));
    }
    QString absolutePath;
    if (!isoPath.isEmpty()) {
        absolutePath = QDir::cleanPath(QDir(isoPath).absolutePath());
        // Checked before the present CD is taken out.
        const QFileInfo iso(absolutePath);
        if (!iso.isFile() || !iso.isReadable()) {
            return fail(ErrorCode::NotFound, i18n("The ISO file %1 cannot be read.", absolutePath));
        }
    }

    Status changed;
    const Result<QString> runtimeDir = Paths::runtimeDir(config.uuid);
    const bool running = runtimeDir && QFileInfo::exists(CommandLine::controlMonitorSocket(*runtimeDir));
    if (running) {
        Result<Session> session = openRunning(vm);
        if (!session) {
            return fail(session.error());
        }
        if (const Status emptied = emptyDrive(session->client, *cdrom, force); !emptied) {
            return emptied;
        }
        cdrom->file.clear();
        if (!absolutePath.isEmpty()) {
            changed = fillDrive(session->client, cdrom->id, absolutePath, true);
        }
        // The tray is closed again also when it stays empty, as it was before.
        (void)run(session->client, u"blockdev-close-tray"_s, QJsonObject{{u"id"_s, QString(cdrom->id + u"-dev"_s)}});
    }
    // When the new CD was refused the drive is empty now, and that is what is saved.
    cdrom->file = changed && !absolutePath.isEmpty() ? VmStore::storablePath(vm.folder, absolutePath) : QString();
    if (running) {
        // The plan of the running VM follows, so this does not count as a pending change.
        if (Result<LaunchPlan> plan = LaunchPlan::load(*runtimeDir)) {
            if (Result<RunningConfig> hardware = RunningConfig::load(*runtimeDir)) {
                std::ranges::replace_if(
                    hardware->config.cdroms,
                    [&cdromId](const CdromConfig &other) {
                        return other.id == cdromId;
                    },
                    *cdrom);
                (void)hardware->save(*runtimeDir);
            }
            plan->qemuArguments = CommandLine::withCdromReplaced(plan->qemuArguments, config.machine.chipset, *cdrom, GenContext{vm.folder, *runtimeDir});
            (void)writeFileAtomic(LaunchPlan::filePath(*runtimeDir), plan->toJson());
        }
    }
    // The user chose the image just now.
    if (const Status agreed = LocalAccess::agreeToAdded(vm.folder, *vm.config, config); !agreed) {
        return agreed;
    }
    if (const Status saved = VmStore::save(vm.folder, config); !saved) {
        return saved;
    }
    return changed;
}

Status checkFloppyImage(const QString &imagePath, bool readOnly)
{
    const QFileInfo image(imagePath);
    if (!image.isFile() || !image.isReadable()) {
        return fail(ErrorCode::NotFound, i18n("The image file %1 cannot be read.", imagePath));
    }
    if (image.size() > MaxFloppyBytes) {
        return fail(ErrorCode::Usage, i18n("%1 is too large for a floppy disk.", imagePath));
    }
    if (!readOnly && !image.isWritable()) {
        return fail(ErrorCode::Usage, i18n("The image file %1 cannot be written. Insert it write-protected.", imagePath));
    }
    return {};
}

Status changeFloppy(const KnownVm &vm, const QString &floppyId, const QString &imagePath, bool readOnly)
{
    if (!vm.config) {
        return fail(ErrorCode::InvalidConfig, i18n("The configuration of this virtual machine cannot be read."));
    }
    VmConfig config = *vm.config;
    const auto floppy = std::ranges::find(config.floppies, floppyId, &FloppyConfig::id);
    if (floppy == config.floppies.end()) {
        return fail(ErrorCode::NotFound, i18n("%1 has no floppy drive \"%2\".", config.name, floppyId));
    }
    QString absolutePath;
    if (!imagePath.isEmpty()) {
        absolutePath = QDir::cleanPath(QDir(imagePath).absolutePath());
        if (const Status usable = checkFloppyImage(absolutePath, readOnly); !usable) {
            return usable;
        }
    }

    Status changed;
    const Result<QString> runtimeDir = Paths::runtimeDir(config.uuid);
    const bool running = runtimeDir && QFileInfo::exists(CommandLine::controlMonitorSocket(*runtimeDir));
    if (running) {
        Result<Session> session = openRunning(vm);
        if (!session) {
            return fail(session.error());
        }
        // A floppy drive has no tray and no lock.
        const Result<Drive> drive = queryDrive(session->client, floppyId + u"-dev"_s);
        if (!drive) {
            return fail(drive.error());
        }
        if (!drive->found) {
            return fail(ErrorCode::WrongState, i18n("The running virtual machine does not have the drive %1 yet. It gets it at its next start.", floppyId));
        }
        if (drive->hasMedium) {
            if (const Status emptied = removeMedium(session->client, floppyId); !emptied) {
                return emptied;
            }
        }
        if (!absolutePath.isEmpty()) {
            changed = fillDrive(session->client, floppyId, absolutePath, readOnly);
        }
    }
    // When the new image was refused the drive is empty now, and that is what is saved.
    const bool filled = changed && !absolutePath.isEmpty();
    floppy->file = filled ? VmStore::storablePath(vm.folder, absolutePath) : QString();
    floppy->readOnly = filled && readOnly;
    if (running) {
        if (Result<LaunchPlan> plan = LaunchPlan::load(*runtimeDir)) {
            if (Result<RunningConfig> hardware = RunningConfig::load(*runtimeDir)) {
                std::ranges::replace_if(
                    hardware->config.floppies,
                    [&floppyId](const FloppyConfig &other) {
                        return other.id == floppyId;
                    },
                    *floppy);
                (void)hardware->save(*runtimeDir);
            }
            plan->qemuArguments = CommandLine::withFloppyReplaced(plan->qemuArguments, *floppy, GenContext{vm.folder, *runtimeDir});
            (void)writeFileAtomic(LaunchPlan::filePath(*runtimeDir), plan->toJson());
        }
    }
    // The user chose the image just now.
    if (const Status agreed = LocalAccess::agreeToAdded(vm.folder, *vm.config, config); !agreed) {
        return agreed;
    }
    if (const Status saved = VmStore::save(vm.folder, config); !saved) {
        return saved;
    }
    return changed;
}

Result<QStringList> parseKeys(const QString &combination)
{
    static const QHash<QString, QString> aliases{
        {u"super"_s, u"meta_l"_s},
        {u"meta"_s, u"meta_l"_s},
        {u"win"_s, u"meta_l"_s},
        {u"del"_s, u"delete"_s},
        {u"enter"_s, u"ret"_s},
        {u"return"_s, u"ret"_s},
        {u"escape"_s, u"esc"_s},
        {u"space"_s, u"spc"_s},
        {u"control"_s, u"ctrl"_s},
        {u"printscreen"_s, u"print"_s},
    };
    static const QRegularExpression nameExpression(u"^[a-z0-9_]{1,32}\\z"_s);
    QString text = combination.toLower();
    text.replace(u'+', u'-');
    const QStringList words = text.split(u'-');
    if (words.size() > 8) {
        return fail(ErrorCode::Usage, i18n("A combination can have at most 8 keys."));
    }
    QStringList keys;
    for (const QString &word : words) {
        if (!nameExpression.match(word).hasMatch()) {
            return fail(ErrorCode::Usage, i18n("\"%1\" is not a key combination. Use names such as ctrl-alt-delete, alt-f4 or ret.", combination));
        }
        keys.append(aliases.value(word, word));
    }
    return keys;
}

Status sendKeys(const KnownVm &vm, const QString &combination)
{
    const Result<QStringList> keys = parseKeys(combination);
    if (!keys) {
        return fail(keys.error());
    }
    Result<Session> session = openRunning(vm);
    if (!session) {
        return fail(session.error());
    }
    QJsonArray keyArray;
    for (const QString &key : *keys) {
        keyArray.append(QJsonObject{{u"type"_s, u"qcode"_s}, {u"data"_s, key}});
    }
    return run(session->client, u"send-key"_s, QJsonObject{{u"keys"_s, keyArray}});
}

Status typeKeys(QmpClient &client, const QList<KeyPress> &presses, int pauseMs, const std::function<bool()> &cancelled)
{
    QList<uint> held;
    const auto send = [&client](const QList<uint> &keys, bool down) {
        QJsonArray events;
        for (const uint key : keys) {
            const std::optional<uint> code = KeyCodes::qemuFromLinux(key);
            if (!code) {
                return Status(fail(ErrorCode::Usage, i18n("The guest has no key with number %1.", key)));
            }
            events.append(QJsonObject{
                {u"type"_s, u"key"_s},
                {u"data"_s, QJsonObject{{u"down"_s, down}, {u"key"_s, QJsonObject{{u"type"_s, u"number"_s}, {u"data"_s, static_cast<int>(*code)}}}}},
            });
        }
        return events.isEmpty() ? Status{} : run(client, u"input-send-event"_s, QJsonObject{{u"events"_s, events}});
    };
    const auto releaseAll = qScopeGuard([&held, &send] {
        (void)send(held, false);
    });
    for (const KeyPress &press : presses) {
        if (cancelled && cancelled()) {
            return fail(ErrorCode::Cancelled, i18n("Typing was stopped."));
        }
        QList<uint> modifiers;
        if (press.shift) {
            modifiers.append(KEY_LEFTSHIFT);
        }
        if (press.altGr) {
            modifiers.append(KEY_RIGHTALT);
        }
        // Noted before it is sent, so that it is released whatever happens.
        held = QList<uint>{press.key} + modifiers;
        if (const Status pressed = send(modifiers + QList<uint>{press.key}, true); !pressed) {
            return pressed;
        }
        QThread::msleep(static_cast<unsigned long>(pauseMs));
        if (const Status released = send(held, false); !released) {
            return released;
        }
        held.clear();
        QThread::msleep(static_cast<unsigned long>(pauseMs));
    }
    return {};
}

Status typeKeys(const KnownVm &vm, const QList<KeyPress> &presses, const TaskControl &control)
{
    // The keyboard of a PC remembers about sixteen movements of keys, and a guest that is busy reads them late.
    constexpr int PauseMs = 15;
    // Other commands for this VM have to wait for a connection, so a long text gives it back now and then.
    constexpr qsizetype PartSize = 50;
    for (qsizetype begin = 0; begin < presses.size(); begin += PartSize) {
        control.report(static_cast<int>(begin * 100 / presses.size()));
        Result<Session> session = openRunning(vm);
        if (!session) {
            return fail(session.error());
        }
        if (const Status typed = typeKeys(session->client, presses.mid(begin, PartSize), PauseMs, control.cancelled); !typed) {
            return typed;
        }
    }
    control.report(100);
    return {};
}

Status screenshot(const KnownVm &vm, const QString &filePath)
{
    Result<Session> session = openRunning(vm);
    if (!session) {
        return fail(session.error());
    }
    if (const Result<RunningConfig> running = RunningConfig::load(session->runtimeDir); running && running->config.video.acceleration) {
        return fail(ErrorCode::WrongState, i18n("QEMU cannot save a picture of the screen while 3D acceleration is on."));
    }
    // QEMU writes into the VM's own runtime directory; the copy to the place the user
    // chose is made here, with an ordinary error when that fails.
    const QString temporary = QDir(session->runtimeDir).filePath(u"screenshot.png"_s);
    const auto removeTemporary = qScopeGuard([&temporary] {
        QFile::remove(temporary);
    });
    if (const Status dumped = run(session->client, u"screendump"_s, {{u"filename"_s, temporary}, {u"format"_s, u"png"_s}}); !dumped) {
        return dumped;
    }
    const Result<QByteArray> data = readFileLimited(temporary, MaxScreenshotBytes);
    if (!data) {
        return fail(data.error());
    }
    return writeFileAtomic(QDir::cleanPath(QDir(filePath).absolutePath()), *data);
}

} // namespace PlasmaVm::GuestControl
