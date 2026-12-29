// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "config/vmconfig.h"
#include "util/result.h"

#include <QList>
#include <QString>
#include <QStringList>

#include <optional>

#include <functional>

namespace PlasmaVm
{

/// One VM folder found through the registry.
struct KnownVm {
    QString folder;
    /// Present when `vm.json` could be read and is valid.
    std::optional<VmConfig> config;
    /// Present when it could not; the folder is still listed (REG-4).
    std::optional<Error> error;
    /// Another known folder carries the same UUID (CFG-4).
    bool duplicateUuid = false;
    /// Another known folder carries the same name, ignoring case.
    bool duplicateName = false;

    [[nodiscard]] bool usable() const
    {
        return config.has_value() && !duplicateUuid && !duplicateName;
    }

    /// The configuration of a VM that is known to be readable, for example because it came
    /// from a lookup that refuses unreadable ones. Calling this without one is a bug.
    [[nodiscard]] const VmConfig &validConfig() const
    {
        Q_ASSERT(config.has_value());
        return *config; // NOLINT(bugprone-unchecked-optional-access)
    }
};

/// A VM location that could not be scanned.
struct LocationProblem {
    QString location;
    QString message;
};

struct Discovery {
    QList<KnownVm> vms;
    QList<LocationProblem> problems;
};

/// The per-user list of VM locations and individually registered VM folders.
class Registry
{
public:
    /// Default file: `registry.json` in the application's configuration directory.
    [[nodiscard]] static QString defaultFilePath();

    /// Loads the registry. A missing file yields the default registry (one location,
    /// `~/VM`), which is not written until something changes.
    [[nodiscard]] static Result<Registry> load(const QString &filePath = defaultFilePath());

    /// Parses registry content; separate from load() so it can be tested and fuzzed.
    [[nodiscard]] static Result<Registry> fromJson(const QByteArray &data, const QString &filePath);

    [[nodiscard]] QByteArray toJson() const;
    [[nodiscard]] Status save() const;
    /// Changes the default file: loads it, calls @p edit and saves it, so that nothing gets lost that another
    /// program wrote meanwhile.
    [[nodiscard]] static Status change(const std::function<Status(Registry &)> &edit);

    [[nodiscard]] QStringList locations() const;
    [[nodiscard]] QStringList folders() const;

    [[nodiscard]] Status addLocation(const QString &path);
    [[nodiscard]] Status removeLocation(const QString &path);
    [[nodiscard]] Status registerFolder(const QString &path);
    [[nodiscard]] Status unregisterFolder(const QString &path);

    /// Finds all known VMs (REG-3) and marks duplicates.
    [[nodiscard]] Discovery discover() const;

private:
    QString m_filePath;
    QStringList m_locations;
    QStringList m_folders;
};

/// Largest registry file that is accepted.
inline constexpr qint64 MaxRegistryBytes = 1024LL * 1024;

} // namespace PlasmaVm
