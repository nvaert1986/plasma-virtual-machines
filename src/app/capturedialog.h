// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <QDialog>

class QLineEdit;

namespace PlasmaVm
{

class SizeEdit;

/// Asks where the traffic of a network card goes, and how large the file may get (NET-28, NET-29).
class CaptureDialog : public QDialog
{
    Q_OBJECT

public:
    /// @p file is what is proposed.
    CaptureDialog(const QString &nic, const QString &file, QWidget *parent = nullptr);

    [[nodiscard]] QString file() const;
    [[nodiscard]] qint64 maxBytes() const;

private:
    void chooseFile();

    QLineEdit *m_file;
    SizeEdit *m_size;
};

} // namespace PlasmaVm
