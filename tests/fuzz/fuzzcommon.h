// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <QByteArray>
#include <QCoreApplication>

#include <cstddef>
#include <cstdint>
#include <cstdlib>

/// The code under test produces translated messages, which need an application object.
/// libFuzzer calls this once before the first input.
extern "C" int LLVMFuzzerInitialize(int *argc, char ***argv)
{
    static QCoreApplication application(*argc, *argv);
    return 0;
}

/// A finding in a fuzz target: a property that must always hold did not.
#define FUZZ_REQUIRE(condition)                                                                                                                      \
    do {                                                                                                                                             \
        if (!(condition)) {                                                                                                                          \
            std::abort();                                                                                                                            \
        }                                                                                                                                            \
    } while (false)

inline QByteArray fuzzInput(const std::uint8_t *data, std::size_t size)
{
    return QByteArray(reinterpret_cast<const char *>(data), static_cast<qsizetype>(size));
}
