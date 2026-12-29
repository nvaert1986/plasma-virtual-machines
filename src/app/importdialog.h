// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "manage/vmimport.h"

#include <QDialog>
#include <QString>
#include <QStringList>

class KUrlRequester;
class QCheckBox;
class QLineEdit;
class QPushButton;

namespace PlasmaVm
{

class WrappedLabel;

/// Tells what an import takes over, and asks for the name and the location (COPY-7).
class ImportDialog : public QDialog
{
    Q_OBJECT

public:
    /// @p taken are the names of the present VMs, or of the present groups when the file has one.
    ImportDialog(QString file, const VmImport::Preview &preview, QStringList taken, const QString &location, QWidget *parent = nullptr);

    [[nodiscard]] VmImport::Request request() const;

private:
    void check();

    QString m_file;
    QStringList m_taken;
    bool m_isGroup;
    QLineEdit *m_name;
    QCheckBox *m_keepAddresses;
    KUrlRequester *m_location;
    WrappedLabel *m_problem;
    QPushButton *m_ok = nullptr;
};

} // namespace PlasmaVm
