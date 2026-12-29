// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

// The clipboard, a guest that follows the window, and the agents, with a small desktop in a real guest
// (spec 006). This program has no display, so its clipboard is its own: the one of the user is never
// read or changed (TST-25).

#include "itestsupport.h"

#include "config/vmstore.h"
#include "host/hostcards.h"
#include "host/hostuse.h"
#include "lifecycle/vmmonitor.h"
#include "mainwindow.h"
#include "openrequest.h"
#include "overviewpage.h"
#include "qemu/commandline.h"
#include "screenfollower.h"
#include "screentab.h"
#include "screenwindow.h"
#include "settingsdialog.h"
#include "vmlistmodel.h"

#include <KActionCollection>
#include <KLocalizedString>
#include <KMessageDialog>
#include <KMessageWidget>

#include <QAction>
#include <QApplication>
#include <QBuffer>
#include <QClipboard>
#include <QCryptographicHash>
#include <QDialog>
#include <QElapsedTimer>
#include <QFile>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLocalSocket>
#include <QMimeData>
#include <QProcess>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTest>
#include <QThread>
#include <QTreeView>

#include <algorithm>
#include <memory>
#include <optional>

using namespace Qt::StringLiterals;
using namespace PlasmaVm;
using namespace PlasmaVm::ITest;

namespace
{

constexpr QLatin1StringView DesktopImage("debian-13-desktop.qcow2");
/// Not made by a script, because it needs a CD of Windows. See README.md.
constexpr QLatin1StringView WindowsImage("windows-11-agent.qcow2");
constexpr int DesktopMs = 60000;

/// The application with one VM selected and its screen shown.
struct Application {
    explicit Application(const QString &name)
        : window(&monitor)
    {
        monitor.start();
        window.resize(1100, 800);
        window.show();
        auto *list = window.findChild<QTreeView *>(u"vmlist"_s);
        (void)QTest::qWaitFor(
            [&] {
                for (int row = 0; row < list->model()->rowCount(); ++row) {
                    const QModelIndex index = list->model()->index(row, 0);
                    if (index.data(VmListModel::PathRole).toString().endsWith(u'/' + name)) {
                        list->setCurrentIndex(index);
                    }
                }
                return window.selectedFolder().endsWith(u'/' + name);
            },
            10000);
        screen = window.findChild<ScreenTab *>();
        window.findChild<QTabWidget *>()->setCurrentWidget(screen);
        window.activateWindow();
        screen->focusScreen();
    }

    /// Whether the guest has the size that fits in the window.
    [[nodiscard]] bool fits() const
    {
        const QSize wanted = ScreenFollower::wanted(screen->size());
        const QSize present = screen->picture().size();
        return present.height() == wanted.height() && present.width() <= wanted.width() && present.width() > wanted.width() - 8;
    }

    VmMonitor monitor;
    MainWindow window;
    ScreenTab *screen = nullptr;
};

} // namespace

class DesktopITest : public QObject
{
    Q_OBJECT

private:
    Environment &env = Environment::instance();
    std::optional<SerialSession> m_shell;

    /// Starts a VM with both agents, up to a shell.
    void boot(const QString &name, const QString &video, int screens = 1, bool withDrive = false, const QList<std::pair<QString, QString>> &settings = {})
    {
        if (!env.useImage(QString(DesktopImage))) {
            QSKIP("the image with a desktop is missing; make it with make-desktop-image.sh");
        }
        const Status created = env.createVm(name, {u"--video"_s, video});
        QVERIFY2(created.has_value(), qPrintable(created ? QString() : created.error().fullText()));
        QCOMPARE(env.tool({u"set"_s, name, u"agent"_s, u"on"_s}).exitCode, 0);
        QCOMPARE(env.tool({u"set"_s, name, u"qemu-agent"_s, u"on"_s}).exitCode, 0);
        QCOMPARE(env.tool({u"set"_s, name, u"screens"_s, QString::number(screens)}).exitCode, 0);
        for (const auto &[key, value] : settings) {
            const Outcome set = env.tool({u"set"_s, name, key, value, u"--yes"_s});
            QVERIFY2(set.exitCode == 0, qPrintable(set.err));
        }
        if (withDrive) {
            QCOMPARE(env.tool({u"cd"_s, u"add"_s, name}).exitCode, 0);
        }
        const Outcome started = env.tool({u"start"_s, name});
        QVERIFY2(started.exitCode == 0, qPrintable(started.err));
        QVERIFY(env.waitForLog(name, QRegularExpression(u"login: "_s), env.bootTimeoutMs()));
        Result<SerialSession> shell = SerialSession::open(name);
        QVERIFY2(shell.has_value(), qPrintable(shell ? QString() : shell.error().fullText()));
        m_shell.emplace(std::move(*shell));
        // Nobody reads the console between two commands, and a kernel that cannot write to it stands still.
        QCOMPARE(*m_shell->run(u"dmesg -n 1"_s), 0);
    }

    /// A desktop makes these folders at the first login. Without them the agent of the guest takes no files.
    void makeDownloads()
    {
        QCOMPARE(
            *m_shell->run(
                u"runuser -u tester -- mkdir -p /home/tester/.config /home/tester/Downloads && echo 'XDG_DOWNLOAD_DIR=\"$HOME/Downloads\"' > /home/tester/.config/user-dirs.dirs"_s),
            0);
    }

