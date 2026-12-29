// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "unattended/answerfile.h"

#include "keyboard/keyboardlayouts.h"
#include "unattended/isowriter.h"

#include <KLocalizedString>

#include <QLocale>
#include <QRegularExpression>
#include <QTimeZone>
#include <QXmlStreamWriter>

#include <algorithm>
#include <array>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

constexpr qsizetype MaxScriptBytes = 1024LL * 1024;

/// Accounts that Windows makes itself.
bool isReserved(const QString &name, bool server)
{
    static const QStringList names{u"guest"_s, u"defaultaccount"_s, u"wdagutilityaccount"_s, u"system"_s, u"network service"_s, u"local service"_s, u"none"_s};
    // On a server it is the account that people use.
    return names.contains(name.toLower()) || (!server && name.compare("Administrator"_L1, Qt::CaseInsensitive) == 0);
}

/// The rules that a server has from the start. A password outside them stops the installation at its end.
bool isStrongEnough(const QString &password)
{
    int capitals = 0;
    int small = 0;
    int digits = 0;
    int others = 0;
    for (const QChar character : password) {
        ++(character.isUpper() ? capitals : character.isLower() ? small : character.isDigit() ? digits : others);
    }
    const int kinds = (capitals > 0 ? 1 : 0) + (small > 0 ? 1 : 0) + (digits > 0 ? 1 : 0) + (others > 0 ? 1 : 0);
    return password.size() >= 8 && kinds >= 3;
}

/// A server also refuses a password with the name in it, or a part of the name of three characters or more.
bool hasNameInIt(const QString &password, const QString &name)
{
    static const QRegularExpression separators(u"[,.\\-_ #\t]+"_s);
    const QStringList parts = name.split(separators) + QStringList{name};
    return std::ranges::any_of(parts, [&password](const QString &part) {
        return part.size() >= 3 && password.contains(part, Qt::CaseInsensitive);
    });
}

class Writer
{
public:
    Writer(const WindowsAnswers &answers, const AnswerFile::Machine &machine, bool hidden)
        : m_answers(answers)
        , m_machine(machine)
        , m_password(hidden ? u"(left out)"_s : answers.password)
        , m_key(hidden && !answers.productKey.isEmpty() ? u"(left out)"_s : answers.productKey)
        , m_xml(&m_data)
    {
    }

    QByteArray write()
    {
        m_xml.setAutoFormatting(true);
        m_xml.setAutoFormattingIndent(2);
        m_xml.writeStartDocument();
        m_xml.writeStartElement(u"unattend"_s);
        m_xml.writeDefaultNamespace(u"urn:schemas-microsoft-com:unattend"_s);
        m_xml.writeNamespace(QString(Wcm), u"wcm"_s);
        pass(u"windowsPE"_s, [this] {
            component(u"Microsoft-Windows-International-Core-WinPE"_s, [this] {
                m_xml.writeStartElement(u"SetupUILanguage"_s);
                text("UILanguage", m_answers.edition.language);
                m_xml.writeEndElement();
                languages();
            });
            const QStringList folders = driverPaths();
            if (!folders.isEmpty()) {
                component(u"Microsoft-Windows-PnpCustomizationsWinPE"_s, [this, &folders] {
                    drivers(folders);
                });
            }
            component(u"Microsoft-Windows-Setup"_s, [this] {
                disks();
                edition();
                user();
            });
        });
        pass(u"specialize"_s, [this] {
            const QStringList commands = earlyCommands();
            if (!commands.isEmpty()) {
                component(u"Microsoft-Windows-Deployment"_s, [this, &commands] {
                    runEarly(commands);
                });
            }
            component(u"Microsoft-Windows-Shell-Setup"_s, [this] {
                text("ComputerName", m_answers.computerName);
                text("TimeZone", m_answers.timeZone);
            });
        });
        pass(u"oobeSystem"_s, [this] {
            component(u"Microsoft-Windows-International-Core"_s, [this] {
                languages();
            });
            component(u"Microsoft-Windows-Shell-Setup"_s, [this] {
                welcome();
                accounts();
                firstLogin();
            });
        });
        m_xml.writeEndElement();
        m_xml.writeEndDocument();
        return m_data;
    }

private:
    static constexpr QLatin1StringView Wcm = "http://schemas.microsoft.com/WMIConfig/2002/State"_L1;

