// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "config/vmconfig.h"
#include "util/result.h"

#include <QList>
#include <QSet>
#include <QString>
#include <QStringList>

/// The processors of this computer, and the processor functions a VM can have (ADV-2 to ADV-6).
namespace PlasmaVm::Processor
{

/// A function that is worth a place in the settings.
struct KnownFunction {
    /// As QEMU calls it.
    QString name;
    QString label;
    QString explanation;
};

/// The functions with an explanation. Nested virtualization has the name that fits this computer.
[[nodiscard]] QList<KnownFunction> knownFunctions(const QString &root);

/// The functions that Linux reports for this computer, in the spelling of functionKey().
[[nodiscard]] QSet<QString> functions(const QString &root);
/// The name without the characters that Linux and QEMU write differently.
[[nodiscard]] QString functionKey(const QString &name);

/// The functions of @p cpu that are switched on and that this computer lacks. Only what Linux would
/// report, because nothing can be said about the others before the VM runs.
[[nodiscard]] QStringList missingFunctions(const CpuConfig &cpu, const QString &root);

/// "aes=on,vmx=off" as a list. @p qemuNames is what the installed QEMU knows; every well-formed name
/// is accepted when it is empty.
[[nodiscard]] Result<QList<CpuFeature>> parseFunctions(const QString &text, const QStringList &qemuNames);
[[nodiscard]] QString functionsText(const QList<CpuFeature> &features);

/// "1.5" processors as 150 percent.
[[nodiscard]] Result<int> parseLimit(const QString &text);

/// The processors that are switched on, or none when that cannot be read.
[[nodiscard]] QList<int> online(const QString &root);

/// Processors of two kinds in one computer. Both are empty when all are the same.
struct Kinds {
    QList<int> fast;
    QList<int> efficient;
};
[[nodiscard]] Kinds kinds(const QString &root);

/// "0-3,8" as numbers in order, each once. Empty when the text is not such a list.
[[nodiscard]] QList<int> parseList(const QString &text);
/// The shortest text for numbers that are in order.
[[nodiscard]] QString listText(const QList<int> &numbers);

} // namespace PlasmaVm::Processor
