// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

// The plugins for Dolphin, loaded as Dolphin does but without it (TST-44).

#include "filesaddress.h"
#include "manage/imageuse.h"
#include "manage/vmmanager.h"
#include "menufiller.h"
#include "testsupport.h"
#include "util/paths.h"
#include "util/process.h"
#include "vmquery.h"

#include <KAbstractFileItemActionPlugin>
#include <KFileItemListProperties>
#include <KIO/DeleteJob>
#include <KIO/ListJob>
#include <KIO/StoredTransferJob>
#include <KIO/TransferJob>
#include <KOverlayIconPlugin>
#include <KPluginFactory>
#include <KPropertiesDialog>
#include <KPropertiesDialogPlugin>
#include <KProtocolInfo>
#include <KProtocolManager>

#include <QApplication>
#include <QElapsedTimer>
#include <QLabel>
#include <QMenu>
#include <QPluginLoader>
#include <QPushButton>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QVBoxLayout>

#include <sys/stat.h>
#include <unistd.h>

using namespace PlasmaVm;
using namespace Qt::StringLiterals;
using MenuFiller::Kind;

namespace
{

const QString First = u"11111111-2222-4333-8444-555555555555"_s;

/// The texts of a menu, with those of its submenus behind a ">".
QStringList textsOf(const QMenu *menu)
{
    QStringList texts;
    const QList<QAction *> actions = menu->actions();
    for (const QAction *action : actions) {
        texts.append(action->isEnabled() ? action->text() : u"("_s + action->text() + u")"_s);
        if (action->menu() != nullptr) {
            const QStringList inner = textsOf(action->menu());
            for (const QString &text : inner) {
                texts.append(u"> "_s + text);
            }
        }
    }
    return texts;
}

Query::Vm vm(const QString &name, const QString &state, bool drive = false, const QString &group = {})
{
    Query::Vm vm{.uuid = First, .name = name, .group = group, .state = state, .isTemplate = false, .drives = {}};
    if (drive) {
        vm.drives.append({u"cd0"_s, {}});
    }
    return vm;
}

/// A program that takes the place of another.
QString script(const QTemporaryDir &folder, const QString &name, const QByteArray &text)
{
    const QString path = folder.filePath(name);
    TestSupport::writeTestFile(path, "#!/bin/sh\n" + text + '\n');
    QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
    return path;
}

} // namespace

class DolphinTest : public QObject
{
    Q_OBJECT

private:
    QTemporaryDir m_files;
    QWidget m_window;

    /// The submenu for some files, or null when there is none.
    QMenu *menuFor(const QStringList &names)
    {
        KFileItemList items;
        for (const QString &name : names) {
            items.append(KFileItem(QUrl::fromLocalFile(m_files.filePath(name))));
        }
        const auto plugin = KPluginFactory::instantiatePlugin<KAbstractFileItemActionPlugin>(KPluginMetaData(QStringLiteral(PVM_MENU_PLUGIN)), this).plugin;
        if (plugin == nullptr) {
            return nullptr;
        }
        const QList<QAction *> actions = plugin->actions(KFileItemListProperties(items), &m_window);
        return actions.size() == 1 ? actions.constFirst()->menu() : nullptr;
    }

private Q_SLOTS:
    void initTestCase()
    {
        for (const QString &name : {u"text.txt"_s, u"other.txt"_s}) {
            TestSupport::writeTestFile(m_files.filePath(name), "text");
        }
        QVERIFY(QDir(m_files.path()).mkpath(u"folder"_s));
        // An ISO file by its name and its content.
        QByteArray iso(65536, '\0');
        iso.replace(32769, 5, "CD001");
        TestSupport::writeTestFile(m_files.filePath(u"system.iso"_s), iso);
        TestSupport::writeTestFile(m_files.filePath(u"fixed.vhd"_s), QByteArray(3 * 1024 * 1024 + 512, 'x'));
        TestSupport::writeTestFile(m_files.filePath(u"source.vhd"_s), "entity gate is end;");
    }

    void cleanup()
    {
        qputenv("PLASMA_VM_CLI", PVM_CLI_BINARY);
        qunsetenv("PLASMA_VM_APPLICATION");
        qputenv("PLASMA_VM_APPLICATION", "/bin/true");
    }