    void text(const char *name, const QString &value)
    {
        m_xml.writeTextElement(QString::fromLatin1(name), value);
    }

    /// An element of a list, which Windows wants to be marked.
    template<typename Content>
    void item(const char *name, Content content)
    {
        m_xml.writeStartElement(QString::fromLatin1(name));
        m_xml.writeAttribute(QString(Wcm), u"action"_s, u"add"_s);
        content();
        m_xml.writeEndElement();
    }

    template<typename Content>
    void element(const char *name, Content content)
    {
        m_xml.writeStartElement(QString::fromLatin1(name));
        content();
        m_xml.writeEndElement();
    }

    template<typename Content>
    void pass(const QString &name, Content content)
    {
        m_xml.writeStartElement(u"settings"_s);
        m_xml.writeAttribute(u"pass"_s, name);
        content();
        m_xml.writeEndElement();
    }

    template<typename Content>
    void component(const QString &name, Content content)
    {
        m_xml.writeStartElement(u"component"_s);
        m_xml.writeAttribute(u"name"_s, name);
        m_xml.writeAttribute(u"processorArchitecture"_s, u"amd64"_s);
        m_xml.writeAttribute(u"publicKeyToken"_s, u"31bf3856ad364e35"_s);
        m_xml.writeAttribute(u"language"_s, u"neutral"_s);
        m_xml.writeAttribute(u"versionScope"_s, u"nonSxS"_s);
        content();
        m_xml.writeEndElement();
    }

    void languages()
    {
        text("InputLocale", m_answers.keyboard);
        text("SystemLocale", m_answers.edition.language);
        text("UILanguage", m_answers.edition.language);
        text("UserLocale", m_answers.region);
    }

    /// The drivers without which the installer has no disk, and Windows no network at first. The CD can have any letter.
    QStringList driverPaths() const
    {
        QStringList names;
        if (m_machine.disk == DiskBus::VirtioScsi) {
            names.append(u"vioscsi"_s);
        } else if (m_machine.disk == DiskBus::VirtioBlk) {
            names.append(u"viostor"_s);
        }
        if (m_machine.nic == NicModel::VirtioNet) {
            names.append(u"NetKVM"_s);
        }
        QStringList paths;
        const QString folder = AnswerFile::driverFolder(m_answers.edition);
        const QString letters = m_machine.driversCd ? u"DEFGH"_s : QString();
        for (const QChar letter : letters) {
            for (const QString &name : std::as_const(names)) {
                paths.append(letter + u":\\"_s + name + u'\\' + folder + u"\\amd64"_s);
            }
        }
        return paths;
    }

    void drivers(const QStringList &folders)
    {
        element("DriverPaths", [this, &folders] {
            int number = 0;
            for (const QString &folder : folders) {
                m_xml.writeStartElement(u"PathAndCredentials"_s);
                m_xml.writeAttribute(QString(Wcm), u"action"_s, u"add"_s);
                m_xml.writeAttribute(QString(Wcm), u"keyValue"_s, QString::number(++number));
                text("Path", folder);
                m_xml.writeEndElement();
            }
        });
    }

    void partition(int order, const QString &type, int sizeMiB)
    {
        item("CreatePartition", [&] {
            text("Order", QString::number(order));
            text("Type", type);
            if (sizeMiB > 0) {
                text("Size", QString::number(sizeMiB));
            } else {
                text("Extend", u"true"_s);
            }
        });
    }

    void format(int order, int number, const QString &system, bool letter, bool active)
    {
        item("ModifyPartition", [&] {
            text("Order", QString::number(order));
            text("PartitionID", QString::number(number));
            text("Format", system);
            if (letter) {
                text("Letter", u"C"_s);
            }
            if (active) {
                text("Active", u"true"_s);
            }
        });
    }

