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

#include <QDir>
#include <QHash>
#include <QList>
#include <QString>

#include "tasks/Task.h"

class Resource;

/**
 * Writes GitHub metadata for mods that have none, using the GitHub repository named in their own metadata
 * (the "sources" link of fabric.mod.json, for instance). Each repository's releases are listed once, and the release
 * the installed file came from is found by its digest, its file name or its version.
 */
class GitHubEnsureMetadataTask : public Task {
    Q_OBJECT

   public:
    /** @param repos the resources to look up, each with the "owner/name" of its repository */
    GitHubEnsureMetadataTask(QHash<Resource*, QString> repos, const QDir& indexDir);

   public slots:
    bool abort() override;

   protected slots:
    void executeTask() override;

   signals:
    void metadataReady(Resource*);
    void metadataFailed(Resource*);

   private:
    void matchReleases(const QString& repo, const QByteArray& response);
    void failRepo(const QString& repo);

    QHash<Resource*, QString> m_repos;
    QDir m_indexDir;
    Task::Ptr m_job;
};