    void menus_data()
    {
        QTest::addColumn<Kind>("kind");
        QTest::addColumn<QStringList>("expected");
        QTest::newRow("iso") << Kind::Iso << QStringList{u"New Virtual Machine…"_s, u"Insert Into"_s, u"> on"_s, u"> a&&b"_s, u"> (busy)"_s};
        QTest::newRow("image")
            << Kind::DiskImage
            << QStringList{u"Browse Files…"_s, u"New Virtual Machine…"_s, u"Attach To"_s, u"> asleep"_s, u"> on"_s, u"> a&&b"_s, u"> (busy)"_s, u"> off"_s};
        QTest::newRow("folder") << Kind::Folder << QStringList{u"Share With"_s, u"> asleep"_s, u"> on"_s, u"> a&&b"_s, u"> (busy)"_s, u"> off"_s};
        QTest::newRow("files") << Kind::Files << QStringList{u"Send To"_s, u"> (asleep)"_s, u"> on"_s};
    }

    // DOL-2 to DOL-10.
    void menus()
    {
        QFETCH(Kind, kind);
        QFETCH(QStringList, expected);
        QList<Query::Vm> vms{vm(u"off"_s, u"stopped"_s),
                             vm(u"a&b"_s, u"stopped"_s, true),
                             vm(u"on"_s, u"running"_s, true),
                             vm(u"busy"_s, u"starting"_s, true),
                             vm(u"asleep"_s, u"paused"_s),
                             vm(u"mould"_s, u"stopped"_s, true)};
        vms.last().isTemplate = true;
        QMenu menu;
        MenuFiller::fill(&menu, {kind, {u"/file"_s}}, vms, Query::Images{}, nullptr);
        QCOMPARE(textsOf(&menu), expected);
        MenuFiller::fill(&menu, {kind, {u"/file"_s}}, {}, {}, nullptr);
        QVERIFY(textsOf(&menu).constLast().startsWith(u'('));
    }

    // BRW-9, BRW-11.
    void fileAddresses()
    {
        const auto place = [](const QString &path) {
            QUrl url(u"vmfiles:/"_s);
            url.setPath(path);
            return FilesAddress::from(url);
        };
        QVERIFY(place(u"/"_s)->disk.isEmpty());
        QCOMPARE(place(u"/a-1/"_s)->disk, u"a-1"_s);
        QCOMPARE(place(u"/a-1/"_s)->part, -1);
        QCOMPARE(place(u"/a-1/2"_s)->part, 2);
        QVERIFY(place(u"/a-1/2/"_s)->path.isEmpty());
        QCOMPARE(place(u"/a-1/2/etc/hosts"_s)->path, "etc/hosts"_ba);
        QCOMPARE(place(u"/a-1/0/\\xffb"_s)->path,
                 "\xff"
                 "b"_ba);
        for (const QString &wrong : {u"/a-1/x"_s, u"/a-1/-1/etc"_s, u"/a-1/02"_s, u"/a-1/+2"_s, u"/a-1/99999999999"_s}) {
            QVERIFY2(!place(wrong), qPrintable(wrong));
        }
    }

