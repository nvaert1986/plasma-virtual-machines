// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

// Property test for QEMU option escaping (GEN-4): any value placed in an option string
// comes back unchanged when the string is split by QEMU's rule, and never spills into a
// neighbouring option.

#include "fuzzcommon.h"

#include "qemu/qemuoption.h"
#include "referencesplit.h"
#include "util/process.h"

using namespace PlasmaVm;

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size)
{
    const QString value = QString::fromUtf8(fuzzInput(data, size));

    const QString option = QemuOptions(QStringLiteral("driver")).add(QLatin1StringView("before"), QStringLiteral("x")).add(QLatin1StringView("path"), value)
                               .add(QLatin1StringView("after"), QStringLiteral("y"))
                               .text();
    const auto parts = TestSupport::splitLikeQemu(option);
    FUZZ_REQUIRE(parts.size() == 4);
    FUZZ_REQUIRE(parts.at(0).first == QStringLiteral("driver"));
    FUZZ_REQUIRE(parts.at(1).first == QStringLiteral("before") && parts.at(1).second == QStringLiteral("x"));
    FUZZ_REQUIRE(parts.at(2).first == QStringLiteral("path") && parts.at(2).second == value);
    FUZZ_REQUIRE(parts.at(3).first == QStringLiteral("after") && parts.at(3).second == QStringLiteral("y"));

    // Shell quoting is used by "show-command --shell"; it must never throw or loop.
    (void)shellQuote({value, value});
    (void)parseSize(value);
    return 0;
}