    void disks()
    {
        element("DiskConfiguration", [this] {
            item("Disk", [this] {
                text("DiskID", u"0"_s);
                text("WillWipeDisk", u"true"_s);
                element("CreatePartitions", [this] {
                    if (m_machine.uefi) {
                        partition(1, u"EFI"_s, 260);
                        partition(2, u"MSR"_s, 16);
                        partition(3, u"Primary"_s, 0);
                    } else {
                        partition(1, u"Primary"_s, 0);
                    }
                });
                element("ModifyPartitions", [this] {
                    if (m_machine.uefi) {
                        format(1, 1, u"FAT32"_s, false, false);
                        format(2, 3, u"NTFS"_s, true, false);
                    } else {
                        format(1, 1, u"NTFS"_s, true, true);
                    }
                });
            });
        });
    }

    void edition()
    {
        element("ImageInstall", [this] {
            element("OSImage", [this] {
                element("InstallFrom", [this] {
                    item("MetaData", [this] {
                        text("Key", u"/IMAGE/NAME"_s);
                        text("Value", m_answers.edition.name);
                    });
                });
                element("InstallTo", [this] {
                    text("DiskID", u"0"_s);
                    text("PartitionID", m_machine.uefi ? u"3"_s : u"1"_s);
                });
            });
        });
    }

    void user()
    {
        element("UserData", [this] {
            // An empty key counts as an answer, and the edition is chosen by its name.
            element("ProductKey", [this] {
                text("Key", m_key);
                text("WillShowUI", u"OnError"_s);
            });
            text("AcceptEula", u"true"_s);
            text("FullName", m_answers.userName);
        });
    }

    void welcome()
    {
        element("OOBE", [this] {
            text("HideEULAPage", u"true"_s);
            text("HideOnlineAccountScreens", u"true"_s);
            text("HideWirelessSetupInOOBE", u"true"_s);
            // Sends no more to Microsoft than has to be.
            text("ProtectYourPC", u"3"_s);
        });
    }

    void password(const char *name)
    {
        element(name, [this] {
            text("Value", m_password);
            text("PlainText", u"true"_s);
        });
    }

    void accounts()
    {
        const bool administrator = m_answers.userName.compare("Administrator"_L1, Qt::CaseInsensitive) == 0;
        element("UserAccounts", [&] {
            if (m_answers.edition.isServer) {
                password("AdministratorPassword");
            }
            if (!administrator) {
                element("LocalAccounts", [this] {
                    item("LocalAccount", [this] {
                        text("Name", m_answers.userName);
                        text("Group", u"Administrators"_s);
                        password("Password");
                    });
                });
            }
        });
        // Once, so that the script can run and the installation ends on the desktop.
        element("AutoLogon", [this] {
            text("Enabled", u"true"_s);
            text("Username", m_answers.userName);
            text("LogonCount", u"1"_s);
            password("Password");
        });
    }

    /// What has to be right before the screens of the first start.
    QStringList earlyCommands() const
    {
        QStringList commands;
        if (m_machine.utcClock) {
            commands.append(u"reg add HKLM\\SYSTEM\\CurrentControlSet\\Control\\TimeZoneInformation /v RealTimeIsUniversal /t REG_DWORD /d 1 /f"_s);
        }
        if (!m_answers.edition.isServer) {
            // With a network these screens fetch an update, and wait for a click when that goes wrong. The script
            // of the first login turns the cards on again.
            commands.append(u"powershell -NoProfile -Command \"Disable-NetAdapter -Name * -Confirm:$false\""_s);
        }
        return commands;
    }

    void runEarly(const QStringList &commands)
    {
        element("RunSynchronous", [this, &commands] {
            for (qsizetype i = 0; i < commands.size(); ++i) {
                item("RunSynchronousCommand", [this, &commands, i] {
                    text("Order", QString::number(i + 1));
                    text("Path", commands.at(i));
                });
            }
        });
    }

