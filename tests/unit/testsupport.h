// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "config/vmconfig.h"

#include <QByteArray>
#include <QJsonObject>
#include <QString>

namespace PlasmaVm::TestSupport
{

/// A small valid configuration: one disk, one NAT network card, serial port and
/// random number device. All values are invented.
[[nodiscard]] VmConfig sampleConfig();

/// sampleConfig() as a JSON object, for tests that damage one value.
[[nodiscard]] QJsonObject sampleJson();

/// The same VM as version 0.1.0 wrote it.
[[nodiscard]] QJsonObject sampleJsonVersionOne();

/// The same VM as version 0.2.0 wrote it.
[[nodiscard]] QJsonObject sampleJsonVersionTwo();

/// The names of all test functions of @p test, in their order, but not @p without.
[[nodiscard]] QStringList functionsOf(const QObject &test, const QStringList &without = {});
/// Runs the functions of @p test. With PVM_TEST_PART=1/4 in the environment only a quarter of them, for a test whose
/// functions do not need each other.
[[nodiscard]] int runPart(QObject &test, int argc, char **argv);

[[nodiscard]] QByteArray toBytes(const QJsonObject &object);

/// Replaces the value at a dotted path such as `machine.pciPorts.0.slot`. Numeric path
/// elements index arrays.
[[nodiscard]] QJsonObject withValue(const QJsonObject &root, const QString &path, const QJsonValue &value);

/// Removes the value at a dotted path.
[[nodiscard]] QJsonObject without(const QJsonObject &root, const QString &path);

/// Without what format 11 added.
[[nodiscard]] QJsonObject withoutEncryption(QJsonObject document);
/// Without what is new in format 15.
[[nodiscard]] QJsonObject withoutSleep(const QJsonObject &document);
/// Without the settings of SPICE, vsock, shared memory and the smartcard reader, which are optional.
[[nodiscard]] QJsonObject withoutCards(const QJsonObject &document);
[[nodiscard]] QJsonObject withoutLinks(QJsonObject document);
/// Without what is new in format 14.
[[nodiscard]] QJsonObject withoutTemplates(const QJsonObject &document);
[[nodiscard]] QJsonObject withoutSpecialist(const QJsonObject &document);

/// Without what format 10 added.
[[nodiscard]] QJsonObject withoutComputer(const QJsonObject &document);
/// @p document as it was before processors and memory of format 9 that can change.
[[nodiscard]] QJsonObject withoutGrowth(const QJsonObject &document);

/// @p document as it was before the guest agents and the microphone of format 8.
[[nodiscard]] QJsonObject withoutAgents(const QJsonObject &document);

/// @p document as it was before the options of format 7.
[[nodiscard]] QJsonObject withoutOptions(QJsonObject document);

/// Writes a file and the folders above it. Fails the test when that is not possible.
void writeTestFile(const QString &path, const QByteArray &data);

/// A firmware description file as QEMU defines it, for split images in raw format.
[[nodiscard]] QJsonObject firmwareDescription(const QString &code, const QString &variables, const QStringList &machines, const QStringList &features);

/// The features that mark an image with Secure Boot and the usual keys.
[[nodiscard]] QStringList secureBootFeatures();

/// Fills @p folder with two invented UEFI images, one plain and one with Secure Boot and a
/// larger store. Their descriptions are in `system` below it.
void writeFirmware(const QString &folder);

} // namespace PlasmaVm::TestSupport