    /// Runs a command as the user of the desktop. Meanwhile the application goes on, because the guest may
    /// ask it for something.
    int inDesktop(const QString &command, QString *output = nullptr)
    {
        int code = -1;
        const std::unique_ptr<QThread> thread(QThread::create([this, &command, output, &code] {
            code = m_shell
                       ->run(u"runuser -u tester -- env DISPLAY=:0 XAUTHORITY=/home/tester/.Xauthority XDG_RUNTIME_DIR=/run/user/1000 sh -c '"_s + command
                                 + u"'"_s,
                             output,
                             20000)
                       .value_or(-1);
        }));
        thread->start();
        (void)QTest::qWaitFor(
            [&thread] {
                return thread->isFinished();
            },
            25000);
        thread->wait();
        return code;
    }

    /// What @p command prints in the guest, which must be without spaces.
    QString answer(const QString &command)
    {
        QString output;
        (void)inDesktop(u"echo \"<<$("_s + command + u")>>\""_s, &output);
        // The typed command comes back as well.
        static const QRegularExpression marked(u"<<([A-Za-z0-9+/=]*)>>"_s);
        return marked.match(output).captured(1);
    }

    /// What a program in the guest pastes, when there is something.
    QString pasted()
    {
        return QString::fromUtf8(QByteArray::fromBase64(answer(u"timeout 3 xclip -selection clipboard -o 2>/dev/null | base64 -w0"_s).toLatin1()));
    }

    void copyInGuest(const QString &text)
    {
        QCOMPARE(inDesktop(u"echo "_s + QString::fromLatin1(text.toUtf8().toBase64()) + u" | base64 -d | xclip -selection clipboard -i >/dev/null 2>&1"_s), 0);
    }

private Q_SLOTS:
    void initTestCase()
    {
        ITEST_REQUIRE_ENVIRONMENT();
    }

    void cleanup()
    {
        if (QTest::currentTestFailed() && m_shell) {
            QString output;
            (void)m_shell->run(
                u"systemctl --no-pager -n 15 status 'desktop@*' spice-vdagentd; pgrep -a 'vdagent|Xorg|labwc'; cat /sys/class/drm/*/modes | sort | uniq -c | head -5; tail -5 /home/tester/.local/share/xorg/Xorg.0.log"_s,
                &output,
                15000);
            qInfo("%s", qPrintable(output));
        }
        m_shell.reset();
        env.stopAll();
    }

    void cleanupTestCase()
    {
        env.destroyAll();
    }

    // AGT-3, AGT-5, CLP-1 to CLP-4, CLP-6, SCR-27, SCR-30, with a display adapter that needs the agent.
    void sharedClipboard()
    {
        boot(u"clip"_s, u"vga"_s);
        if (QTest::currentTestFailed() || !m_shell) {
            return;
        }
        // The desktop starts while no application is there: nobody answers its agent.
        QCOMPARE(*m_shell->run(u"systemctl start desktop@x11"_s), 0);
        QTest::qWait(3000);
        QCOMPARE(env.state(u"clip"_s), u"running"_s);

        Application app(u"clip"_s);
        ScreenTab &screen = *app.screen;
        QVERIFY(QTest::qWaitFor(
            [&] {
                return screen.agentState() == AgentState::Answers;
            },
            DesktopMs));
        QTRY_VERIFY_WITH_TIMEOUT(app.fits(), 20000);
        app.window.resize(1300, 900);
        QTRY_VERIFY_WITH_TIMEOUT(app.fits(), 15000);

        QClipboard &clipboard = *QGuiApplication::clipboard();
        const QString text = u"Grüße 👋\nsecond line\n"_s;
        clipboard.setText(text);
        QTRY_VERIFY(screen.screenWidget()->hasFocus());
        // Off is what a VM starts with.
        QCOMPARE(pasted(), QString());
        screen.setClipboard(ClipboardMode::Both);
        QTRY_COMPARE_WITH_TIMEOUT(pasted(), text, 15000);

        // A guest in the background sees nothing.
        app.window.findChild<QTreeView *>(u"vmlist"_s)->setFocus();
        clipboard.setText(u"private"_s);
        QTest::qWait(500);
        QCOMPARE(pasted(), QString());
        copyInGuest(u"from the background"_s);
        QTest::qWait(1000);
        QCOMPARE(clipboard.text(), u"private"_s);

        // Out of the guest.
        screen.focusScreen();
        const QString other = u"aus dem Gast: ñ 漢字\nline"_s;
        copyInGuest(other);
        QTRY_COMPARE_WITH_TIMEOUT(clipboard.text(), other, 10000);
        QCOMPARE(pasted(), other);

        // Too much is refused, with a word about it.
        clipboard.setText(QString(1024 * 1024 + 1, u'x'));
        auto *notice = screen.findChild<QLabel *>(u"notice"_s);
        QTRY_VERIFY(notice->isVisible() && notice->text().contains(u"1 MiB"_s));
        // The guest keeps what it had copied itself.
        QCOMPARE(pasted(), other);
        // As much as is allowed.
        clipboard.setText(QString(1024 * 1024, u'y'));
        QTRY_COMPARE_WITH_TIMEOUT(answer(u"timeout 5 xclip -selection clipboard -o 2>/dev/null | wc -c"_s), u"1048576"_s, 15000);

        // The agent goes and comes back.
        QCOMPARE(*m_shell->run(u"systemctl restart spice-vdagentd"_s), 0);
        QTest::qWait(1000);
        QVERIFY(QTest::qWaitFor(
            [&] {
                return screen.agentState() == AgentState::Answers;
            },
            DesktopMs));
        clipboard.setText(u"once more"_s);
        QTRY_COMPARE_WITH_TIMEOUT(pasted(), u"once more"_s, 15000);
    }