    // BRW-9 to BRW-12: the worker itself, with a folder for a partition and a script for plasma-vm.
    void filesWorker()
    {
        QTemporaryDir dir;
        const QDir part(dir.filePath(u"part"_s));
        QVERIFY(part.mkpath(u"etc"_s));
        const auto write = [&part](const QString &name, const QByteArray &text) {
            QFile file(part.filePath(name));
            return file.open(QIODevice::WriteOnly) && file.write(text) == text.size();
        };
        const QByteArray large(700000, 'x');
        QVERIFY(write(u"etc/hosts"_s, "127.0.0.1\n") && write(u"large"_s, large));
        QVERIFY(QFile::link(u"/etc/hosts"_s, part.filePath(u"in"_s)) && QFile::link(u"/../../../../etc/shadow"_s, part.filePath(u"out"_s)));
        QVERIFY(::mknod(QFile::encodeName(part.filePath(u"pipe"_s)).constData(), S_IFIFO | 0600, 0) == 0);
        // It notes each call, and the second partition is encrypted.
        QFile script(dir.filePath(u"plasma-vm"_s));
        QVERIFY(script.open(QIODevice::WriteOnly));
        script.write(
            uR"(#!/bin/sh
echo "$*" >> '%1/calls'
case "$2 $3" in
"files-open a-1") echo '{"title":"Disk","inUse":"%1/lock","session":"%1/session","partitions":[{"number":2,"name":"root","sizeBytes":1048576,"content":"Ext4","encrypted":false,"readable":true},{"number":3,"name":"","sizeBytes":5,"content":"Swap","encrypted":false,"readable":false}]}' ;;
"files-reach a-1") echo x > '%1/session'; echo '{"folder":"%1/part"}' ;;
*) echo "plasma-vm: No such disk." >&2; exit 3 ;;
esac
)"_s.arg(dir.path())
                .toUtf8());
        script.close();
        QVERIFY(script.setPermissions(QFileDevice::ReadOwner | QFileDevice::ExeOwner));
        qputenv("PLASMA_VM_CLI", script.fileName().toUtf8());
        QCoreApplication::addLibraryPath(QFileInfo(QStringLiteral(PVM_WORKER_PLUGIN)).dir().absoluteFilePath(u"../.."_s));
        qputenv("QT_PLUGIN_PATH", QFileInfo(QStringLiteral(PVM_WORKER_PLUGIN)).dir().absoluteFilePath(u"../.."_s).toUtf8());
        QVERIFY(KProtocolInfo::isKnownProtocol(u"vmfiles"_s));
        // No program makes pictures of what is in a guest by itself.
        QCOMPARE(KProtocolInfo::protocolClass(u"vmfiles"_s), u":internet"_s);
        QVERIFY(!KProtocolManager::supportsWriting(QUrl(u"vmfiles:/a-1/2"_s)) && !KProtocolManager::supportsDeleting(QUrl(u"vmfiles:/a-1/2"_s)));

        // Without a window for the error, which nobody would close.
        const auto run = [](KJob *job) {
            job->setUiDelegate(nullptr);
            return job->exec();
        };
        const auto list = [run](const QString &path, QString *problem = nullptr) {
            QMap<QString, KIO::UDSEntry> found;
            KIO::ListJob *job = KIO::listDir(QUrl(u"vmfiles:"_s + path), KIO::HideProgressInfo);
            QObject::connect(job, &KIO::ListJob::entries, job, [&found](KIO::Job *, const KIO::UDSEntryList &entries) {
                for (const KIO::UDSEntry &entry : entries) {
                    found.insert(entry.stringValue(KIO::UDSEntry::UDS_NAME), entry);
                }
            });
            if (!run(job) && problem != nullptr) {
                *problem = job->errorString();
            }
            return found;
        };
        const auto read = [run](const QString &path, QByteArray *data) {
            KIO::StoredTransferJob *job = KIO::storedGet(QUrl(u"vmfiles:"_s + path), KIO::NoReload, KIO::HideProgressInfo);
            const bool done = run(job);
            *data = job->data();
            return done;
        };
        // The swap has nothing to show.
        QCOMPARE(list(u"/a-1"_s).keys(), (QStringList{u"."_s, u"2"_s}));
        QVERIFY(list(u"/a-1"_s).value(u"2"_s).stringValue(KIO::UDSEntry::UDS_DISPLAY_NAME).startsWith(u"2 root (Ext4"_s));
        const QMap<QString, KIO::UDSEntry> top = list(u"/a-1/2"_s);
        QCOMPARE(top.keys(), (QStringList{u"."_s, u"etc"_s, u"in"_s, u"large"_s, u"out"_s, u"pipe"_s}));
        QVERIFY(top.value(u"etc"_s).isDir());
        QCOMPARE(top.value(u"in"_s).stringValue(KIO::UDSEntry::UDS_LINK_DEST), u"/etc/hosts"_s);
        // Nothing gets the path here, so that everything goes through the worker (BRW-9).
        QVERIFY(top.value(u"large"_s).stringValue(KIO::UDSEntry::UDS_LOCAL_PATH).isEmpty());
        QByteArray data;
        QVERIFY(read(u"/a-1/2/large"_s, &data));
        QCOMPARE(data, large);
        QVERIFY(read(u"/a-1/2/in"_s, &data));
        QCOMPARE(data, "127.0.0.1\n"_ba);
        QVERIFY(!read(u"/a-1/2/out"_s, &data) && data.isEmpty());
        QVERIFY(!read(u"/a-1/2/pipe"_s, &data) && data.isEmpty());
        QVERIFY(!read(u"/a-1/2/../../../etc/hostname"_s, &data) && data.isEmpty());
        QVERIFY(!run(KIO::put(QUrl(u"vmfiles:/a-1/2/new"_s), -1, KIO::HideProgressInfo)));
        // KIO skips what a protocol cannot delete, without an error.
        (void)run(KIO::del(QUrl(u"vmfiles:/a-1/2/large"_s), KIO::HideProgressInfo));
        QVERIFY(part.exists(u"large"_s) && !part.exists(u"new"_s));
        QString problem;
        QVERIFY(list(u"/b-1"_s, &problem).isEmpty() && problem.contains(u"No such disk."_s));
        QVERIFY(list(u"/"_s, &problem).isEmpty() && problem.contains(u"Browse Files"_s));
        QVERIFY(list(u"/a-1/9"_s).isEmpty());

        // What is known is used again until something changed.
        const auto calls = [&dir] {
            QFile file(dir.filePath(u"calls"_s));
            return file.open(QIODevice::ReadOnly) ? file.readAll().count("files-reach a-1 2") : 0;
        };
        const auto before = calls();
        QVERIFY(!list(u"/a-1/2/etc"_s).isEmpty());
        QCOMPARE(calls(), before);
        QVERIFY(QFile::remove(dir.filePath(u"session"_s)));
        QVERIFY(!list(u"/a-1/2/etc"_s).isEmpty());
        QCOMPARE(calls(), before + 1);
    }

    // DOL-6.
    void imageInUse()
    {
        Query::Images images;
        images.images.append({{u"/real"_s, u"/file"_s}, {{First, u"one"_s, false}, {First, u"two"_s, true}}});
        QMenu menu;
        MenuFiller::fill(&menu, {Kind::DiskImage, {u"/file"_s}}, {vm(u"one"_s, u"stopped"_s)}, images, nullptr);
        QCOMPARE(textsOf(&menu), (QStringList{u"Browse Files…"_s, u"Used by one"_s, u"Needed by two"_s}));
    }

    // DOL-11.
    void groups()
    {
        QList<Query::Vm> vms;
        for (int i = 0; i < 12; ++i) {
            vms.append(vm(u"vm%1"_s.arg(i, 2, 10, QLatin1Char('0')), u"stopped"_s, false, i < 2 ? u"Lab"_s : QString()));
        }
        QMenu menu;
        MenuFiller::fill(&menu, {Kind::Folder, {u"/folder"_s}}, vms, {}, nullptr);
        QCOMPARE(textsOf(&menu).size(), 13);
        vms.append(vm(u"vm99"_s, u"stopped"_s));
        MenuFiller::fill(&menu, {Kind::Folder, {u"/folder"_s}}, vms, {}, nullptr);
        const QStringList texts = textsOf(&menu);
        QCOMPARE(texts.at(1), u"> Lab"_s);
        QCOMPARE(texts.at(2), u"> > vm00"_s);
        QCOMPARE(texts.size(), 15);
    }

    void menuOfThePlugin()
    {
        const QTemporaryDir folder;
        qputenv("PLASMA_VM_CLI",
                script(folder,
                       u"tool"_s,
                       "[ \"$1\" = image ] && echo '{\"images\":[]}' || echo '{\"vms\":[{\"name\":\"one\",\"state\":\"running\",\"uuid\":\"" + First.toUtf8()
                           + "\",\"cdroms\":[{\"id\":\"cd0\",\"file\":\"\"}]}]}'")
                    .toUtf8());
        QMenu *menu = menuFor({u"text.txt"_s, u"other.txt"_s});
        QVERIFY(menu != nullptr);
        // DOL-25: the menu is there before the answer.
        QCOMPARE(textsOf(menu), QStringList{u"(Loading…)"_s});
        QTRY_COMPARE(textsOf(menu), (QStringList{u"Send To"_s, u"> one"_s}));

        for (const auto &[name, expected] : {std::pair{u"system.iso"_s, u"Insert Into"_s},
                                             std::pair{u"fixed.vhd"_s, u"Attach To"_s},
                                             std::pair{u"folder"_s, u"Share With"_s},
                                             std::pair{u"source.vhd"_s, u"Send To"_s}}) {
            menu = menuFor({name});
            QVERIFY(menu != nullptr);
            QTRY_VERIFY2(textsOf(menu).contains(expected), qPrintable(name));
        }
        {
            // Nothing stays behind in the window when the menu of Dolphin is gone.
            const auto before = m_window.children().size();
            QObject actions;
            auto *plugin = KPluginFactory::instantiatePlugin<KAbstractFileItemActionPlugin>(KPluginMetaData(QStringLiteral(PVM_MENU_PLUGIN)), &actions).plugin;
            QVERIFY(!plugin->actions(KFileItemListProperties({KFileItem(QUrl::fromLocalFile(m_files.filePath(u"folder"_s)))}), &m_window).isEmpty());
            QVERIFY(m_window.children().size() > before);
            delete plugin;
            QTRY_COMPARE(m_window.children().size(), before);
        }

        // What can be imported needs no list of virtual machines.
        for (const QString &name : {u"other.OVA"_s,
                                    u"other.pvm"_s,
                                    u"other.ovf"_s,
                                    u"other.vmx"_s,
                                    u"other.vbox"_s,
                                    u"0F1E2D3C-4B5A-6978-8796-A5B4C3D2E1F0.vmcx"_s,
                                    u"renamed.vmcx"_s,
                                    u"0F1E2D3C-4B5A-6978-8796-A5B4C3D2E1F0.xml"_s}) {
            TestSupport::writeTestFile(m_files.filePath(name), "x");
            menu = menuFor({name});
            QVERIFY2(menu != nullptr, qPrintable(name));
            QCOMPARE(textsOf(menu), QStringList{u"Import…"_s});
        }
        // Any other XML file is only a file.
        TestSupport::writeTestFile(m_files.filePath(u"settings.xml"_s), "x");
        menu = menuFor({u"settings.xml"_s});
        QVERIFY(menu != nullptr);
        QVERIFY(!textsOf(menu).contains(u"Import…"_s));
        // Folders cannot be sent (DOL-9).
        QVERIFY(menuFor({u"folder"_s, u"text.txt"_s}) == nullptr);

        // A name is one argument, whatever is in it (DOL-22).
        const QString strange = u"--vm; $(touch x) 'a\" b&c.txt"_s;
        TestSupport::writeTestFile(m_files.filePath(strange), "x");
        const QString output = folder.filePath(u"arguments"_s);
        qputenv("PLASMA_VM_APPLICATION",
                script(folder,
                       u"application"_s,
                       "printf '%s\\n' \"$@\" > '" + output.toUtf8() + ".new'; mv '" + output.toUtf8() + ".new' '" + output.toUtf8() + "'")
                    .toUtf8());
        menu = menuFor({strange});
        QVERIFY(menu != nullptr);
        QTRY_VERIFY(textsOf(menu).contains(u"> one"_s));
        menu->actions().constFirst()->menu()->actions().constFirst()->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(output), 10000);
        QFile file(output);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(QString::fromUtf8(file.readAll()), (QStringList{u"--send"_s, u"--vm"_s, First, u"--"_s, m_files.filePath(strange)}.join(u'\n') + u'\n'));
    }

    void badTools_data()
    {
        QTest::addColumn<QByteArray>("text");
        QTest::newRow("fails") << QByteArray("echo 'plasma-vm: broken' >&2; exit 1");
        QTest::newRow("crashes") << QByteArray("kill -SEGV $$");
        QTest::newRow("nonsense") << QByteArray("echo '[1, 2'");
        QTest::newRow("nothing") << QByteArray("exit 0");
        QTest::newRow("another answer") << QByteArray("echo '{\"vms\": 3}'");
        QTest::newRow("too much") << QByteArray("exec cat /dev/zero");
        QTest::newRow("hangs") << QByteArray("exec sleep 60");
    }

    // DOL-21.
    void badTools()
    {
        QFETCH(QByteArray, text);
        const QTemporaryDir folder;
        qputenv("PLASMA_VM_CLI", script(folder, u"tool"_s, text).toUtf8());
        QElapsedTimer timer;
        timer.start();
        QMenu *menu = menuFor({u"text.txt"_s});
        QVERIFY(menu != nullptr);
        // The one that hangs does so much longer than the slowest computer needs for a menu.
        QVERIFY2(timer.elapsed() < 10000, "it waits for the tool");
        if (QLatin1StringView(QTest::currentDataTag()) == "hangs"_L1) {
            // The menu closes before there is an answer.
            QCOMPARE(textsOf(menu), QStringList{u"(Loading…)"_s});
            timer.restart();
            delete menu;
            QVERIFY2(timer.elapsed() < 10000, "closing the menu waits for the tool");
            Query::Answer answer{.ok = true, .output = {}, .problem = {}};
            Query::ask(
                this,
                {},
                [&answer](const Query::Answer &given) {
                    answer = given;
                },
                200);
            QTRY_VERIFY(!answer.ok);
            QVERIFY(answer.problem.contains(u"in time"_s));
            return;
        }
        QTRY_COMPARE_WITH_TIMEOUT(textsOf(menu), QStringList{u"(The virtual machines cannot be listed now)"_s}, 10000);
    }

    void missingTool()
    {
        qputenv("PLASMA_VM_CLI", "");
        QVERIFY(menuFor({u"text.txt"_s}) == nullptr);
        qputenv("PLASMA_VM_CLI", "/nonexistent/tool");
        QMenu *menu = menuFor({u"text.txt"_s});
        QVERIFY(menu != nullptr);
        QTRY_COMPARE(textsOf(menu), QStringList{u"(The virtual machines cannot be listed now)"_s});
    }

    // DOL-12 to DOL-14, with the real tool.
    void properties()
    {
        if (Paths::qemuImgBinary().isEmpty()) {
            QSKIP("qemu-img is not installed");
        }
        const QString image = m_files.filePath(u"disk.qcow2"_s);
        QCOMPARE(runProcess(Paths::qemuImgBinary(), {u"create"_s, u"-q"_s, u"-f"_s, u"qcow2"_s, image, u"64M"_s})->exitCode, 0);
        QCOMPARE(runProcess(Paths::qemuImgBinary(), {u"snapshot"_s, u"-c"_s, u"<b>before</b>"_s, image})->exitCode, 0);
        const auto pageOf = [](KPropertiesDialog &dialog) {
            const auto plugin =
                KPluginFactory::instantiatePlugin<KPropertiesDialogPlugin>(KPluginMetaData(QStringLiteral(PVM_PROPERTIES_PLUGIN)), &dialog).plugin;
            return plugin == nullptr ? nullptr : dialog.findChild<QWidget *>(u"virtualdisk"_s);
        };
        const auto labels = [](const QWidget *page) {
            QStringList texts;
            const QList<QLabel *> all = page->findChildren<QLabel *>();
            for (const QLabel *label : all) {
                texts.append(label->text());
            }
            return texts;
        };
        KPropertiesDialog dialog(KFileItem(QUrl::fromLocalFile(image)));
        QWidget *page = pageOf(dialog);
        QVERIFY(page != nullptr);
        QTRY_VERIFY(labels(page).contains(u"64.0 MiB"_s));
        QVERIFY(labels(page).contains(u"qcow2"_s));
        QVERIFY(page->findChild<QWidget *>(u"snapshots"_s) != nullptr);
        if (const QString folder = qEnvironmentVariable("PVM_PICTURE_DIR"); !folder.isEmpty()) {
            QWidget holder;
            auto *layout = new QVBoxLayout(&holder);
            layout->addWidget(page);
            page->show();
            holder.resize(480, 380);
            holder.show();
            QTest::qWait(200);
            QVERIFY(holder.grab().save(QDir(folder).filePath(u"dolphin-properties.png"_s)));
            return;
        }

        TestSupport::writeTestFile(image, "QFI\xfb" + QByteArray(1000, 'x'));
        KPropertiesDialog broken(KFileItem(QUrl::fromLocalFile(image)));
        page = pageOf(broken);
        QVERIFY(page != nullptr);
        const auto *state = page->findChild<QLabel *>(u"state"_s);
        QTRY_VERIFY(state->text() != u"Reading…"_s);
        QVERIFY(!state->isHidden() && !state->text().isEmpty());

        KPropertiesDialog other(KFileItem(QUrl::fromLocalFile(m_files.filePath(u"source.vhd"_s))));
        QVERIFY(pageOf(other) == nullptr);
    }

    // DOL-16 to DOL-18, with the real tool and a VM that is made while Dolphin looks.
    void marks()
    {
        if (Paths::qemuImgBinary().isEmpty() || Paths::qemuBinary().isEmpty()) {
            QSKIP("QEMU is not installed");
        }
        QPluginLoader loader(QStringLiteral(PVM_OVERLAY_PLUGIN));
        auto *plugin = qobject_cast<KOverlayIconPlugin *>(loader.instance());
        QVERIFY2(plugin != nullptr, qPrintable(loader.errorString()));
        const QSignalSpy changed(plugin, &KOverlayIconPlugin::overlaysChanged);
        const QString folder = QDir::homePath() + u"/VM/marked"_s;
        QVERIFY(plugin->getOverlays(QUrl::fromLocalFile(folder)).isEmpty());
        QVERIFY(plugin->getOverlays(QUrl(u"sftp://server/file"_s)).isEmpty());
        QTest::qWait(1000);

        VmManager::CreateRequest request;
        request.options.name = u"marked"_s;
        request.options.memoryMiB = 256;
        VmManager::DiskSource disk;
        disk.sizeBytes = 1024 * 1024;
        request.disk = disk;
        const Result<QString> made = VmManager::create(request);
        QVERIFY2(made, made ? "" : qPrintable(made.error().fullText()));
        QCOMPARE(*made, folder);
        const auto isMarked = [plugin](const QString &path) {
            return !plugin->getOverlays(QUrl::fromLocalFile(path)).isEmpty();
        };
        QTRY_VERIFY_WITH_TIMEOUT(isMarked(folder) && isMarked(folder + u"/disks/disk0.qcow2"_s), 10000);
        QVERIFY(changed.size() >= 2);
        QVERIFY(!isMarked(folder + u"/vm.json"_s));

        QVERIFY(ImageUse::showMarks(false));
        QTRY_VERIFY_WITH_TIMEOUT(!isMarked(folder), 10000);
        QVERIFY(ImageUse::showMarks(true));
        QTRY_VERIFY_WITH_TIMEOUT(isMarked(folder), 10000);
        QVERIFY(QDir(folder).removeRecursively());
        QTRY_VERIFY_WITH_TIMEOUT(!isMarked(folder), 10000);
        delete plugin;
    }
};

