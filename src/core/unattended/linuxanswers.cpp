// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "unattended/linuxanswers.h"

#include "keyboard/keyboardlayouts.h"
#include "unattended/cloudinit.h"
#include "unattended/isowriter.h"
#include "unattended/passwordhash.h"

#include <KLocalizedString>

#include <QDateTime>
#include <QLocale>
#include <QRegularExpression>
#include <QTimeZone>

#include <algorithm>
#include <array>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

/// Where the signed boot loader of Debian looks for its menu, on the disc from which it started.
constexpr QLatin1StringView MenuFile("EFI/debian/grub.cfg");
constexpr QLatin1StringView AnswersFile("answers.img");
constexpr QLatin1StringView AnswersLabel("PVM_ANSWERS");

/// `us(intl)` is the layout `us` with the variant `intl`.
QString layoutOf(const QString &keyboard)
{
    return keyboard.section(u'(', 0, 0);
}
QString variantOf(const QString &keyboard)
{
    return keyboard.section(u'(', 1).section(u')', 0, 0);
}

/// An archive as the kernel unpacks it before it starts (cpio, "newc").
QByteArray archive(const QByteArray &name, const QByteArray &content)
{
    QByteArray data;
    const auto add = [&data](const QByteArray &entry, const QByteArray &bytes, quint32 mode, quint32 inode) {
        const std::array<quint32, 13>
            fields{inode, mode, 0, 0, 1, 0, static_cast<quint32>(bytes.size()), 0, 0, 0, 0, static_cast<quint32>(entry.size() + 1), 0};
        data += "070701";
        for (const quint32 field : fields) {
            data += QByteArray::number(field, 16).toUpper().rightJustified(8, '0');
        }
        const auto align = [&data] {
            data.resize((data.size() + 3) / 4 * 4, '\0');
        };
        data += entry + '\0';
        align();
        data += bytes;
        align();
    };
    add(name, content, 0100600, 1);
    add("TRAILER!!!", {}, 0, 0);
    data.resize((data.size() + 511) / 512 * 512, '\0');
    return data;
}

} // namespace

Status LinuxAnswers::check() const
{
    FirstStartData account;
    account.hostName = hostName;
    account.userName = userName;
    account.passwordHash = passwordHash;
    if (hostName.isEmpty() || userName.isEmpty()) {
        return fail(ErrorCode::Usage, i18n("Give the name of the computer and of the account."));
    }
    if (const Status valid = account.check(); !valid) {
        return valid;
    }
    const QList<LinuxInstall::Language> &languages = LinuxInstall::languages();
    if (std::ranges::find(languages, language, &LinuxInstall::Language::id) == languages.cend()) {
        return fail(ErrorCode::Usage, i18n("There is no language \"%1\".", language));
    }
    static const QRegularExpression keyboardExpression(u"^[a-z]{2,8}(?:\\([A-Za-z0-9_+-]{1,40}\\))?\\z"_s);
    if (!keyboardExpression.match(keyboard).hasMatch()) {
        return fail(ErrorCode::Usage, i18n("There is no keyboard \"%1\".", keyboard));
    }
    static const QRegularExpression zoneExpression(u"^[A-Za-z0-9_+/-]{1,60}\\z"_s);
    if (!zoneExpression.match(timeZone).hasMatch() || !QTimeZone::isTimeZoneIdAvailable(timeZone.toLatin1())) {
        return fail(ErrorCode::Usage, i18n("There is no time zone \"%1\".", timeZone));
    }
    return {};
}

