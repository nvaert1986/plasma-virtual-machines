// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "vmquery.h"

#include <KIO/CommandLauncherJob>
#include <KIO/JobUiDelegateFactory>
#include <KLocalizedString>

#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QStandardPaths>
#include <QTimer>
#include <QUuid>
#include <QWidget>

#include <algorithm>
#include <memory>

using namespace Qt::StringLiterals;

namespace PlasmaVm::Query
{

namespace
{

constexpr qsizetype MaxProblemLength = 300;

std::optional<QJsonObject> objectOf(const QByteArray &answer)
{
    if (answer.size() > MaxAnswerBytes) {
        return std::nullopt;
    }
    const QJsonDocument document = QJsonDocument::fromJson(answer);
    return document.isObject() ? std::optional(document.object()) : std::nullopt;
}

/// Calls @p read for every object in the array @p name.
template<typename Read>
void forEach(const QJsonObject &object, QLatin1StringView name, Read read)
{
    const QJsonArray array = object.value(name).toArray();
    const qsizetype count = std::min(array.size(), MaxEntries);
    for (qsizetype i = 0; i < count; ++i) {
        if (array.at(i).isObject()) {
            read(array.at(i).toObject());
        }
    }
}

QStringList textsOf(const QJsonObject &object, QLatin1StringView name)
{
    const QJsonArray array = object.value(name).toArray();
    const qsizetype count = std::min(array.size(), MaxEntries);
    QStringList texts;
    for (qsizetype i = 0; i < count; ++i) {
        if (const QString text = array.at(i).toString(); text.startsWith(u'/')) {
            texts.append(text);
        }
    }
    return texts;
}

/// It becomes an argument of the application, so it has to be what it says.
QString uuidOf(const QJsonObject &object)
{
    const QUuid uuid = QUuid::fromString(object.value("uuid"_L1).toString());
    return uuid.isNull() ? QString() : uuid.toString(QUuid::WithoutBraces);
}

QList<User> usersOf(const QJsonObject &object)
{
    QList<User> users;
    forEach(object, "vms"_L1, [&users](const QJsonObject &entry) {
        const User user{uuidOf(entry), entry.value("name"_L1).toString(), entry.value("asBase"_L1).toBool()};
        if (!user.uuid.isEmpty() && !user.name.isEmpty()) {
            users.append(user);
        }
    });
    return users;
}

/// Ends a program and deletes the object once it is gone, without waiting.
void letGo(QProcess *process)
{
    if (process->state() == QProcess::NotRunning) {
        process->deleteLater();
        return;
    }
    QObject::connect(process, &QProcess::finished, process, &QObject::deleteLater);
    process->closeReadChannel(QProcess::StandardOutput);
    process->closeReadChannel(QProcess::StandardError);
    process->kill();
}

QString programOf(const char *variable, const QString &name)
{
    if (qEnvironmentVariableIsSet(variable)) {
        return qEnvironmentVariable(variable);
    }
    const QString installed = QStringLiteral(PVM_INSTALL_BINDIR) + u'/' + name;
    return QFileInfo(installed).isExecutable() ? installed : QStandardPaths::findExecutable(name);
}

} // namespace

const Image *Images::find(const QString &path) const
{
    const auto found = std::ranges::find_if(images, [&path](const Image &image) {
        return image.paths.contains(path);
    });
    return found == images.cend() ? nullptr : &*found;
}

std::optional<QList<Vm>> parseVms(const QByteArray &answer)
{
    const std::optional<QJsonObject> object = objectOf(answer);
    if (!object || !object->value("vms"_L1).isArray()) {
        return std::nullopt;
    }
    QList<Vm> vms;
    forEach(*object, "vms"_L1, [&vms](const QJsonObject &entry) {
        Vm vm{.uuid = uuidOf(entry),
              .name = entry.value("name"_L1).toString(),
              .group = entry.value("group"_L1).toString(),
              .state = entry.value("state"_L1).toString(),
              .isTemplate = entry.value("template"_L1).toBool(),
              .drives = {}};
        // One that cannot be read has neither.
        if (vm.uuid.isEmpty() || vm.name.isEmpty()) {
            return;
        }
        forEach(entry, "cdroms"_L1, [&vm](const QJsonObject &drive) {
            vm.drives.append({drive.value("id"_L1).toString(), drive.value("file"_L1).toString()});
        });
        vms.append(vm);
    });
    return vms;
}

std::optional<Images> parseImages(const QByteArray &answer)
{
    const std::optional<QJsonObject> object = objectOf(answer);
    if (!object || !object->value("images"_L1).isArray()) {
        return std::nullopt;
    }
    Images result;
    forEach(*object, "images"_L1, [&result](const QJsonObject &entry) {
        Image image{.paths = textsOf(entry, "otherPaths"_L1), .users = usersOf(entry)};
        if (const QString file = entry.value("file"_L1).toString(); file.startsWith(u'/')) {
            image.paths.prepend(file);
        }
        if (!image.paths.isEmpty() && !image.users.isEmpty()) {
            result.images.append(image);
        }
    });
    result.vmFolders = textsOf(*object, "folders"_L1);
    result.watch = textsOf(*object, "watch"_L1);
    result.marks = object->value("marks"_L1).toBool(true);
    return result;
}

std::optional<Properties> parseProperties(const QByteArray &answer)
{
    const std::optional<QJsonObject> object = objectOf(answer);
    if (!object) {
        return std::nullopt;
    }
    Properties properties;
    properties.format = object->value("format"_L1).toString();
    if (properties.format.isEmpty()) {
        return std::nullopt;
    }
    const auto sizeOf = [&object](QLatin1StringView name) {
        return std::max<qint64>(0, object->value(name).toInteger());
    };
    if (object->value("virtualSizeBytes"_L1).isDouble()) {
        properties.virtualSizeBytes = sizeOf("virtualSizeBytes"_L1);
    }
    properties.actualSizeBytes = sizeOf("actualSizeBytes"_L1);
    properties.encrypted = object->value("encrypted"_L1).toBool();
    properties.backingFile = object->value("backingFile"_L1).toString();
    forEach(*object, "snapshots"_L1, [&properties](const QJsonObject &entry) {
        properties.snapshots.append({entry.value("name"_L1).toString(), QDateTime::fromString(entry.value("created"_L1).toString(), Qt::ISODate)});
    });
    properties.users = usersOf(*object);
    return properties;
}

QString tool()
{
    return programOf("PLASMA_VM_CLI", u"plasma-vm"_s);
}

QString application()
{
    return programOf("PLASMA_VM_APPLICATION", u"plasma-virtual-machines"_s);
}

void ask(QObject *context, const QStringList &arguments, std::function<void(const Answer &)> done, int timeoutMs)
{
    struct Run {
        QByteArray output;
        QByteArray errors;
        std::function<void(const Answer &)> done;
    };
    // It belongs to nobody: when its owner deletes a QProcess, that waits until the program is gone, and one that
    // hangs on a drive does not go.
    auto *process = new QProcess;
    const auto run = std::make_shared<Run>(Run{{}, {}, std::move(done)});
    // Whatever comes first: the end, a program that does not start, too much or too late.
    const auto finish = [process, run](bool ok, const QString &problem) {
        if (!run->done) {
            return;
        }
        const auto tell = std::exchange(run->done, {});
        letGo(process);
        tell(Answer{ok, ok ? run->output : QByteArray(), problem});
    };
    const auto read = [process, run, finish] {
        run->output += process->readAllStandardOutput();
        run->errors += process->readAllStandardError().left(MaxProblemLength * 4);
        if (run->output.size() > MaxAnswerBytes || run->errors.size() > MaxAnswerBytes) {
            finish(false, i18n("The answer of plasma-vm is too long."));
        }
    };
    QObject::connect(process, &QProcess::readyReadStandardOutput, process, read);
    QObject::connect(process, &QProcess::readyReadStandardError, process, read);
    QObject::connect(process, &QProcess::errorOccurred, process, [finish](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            finish(false, i18n("plasma-vm could not be started."));
        }
    });
    QObject::connect(process, &QProcess::finished, process, [run, read, finish](int exitCode, QProcess::ExitStatus status) {
        read();
        if (status == QProcess::NormalExit && exitCode == 0) {
            finish(true, {});
            return;
        }
        QString problem = QString::fromUtf8(run->errors).section(u'\n', 0, 0).trimmed().left(MaxProblemLength);
        problem = problem.startsWith("plasma-vm: "_L1) ? problem.mid(11) : problem;
        finish(false, problem.isEmpty() ? i18n("plasma-vm gave no answer.") : problem);
    });
    QTimer::singleShot(timeoutMs, process, [finish] {
        finish(false, i18n("plasma-vm did not answer in time."));
    });
    QObject::connect(context, &QObject::destroyed, process, [process, run] {
        if (std::exchange(run->done, {})) {
            letGo(process);
        }
    });
    process->setStandardInputFile(QProcess::nullDevice());
    process->start(tool(), arguments);
}

void openApplication(QWidget *window, const QStringList &arguments)
{
    // The job asks the compositor to let the application come to the front (WIN-26).
    auto *job = new KIO::CommandLauncherJob(application(), arguments, window);
    job->setDesktopName(u"io.github.nvaert1986.plasmavirtualmachines"_s);
    job->setUiDelegate(KIO::createDefaultJobUiDelegate(KJobUiDelegate::AutoHandlingEnabled, window));
    job->start();
}

} // namespace PlasmaVm::Query