    void firstLogin()
    {
        element("FirstLogonCommands", [this] {
            item("SynchronousCommand", [this] {
                text("Order", u"1"_s);
                text("CommandLine",
                     u"cmd /c for %d in (D E F G H) do if exist %d:\\pvm-setup.ps1 powershell -NoProfile -ExecutionPolicy Bypass -File %d:\\pvm-setup.ps1"_s);
            });
        });
    }

    const WindowsAnswers &m_answers;
    const AnswerFile::Machine &m_machine;
    QString m_password;
    QString m_key;
    QByteArray m_data;
    QXmlStreamWriter m_xml;
};

} // namespace

Status WindowsAnswers::check() const
{
    const auto wrong = [](const QString &message) {
        return Status(fail(ErrorCode::Usage, message));
    };
    if (!edition.isSupported()) {
        return wrong(i18n("This edition cannot be installed unattended. That needs Microsoft Windows 10 or Server 2016, 64-bit, or later."));
    }
    if (edition.language.isEmpty()) {
        return wrong(i18n("The language of the ISO file is not known, so Microsoft Windows cannot be installed unattended."));
    }
    static const QRegularExpression computerExpression(u"^(?=.*[A-Za-z-])[A-Za-z0-9]([A-Za-z0-9-]{0,13}[A-Za-z0-9])?\\z"_s);
    if (!computerExpression.match(computerName).hasMatch()) {
        return wrong(i18n("The name of the computer must have 1 to 15 letters, digits and hyphens, and not only digits."));
    }
    static const QRegularExpression userExpression(u"^[^\"/\\\\\\[\\]:;|=,+*?<>@%\\p{C}]{1,20}\\z"_s);
    if (!userExpression.match(userName).hasMatch() || userName.trimmed() != userName || userName.endsWith(u'.')) {
        return wrong(i18n("The name of the account must have 1 to 20 characters, and none of these: %1", u"\" / \\ [ ] : ; | = , + * ? < > @ %"_s));
    }
    if (isReserved(userName, edition.isServer) || userName.compare(computerName, Qt::CaseInsensitive) == 0) {
        return wrong(i18n("Microsoft Windows uses the name %1 for something else. Choose another name for the account.", userName));
    }
    if (password.size() > 127 || std::ranges::any_of(password, [](QChar character) {
            return character.category() == QChar::Other_Control;
        })) {
        return wrong(i18n("The password can have at most 127 characters, without line breaks."));
    }
    if (edition.isServer && !isStrongEnough(password)) {
        return wrong(i18n(
            "Microsoft Windows Server wants a password of at least 8 characters, with three of these: capitals, small letters, digits, other characters."));
    }
    if (edition.isServer && hasNameInIt(password, userName)) {
        return wrong(i18n("Microsoft Windows Server does not want the name of the account in the password."));
    }
    static const QRegularExpression keyExpression(u"^([A-Za-z0-9]{5}-){4}[A-Za-z0-9]{5}\\z"_s);
    if (!productKey.isEmpty() && !keyExpression.match(productKey).hasMatch()) {
        return wrong(i18n("A product key has five groups of five letters and digits."));
    }
    if (!std::ranges::contains(WindowsRegional::keyboards(), keyboard, &WindowsRegional::Choice::id)
        || !std::ranges::contains(WindowsRegional::regions(), region, &WindowsRegional::Choice::id)
        || !std::ranges::contains(WindowsRegional::timeZones(), timeZone, &WindowsRegional::Choice::id)) {
        return wrong(i18n("The keyboard, the region or the time zone is not one that Microsoft Windows has."));
    }
    if (ownScript.size() > MaxScriptBytes) {
        return wrong(i18n("The script can have at most 1 MiB."));
    }
    return {};
}