    // USE-6 and USE-7.
    void picturesAndFiles()
    {
        boot(u"files"_s, u"vga"_s);
        if (QTest::currentTestFailed() || !m_shell) {
            return;
        }
        makeDownloads();
        QCOMPARE(*m_shell->run(u"systemctl start desktop@x11"_s), 0);
        Application app(u"files"_s);
        ScreenTab &screen = *app.screen;
        QVERIFY(QTest::qWaitFor(
            [&] {
                return screen.agentState() == AgentState::Answers;
            },
            DesktopMs));
        QTRY_VERIFY(screen.screenWidget()->hasFocus());
        screen.setClipboard(ClipboardMode::Both);

        // Noise, so that the file is large.
        QImage image(900, 700, QImage::Format_RGB32);
        QRandomGenerator random(5);
        random.fillRange(reinterpret_cast<quint32 *>(image.bits()), image.sizeInBytes() / 4);
        QByteArray png;
        QBuffer buffer(&png);
        QVERIFY(buffer.open(QIODevice::WriteOnly) && image.save(&buffer, "PNG"));
        const auto sumOf = [](const QByteArray &data) {
            return QString::fromLatin1(QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex());
        };
        auto *data = new QMimeData;
        data->setData(u"image/png"_s, png);
        QClipboard &clipboard = *QGuiApplication::clipboard();
        clipboard.setMimeData(data);
        QTRY_COMPARE_WITH_TIMEOUT(answer(u"timeout 15 xclip -selection clipboard -t image/png -o 2>/dev/null | sha256sum | cut -c1-64"_s), sumOf(png), 60000);

        QImage small(30, 20, QImage::Format_RGB32);
        small.fill(QColor(10, 200, 30));
        QByteArray fromGuest;
        QBuffer other(&fromGuest);
        QVERIFY(other.open(QIODevice::WriteOnly) && small.save(&other, "PNG"));
        QCOMPARE(
            inDesktop(u"echo "_s + QString::fromLatin1(fromGuest.toBase64()) + u" | base64 -d | xclip -selection clipboard -t image/png -i >/dev/null 2>&1"_s),
            0);
        QTRY_COMPARE_WITH_TIMEOUT(clipboard.mimeData()->data(u"image/png"_s), fromGuest, 20000);

        // Files, with the question that comes first.
        const QTemporaryDir folder;
        const QStringList names{u"Grüße aus dem Host.bin"_s, u"empty.txt"_s};
        const QByteArray content = png.repeated(4);
        QStringList paths;
        for (const QString &name : names) {
            paths.append(folder.filePath(name));
            QFile file(paths.constLast());
            QVERIFY(file.open(QIODevice::WriteOnly) && file.write(name == names.at(0) ? content : QByteArray()) >= 0);
        }
        screen.offerFiles(paths);
        auto *question = screen.findChild<KMessageDialog *>();
        QVERIFY(question != nullptr);
        question->done(KMessageDialog::PrimaryAction);
        const auto *notice = screen.findChild<QLabel *>(u"notice"_s);
        QTRY_VERIFY_WITH_TIMEOUT(notice->isVisible() && notice->text().contains(u"2 files"_s), 120000);
        QString output;
        QCOMPARE(*m_shell->run(u"cd /home/tester/Downloads && sha256sum Gr*.bin && stat -c '%s %U' empty.txt"_s, &output), 0);
        QVERIFY2(output.contains(sumOf(content)) && output.contains(u"0 tester"_s), qPrintable(output));
    }

