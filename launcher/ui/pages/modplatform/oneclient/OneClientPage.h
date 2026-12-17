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

#include <QWidget>

#include "modplatform/oneclient/OneClientBundles.h"
#include "net/NetJob.h"
#include "ui/pages/BasePage.h"
#include "ui/widgets/ProgressWidget.h"

class NewInstanceDialog;
class QComboBox;
class QLabel;
class QListWidget;
class QListWidgetItem;
class QTextBrowser;

/** "OneClient" page of the new instance dialog: creates instances from Polyfrost's OneClient bundles. */
class OneClientPage : public QWidget, public BasePage {
    Q_OBJECT

   public:
    explicit OneClientPage(NewInstanceDialog* dialog, QWidget* parent = nullptr);
    ~OneClientPage() override = default;

    QString displayName() const override { return "OneClient"; }
    QIcon icon() const override { return QIcon::fromTheme("oneclient", QIcon::fromTheme("launcher")); }
    QString id() const override { return "oneclient"; }
    QString helpPage() const override { return {}; }
    void retranslate() override;

    void openedImpl() override;

   private:
    void loadCatalog();
    void onCatalogLoaded(const QByteArray& data);
    void onVersionChanged();
    void loadBundles(int versionIndex);
    void onBundlesDownloaded(int versionIndex);
    void onBundleItemChanged(QListWidgetItem* item);
    void updateDetails();
    void suggestCurrent();
    QList<OneClient::Bundle> checkedBundles() const;

    NewInstanceDialog* m_dialog = nullptr;

    QComboBox* m_channel = nullptr;
    QListWidget* m_versionList = nullptr;
    QListWidget* m_bundleList = nullptr;
    QTextBrowser* m_details = nullptr;
    QLabel* m_info = nullptr;
    ProgressWidget m_progress;

    QList<OneClient::GameVersion> m_versions;
    QList<OneClient::Bundle> m_bundles;  // bundles of the selected version, in the order of m_bundleList
    int m_loadedVersion = -1;
    bool m_catalogLoaded = false;

    NetJob::Ptr m_catalogJob;
    NetJob::Ptr m_bundleJob;
};