QString AnswerFile::computerNameFor(const QString &vmName)
{
    static const QRegularExpression others(u"[^A-Za-z0-9]+"_s);
    QString name = vmName;
    name.replace(others, u"-"_s);
    name = name.left(15);
    while (name.startsWith(u'-')) {
        name.remove(0, 1);
    }
    while (name.endsWith(u'-')) {
        name.chop(1);
    }
    if (name.isEmpty()) {
        return u"PC"_s;
    }
    const bool onlyDigits = std::ranges::all_of(name, [](QChar character) {
        return character.isDigit();
    });
    return onlyDigits ? QString(u"PC-"_s + name).left(15) : name;
}

WindowsAnswers AnswerFile::proposal(const WindowsEdition &edition, const QString &vmName)
{
    return {
        .edition = edition,
        .computerName = computerNameFor(vmName),
        .userName = {},
        .password = {},
        .keyboard = WindowsRegional::keyboardFor(KeyboardLayouts::ofThisComputer()),
        .region = WindowsRegional::regionFor(QLocale::system().name()),
        .timeZone = WindowsRegional::timeZoneFor(QTimeZone::systemTimeZoneId()),
        .productKey = {},
        .ownScript = {},
    };
}

QString AnswerFile::driverFolder(const WindowsEdition &edition)
{
    struct Version {
        int build;
        QLatin1StringView folder;
    };
    static constexpr std::array Clients{Version{.build = 22000, .folder = "w11"_L1}, Version{.build = 0, .folder = "w10"_L1}};
    static constexpr std::array Servers{Version{.build = 26100, .folder = "2k25"_L1},
                                        Version{.build = 20348, .folder = "2k22"_L1},
                                        Version{.build = 17763, .folder = "2k19"_L1},
                                        Version{.build = 0, .folder = "2k16"_L1}};
    const auto newest = [&edition](const auto &versions) {
        return QString(std::ranges::find_if(versions, [&edition](const Version &version) {
                           return edition.build >= version.build;
                       })->folder);
    };
    return edition.isServer ? newest(Servers) : newest(Clients);
}

QByteArray AnswerFile::xml(const WindowsAnswers &answers, const Machine &machine, bool hidden)
{
    return Writer(answers, machine, hidden).write();
}