    // DOL-3, DOL-8, DOL-15: what the file manager asks for a VM that runs, while its screen was not shown yet.
    void askedFromOutside()
    {
        const QString name = u"outside"_s;
        boot(name, u"virtio"_s, 1, true);
        if (QTest::currentTestFailed() || !m_shell) {
            return;
        }
        makeDownloads();
        QCOMPARE(*m_shell->run(u"systemctl start desktop@x11"_s), 0);
        const Result<VmConfig> config = VmStore::load(env.folderOf(name));
        QVERIFY(config.has_value());
        const QString image = VmStore::resolvePath(env.folderOf(name), config->disks.constFirst().file);

        // The properties of its disk, while the guest writes to it.
        QCOMPARE(
            *m_shell->run(u"(for i in $(seq 40); do dd if=/dev/urandom of=/root/busy bs=1M count=8 conv=fsync 2>/dev/null; done; touch /root/done) & true"_s),
            0);
        for (int i = 0; i < 10; ++i) {
            const Outcome shown = env.tool({u"image"_s, u"info"_s, image, u"--json"_s});
            QVERIFY2(shown.exitCode == 0, qPrintable(shown.err));
            QVERIFY(shown.out.contains(u"\"qcow2\""_s) && shown.out.contains(name));
        }
        QCOMPARE(*m_shell->run(u"for i in $(seq 90); do [ -e /root/done ] && break; sleep 1; done; [ -e /root/done ]"_s, nullptr, 100000), 0);

        Application app(name);
        app.window.findChild<QTabWidget *>()->setCurrentIndex(0);
        QVERIFY(!app.screen->isVisible());
        const QTemporaryDir folder;
        const QString path = folder.filePath(u"from outside.txt"_s);
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly) && file.write("hello") == 5);
        file.close();
        const auto question = [&app] {
            return app.window.findChild<KMessageDialog *>();
        };
        app.window.handle(OpenRequest{.action = OpenRequest::Action::SendFiles, .vm = config->uuid, .files = {path}});
        QTRY_VERIFY_WITH_TIMEOUT(question() != nullptr, 20000);
        QVERIFY(app.screen->isVisible());
        question()->done(KMessageDialog::PrimaryAction);
        const auto *notice = app.screen->findChild<QLabel *>(u"notice"_s);
        const auto hasIt = [notice] {
            return notice->isVisible() && notice->text().contains(u"has the file"_s);
        };
        const auto seen = [&app, notice] {
            QStringList texts{notice->text()};
            const QList<QDialog *> dialogs = app.window.findChildren<QDialog *>();
            for (const QDialog *dialog : dialogs) {
                const QList<QLabel *> labels = dialog->findChildren<QLabel *>();
                for (const QLabel *label : labels) {
                    texts.append(label->text());
                }
            }
            return texts.join(u" | "_s);
        };
        QVERIFY2(QTest::qWaitFor(hasIt, 30000), qPrintable(seen()));
        QCOMPARE(*m_shell->run(u"grep -q hello '/home/tester/Downloads/from outside.txt'"_s), 0);

        const QString iso = folder.filePath(u"small.iso"_s);
        QFile disc(iso);
        QVERIFY(disc.open(QIODevice::WriteOnly) && disc.write(QByteArray(2048 * 100, 'x')) > 0);
        disc.close();
        app.window.handle(OpenRequest{.action = OpenRequest::Action::InsertMedium, .vm = config->uuid, .files = {iso}});
        QTRY_COMPARE_WITH_TIMEOUT(VmStore::load(env.folderOf(name))->cdroms.constFirst().file, iso, 10000);
        QCOMPARE(
            *m_shell->run(
                u"for i in $(seq 20); do [ $(blockdev --getsize64 /dev/sr0 2>/dev/null || echo 0) = 204800 ] && break; sleep 1; done; [ $(blockdev --getsize64 /dev/sr0) = 204800 ]"_s,
                nullptr,
                40000),
            0);

        // A disk image that the guest has at once, used where it is.
        const QString extra = folder.filePath(u"extra.qcow2"_s);
        QCOMPARE(QProcess::execute(u"qemu-img"_s, {u"create"_s, u"-q"_s, u"-f"_s, u"qcow2"_s, extra, u"64M"_s}), 0);
        app.window.handle(OpenRequest{.action = OpenRequest::Action::AttachDisk, .vm = config->uuid, .files = {extra}});
        QDialog *offer = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT((offer = app.window.findChild<QDialog *>(u"offerimage"_s)) != nullptr, 15000);
        offer->accept();
        auto *settings = app.window.findChild<SettingsDialog *>();
        QVERIFY(settings != nullptr);
        const auto disks = [&] {
            return VmStore::load(env.folderOf(name))->disks;
        };
        if (!QTest::qWaitFor(
                [&] {
                    return disks().size() == 2;
                },
                10000)) {
            settings->accept();
        }
        const auto said = [&app] {
            QStringList texts;
            const QList<KMessageWidget *> messages = app.window.findChildren<KMessageWidget *>();
            for (const KMessageWidget *message : messages) {
                texts.append(message->text());
            }
            const QList<QDialog *> dialogs = app.window.findChildren<QDialog *>();
            for (const QDialog *dialog : dialogs) {
                texts.append(dialog->objectName() + u'/' + dialog->windowTitle());
            }
            return texts.join(u" | "_s);
        };
        QVERIFY2(QTest::qWaitFor(
                     [&] {
                         return disks().size() == 2;
                     },
                     10000),
                 qPrintable(said()));
        QCOMPARE(disks().constLast().file, extra);
        QCOMPARE(*m_shell->run(u"for i in $(seq 20); do lsblk -bdno SIZE | grep -q 67108864 && break; sleep 1; done; lsblk -bdno SIZE | grep -q 67108864"_s,
                               nullptr,
                               40000),
                 0);
        settings->reject();
    }

    void followsTheWindow_data()
    {
        QTest::addColumn<QString>("desktop");
        QTest::newRow("x11") << u"x11"_s;
        QTest::newRow("wayland") << u"wayland"_s;
    }

    // SCR-27 to SCR-31: VirtIO tells the guest itself.
    void followsTheWindow()
    {
        QFETCH(QString, desktop);
        boot(desktop, u"virtio"_s);
        if (QTest::currentTestFailed() || !m_shell) {
            return;
        }
        QCOMPARE(*m_shell->run(u"systemctl start desktop@"_s + desktop), 0);
        Application app(desktop);
        QVERIFY(QTest::qWaitFor(
            [&] {
                return app.screen->agentState() == AgentState::Answers;
            },
            DesktopMs));
        const QSize first = app.screen->picture().size();
        qInfo("%s: %dx%d at first", qPrintable(desktop), first.width(), first.height());
        if (desktop == u"wayland"_s) {
            // The guest hears of the size, which is what counts here. This small compositor keeps the one it
            // has; those of KDE and GNOME take it.
            const QSize offered = ScreenFollower::wanted(app.screen->size());
            QString modes;
            QTRY_VERIFY_WITH_TIMEOUT(m_shell->run(u"head -1 -q /sys/class/drm/*/modes"_s, &modes).value_or(-1) == 0
                                         && modes.contains(u"%1x%2"_s.arg(offered.width()).arg(offered.height())),
                                     15000);
            // SCR-31.
            QVERIFY(QTest::qWaitFor(
                [&app] {
                    return !app.screen->picture().isNull();
                },
                20000));
            return;
        }
        const bool fits = QTest::qWaitFor(
            [&app] {
                return app.fits();
            },
            20000);
        QVERIFY2(fits,
                 qPrintable(u"the room is %1x%2, the guest has %3x%4"_s.arg(app.screen->width())
                                .arg(app.screen->height())
                                .arg(app.screen->picture().width())
                                .arg(app.screen->picture().height())));
        for (const QSize &size : {QSize(1400, 1000), QSize(1001, 777), QSize(1200, 900)}) {
            app.window.resize(size);
            QTRY_VERIFY_WITH_TIMEOUT(app.fits(), 10000);
        }
        // Switched off, it keeps what it has.
        const QSize kept = app.screen->picture().size();
        app.screen->setFollowWindow(false);
        app.window.resize(1350, 950);
        QTest::qWait(ScreenFollower::QuietMs + ScreenFollower::PatienceMs + 1500);
        QCOMPARE(app.screen->picture().size(), kept);
        app.screen->setFollowWindow(true);
        QTRY_VERIFY_WITH_TIMEOUT(app.fits(), 10000);
    }

    // GCM-1 to GCM-3.
    void acceleration_data()
    {
        QTest::addColumn<int>("number");
        QTest::newRow("the first graphics card") << 0;
        QTest::newRow("the second graphics card") << 1;
    }

    // GL-2 to GL-4. It draws on a graphics card of this computer, without a window (TST-51).
    void acceleration()
    {
        QFETCH(const int, number);
        const QList<HostCards::Renderer> renderers = HostCards::renderers(HostUse::thisComputer());
        if (renderers.size() <= number) {
            QSKIP("this computer has no such graphics card");
        }
        const QString name = u"drawing%1"_s.arg(number);
        boot(name, u"virtio"_s, 1, false, {{u"3d"_s, u"on"_s}, {u"3d-card"_s, renderers.at(number).address}});
        if (QTest::currentTestFailed() || !m_shell) {
            return;
        }
        QString output;
        QCOMPARE(*m_shell->run(u"dmesg | grep -i 'features: +virgl'"_s, &output), 0);

        Application app(name);
        ScreenTab &screen = *app.screen;
        // The text of the console comes from the graphics card already.
        QTRY_VERIFY_WITH_TIMEOUT(!screen.picture().isNull(), 10000);
        QCOMPARE(*m_shell->run(u"systemctl start desktop@wayland"_s), 0);
        QTRY_VERIFY_WITH_TIMEOUT(app.fits(), DesktopMs);
        // The desktop needs a moment before it takes windows.
        QTRY_VERIFY_WITH_TIMEOUT(
            inDesktop(u"pidof xterm >/dev/null || { setsid -f xterm -fn fixed -geometry 60x8+0+0 -bg red -fg red >/dev/null 2>&1; sleep 1; pidof xterm; }"_s)
                == 0,
            DesktopMs);

        // The colour is right, and the top is on top.
        const auto redIn = [&screen](bool top) {
            const QImage picture = screen.picture();
            int found = 0;
            for (int y = top ? 0 : picture.height() / 2; y < (top ? picture.height() / 2 : picture.height()); ++y) {
                for (int x = 0; x < picture.width(); ++x) {
                    found += (picture.pixel(x, y) & 0xffffffU) == 0xff0000U ? 1 : 0;
                }
            }
            return found;
        };
        (void)QTest::qWaitFor(
            [&redIn] {
                return redIn(true) > 10000;
            },
            15000);
        if (const QString folder = qEnvironmentVariable("PVM_PICTURE_DIR"); !folder.isEmpty()) {
            QVERIFY(screen.picture().save(folder + u"/3d-%1.png"_s.arg(number)));
        }
        QVERIFY(redIn(true) > 10000);
        QCOMPARE(redIn(false), 0);

        // The guest draws with the graphics card and not with its processor.
        QCOMPARE(*m_shell->run(u"ls -l /proc/$(pidof labwc)/fd | grep -q /dev/dri/render"_s), 0);

        // QEMU cannot do these with a picture that is on the graphics card (GL-7).
        const Outcome shot = env.tool({u"screenshot"_s, name, env.workDir() + u"/3d.png"_s});
        QVERIFY2(shot.exitCode != 0 && shot.err.contains(u"3D acceleration"_s), qPrintable(shot.err));
        const Outcome state = env.tool({u"snapshot"_s, u"take"_s, name, u"--state"_s, u"one"_s});
        QVERIFY2(state.exitCode != 0 && state.err.contains(u"3D acceleration"_s), qPrintable(state.err));
        const Outcome disks = env.tool({u"snapshot"_s, u"take"_s, name, u"two"_s});
        QVERIFY2(disks.exitCode == 0, qPrintable(disks.err));

        // This compositor keeps its size, so another desktop has to follow the window.
        QCOMPARE(*m_shell->run(u"systemctl stop desktop@wayland; systemctl start desktop@x11"_s), 0);
        app.window.resize(1300, 900);
        QTRY_VERIFY_WITH_TIMEOUT(app.fits(), DesktopMs);
        QTRY_VERIFY_WITH_TIMEOUT(inDesktop(u"xsetroot -solid red"_s) == 0, 20000);
        QTRY_VERIFY_WITH_TIMEOUT(redIn(true) > 10000 && redIn(false) > 10000, 15000);
        QCOMPARE(env.state(name), u"running"_s);
    }

    void commandsInTheGuest()
    {
        const QString name = u"gcm"_s;
        boot(name, u"vga"_s);
        if (QTest::currentTestFailed() || !m_shell) {
            return;
        }
        QCOMPARE(*m_shell->run(u"for i in $(seq 60); do systemctl is-active -q qemu-guest-agent && break; sleep 0.5; done"_s), 0);
        const Outcome listed = env.tool({u"run"_s, name, u"--"_s, u"/bin/ls"_s, u"-d"_s, u"/etc"_s, u"/no such"_s});
        QCOMPARE(listed.out, u"/etc\n"_s);
        QVERIFY(listed.err.contains(u"/no such"_s));
        QCOMPARE(listed.exitCode, 2);
        const Outcome shell = env.tool({u"run"_s, u"--shell"_s, name, u"--"_s, u"printf '\\033[31mred\\033[0m\\n' | tee /tmp/x; exit 7"_s});
        QCOMPARE(shell.out, u"red\n"_s);
        QCOMPARE(shell.exitCode, 7);
        // Larger than one answer of any other command.
        const Outcome large = env.tool({u"run"_s, u"--shell"_s, name, u"--"_s, u"head -c 3000000 /dev/zero | tr '\\0' x"_s});
        QCOMPARE(large.out.size(), 3000000);
        QVERIFY(env.tool({u"run"_s, name, u"--"_s, u"/bin/absent"_s}).exitCode != 0);
        // As Fedora has it.
        QCOMPARE(*m_shell->run(u"systemctl stop qemu-guest-agent; qemu-ga --help | grep -q -- --block-rpcs && o=--block-rpcs || o=--blacklist; "
                               "systemd-run -q qemu-ga $o=guest-exec,guest-exec-status; sleep 2"_s),
                 0);
        const Outcome refused = env.tool({u"run"_s, name, u"--"_s, u"/bin/ls"_s});
        QVERIFY2(refused.err.contains(u"/etc/sysconfig/qemu-ga"_s), qPrintable(refused.err));
        QCOMPARE(refused.exitCode, 4);
        QCOMPARE(env.tool({u"stop"_s, u"--force"_s, name}).exitCode, 0);
    }

    // AGT-7.
    void qemuGuestAgent()
    {
        boot(u"qga"_s, u"vga"_s);
        if (QTest::currentTestFailed() || !m_shell) {
            return;
        }
        QCOMPARE(*m_shell->run(u"hostname sample-guest; systemctl is-active qemu-guest-agent"_s), 0);
        QTRY_VERIFY_WITH_TIMEOUT(env.status(u"qga"_s).contains(u"guest"_s), 10000);
        const QJsonObject guest = env.status(u"qga"_s).value(u"guest"_s).toObject();
        QCOMPARE(guest.value(u"hostName"_s).toString(), u"sample-guest"_s);
        QVERIFY(guest.value(u"system"_s).toString().contains(u"Debian"_s));
        QVERIFY(!guest.value(u"addresses"_s).toArray().isEmpty());
        {
            Application app(u"qga"_s);
            auto *overview = app.window.findChild<OverviewPage *>();
            app.window.findChild<QTabWidget *>()->setCurrentWidget(overview);
            QVERIFY(QTest::qWaitFor(
                [overview] {
                    const QList<QLabel *> labels = overview->findChildren<QLabel *>();
                    return std::ranges::any_of(labels, [](const QLabel *label) {
                        return label->text() == u"sample-guest"_s;
                    });
                },
                10000));
        }
        // The power button does nothing, so only the agent can have done it.
        QCOMPARE(
            *m_shell->run(
                u"mkdir -p /etc/systemd/logind.conf.d && printf \"[Login]\\nHandlePowerKey=ignore\\n\" > /etc/systemd/logind.conf.d/x.conf && systemctl reload systemd-logind"_s),
            0);
        m_shell->close();
        QElapsedTimer timer;
        timer.start();
        const Outcome stopped = env.tool({u"stop"_s, u"qga"_s});
        QVERIFY2(stopped.exitCode == 0, qPrintable(stopped.err));
        qInfo("off after %lld ms", timer.elapsed());
        QVERIFY(timer.elapsed() < 15000);
        QCOMPARE(env.status(u"qga"_s).value(u"lastExit"_s).toObject().value(u"reason"_s).toString(), u"requested"_s);
    }

    // SCR-29
    void fullScreenAndSecondScreen()
    {
        const QString name = u"screens"_s;
        boot(name, u"virtio"_s, 2);
        if (QTest::currentTestFailed() || !m_shell) {
            return;
        }
        QCOMPARE(*m_shell->run(u"systemctl start desktop@x11"_s), 0);
        Application app(name);
        QTRY_VERIFY_WITH_TIMEOUT(app.fits(), DesktopMs);
        const auto windowOf = [](int console) -> ScreenWindow * {
            const QList<QWidget *> widgets = QApplication::topLevelWidgets();
            for (QWidget *widget : widgets) {
                if (auto *window = qobject_cast<ScreenWindow *>(widget); window != nullptr && window->isVisible() && window->console() == console) {
                    return window;
                }
            }
            return nullptr;
        };
        const auto fits = [](const ScreenTab &tab) {
            const QSize wanted = ScreenFollower::wanted(tab.size());
            const QSize present = tab.picture().size();
            return present.height() == wanted.height() && present.width() <= wanted.width() && present.width() > wanted.width() - 8;
        };
        QAction *fullScreen = app.window.actionCollection()->action(u"screen_fullscreen"_s);
        QVERIFY(fullScreen != nullptr);
        fullScreen->trigger();
        QTRY_VERIFY(windowOf(0) != nullptr && windowOf(0)->isFullScreen());
        const QSize small = ScreenFollower::wanted(app.screen->size());
        QVERIFY(ScreenFollower::wanted(windowOf(0)->tab()->size()) != small);
        QTRY_VERIFY_WITH_TIMEOUT(windowOf(0) != nullptr && fits(*windowOf(0)->tab()), 10000);
        QTest::keyClick(windowOf(0)->tab()->screenWidget(), Qt::Key_F, Qt::ControlModifier | Qt::AltModifier);
        QTRY_VERIFY(windowOf(0) == nullptr);
        QTRY_VERIFY_WITH_TIMEOUT(app.fits(), 10000);

        // The second screen has a size of its own. This desktop does not use it, but the guest hears of it.
        app.window.actionCollection()->action(u"screen_2"_s)->trigger();
        QTRY_VERIFY(windowOf(1) != nullptr);
        windowOf(1)->resize(900, 700);
        QTRY_VERIFY(ScreenFollower::wanted(windowOf(1)->tab()->size()).width() == 900);
        const QSize offered = ScreenFollower::wanted(windowOf(1)->tab()->size());
        QString modes;
        QTRY_VERIFY_WITH_TIMEOUT(m_shell->run(u"head -1 -q /sys/class/drm/*-Virtual-2/modes"_s, &modes).value_or(-1) == 0
                                     && modes.contains(u"%1x%2"_s.arg(offered.width()).arg(offered.height())),
                                 15000);
        QVERIFY(app.fits());
    }

    // AGT-1, AGT-7, CLP-2, SCR-27 with the guest tools of virtio-win.
    void windows()
    {
        if (!env.useImage(QString(WindowsImage))) {
            qInfo("not tested: there is no image with Windows");
            return;
        }
        const QString name = u"windows"_s;
        const Status created = env.createVm(name, {u"--os"_s, u"win11"_s, u"--video"_s, u"virtio"_s, u"--sound"_s, u"none"_s});
        QVERIFY2(created.has_value(), qPrintable(created ? QString() : created.error().fullText()));
        QCOMPARE(env.tool({u"set"_s, name, u"memory"_s, u"6G"_s}).exitCode, 0);
        QCOMPARE(env.tool({u"set"_s, name, u"cpus"_s, u"4"_s}).exitCode, 0);
        // AGT-1: this system has them without being asked.
        QVERIFY(VmStore::load(env.folderOf(name))->agents.spice && VmStore::load(env.folderOf(name))->agents.qemu);
        const Outcome started = env.tool({u"start"_s, name});
        QVERIFY2(started.exitCode == 0, qPrintable(started.err));
        QVERIFY(env.waitForLog(name, QRegularExpression(u"CTL ready"_s), 240000));

        QLocalSocket serial;
        serial.connectToServer(CommandLine::serialSocket(env.runtimeDir(name), u"serial0"_s));
        QTRY_COMPARE(serial.state(), QLocalSocket::ConnectedState);
        // A program in the guest runs what it gets there.
        const auto run = [&serial](const QString &command) {
            serial.readAll();
            serial.write(command.toUtf8().toBase64() + "\r\n");
            QByteArray received;
            static const QRegularExpression answer(u"RESULT ([A-Za-z0-9+/=]*)[\r\n]"_s);
            (void)QTest::qWaitFor(
                [&] {
                    received += serial.readAll();
                    return answer.match(QString::fromLatin1(received)).hasMatch();
                },
                20000);
            return QString::fromUtf8(QByteArray::fromBase64(answer.match(QString::fromLatin1(received)).captured(1).toLatin1()));
        };
        const auto pastedThere = [&run] {
            return QString::fromUtf8(
                QByteArray::fromBase64(run(u"[Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes((Get-Clipboard -Raw)))"_s).trimmed().toLatin1()));
        };

        const auto explain = [&run] {
            qInfo("%s",
                  qPrintable(run(
                      uR"(Get-CimInstance Win32_VideoController | Format-List Name,DriverVersion,Status,CurrentHorizontalResolution,CurrentVerticalResolution
Get-Service | Where-Object Name -match 'gpu|spice|vds|vdagent|qemu' | Format-Table -AutoSize
Get-Process | Where-Object Name -match 'vda|vds|gpu' | Format-Table Name,Id,SessionId -AutoSize
Get-PnpDevice -PresentOnly | Where-Object FriendlyName -match 'VirtIO|Display' | Format-Table Status,FriendlyName -AutoSize
Get-ChildItem 'C:\Program Files','C:\Program Files (x86)' -Recurse -Include vgpusrv.exe,vdagent.exe,vdservice.exe -ErrorAction SilentlyContinue | Select-Object -ExpandProperty FullName
Get-Content C:\Windows\Temp\vdservice.log -Tail 12
Get-ChildItem C:\Windows\Temp,$env:TEMP -Filter vdagent*.log | ForEach-Object { Get-Content $_.FullName -Tail 15 })"_s)));
        };
        // Long enough for the service of the agent to give up, if it could not write in the meantime.
        QTest::qWait(45000);
        Application app(name);
        ScreenTab &screen = *app.screen;
        const bool answers = QTest::qWaitFor(
            [&screen] {
                return screen.agentState() == AgentState::Answers;
            },
            DesktopMs);
        if (!answers) {
            explain();
        }
        QVERIFY(answers);
        screen.setClipboard(ClipboardMode::Both);
        QTRY_VERIFY(screen.screenWidget()->hasFocus());
        QClipboard &clipboard = *QGuiApplication::clipboard();
        clipboard.setText(u"Grüße 👋\nzweite Zeile"_s);
        QTRY_COMPARE_WITH_TIMEOUT(pastedThere(), u"Grüße 👋\r\nzweite Zeile"_s, 20000);
        (void)run(u"Set-Clipboard -Value (\"from Windows \" + [char]0x00E9 + \"`r`nline\")"_s);
        QTRY_COMPARE_WITH_TIMEOUT(clipboard.text(), u"from Windows é\nline"_s, 15000);

        const QJsonObject guest = env.status(name).value(u"guest"_s).toObject();
        qInfo("%s", QJsonDocument(guest).toJson(QJsonDocument::Compact).constData());
        QVERIFY(guest.value(u"system"_s).toString().contains(u"Windows"_s));

        for (const QSize &size : {QSize(1300, 900), QSize(1500, 1000)}) {
            app.window.resize(size);
            const bool fits = QTest::qWaitFor(
                [&app] {
                    return app.fits();
                },
                20000);
            if (!fits) {
                explain();
            }
            QVERIFY2(fits,
                     qPrintable(u"the room is %1x%2, the guest has %3x%4"_s.arg(screen.width())
                                    .arg(screen.height())
                                    .arg(screen.picture().width())
                                    .arg(screen.picture().height())));
        }
        const Outcome stopped = env.tool({u"stop"_s, name});
        QVERIFY2(stopped.exitCode == 0, qPrintable(stopped.err));
    }

    // An agent that hangs: the power button is the second way.
    void hangingGuestAgent()
    {
        boot(u"hang"_s, u"vga"_s);
        if (QTest::currentTestFailed() || !m_shell) {
            return;
        }
        QCOMPARE(*m_shell->run(u"pkill -STOP qemu-ga"_s), 0);
        QElapsedTimer timer;
        timer.start();
        const QJsonObject status = env.status(u"hang"_s);
        QVERIFY(status.value(u"state"_s).toString() == u"running"_s && !status.contains(u"guest"_s));
        QVERIFY2(timer.elapsed() < 6000, qPrintable(QString::number(timer.elapsed())));
        m_shell->close();
        const Outcome stopped = env.tool({u"stop"_s, u"hang"_s});
        QVERIFY2(stopped.exitCode == 0, qPrintable(stopped.err));
        QCOMPARE(env.status(u"hang"_s).value(u"lastExit"_s).toObject().value(u"reason"_s).toString(), u"requested"_s);
    }
};

int main(int argc, char **argv)
{
    // Nobody wants to hear the tests.
    qputenv("CANBERRA_DRIVER", "null");
    qputenv("PULSE_SERVER", "unix:/nonexistent");
    qputenv("PIPEWIRE_REMOTE", "nonexistent");
    // Must happen before Qt looks at the environment.
    const QProcessEnvironment environment = Environment::instance().toolEnvironment();
    const QStringList names = environment.keys();
    for (const QString &name : names) {
        qputenv(name.toLocal8Bit().constData(), environment.value(name).toLocal8Bit());
    }
    qputenv("QT_QPA_PLATFORM", "offscreen");
    qputenv("OSINFO_SYSTEM_DIR", PVM_TEST_OSINFO_DIR);
    qputenv("QT_QPA_PLATFORMTHEME", "");
    qputenv("LANGUAGE", "en");
    QApplication application(argc, argv);
    KLocalizedString::setApplicationDomain("plasma-virtual-machines");
    QApplication::setApplicationName(u"plasma-virtual-machines"_s);
    QIcon::setThemeName(u"breeze"_s);
    DesktopITest test;
    return QTest::qExec(&test, argc, argv);
}

#include "desktopitest.moc"
