// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "openrequest.h"

#include <KLocalizedString>

#include <QCommandLineParser>
#include <QDir>
#include <QUrl>

#include <array>
#include <optional>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

using Action = OpenRequest::Action;

struct Option {
    QLatin1StringView name;
    qsizetype fewest;
    qsizetype most;
    Action action;
    bool forVm;
};
constexpr std::array Options{
    Option{"new-vm"_L1, 1, 1, Action::NewVm, false},
    Option{"insert"_L1, 1, 1, Action::InsertMedium, true},
    Option{"attach"_L1, 1, 1, Action::AttachDisk, true},
    Option{"share"_L1, 1, 1, Action::ShareFolder, true},
    Option{"send"_L1, 1, OpenRequest::MaxFiles, Action::SendFiles, true},
    Option{"browse"_L1, 1, 1, Action::BrowseImage, false},
    Option{"show"_L1, 0, 0, Action::ShowVm, true},
    Option{"start"_L1, 0, 0, Action::StartVm, true},
};

QString descriptionOf(Action action)
{
    switch (action) {
    case Action::NewVm:
        return i18nc("@info:shell", "Make a virtual machine from this ISO file or disk image.");
    case Action::InsertMedium:
        return i18nc("@info:shell", "Put this ISO file in the CD drive of a virtual machine.");
    case Action::AttachDisk:
        return i18nc("@info:shell", "Add this disk image to a virtual machine.");
    case Action::ShareFolder:
        return i18nc("@info:shell", "Share this folder with a virtual machine.");
    case Action::SendFiles:
        return i18nc("@info:shell", "Send these files to a running virtual machine.");
    case Action::BrowseImage:
        return i18nc("@info:shell", "Show the files in this disk image.");
    case Action::ShowVm:
        return i18nc("@info:shell", "Select a virtual machine.");
    case Action::StartVm:
        return i18nc("@info:shell", "Start a virtual machine.");
    case Action::Present:
    case Action::Import:
        break;
    }
    return {};
}

std::unexpected<Error> refused(const QString &message)
{
    return fail(ErrorCode::Failure, message);
}

/// Empty for what is no file of this computer.
QString pathOf(const QString &argument, const QString &folder)
{
    if (argument.startsWith("file:"_L1)) {
        const QUrl address(argument);
        const QString local = address.toLocalFile();
        return address.host().isEmpty() && QDir::isAbsolutePath(local) ? QDir::cleanPath(local) : QString();
    }
    return argument.isEmpty() ? QString() : QDir::cleanPath(QDir(folder).absoluteFilePath(argument));
}

} // namespace

void OpenRequest::addOptions(QCommandLineParser &parser)
{
    for (const Option &option : Options) {
        parser.addOption(QCommandLineOption(QString(option.name), descriptionOf(option.action)));
    }
    parser.addOption(QCommandLineOption(u"vm"_s, i18nc("@info:shell", "The virtual machine, by its identity (UUID)."), u"uuid"_s));
    parser.addPositionalArgument(u"files"_s, i18nc("@info:shell", "Virtual machines to import, or the files for one of the options."), u"[files...]"_s);
}

Result<OpenRequest> OpenRequest::read(const QCommandLineParser &parser, const QString &folder)
{
    const Option *chosen = nullptr;
    for (const Option &option : Options) {
        if (!parser.isSet(QString(option.name))) {
            continue;
        }
        if (chosen != nullptr) {
            return refused(i18n("The application can only do one of these at a time: %1, %2.", QString(chosen->name), QString(option.name)));
        }
        chosen = &option;
    }

    OpenRequest request;
    const QStringList names = parser.positionalArguments();
    if (names.size() > MaxFiles) {
        return refused(i18n("These are %1 files. The application takes at most %2 at a time.", names.size(), MaxFiles));
    }
    for (const QString &name : names) {
        const QString path = pathOf(name, folder);
        if (path.isEmpty()) {
            return refused(i18n("%1 is no file of this computer.", name));
        }
        if (!request.files.contains(path)) {
            request.files.append(path);
        }
    }
    if (chosen == nullptr) {
        request.action = request.files.isEmpty() ? Action::Present : Action::Import;
        return request;
    }

    request.action = chosen->action;
    if (request.files.size() < chosen->fewest || request.files.size() > chosen->most) {
        return refused(i18n("The option %1 has the wrong number of files.", QString(chosen->name)));
    }
    if (chosen->forVm) {
        request.vm = QUuid::fromString(parser.value(u"vm"_s));
        if (request.vm.isNull()) {
            return refused(i18n("The option %1 needs the identity (UUID) of a virtual machine.", QString(chosen->name)));
        }
    }
    return request;
}

Result<OpenRequest> OpenRequest::read(const QStringList &arguments, const QString &folder)
{
    QCommandLineParser parser;
    addOptions(parser);
    // Without a name of the program there is nothing to read either.
    if (!arguments.isEmpty() && !parser.parse(arguments)) {
        return refused(parser.errorText());
    }
    return read(parser, folder);
}

} // namespace PlasmaVm
