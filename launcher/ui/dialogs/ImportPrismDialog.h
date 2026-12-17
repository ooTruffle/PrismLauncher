// SPDX-License-Identifier: GPL-3.0-only
/*
 *  Prism Launcher - Minecraft Launcher
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, version 3.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#pragma once

#include <QDialog>
#include <QList>

#include "PrismImport.h"

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;

/** Lets the user pick which instances (and whether the accounts) to copy from Prism Launcher, PolyMC or MultiMC. */
class ImportPrismDialog : public QDialog {
    Q_OBJECT

   public:
    explicit ImportPrismDialog(QWidget* parent = nullptr);

    QString dataDir() const;
    PrismImport::Source source() const;
    QList<PrismImport::InstanceEntry> selectedInstances() const;
    bool importAccounts() const;

   private:
    void loadFolder();
    void sourceChanged();
    void updateOkButton();

    QComboBox* m_source;
    QLabel* m_pathLabel;
    QLineEdit* m_pathEdit;
    QLabel* m_statusLabel;
    QListWidget* m_list;
    QCheckBox* m_accounts;
    QPushButton* m_okButton;
    QList<PrismImport::InstanceEntry> m_instances;
};