QByteArray AnswerFile::script(const WindowsAnswers &answers, const Machine &machine)
{
    // The guest tools come last, because their network driver interrupts the network for a moment.
    QByteArray text =
        "# Made by plasma-virtual-machines. Runs once, at the first login after the installation.\r\n"
        "$ErrorActionPreference = 'Continue'\r\n"
        "Start-Transcript -Path \"$env:SystemRoot\\Temp\\pvm-setup.log\" | Out-Null\r\n";
    if (!answers.edition.isServer) {
        text +=
            "# Off since the installation, so that the first start does not wait for updates.\r\n"
            "Enable-NetAdapter -Name * -Confirm:$false\r\n"
            "for ($i = 0; $i -lt 30 -and -not (Get-NetRoute -DestinationPrefix '0.0.0.0/0', '::/0' -ErrorAction SilentlyContinue); $i++) { Start-Sleep 1 }\r\n";
    }
    text +=
        "# The answers have a password in them.\r\n"
        "Remove-Item \"$env:SystemRoot\\Panther\\unattend.xml\", \"$env:SystemRoot\\Panther\\unattend-original.xml\", "
        "\"$env:SystemRoot\\Panther\\Unattend\\unattend.xml\" -Force -ErrorAction SilentlyContinue\r\n"
        "# Windows can log in once more than it was asked, and it keeps the password for that.\r\n"
        "$logon = 'HKLM:\\SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Winlogon'\r\n"
        "Set-ItemProperty $logon AutoAdminLogon '0'\r\n"
        "Remove-ItemProperty $logon DefaultPassword, AutoLogonCount -Force -ErrorAction SilentlyContinue\r\n"
        "# It is also among the secrets of Windows, where only this function removes it.\r\n"
        "Add-Type -Namespace Pvm -Name Lsa -MemberDefinition @'\r\n"
        "[StructLayout(LayoutKind.Sequential)] public struct Text { public ushort Length; public ushort MaximumLength; public IntPtr Buffer; }\r\n"
        "[StructLayout(LayoutKind.Sequential)] public struct Attributes { public int Length; public IntPtr Root; public IntPtr Name; public int Flags; "
        "public IntPtr Descriptor; public IntPtr Quality; }\r\n"
        "[DllImport(\"advapi32.dll\")] public static extern uint LsaOpenPolicy(IntPtr system, ref Attributes attributes, uint access, out IntPtr policy);\r\n"
        "[DllImport(\"advapi32.dll\")] public static extern uint LsaStorePrivateData(IntPtr policy, ref Text name, IntPtr data);\r\n"
        "[DllImport(\"advapi32.dll\")] public static extern uint LsaClose(IntPtr policy);\r\n"
        "'@\r\n"
        "$attributes = New-Object Pvm.Lsa+Attributes\r\n"
        "$policy = [IntPtr]::Zero\r\n"
        "if ([Pvm.Lsa]::LsaOpenPolicy([IntPtr]::Zero, [ref]$attributes, 0xF0FFF, [ref]$policy) -eq 0) {\r\n"
        "    $name = New-Object Pvm.Lsa+Text\r\n"
        "    $name.Buffer = [Runtime.InteropServices.Marshal]::StringToHGlobalUni('DefaultPassword')\r\n"
        "    $name.Length = 30\r\n"
        "    $name.MaximumLength = 32\r\n"
        "    [Pvm.Lsa]::LsaStorePrivateData($policy, [ref]$name, [IntPtr]::Zero) | Out-Null\r\n"
        "    [Pvm.Lsa]::LsaClose($policy) | Out-Null\r\n"
        "}\r\n";
    if (!answers.ownScript.isEmpty()) {
        text +=
            "$own = Join-Path $env:TEMP 'own.ps1'\r\n"
            "Copy-Item (Join-Path $PSScriptRoot 'own.ps1') $own -Force\r\n"
            "Start-Process powershell -Wait -ArgumentList '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', \"`\"$own`\"\"\r\n"
            "Remove-Item $own -Force -ErrorAction SilentlyContinue\r\n";
    }
    if (machine.driversCd) {
        text +=
            "$tools = 'D', 'E', 'F', 'G', 'H' | ForEach-Object { \"${_}:\\virtio-win-guest-tools.exe\" } | Where-Object { Test-Path $_ } | Select-Object "
            "-First 1\r\n"
            "if ($tools) {\r\n"
            "    # From the disk, because the CD can be taken out as soon as the agent answers.\r\n"
            "    $copy = Join-Path $env:TEMP 'virtio-win-guest-tools.exe'\r\n"
            "    Copy-Item $tools $copy -Force\r\n"
            "    Start-Process $copy -Wait -ArgumentList '/install', '/quiet', '/norestart'\r\n"
            "    Remove-Item $copy -Force -ErrorAction SilentlyContinue\r\n"
            "}\r\n";
    }
    text +=
        "Stop-Transcript | Out-Null\r\n"
        "New-Item -ItemType File -Force -Path '"
        + QByteArray(ReadyMark.data(), ReadyMark.size()) + "' | Out-Null\r\n";
    return text;
}

Result<QByteArray> AnswerFile::disc(const WindowsAnswers &answers, const Machine &machine, bool hidden)
{
    if (const Status valid = answers.check(); !valid) {
        return fail(valid.error());
    }
    QList<IsoWriter::File> files{{.name = u"Autounattend.xml"_s, .content = xml(answers, machine, hidden)},
                                 {.name = u"pvm-setup.ps1"_s, .content = script(answers, machine)}};
    if (!answers.ownScript.isEmpty()) {
        files.append({.name = u"own.ps1"_s, .content = answers.ownScript});
    }
    return IsoWriter::make(u"PVM_ANSWERS"_s, files, QDateTime::currentDateTimeUtc());
}

} // namespace PlasmaVm
