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

#include "modplatform/CheckUpdateTask.h"

/**
 * Checks resources whose metadata uses the GitHub provider for updates,
 * by looking at the releases of their repository.
 */
class GitHubCheckUpdate : public CheckUpdateTask {
    Q_OBJECT

   public:
    GitHubCheckUpdate(QList<Resource*>& resources,
                      std::vector<Version>& mcVersions,
                      QSet<ModLoaderType> loadersList,
                      ResourceFolderModel* resourceModel,
                      std::vector<ModPlatform::IndexedVersionType> releaseTypes = {});

   public slots:
    bool abort() override;

   protected slots:
    void executeTask() override;

   private:
    void checkReleases(Resource* resource, const QByteArray& response);

    Task::Ptr m_job = nullptr;
};
