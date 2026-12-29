// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "host/processor.h"

#include "util/fileio.h"

#include <KLocalizedString>

#include <QDir>

#include <algorithm>
#include <array>
#include <cmath>

using namespace Qt::StringLiterals;

namespace PlasmaVm::Processor
{

namespace
{

constexpr qint64 MaxCpuInfoBytes = 8LL * 1024 * 1024;

/// What Linux calls by another name than QEMU. The first is the name in QEMU.
struct OtherName {
    QLatin1StringView qemu;
    QLatin1StringView linux;
};
constexpr std::array OtherNames{
    OtherName{"spec-ctrl"_L1, "ibrs"_L1},
    OtherName{"fxsr-opt"_L1, "fxsr_opt"_L1},
};

/// Functions besides the known ones that Linux always reports when they are there. Without the ones that
/// KVM can give a guest by itself: tsc-deadline, umip and x2apic.
constexpr std::array Reported{
    "3dnow"_L1,    "abm"_L1,        "adx"_L1,          "avx"_L1,        "avx2"_L1,        "avx512f"_L1,     "avx512bw"_L1,  "avx512cd"_L1, "avx512dq"_L1,
    "avx512vl"_L1, "avx512vnni"_L1, "avx512bitalg"_L1, "avx512vbmi"_L1, "avx512vbmi2"_L1, "avx512-bf16"_L1, "avx-vnni"_L1,  "amx-tile"_L1, "amx-int8"_L1,
    "bmi1"_L1,     "bmi2"_L1,       "cx16"_L1,         "erms"_L1,       "f16c"_L1,        "fma"_L1,         "fma4"_L1,      "fsgsbase"_L1, "fsrm"_L1,
    "gfni"_L1,     "invpcid"_L1,    "la57"_L1,         "lahf-lm"_L1,    "movbe"_L1,       "movdiri"_L1,     "pclmulqdq"_L1, "pku"_L1,      "popcnt"_L1,
    "rdrand"_L1,   "rdseed"_L1,     "rdtscp"_L1,       "sha-ni"_L1,     "smap"_L1,        "smep"_L1,        "sse4.1"_L1,    "sse4.2"_L1,   "sse4a"_L1,
    "ssse3"_L1,    "vaes"_L1,       "vpclmulqdq"_L1,   "xop"_L1,        "xsave"_L1,
};

QString readText(const QString &path, qint64 limit)
{
    const Result<QByteArray> data = readFileLimited(path, limit);
    return data ? QString::fromLatin1(*data) : QString();
}

QSet<QString> flagsOf(const QString &root)
{
    // The first processor stands for all of them.
    const QString text = readText(QDir(root).filePath(u"proc/cpuinfo"_s), MaxCpuInfoBytes);
    QSet<QString> flags;
    for (const QStringView line : QStringTokenizer(text, u'\n')) {
        const qsizetype colon = line.indexOf(u':');
        if (colon < 0 || line.first(colon).trimmed() != "flags"_L1) {
            continue;
        }
        for (const QStringView flag : QStringTokenizer(line.sliced(colon + 1), u' ', Qt::SkipEmptyParts)) {
            flags.insert(flag.toString());
        }
        break;
    }
    return flags;
}

} // namespace

QString functionKey(const QString &name)
{
    QString key = name;
    key.removeIf([](QChar c) {
        return c == u'-' || c == u'_' || c == u'.';
    });
    return key;
}

QSet<QString> functions(const QString &root)
{
    const QSet<QString> flags = flagsOf(root);
    QSet<QString> keys;
    for (const QString &flag : flags) {
        keys.insert(functionKey(flag));
    }
    for (const OtherName &other : OtherNames) {
        if (flags.contains(QString(other.linux))) {
            keys.insert(functionKey(QString(other.qemu)));
        }
    }
    return keys;
}

QList<KnownFunction> knownFunctions(const QString &root)
{
    const QString nested = flagsOf(root).contains(u"svm"_s) ? u"svm"_s : u"vmx"_s;
    return {
        {nested,
         i18n("Nested virtualization"),
         i18n("The guest can run virtual machines itself. Microsoft Windows needs it for WSL 2, Hyper-V and memory integrity.")},
        {u"aes"_s, i18n("AES"), i18n("Encryption in the processor, which is much faster than without it.")},
        {u"pcid"_s, i18n("PCID"), i18n("Makes the protection against Meltdown cost less time.")},
        {u"pdpe1gb"_s, i18n("1 GiB pages"), i18n("Lets the guest use very large memory pages, for databases and for nested virtual machines.")},
        {u"spec-ctrl"_s, i18n("Protection against Spectre (Intel)"), i18n("Lets the guest protect itself against Spectre on an Intel processor.")},
        {u"ibpb"_s, i18n("Protection against Spectre (AMD)"), i18n("Lets the guest protect itself against Spectre on an AMD processor.")},
        {u"ssbd"_s, i18n("Protection against Spectre variant 4"), i18n("Lets the guest switch off a shortcut of the processor that can leak data.")},
        {u"md-clear"_s, i18n("Protection against MDS"), i18n("Lets the guest clear buffers of an Intel processor that can leak data.")},
    };
}

QStringList missingFunctions(const CpuConfig &cpu, const QString &root)
{
    const QSet<QString> present = functions(root);
    if (present.isEmpty()) {
        return {};
    }
    QSet<QString> reported;
    for (const QLatin1StringView name : Reported) {
        reported.insert(functionKey(QString(name)));
    }
    reported += {u"vmx"_s, u"svm"_s};
    const QList<KnownFunction> known = knownFunctions(root);
    for (const KnownFunction &function : known) {
        reported.insert(functionKey(function.name));
    }
    QStringList missing;
    for (const CpuFeature &feature : cpu.features) {
        const QString key = functionKey(feature.name);
        if (feature.enabled && reported.contains(key) && !present.contains(key)) {
            missing.append(feature.name);
        }
    }
    return missing;
}

Result<QList<CpuFeature>> parseFunctions(const QString &text, const QStringList &qemuNames)
{
    QList<CpuFeature> features;
    for (const QStringView part : QStringTokenizer(text, u',', Qt::SkipEmptyParts)) {
        const qsizetype sign = part.indexOf(u'=');
        const QString name = (sign < 0 ? part : part.first(sign)).trimmed().toString();
        const QStringView value = sign < 0 ? QStringView(u"on") : part.sliced(sign + 1).trimmed();
        if (name.isEmpty() && sign < 0) {
            continue;
        }
        if (value != "on"_L1 && value != "off"_L1) {
            return fail(ErrorCode::Usage, i18n("Write a processor function as its name with \"=on\" or \"=off\", such as aes=on."));
        }
        if (!isCpuFeatureName(name) || (!qemuNames.isEmpty() && !qemuNames.contains(name))) {
            return fail(ErrorCode::Usage, i18n("The installed QEMU does not know the processor function %1.", name));
        }
        if (std::ranges::contains(features, name, &CpuFeature::name)) {
            return fail(ErrorCode::Usage, i18n("The processor function %1 is there twice.", name));
        }
        features.append(CpuFeature{name, value == "on"_L1});
    }
    return features;
}

QString functionsText(const QList<CpuFeature> &features)
{
    QStringList parts;
    for (const CpuFeature &feature : features) {
        parts.append(feature.name + (feature.enabled ? u"=on"_s : u"=off"_s));
    }
    return parts.join(u", "_s);
}

Result<int> parseLimit(const QString &text)
{
    bool ok = false;
    const double processors = QString(text).replace(u',', u'.').toDouble(&ok);
    // Not a number compares as false, so the question is whether it is within the limits.
    const bool possible = ok && processors * 100 >= Limits::MinLimitPercent && processors <= Limits::MaxCpus;
    if (!possible) {
        return fail(ErrorCode::Usage, i18n("The limit has to be a number of processors, such as 1.5."));
    }
    return static_cast<int>(std::lround(processors * 100));
}

QList<int> online(const QString &root)
{
    return parseList(readText(QDir(root).filePath(u"sys/devices/system/cpu/online"_s), 4096).trimmed());
}

Kinds kinds(const QString &root)
{
    const QDir devices(QDir(root).filePath(u"sys/devices"_s));
    return {parseList(readText(devices.filePath(u"cpu_core/cpus"_s), 4096).trimmed()),
            parseList(readText(devices.filePath(u"cpu_atom/cpus"_s), 4096).trimmed())};
}

QList<int> parseList(const QString &text)
{
    QSet<int> numbers;
    const auto number = [](QStringView part) {
        part = part.trimmed();
        const bool digits = !part.isEmpty() && std::ranges::all_of(part, [](QChar c) {
            return c >= u'0' && c <= u'9';
        });
        bool ok = false;
        const int value = part.toInt(&ok);
        return digits && ok && value < Limits::MaxHostCpus ? value : -1;
    };
    for (const QStringView part : QStringTokenizer(text, u',')) {
        const qsizetype dash = part.indexOf(u'-');
        const int first = number(dash < 0 ? part : part.first(dash));
        const int last = dash < 0 ? first : number(part.sliced(dash + 1));
        if (first < 0 || last < first) {
            return {};
        }
        for (int i = first; i <= last; ++i) {
            numbers.insert(i);
        }
    }
    QList<int> sorted(numbers.cbegin(), numbers.cend());
    std::ranges::sort(sorted);
    return sorted;
}

QString listText(const QList<int> &numbers)
{
    QStringList parts;
    for (qsizetype i = 0; i < numbers.size();) {
        qsizetype end = i;
        while (end + 1 < numbers.size() && numbers.at(end + 1) == numbers.at(end) + 1) {
            ++end;
        }
        parts.append(end == i ? QString::number(numbers.at(i)) : u"%1-%2"_s.arg(numbers.at(i)).arg(numbers.at(end)));
        i = end + 1;
    }
    return parts.join(u',');
}

} // namespace PlasmaVm::Processor
