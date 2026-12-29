// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "diskpassword.h"
#include "lifecycle/vmmonitor.h"
#include "mainwindow.h"
#include "notifier.h"
#include "pvm_version.h"
#include "trayicon.h"

#include <KAboutData>
#include <KCrash>
#include <KDBusService>
#include <KLocalizedString>
#include <KWindowSystem>

#include <QApplication>
#include <QCommandLineParser>
#include <QDir>
#include <QIcon>

using namespace Qt::StringLiterals;

int main(int argc, char **argv)
{
    QApplication application(argc, argv);
    KLocalizedString::setApplicationDomain("plasma-virtual-machines");
    KAboutData about(u"plasma-virtual-machines"_s,
                     i18n("Plasma Virtual Machines"),
                     QStringLiteral(PVM_VERSION_STRING),
                     i18n("Creates and runs virtual machines with QEMU"),
                     KAboutLicense::GPL_V2,
                     i18n("© 2026 The plasma-virtual-machines authors"));
    about.setLicense(KAboutLicense::GPL_V2).setOrganizationDomain("nvaert1986.github.io");
    about.setDesktopFileName(u"io.github.nvaert1986.plasmavirtualmachines"_s);
    KAboutData::setApplicationData(about);
    QApplication::setWindowIcon(QIcon::fromTheme(u"io.github.nvaert1986.plasmavirtualmachines"_s, QIcon::fromTheme(u"computer"_s)));
    KCrash::initialize();

    QCommandLineParser parser;
    about.setupCommandLine(&parser);
    PlasmaVm::OpenRequest::addOptions(parser);
    parser.process(application);
    about.processCommandLine(&parser);

    // A second start raises the window of the first and ends here (WIN-7).
    const KDBusService service(KDBusService::Unique);
    PlasmaVm::VmMonitor monitor;
    PlasmaVm::TrayIcon tray;
    PlasmaVm::Notifier notifier(&monitor);
    PlasmaVm::MainWindow window(&monitor);
    window.setTray(&tray);
    window.setNotifier(&notifier);
    window.setAttribute(Qt::WA_DeleteOnClose, false);
    const PlasmaVm::DiskPasswordAsker asker(&window);
    QObject::connect(&service, &KDBusService::activateRequested, &window, [&window](const QStringList &arguments, const QString &folder) {
        window.show();
        KWindowSystem::updateStartupId(window.windowHandle());
        window.present();
        window.handle(PlasmaVm::OpenRequest::read(arguments, folder));
    });
    tray.attach();
    monitor.start();
    window.checkHost();
    window.show();
    window.handle(PlasmaVm::OpenRequest::read(parser, QDir::currentPath()));
    return QApplication::exec();
}