int main(int argc, char **argv)
{
    // Nothing of the user's is read or changed. This must happen before Qt looks at it.
    const QTemporaryDir home;
    const QByteArray path = home.path().toLocal8Bit();
    qputenv("PLASMA_VM_HOST_ROOT", path);
    qputenv("HOME", path);
    qputenv("XDG_CONFIG_HOME", QByteArray(path + "/.config"));
    qputenv("XDG_CACHE_HOME", QByteArray(path + "/.cache"));
    qputenv("XDG_DATA_HOME", QByteArray(path + "/.local/share"));
    qputenv("XDG_STATE_HOME", QByteArray(path + "/.local/state"));
    qputenv("PLASMA_VM_UNIT_PREFIX", QByteArray("plasma-vm-dolphintest" + QByteArray::number(::getpid()) + "-"));
    qputenv("PLASMA_VM_LAUNCHER", PVM_LAUNCHER_BINARY);
    qputenv("PLASMA_VM_CLI", PVM_CLI_BINARY);
    qputenv("PLASMA_VM_APPLICATION", "/bin/true");
    qputenv("PLASMA_VM_WALLET_BUS", "unix:path=/nonexistent");
    qputenv("CANBERRA_DRIVER", "null");
    qputenv("QT_QPA_PLATFORM", "offscreen");
    qputenv("QT_QPA_PLATFORMTHEME", "");
    qputenv("OSINFO_SYSTEM_DIR", PVM_TEST_OSINFO_DIR);
    qputenv("LANGUAGE", "en");
    qputenv("LC_ALL", "C.UTF-8");
    QApplication application(argc, argv);
    DolphinTest test;
    return TestSupport::runPart(test, argc, argv);
}

#include "dolphintest.moc"
