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

#include <QHash>
#include <QJsonArray>
#include <QList>
#include <QStringList>
#include <QWidget>

#include <memory>

#include "InstanceTask.h"
#include "OneClientBundles.h"

class MinecraftInstance;
class Resource;

namespace OneClient {

/**
 * Creates a Prism instance that mirrors a OneClient instance: the Minecraft version and loader of the bundles,
 * their override files, and their mods. Mods from the Modrinth CDN get Modrinth metadata,
 * mods from GitHub releases get GitHub metadata, so both can be updated from the launcher.
 */
class InstanceCreationTask final : public InstanceTask {
    Q_OBJECT

   public:
    InstanceCreationTask(GameVersion version, QList<Bundle> bundles, QWidget* parent);
    ~InstanceCreationTask() override;

    bool abort() override;

   protected:
    void executeTask() override;

   private:
    struct File {
        QString path;  // relative to the game directory
        QString sha1;
        QString sha512;
        QStringList downloads;
        bool disabled = false;
    };

    bool collectFiles();
    bool extractOverrides();
    void fetchOrnitheSetup();
    void fetchOrnitheIntermediary();
    void fetchOrnitheLibraries();
    void fetchOrnitheProfile();
    void createInstance();
    bool writeOrnithePatches();
    bool writeJavaRequirement();
    void downloadMods();
    void writeMetadata();
    void finish();

    GameVersion m_version;
    QList<Bundle> m_bundles;
    QWidget* m_parent = nullptr;

    QString m_mcVersion;
    QString m_loader;  // normalized loader name
    QString m_loaderVersion;
    QList<File> m_files;

    // Ornithe setup, see https://github.com/OrnitheMC/ornithe-installer-rs (src/actions/prism_pack.rs)
    int m_ornitheGeneration = 2;
    QString m_intermediaryMaven;  // "net.ornithemc:calamus-intermediary-gen2"
    QString m_intermediaryVersion;
    QJsonArray m_ornitheLibraries;
    QJsonArray m_ornitheJvmArgs;

    std::unique_ptr<MinecraftInstance> m_instance;
    QList<Resource*> m_modrinthResources;
    QList<Resource*> m_githubResources;
    QHash<Resource*, QString> m_githubRepos;
    Task::Ptr m_task;
};

}  // namespace OneClient
