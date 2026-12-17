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

#include <QJsonObject>
#include <QSet>
#include <QString>

#include "modplatform/ResourceAPI.h"

/**
 * GitHub as a place to download mods from: a "project" is a repository, its versions are its releases.
 * Searching takes a repository link (or "owner/name") to show just that repository, or words to search GitHub with.
 *
 * GitHub releases don't say which Minecraft version or mod loader they are for, so this API is made for one instance:
 * the jar picked from a release is the one whose name fits that instance best.
 */
class GitHubAPI : public ResourceAPI {
   public:
    GitHubAPI(QString mcVersion, QSet<ModLoaderType> loaders) : m_mcVersion(std::move(mcVersion)), m_loaders(std::move(loaders)) {}
    virtual ~GitHubAPI() = default;

    /** "owner/name" if the search text names a single repository (a link to it or "owner/name"), else empty. */
    static QString repoFromSearch(const QString& search);
    /** Reads a repository, as the GitHub API returns it, into a pack. */
    static ModPlatform::IndexedPack loadPack(const QJsonObject& repo);

    auto getSortingMethods() const -> QList<SortingMethod> override;
    bool supportsModLoader(ModLoaderType) const override { return true; }

    std::pair<Task::Ptr, QByteArray*> getProjects(QStringList addonIds) const override;

    Net::RPC::Spec<ModPlatform::IndexedPack> getProject(const QString& id) const override;
    Net::RPC::Spec<QList<ModPlatform::IndexedPack>> searchProjects(const SearchArgs& args) const override;

    auto getVersionsURL(const VersionSearchArgs& args) const -> std::optional<QString> override;
    auto getDependencyURL(const DependencySearchArgs&) const -> std::optional<QString> override { return std::nullopt; }

    Result<ModPlatform::IndexedVersion> loadIndexedPackVersion(QJsonObject& release, ModPlatform::ResourceType) const override;

    std::pair<Task::Ptr, QByteArray*> getModCategories() const override;
    QList<ModPlatform::Category> loadModCategories(const QByteArray&) const override { return {}; }

   protected:
    QString debugName() const override { return "GitHub"; }

   private:
    QString m_mcVersion;
    QSet<ModLoaderType> m_loaders;
};
