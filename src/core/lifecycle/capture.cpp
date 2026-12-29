// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "lifecycle/capture.h"

#include "config/jsonreader.h"
#include "config/vmconfig.h"
#include "host/hostcheck.h"
#include "lifecycle/runningconfig.h"
#include "lifecycle/systemd.h"
#include "qemu/commandline.h"
#include "qmp/qmpclient.h"
#include "storage/diskimport.h"
#include "util/fileio.h"
#include "util/paths.h"

#include <KFormat>
#include <KLocalizedString>

#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QThread>

#include <algorithm>
#include <cstdio>
#include <limits>

using namespace Qt::StringLiterals;

namespace PlasmaVm::Capture
{

namespace
{

constexpr int TimeoutMs = 10000;
constexpr int LookEveryMs = 250;
/// How long the end of a capture may wait for QEMU, which can be busy with a snapshot.
constexpr int EndWithinSec = 90;
constexpr qint64 MaxStateBytes = 64LL * 1024;

QString stateFile(const QString &runtimeDir, const QString &nic)
{
    return QDir(runtimeDir).filePath(u"capture-"_s + nic + u".json"_s);
}

QString filterName(const QString &nic)
{
    return nic + u"-capture"_s;
}

QString unitName(const QUuid &uuid, const QString &nic)
{
    return Paths::cardUnitName(uuid, u"capture-"_s + nic);
}

Result<State> loadState(const QString &runtimeDir, const QString &nic)
{
    const Result<QByteArray> data = readFileLimited(stateFile(runtimeDir, nic), MaxStateBytes);
    return data ? State::fromJson(*data) : fail(data.error());
}

Status setFilter(const QString &runtimeDir, const QString &nic, const QString &file)
{
    Result<QmpClient> client = QmpClient::connectLocked(CommandLine::controlMonitorSocket(runtimeDir), TimeoutMs);
    if (!client) {
        return fail(client.error());
    }
    const Result<QJsonValue> done = client->execute(u"object-add"_s, {{u"qom-type"_s, u"filter-dump"_s}, {u"id"_s, filterName(nic)}, {u"netdev"_s, nic}, {u"file"_s, file}});
    return done ? Status{} : fail(done.error());
}

} // namespace

QByteArray State::toJson() const
{
    return QJsonDocument(QJsonObject{
                             {u"nic"_s, nic},
                             {u"file"_s, file},
                             {u"maxBytes"_s, maxBytes},
                             {u"started"_s, started.toUTC().toString(Qt::ISODate)},
                             {u"ended"_s, ended},
                         })
        .toJson();
}

Result<State> State::fromJson(const QByteArray &data)
{
    const QJsonDocument document = QJsonDocument::fromJson(data);
    QList<ConfigIssue> issues;
    JsonObjectReader reader(document.object(), u"$"_s, &issues);
    State state;
    state.nic = reader.readString("nic"_L1).value_or(QString());
    state.file = reader.readString("file"_L1).value_or(QString());
    state.maxBytes = reader.readInteger("maxBytes"_L1, MinBytes, std::numeric_limits<qint64>::max()).value_or(DefaultBytes);
    state.started = QDateTime::fromString(reader.readString("started"_L1).value_or(QString()), Qt::ISODate);
    state.ended = reader.readString("ended"_L1).value_or(QString());
    reader.finish();
    if (!issues.isEmpty() || !document.isObject()) {
        return fail(ErrorCode::Failure, i18n("The description of a packet capture cannot be read."));
    }
    return state;
}

QList<State> all(const QString &runtimeDir)
{
    QList<State> states;
    const QStringList files = QDir(runtimeDir).entryList({u"capture-*.json"_s}, QDir::Files, QDir::Name);
    for (const QString &file : files) {
        // Only with the name that belongs to it: other functions make a path from the name of the card.
        const QString nic = file.sliced(8).chopped(5);
        if (const Result<State> state = loadState(runtimeDir, nic); state && state->nic == nic) {
            states.append(*state);
        }
    }
    return states;
}

bool goesAroundQemu(const NicConfig &nic)
{
    return nic.backend == NicBackend::Bridge && nic.model == NicModel::VirtioNet && nic.vhost && HostCheck::hasVhostNet();
}

QString defaultFile(const QString &vmFolder, const QString &nic)
{
    return QDir(vmFolder).filePath(u"captures/%1-%2.pcap"_s.arg(nic, QDateTime::currentDateTime().toString(u"yyyyMMdd-HHmmss"_s)));
}

QString reasonToEnd(qint64 fileBytes, qint64 maxBytes, qint64 freeBytes)
{
    const KFormat format;
    if (fileBytes >= maxBytes) {
        return i18n("The file reached its largest size of %1.", format.formatByteSize(static_cast<double>(maxBytes)));
    }
    if (freeBytes < MinFreeBytes) {
        return i18n("The disk has less than %1 left.", format.formatByteSize(static_cast<double>(MinFreeBytes)));
    }
    return {};
}

Status start(const QUuid &uuid, const QString &nic, const QString &file, qint64 maxBytes)
{
    const Result<QString> runtimeDir = Paths::runtimeDir(uuid);
    const Result<RunningConfig> running = runtimeDir ? RunningConfig::load(*runtimeDir) : fail(runtimeDir.error());
    if (!running) {
        return fail(ErrorCode::WrongState, i18n("The virtual machine is not running."));
    }
    const auto card = std::ranges::find(running->config.nics, nic, &NicConfig::id);
    if (card == running->config.nics.end()) {
        return fail(ErrorCode::NotFound, i18n("The running virtual machine has no network card %1.", nic));
    }
    if (card->backend == NicBackend::None) {
        return fail(ErrorCode::WrongState, i18n("%1 is not connected to a network.", nic));
    }
    if (goesAroundQemu(*card)) {
        return fail(ErrorCode::WrongState,
                    i18n("The traffic of %1 goes around QEMU, because the kernel moves it (vhost-net). Turn that off for this card first; it is then a little slower.", nic));
    }
    if (maxBytes < MinBytes) {
        return fail(ErrorCode::Usage, i18n("The largest size of a capture must be at least 1 MiB."));
    }
    const QString unit = unitName(uuid, nic);
    if (Systemd::state(unit).value_or(UnitState::Absent) == UnitState::Active) {
        return fail(ErrorCode::WrongState, i18n("The traffic of %1 is being captured already.", nic));
    }
    // It has everything that the guest sends without encryption, so nobody else may read it.
    const QFileInfo info(file);
    const QString path = info.absoluteFilePath();
    if (!QDir().mkpath(info.absolutePath())) {
        return fail(ErrorCode::Io, i18n("Cannot create the folder %1.", info.absolutePath()));
    }
    const qint64 free = DiskImport::freeSpace(info.absolutePath()).value_or(std::numeric_limits<qint64>::max());
    if (const QString reason = reasonToEnd(0, maxBytes, free); !reason.isEmpty()) {
        return fail(ErrorCode::Io, reason);
    }
    QFile created(path);
    if (!created.open(QIODevice::WriteOnly | QIODevice::NewOnly, QFile::ReadOwner | QFile::WriteOwner)) {
        return fail(ErrorCode::Io, i18n("Cannot create the file %1: %2", path, created.errorString()));
    }
    created.close();

    const State state{nic, path, maxBytes, QDateTime::currentDateTime()};
    Status started = writeFileAtomic(stateFile(*runtimeDir, nic), state.toJson());
    if (started) {
        // Left behind when the last one could not be taken out.
        started = removeFilter(uuid, nic);
    }
    if (started) {
        started = setFilter(*runtimeDir, nic, path);
    }
    if (started) {
        UnitSpec spec;
        spec.name = unit;
        spec.description = i18n("Packet capture of %1 of %2", nic, running->config.name);
        spec.execStart = {Paths::cliBinary(), u"internal"_s, u"capture"_s, Paths::uuidText(uuid), nic};
        spec.execStopPost = {Paths::cliBinary(), u"internal"_s, u"capture-end"_s, Paths::uuidText(uuid), nic};
        spec.partOf = Paths::unitName(uuid);
        spec.slice = u"app-plasmavm.slice"_s;
        spec.timeoutStopSec = EndWithinSec;
        started = Systemd::startTransient(spec, TimeoutMs);
        if (!started) {
            (void)removeFilter(uuid, nic);
        }
    }
    if (!started) {
        QFile::remove(stateFile(*runtimeDir, nic));
        QFile::remove(path);
    }
    return started;
}

Result<State> stop(const QUuid &uuid, const QString &nic)
{
    const Result<QString> runtimeDir = Paths::runtimeDir(uuid);
    if (!runtimeDir) {
        return fail(runtimeDir.error());
    }
    const Result<State> state = loadState(*runtimeDir, nic);
    if (!state) {
        return fail(ErrorCode::NotFound, i18n("The traffic of %1 is not being captured.", nic));
    }
    // The end of the watcher takes the filter out, which waits as long as QEMU is busy.
    const Status stopped = Systemd::stop(unitName(uuid, nic), TimeoutMs);
    if (const Status removed = stopped ? removeFilter(uuid, nic) : stopped; !removed) {
        return fail(removed.error().code, i18n("The capture of %1 goes on, because QEMU is busy with something else. It ends as soon as that is done.", nic), {removed.error().fullText()});
    }
    QFile::remove(stateFile(*runtimeDir, nic));
    return state;
}

void endWith(QmpClient &client, const QUuid &uuid, const QString &nic)
{
    const Result<QString> runtimeDir = Paths::runtimeDir(uuid);
    if (!runtimeDir || !QFileInfo::exists(stateFile(*runtimeDir, nic))) {
        return;
    }
    (void)client.execute(u"object-del"_s, {{u"id"_s, filterName(nic)}});
    // Without it removeFilter() has nothing to do.
    QFile::remove(stateFile(*runtimeDir, nic));
    (void)Systemd::stop(unitName(uuid, nic), TimeoutMs);
}

int watch(const QUuid &uuid, const QString &nic)
{
    const Result<QString> runtimeDir = Paths::runtimeDir(uuid);
    Result<State> state = runtimeDir ? loadState(*runtimeDir, nic) : fail(runtimeDir.error());
    if (!state) {
        (void)std::fputs(qPrintable(state.error().fullText() + u'\n'), stderr);
        return 1;
    }
    const QFileInfo file(state->file);
    while (state->ended.isEmpty()) {
        QThread::msleep(LookEveryMs);
        QFileInfo now(state->file);
        now.setCaching(false);
        const qint64 free = DiskImport::freeSpace(file.absolutePath()).value_or(0);
        state->ended = now.exists() ? reasonToEnd(now.size(), state->maxBytes, free) : i18n("The file %1 is gone.", state->file);
    }
    // QEMU can be busy for a long time. Until it takes the filter out, the capture has not ended.
    while (!removeFilter(uuid, nic)) {
        QThread::msleep(LookEveryMs);
    }
    const Status saved = writeFileAtomic(stateFile(*runtimeDir, nic), state->toJson());
    return saved ? 0 : 1;
}

Status removeFilter(const QUuid &uuid, const QString &nic)
{
    const Result<QString> runtimeDir = Paths::runtimeDir(uuid);
    if (!runtimeDir || !QFileInfo::exists(stateFile(*runtimeDir, nic)) || !QFileInfo::exists(CommandLine::controlMonitorSocket(*runtimeDir))) {
        return {};
    }
    Result<QmpClient> client = QmpClient::connectLocked(CommandLine::controlMonitorSocket(*runtimeDir), TimeoutMs);
    if (!client) {
        // Without QEMU there is no filter either.
        return Systemd::state(Paths::unitName(uuid)).value_or(UnitState::Active) == UnitState::Active ? fail(client.error()) : Status();
    }
    // It fails when there is no such filter, which is just as well.
    (void)client->execute(u"object-del"_s, {{u"id"_s, filterName(nic)}});
    return {};
}

void finish(const QUuid &uuid, const QString &nic)
{
    const Result<QString> runtimeDir = Paths::runtimeDir(uuid);
    if (!runtimeDir) {
        return;
    }
    // systemd ends this program when it takes longer than EndWithinSec.
    while (!removeFilter(uuid, nic)) {
        QThread::msleep(LookEveryMs);
    }
    if (Result<State> state = loadState(*runtimeDir, nic); state && state->ended.isEmpty()) {
        state->ended = i18n("It was stopped.");
        (void)writeFileAtomic(stateFile(*runtimeDir, nic), state->toJson());
    }
}

} // namespace PlasmaVm::Capture
