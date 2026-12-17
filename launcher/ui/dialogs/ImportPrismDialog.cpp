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

#include "ImportPrismDialog.h"

#include <QCheckBox>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QVBoxLayout>

#include "Application.h"
#include "BuildConfig.h"
#include "FileSystem.h"
#include "icons/IconList.h"
#include "minecraft/auth/AccountList.h"

ImportPrismDialog::ImportPrismDialog(QWidget* parent) : QDialog(parent)
{
    setWindowTitle(tr("Import from Prism Launcher"));
    resize(560, 520);

    auto* layout = new QVBoxLayout(this);

    auto* intro = new QLabel(tr("Copy instances from Prism Launcher into %1. Nothing in Prism Launcher is changed or removed.")
                                 .arg(BuildConfig.LAUNCHER_DISPLAYNAME),
                             this);
    intro->setWordWrap(true);
    layout->addWidget(intro);

    auto* pathRow = new QHBoxLayout();
    pathRow->addWidget(new QLabel(tr("Prism Launcher folder:"), this));
    m_pathEdit = new QLineEdit(PrismImport::defaultDataDir(), this);
    m_pathEdit->setPlaceholderText(tr("The folder with prismlauncher.cfg and the instances folder"));
    pathRow->addWidget(m_pathEdit, 1);
    auto* browse = new QPushButton(tr("Browse..."), this);
    pathRow->addWidget(browse);
    layout->addLayout(pathRow);

    m_statusLabel = new QLabel(this);
    m_statusLabel->setWordWrap(true);
    layout->addWidget(m_statusLabel);

    m_list = new QListWidget(this);
    layout->addWidget(m_list, 1);

    auto* selectRow = new QHBoxLayout();
    auto* all = new QPushButton(tr("Select All"), this);
    auto* none = new QPushButton(tr("Select None"), this);
    selectRow->addWidget(all);
    selectRow->addWidget(none);
    selectRow->addStretch();
    layout->addLayout(selectRow);

    m_accounts = new QCheckBox(tr("Also copy the Microsoft accounts"), this);
    layout->addWidget(m_accounts);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    m_okButton = buttons->button(QDialogButtonBox::Ok);
    m_okButton->setText(tr("Import"));
    layout->addWidget(buttons);

    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(browse, &QPushButton::clicked, this, [this] {
        auto dir = QFileDialog::getExistingDirectory(this, tr("Choose the Prism Launcher folder"), m_pathEdit->text());
        if (!dir.isEmpty()) {
            m_pathEdit->setText(QDir::toNativeSeparators(dir));
            loadFolder();
        }
    });
    connect(m_pathEdit, &QLineEdit::editingFinished, this, &ImportPrismDialog::loadFolder);
    auto setAll = [this](Qt::CheckState state) {
        for (int i = 0; i < m_list->count(); i++) {
            m_list->item(i)->setCheckState(state);
        }
    };
    connect(all, &QPushButton::clicked, this, [setAll] { setAll(Qt::Checked); });
    connect(none, &QPushButton::clicked, this, [setAll] { setAll(Qt::Unchecked); });
    connect(m_list, &QListWidget::itemChanged, this, &ImportPrismDialog::updateOkButton);
    connect(m_accounts, &QCheckBox::toggled, this, &ImportPrismDialog::updateOkButton);

    loadFolder();
}

void ImportPrismDialog::loadFolder()
{
    m_list->clear();
    m_instances.clear();

    const auto dir = dataDir();
    if (dir.isEmpty()) {
        m_statusLabel->setText(
            tr("Prism Launcher wasn't found in its usual place. Choose its folder with Browse "
               "(in Prism Launcher: Folders > Launcher Root)."));
    } else if (!PrismImport::isDataDir(dir)) {
        m_statusLabel->setText(tr("This folder doesn't look like the folder of Prism Launcher: it has no prismlauncher.cfg or instances."));
    } else {
        m_instances = PrismImport::listInstances(dir);
        for (const auto& entry : m_instances) {
            auto* item = new QListWidgetItem(entry.group.isEmpty() ? entry.name : tr("%1  (%2)").arg(entry.name, entry.group), m_list);
            item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
            item->setCheckState(Qt::Checked);
            item->setIcon(APPLICATION->icons()->getIcon(entry.iconKey));
            item->setToolTip(entry.path);
        }
        m_statusLabel->setText(m_instances.isEmpty() ? tr("Prism Launcher has no instances in this folder.")
                                                     : tr("Found %n instance(s). Untick the ones you don't want.", "", m_instances.size()));
    }

    // accounts are only copied into an empty list, so none of the accounts here are lost
    const bool haveAccounts = APPLICATION->accounts()->count() > 0;
    const bool sourceAccounts = !dir.isEmpty() && QFileInfo::exists(FS::PathCombine(dir, "accounts.json"));
    m_accounts->setEnabled(sourceAccounts && !haveAccounts);
    m_accounts->setChecked(sourceAccounts && !haveAccounts);
    m_accounts->setToolTip(haveAccounts ? tr("You already have accounts here. Add more in Accounts > Manage Accounts.") : QString());

    updateOkButton();
}

void ImportPrismDialog::updateOkButton()
{
    m_okButton->setEnabled(!selectedInstances().isEmpty() || importAccounts());
}

QString ImportPrismDialog::dataDir() const
{
    return QDir::cleanPath(QDir::fromNativeSeparators(m_pathEdit->text().trimmed()));
}

QList<PrismImport::InstanceEntry> ImportPrismDialog::selectedInstances() const
{
    QList<PrismImport::InstanceEntry> selected;
    for (int i = 0; i < m_list->count() && i < m_instances.size(); i++) {
        if (m_list->item(i)->checkState() == Qt::Checked) {
            selected << m_instances.at(i);
        }
    }
    return selected;
}

bool ImportPrismDialog::importAccounts() const
{
    return m_accounts->isEnabled() && m_accounts->isChecked();
}
