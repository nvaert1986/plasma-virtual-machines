// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "manage/groupexport.h"

#include "config/jsonreader.h"
#include "config/vmstore.h"
#include "manage/copytools.h"
#include "manage/inventory.h"
#include "manage/vmexport.h"
#include "manage/vmimport.h"
#include "manage/vmmanager.h"
#include "storage/tararchive.h"
#include "util/paths.h"

#include <KLocalizedString>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QScopeGuard>
#include <QTemporaryDir>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace PlasmaVm::GroupExport
{

namespace
{

constexpr int Version = 1;
constexpr QLatin1StringView Kind("plasma-virtual-machines group");
constexpr int MaxNetworks = 1000;
/// As isNetworkName() has it.
constexpr qsizetype MaxNetworkNameLength = 32;
constexpr qint64 MaxTextBytes = 1024LL * 1024;
constexpr qint64 PartBytes = 1024LL * 1024;

QString memberFile(qsizetype index)
{
    return u"%1%2"_s.arg(index + 1).arg(QString(VmExport::FileSuffix));
}

Error damaged(const QString &reason)
{
    return Error{ErrorCode::InvalidConfig, i18n("This is no exported group, or the file is damaged."), {reason}};
}

/// One file of the archive as a file of its own, from start to end.
class EntryDevice : public QIODevice
{
public:
    explicit EntryDevice(TarReader &tar)
        : m_tar(tar)
    {
        open(QIODevice::ReadOnly | QIODevice::Unbuffered);
    }
    bool isSequential() const override
    {
        return true;
    }

protected:
    qint64 readData(char *data, qint64 maxSize) override
    {
        const Result<QByteArray> part = m_tar.read(maxSize);
        if (!part) {
            setErrorString(part.error().message);
            return -1;
        }
        std::ranges::copy(*part, data);
        return part->size();
    }
    qint64 writeData(const char * /*data*/, qint64 /*maxSize*/) override
    {
        return -1;
    }

private:
    TarReader &m_tar;
};

Status append(TarWriter &tar, const QString &name, const QString &path)
{
    QFile from(path);
    if (!from.open(QIODevice::ReadOnly)) {
        return fail(ErrorCode::Io, i18n("Cannot read %1: %2", path, from.errorString()));
    }
    if (const Status begun = tar.begin({name, from.size()}); !begun) {
        return begun;
    }
    for (QByteArray part = from.read(PartBytes); !part.isEmpty(); part = from.read(PartBytes)) {
        if (const Status written = tar.write(part); !written) {
            return written;
        }
    }
    return tar.end();
}

Status appendText(TarWriter &tar, const QString &name, const QByteArray &text)
{
    if (const Status begun = tar.begin({name, text.size()}); !begun) {
        return begun;
    }
    if (const Status written = tar.write(text); !written) {
        return written;
    }
    return tar.end();
}

Result<Description> readDescription(TarReader &tar)
{
    const Result<std::optional<TarEntry>> entry = tar.next();
    if (!entry) {
        return fail(entry.error());
    }
    if (!entry->has_value() || (*entry)->name != DescriptionName || (*entry)->size > MaxTextBytes) {
        return fail(damaged(i18n("The file \"%1\" is not in its place.", QString(DescriptionName))));
    }
    QByteArray text;
    while (text.size() < (*entry)->size) {
        const Result<QByteArray> part = tar.read(MaxTextBytes);
        if (!part) {
            return fail(part.error());
        }
        text += *part;
    }
    return Description::fromJson(text);
}

/// The internal networks of all known VMs, in small letters.
QSet<QString> presentNetworks(const Inventory &inventory)
{
    QSet<QString> names;
    for (const KnownVm &vm : inventory.discovery.vms) {
        if (!vm.config) {
            continue;
        }
        for (const NicConfig &nic : vm.config->nics) {
            if (nic.backend == NicBackend::Internal) {
                names.insert(nic.network);
            }
        }
    }
    return names;
}

/// What a VM of the group gets here, before it is written.
struct Adapter {
    const ImportRequest &request;
    /// From the numbers in the file to those here.
    QHash<QUuid, QUuid> numbers;
    QHash<QString, QString> networks;
    QUuid expected;

    Status operator()(VmConfig &config) const
    {
        if (config.uuid != expected) {
            return fail(damaged(i18n("The virtual machine %1 is not the one of the description.", config.name)));
        }
        const Result<Inventory> inventory = Inventory::load();
        if (!inventory) {
            return fail(inventory.error());
        }
        config.name = VmImport::freeName(config.name);
        config.uuid = numbers.value(expected);
        if (config.uuid != expected && config.machine.generationId) {
            config.machine.generationId = QUuid::createUuid();
        }
        if (config.uuid != expected && config.vsock.number != 0) {
            config.vsock.number = Allocator::freeVsockNumber(inventory->vsockNumbers());
        }
        QSet<QString> macs = inventory->macs();
        for (NicConfig &nic : config.nics) {
            if (!request.keepAddresses) {
                nic.mac = Allocator::generateMac(macs);
                macs.insert(nic.mac);
            }
            if (nic.backend != NicBackend::Internal) {
                continue;
            }
            const auto network = networks.constFind(nic.network);
            if (network == networks.cend()) {
                return fail(damaged(i18n("The network %1 is not in the description.", nic.network)));
            }
            if (*network != nic.network) {
                nic.network = *network;
                // The interface belongs to the network that this computer has already.
                nic.hostInterface.clear();
            }
            nic.port.mirror.vm = numbers.value(nic.port.mirror.vm, nic.port.mirror.vm);
        }
        return {};
    }
};

} // namespace

QByteArray Description::toJson() const
{
    QJsonArray vms;
    for (const Member &member : members) {
        vms.append(QJsonObject{{u"name"_s, member.name},
                               {u"uuid"_s, Paths::uuidText(member.uuid)},
                               {u"position"_s, member.step.position},
                               {u"waitSec"_s, member.step.waitSec},
                               {u"waitForAgent"_s, member.step.waitForAgent}});
    }
    return QJsonDocument(QJsonObject{{u"kind"_s, QString(Kind)},
                                     {u"version"_s, Version},
                                     {u"name"_s, name},
                                     {u"networks"_s, QJsonArray::fromStringList(networks)},
                                     {u"machines"_s, vms}})
        .toJson();
}

Result<Description> Description::fromJson(const QByteArray &data)
{
    QList<ConfigIssue> issues;
    JsonObjectReader root(QJsonDocument::fromJson(data).object(), u"$"_s, &issues);
    const QString kind = root.readString("kind"_L1).value_or(QString());
    const qint64 version = root.readInteger("version"_L1, 1, std::numeric_limits<int>::max()).value_or(0);
    if (kind == Kind && version > Version) {
        return fail(ErrorCode::InvalidConfig, i18n("The file was made by a newer version of this application."));
    }
    Description result;
    result.name = root.readString("name"_L1).value_or(QString());
    const QJsonArray networks = root.readArray("networks"_L1, MaxNetworks).value_or(QJsonArray());
    const QJsonArray machines = root.readArray("machines"_L1, MaxMembers).value_or(QJsonArray());
    root.finish();
    bool isRight = kind == Kind && Groups::isName(result.name) && !machines.isEmpty();
    for (const auto &network : networks) {
        isRight = isRight && isNetworkName(network.toString()) && !result.networks.contains(network.toString());
        result.networks.append(network.toString());
    }
    for (qsizetype i = 0; i < machines.size(); ++i) {
        JsonObjectReader reader(machines.at(i).toObject(), u"$.machines[%1]"_s.arg(i), &issues);
        Member member;
        member.name = reader.readString("name"_L1).value_or(QString());
        member.uuid = QUuid::fromString(reader.readString("uuid"_L1).value_or(QString()));
        member.step.position = static_cast<int>(reader.readInteger("position"_L1, 0, MaxMembers).value_or(0));
        member.step.waitSec = static_cast<int>(reader.readInteger("waitSec"_L1, 0, GroupStep::MaxWaitSec).value_or(0));
        member.step.waitForAgent = reader.readBool("waitForAgent"_L1).value_or(false);
        reader.finish();
        isRight = isRight && isValidVmName(member.name) && !member.uuid.isNull() && !std::ranges::contains(result.members, member.uuid, &Member::uuid);
        result.members.append(member);
    }
    if (!isRight || !issues.isEmpty()) {
        return fail(damaged(i18n("The description is not right.")));
    }
    return result;
}

QStringList leftOut(const QList<KnownVm> &vms)
{
    QStringList things;
    for (const KnownVm &vm : vms) {
        const QStringList own = VmExport::leftOut(vm);
        for (const QString &thing : own) {
            things.append(i18nc("%1 is a virtual machine, %2 something of it", "%1: %2", vm.validConfig().name, thing));
        }
    }
    return things;
}

Status exportTo(const QString &group, const QList<KnownVm> &vms, const Groups &groups, const QString &file, const TaskControl &control)
{
    if (vms.isEmpty()) {
        return fail(ErrorCode::NotFound, i18n("There is no virtual machine in the group %1.", group));
    }
    if (vms.size() > MaxMembers) {
        return fail(ErrorCode::Usage, i18n("At most %1 virtual machines fit in one file.", MaxMembers));
    }
    Description description{.name = group, .networks = {}, .members = {}};
    QList<qint64> weights;
    qint64 total = 0;
    for (const KnownVm &vm : vms) {
        const VmConfig &config = vm.validConfig();
        // Before the others are written, which can take long.
        if (VmManager::isRunningFromFolder(vm)) {
            return fail(ErrorCode::WrongState, i18n("%1 is running. Stop it first.", config.name));
        }
        description.members.append({config.name, config.uuid, groups.stepOf(config.uuid)});
        for (const NicConfig &nic : config.nics) {
            if (nic.backend == NicBackend::Internal && !description.networks.contains(nic.network)) {
                description.networks.append(nic.network);
            }
        }
        // Only for the progress.
        qint64 bytes = 1;
        for (const DiskConfig &disk : config.disks) {
            bytes += disk.physical ? 0 : QFileInfo(VmStore::resolvePath(vm.folder, disk.file)).size();
        }
        weights.append(bytes);
        total += bytes;
    }
    const QFileInfo info(file);
    const QTemporaryDir work(QDir(info.absolutePath()).filePath(u".plasma-vm-group-XXXXXX"_s));
    QSaveFile target(info.absoluteFilePath());
    if (!work.isValid() || !target.open(QIODevice::WriteOnly)) {
        return fail(ErrorCode::Io, i18n("Cannot write to the folder %1.", info.absolutePath()));
    }
    target.setPermissions(QFile::ReadOwner | QFile::WriteOwner);
    TarWriter tar(target);
    if (const Status written = appendText(tar, QString(DescriptionName), description.toJson()); !written) {
        return written;
    }
    Parts parts(control, total);
    for (qsizetype i = 0; i < vms.size(); ++i) {
        // One after the other, so that at most one of them is there twice.
        const QString own = work.filePath(memberFile(i));
        if (const Status done = VmExport::exportTo(vms.at(i), own, parts.next(weights.at(i))); !done) {
            return done;
        }
        if (const Status added = append(tar, memberFile(i), own); !added) {
            return added;
        }
        QFile::remove(own);
    }
    if (const Status finished = tar.finish(); !finished) {
        return finished;
    }
    if (!target.commit()) {
        return fail(ErrorCode::Io, i18n("The file could not be written: %1", target.errorString()));
    }
    control.report(100);
    return {};
}

Result<Description> inspect(const QString &file)
{
    QFile source(file);
    if (!source.open(QIODevice::ReadOnly)) {
        return fail(ErrorCode::Io, i18n("Cannot read %1: %2", file, source.errorString()));
    }
    TarReader tar(source);
    return readDescription(tar);
}

QHash<QString, QString> newNetworks(const Description &description)
{
    const Result<Inventory> inventory = Inventory::load();
    const QSet<QString> present = inventory ? presentNetworks(*inventory) : QSet<QString>();
    QHash<QString, QString> names;
    QSet<QString> taken = present;
    taken.unite(QSet<QString>(description.networks.cbegin(), description.networks.cend()));
    for (const QString &network : description.networks) {
        QString name = network;
        for (int number = 2; present.contains(network) && taken.contains(name); ++number) {
            const QString end = u"-%1"_s.arg(number);
            name = network.left(MaxNetworkNameLength - end.size()) + end;
        }
        taken.insert(name);
        names.insert(network, name);
    }
    return names;
}

QString freeGroupName(const QString &name)
{
    const Result<Groups> groups = Groups::load();
    QString proposal = name;
    for (int number = 2; groups && !groups->find(proposal).isEmpty(); ++number) {
        proposal = u"%1-%2"_s.arg(name.left(Groups::MaxNameLength - 6)).arg(number);
    }
    return proposal;
}

Result<QStringList> importFrom(const ImportRequest &request, const TaskControl &control)
{
    QFile source(request.file);
    if (!source.open(QIODevice::ReadOnly)) {
        return fail(ErrorCode::Io, i18n("Cannot read %1: %2", request.file, source.errorString()));
    }
    TarReader tar(source);
    const Result<Description> description = readDescription(tar);
    if (!description) {
        return fail(description.error());
    }
    const QString group = request.name.isEmpty() ? freeGroupName(description->name) : request.name;
    const Result<Groups> groups = Groups::load();
    if (!groups) {
        return fail(groups.error());
    }
    if (!Groups::isName(group) || !groups->find(group).isEmpty()) {
        return fail(ErrorCode::Usage, i18n("There is a group \"%1\" already, or a group cannot have this name.", group));
    }
    const Result<Inventory> inventory = Inventory::load();
    if (!inventory) {
        return fail(inventory.error());
    }
    Adapter adapter{.request = request, .numbers = {}, .networks = newNetworks(*description), .expected = {}};
    for (const Description::Member &member : description->members) {
        const bool isKnown = std::ranges::any_of(inventory->discovery.vms, [&member](const KnownVm &vm) {
            return vm.config && vm.config->uuid == member.uuid;
        });
        adapter.numbers.insert(member.uuid, isKnown ? QUuid::createUuid() : member.uuid);
    }

    QStringList folders;
    // These are new, and nobody has seen them yet.
    auto undo = qScopeGuard([&folders] {
        for (const QString &folder : std::as_const(folders)) {
            QDir(folder).removeRecursively();
        }
    });
    Parts parts(control, source.size());
    for (qsizetype i = 0; i < description->members.size(); ++i) {
        const Result<std::optional<TarEntry>> entry = tar.next();
        if (!entry) {
            return fail(entry.error());
        }
        if (!entry->has_value() || (*entry)->name != memberFile(i)) {
            return fail(damaged(i18n("The file \"%1\" is not in its place.", memberFile(i))));
        }
        adapter.expected = description->members.at(i).uuid;
        EntryDevice own(tar);
        const Result<QString> folder =
            VmExport::importFrom(own, {.file = request.file, .name = {}, .location = request.location, .adapt = adapter}, parts.next((*entry)->size));
        if (!folder) {
            return fail(folder.error());
        }
        folders.append(*folder);
    }
    const Status grouped = Groups::change([&](Groups &present) -> Status {
        for (const Description::Member &member : description->members) {
            const QUuid vm = adapter.numbers.value(member.uuid);
            if (const Status assigned = present.assign(vm, group); !assigned) {
                return assigned;
            }
            if (const Status set = present.setStep(vm, member.step); !set) {
                return set;
            }
        }
        return {};
    });
    if (!grouped) {
        return fail(grouped.error());
    }
    undo.dismiss();
    control.report(100);
    return folders;
}

} // namespace PlasmaVm::GroupExport