namespace LinuxInstall
{

const QList<Language> &languages()
{
    static const QList<Language> list = [] {
        QList<Language> all;
        for (const char *id :
             {"ar_EG", "bg_BG", "ca_ES", "cs_CZ", "da_DK", "de_AT", "de_BE", "de_CH", "de_DE", "el_GR", "en_AU", "en_CA", "en_GB", "en_IE", "en_IN",
              "en_US", "es_AR", "es_ES", "es_MX", "et_EE", "eu_ES", "fi_FI", "fr_BE", "fr_CA", "fr_CH", "fr_FR", "gl_ES", "he_IL", "hi_IN", "hr_HR",
              "hu_HU", "id_ID", "is_IS", "it_CH", "it_IT", "ja_JP", "ko_KR", "lt_LT", "lv_LV", "nb_NO", "nl_BE", "nl_NL", "pl_PL", "pt_BR", "pt_PT",
              "ro_RO", "ru_RU", "sk_SK", "sl_SI", "sv_FI", "sv_SE", "th_TH", "tr_TR", "uk_UA", "vi_VN", "zh_CN", "zh_TW"}) {
            const QString name = QString::fromLatin1(id);
            const QLocale locale(name);
            all.append(
                {name,
                 i18nc("a language and a country", "%1 (%2)", QLocale::languageToString(locale.language()), QLocale::territoryToString(locale.territory()))});
        }
        std::ranges::sort(all, [](const Language &one, const Language &other) {
            return QString::localeAwareCompare(one.name, other.name) < 0;
        });
        return all;
    }();
    return list;
}

QList<QByteArray> timeZones()
{
    QList<QByteArray> zones = QTimeZone::availableTimeZoneIds();
    zones.removeIf([](const QByteArray &zone) {
        return zone != "UTC"
            && (!zone.contains('/') || zone.startsWith("Etc/") || zone.startsWith("SystemV/") || zone.startsWith("posix/") || zone.startsWith("right/"));
    });
    return zones;
}

LinuxAnswers proposal(const LinuxMedium &medium, const QString &vmName)
{
    LinuxAnswers answers;
    answers.medium = medium;
    answers.hostName = CloudInit::hostNameFor(vmName);
    const QString locale = QLocale::system().name();
    const QList<Language> &all = languages();
    answers.language = std::ranges::find(all, locale, &Language::id) == all.cend() ? u"en_US"_s : locale;
    answers.keyboard = KeyboardLayouts::ofThisComputer();
    answers.timeZone = QString::fromLatin1(QTimeZone::systemTimeZoneId());
    if (!timeZones().contains(answers.timeZone.toLatin1())) {
        answers.timeZone = u"UTC"_s;
    }
    return answers;
}

QByteArray preseed(const LinuxAnswers &answers)
{
    QString tasks = u"standard"_s;
    if (answers.desktop != LinuxAnswers::Desktop::None) {
        tasks += answers.desktop == LinuxAnswers::Desktop::Plasma ? u", desktop, kde-desktop"_s : u", desktop, gnome-desktop"_s;
    }
    const QString variant = variantOf(answers.keyboard);
    QStringList lines{
        u"# Made for one installation. The password is only here as a hash."_s,
        u"d-i debian-installer/locale string %1.UTF-8"_s.arg(answers.language),
        u"d-i keyboard-configuration/xkb-keymap select %1"_s.arg(layoutOf(answers.keyboard)),
        // The same package in the new system asks again. It takes the codes, and does not ask what has an answer.
        u"keyboard-configuration keyboard-configuration/modelcode string pc105"_s,
        u"keyboard-configuration keyboard-configuration/layoutcode string %1"_s.arg(layoutOf(answers.keyboard)),
        u"keyboard-configuration keyboard-configuration/variantcode string %1"_s.arg(variant),
        u"keyboard-configuration keyboard-configuration/layout select English (US)"_s,
        u"keyboard-configuration keyboard-configuration/variant select English (US)"_s,
        u"d-i netcfg/choose_interface select auto"_s,
        u"d-i netcfg/get_hostname string %1"_s.arg(answers.hostName.section(u'.', 0, 0)),
        u"d-i netcfg/hostname string %1"_s.arg(answers.hostName.section(u'.', 0, 0)),
        u"d-i netcfg/get_domain string %1"_s.arg(answers.hostName.section(u'.', 1)),
        u"d-i hw-detect/load_firmware boolean false"_s,
        u"d-i mirror/country string manual"_s,
        u"d-i mirror/http/hostname string deb.debian.org"_s,
        u"d-i mirror/http/directory string /debian"_s,
        u"d-i mirror/http/proxy string"_s,
        u"d-i passwd/root-login boolean false"_s,
        u"d-i passwd/user-fullname string %1"_s.arg(answers.userName),
        u"d-i passwd/username string %1"_s.arg(answers.userName),
        u"d-i passwd/user-password-crypted password %1"_s.arg(answers.passwordHash),
        u"d-i clock-setup/utc boolean true"_s,
        u"d-i time/zone string %1"_s.arg(answers.timeZone),
        u"d-i clock-setup/ntp boolean true"_s,
        // The answers are in memory by now. With a second CD the installer would take packages from the wrong one.
        u"d-i partman/early_command string for d in /sys/block/sr*; do if dd if=/dev/${d##*/} bs=1 skip=32808 count=11 2>/dev/null | grep -q %1; "
        "then echo 1 > $d/device/delete; fi; done"_s.arg(AnswersLabel),
        // The virtual machine is new and has one empty disk.
        u"d-i partman-auto/method string regular"_s,
        u"d-i partman-auto/choose_recipe select atomic"_s,
        u"d-i partman-partitioning/confirm_write_new_label boolean true"_s,
        u"d-i partman/choose_partition select finish"_s,
        u"d-i partman/confirm boolean true"_s,
        u"d-i partman/confirm_nooverwrite boolean true"_s,
        u"d-i partman-efi/non_efi_system boolean true"_s,
        u"d-i apt-setup/cdrom/set-first boolean false"_s,
        u"d-i apt-setup/use_mirror boolean true"_s,
        u"tasksel tasksel/first multiselect %1"_s.arg(tasks),
        u"d-i pkgsel/include string qemu-guest-agent console-setup%1"_s.arg(answers.desktop == LinuxAnswers::Desktop::None ? QString() : u" spice-vdagent"_s),
        u"popularity-contest popularity-contest/participate boolean false"_s,
        u"d-i grub-installer/only_debian boolean true"_s,
        u"d-i cdrom-detect/eject boolean false"_s,
        u"d-i finish-install/reboot_in_progress note"_s,
    };
    // A system without a desktop has no setting for the keyboard, and the installer knows no variants. One echo for each line,
    // because the installer makes a line break of a backslash with an n.
    lines.append(
        u"d-i preseed/late_command string { echo 'XKBMODEL=\"pc105\"'; echo 'XKBLAYOUT=\"%1\"'; echo 'XKBVARIANT=\"%2\"'; echo 'XKBOPTIONS=\"\"'; "
        "echo 'BACKSPACE=\"guess\"'; } > /target/etc/default/keyboard"_s.arg(layoutOf(answers.keyboard), variant));
    return lines.join(u'\n').toUtf8() + '\n';
}

QByteArray kickstart(const LinuxAnswers &answers)
{
    const QString variant = variantOf(answers.keyboard);
    QString environment = u"@^custom-environment"_s;
    if (answers.desktop != LinuxAnswers::Desktop::None) {
        environment = answers.desktop == LinuxAnswers::Desktop::Plasma ? u"@^kde-desktop-environment"_s : u"@^workstation-product-environment"_s;
    }
    QStringList lines{
        u"# Made for one installation. The password is only here as a hash."_s,
        u"text"_s,
        u"lang %1.UTF-8"_s.arg(answers.language),
        u"keyboard --xlayouts='%1%2'"_s.arg(layoutOf(answers.keyboard), variant.isEmpty() ? QString() : u" (%1)"_s.arg(variant)),
        u"timezone %1 --utc"_s.arg(answers.timeZone),
        u"network --bootproto=dhcp --device=link --activate --hostname=%1"_s.arg(answers.hostName),
        u"url --metalink=https://mirrors.fedoraproject.org/metalink?repo=fedora-$releasever&arch=$basearch"_s,
        u"rootpw --lock"_s,
        u"user --name=%1 --groups=wheel --iscrypted --password=%2"_s.arg(answers.userName, answers.passwordHash),
        // The virtual machine is new and has one empty disk.
        u"zerombr"_s,
        u"clearpart --all --initlabel"_s,
        u"autopart"_s,
        u"firstboot --disable"_s,
        u"reboot"_s,
        u"%packages"_s,
        environment,
        u"qemu-guest-agent"_s,
    };
    if (answers.desktop != LinuxAnswers::Desktop::None) {
        lines.append(u"spice-vdagent"_s);
    }
    lines.append(u"%end"_s);
    return lines.join(u'\n').toUtf8() + '\n';
}

Result<QByteArray> disc(const LinuxAnswers &answers)
{
    if (const Status valid = answers.check(); !valid) {
        return fail(valid.error());
    }
    const QDateTime now = QDateTime::currentDateTimeUtc();
    if (answers.medium.family == LinuxMedium::Family::Fedora) {
        // Its installer looks for a disc with this name.
        return IsoWriter::make(u"OEMDRV"_s, {{.name = u"ks.cfg"_s, .content = kickstart(answers)}}, now);
    }
    // The kernel and the installer come from the ISO file of Debian, and the answers go with them into memory.
    const QByteArray menu =
        u"set timeout=0\n"
        "search --file --set=answers /%1\n"
        "search --file --set=root /.disk/info\n"
        "linux /install.amd/vmlinuz auto=true priority=critical --- quiet\n"
        "initrd /install.amd/initrd.gz ($answers)/%1\n"
        "boot\n"_s.arg(AnswersFile)
            .toLatin1();
    return IsoWriter::make(QString(AnswersLabel),
                           {{.name = QString(MenuFile), .content = menu}, {.name = QString(AnswersFile), .content = archive("preseed.cfg", preseed(answers))}},
                           now,
                           answers.medium.bootImage);
}

} // namespace LinuxInstall

} // namespace PlasmaVm
