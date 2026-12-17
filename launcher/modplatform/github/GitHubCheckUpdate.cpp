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

#include "GitHubCheckUpdate.h"

#include <QJsonArray>

#include <QJsonDocument>
#include <QJsonObject>
#include <algorithm>

#include "Application.h"
#include "ResourceDownloadTask.h"
#include "minecraft/mod/Resource.h"
#include "modplatform/helpers/GitHubHelpers.h"
#include "net/ApiRequest.h"
#include "net/NetJob.h"
#include "net/RawHeaderProxy.h"
#include "tasks/ConcurrentTask.h"

GitHubCheckUpdate::GitHubCheckUpdate(QList<Resource*>& resources,
                                     std::vector<Version>& mcVersions,
                                     QSet<ModLoaderType> loadersList,
                                     ResourceFolderModel* resourceModel,
                                     std::vector<ModPlatform::IndexedVersionType> releaseTypes)
    : CheckUpdateTask(resources, mcVersions, std::move(loadersList), resourceModel, std::move(releaseTypes))
{}

bool GitHubCheckUpdate::abort()
{
    if (m_job) {
        return m_job->abort();
    }
    return true;
}

void GitHubCheckUpdate::executeTask()
{
    setStatus(tr("Checking GitHub releases..."));

    auto job = makeShared<ConcurrentTask>("GitHubCheckUpdate", APPLICATION->settings()->get("NumberOfConcurrentTasks").toInt());
    for (auto* resource : m_resources) {
        const auto repo = resource->metadata()->projectId.toString();
        if (repo.isEmpty()) {
            emit checkFailed(resource, tr("The metadata of this resource does not name a GitHub repository."));
            continue;
        }

        auto netJob = makeShared<NetJob>(QString("GitHub releases of %1").arg(repo), APPLICATION->network());
        auto [action, response] =
            Net::ApiRequest::makeByteArray(QUrl(QString("https://api.github.com/repos/%1/releases?per_page=30").arg(repo)));
        action->addHeaderProxy(std::make_unique<Net::RawHeaderProxy>(QList<Net::HeaderPair>{
            { .headerName = "Accept", .headerValue = "application/vnd.github+json" },
            { .headerName = "X-GitHub-Api-Version", .headerValue = "2022-11-28" },
        }));
        netJob->addNetAction(action);
        // failures are reported together at the end of the update check, not with one dialog per resource
        netJob->setAskRetry(false);

        connect(netJob.get(), &NetJob::succeeded, this, [this, resource, response] { checkReleases(resource, *response); });
        connect(netJob.get(), &NetJob::failed, this, [this, resource, repo, action](const QString& reason) {
            QString message = tr("Could not get the releases of %1 from GitHub: %2").arg(repo, reason);
            if (const auto status = action->replyStatusCode(); status == 403 || status == 429) {
                message = tr("GitHub refused to list the releases of %1, most likely because of its limit of 60 requests an hour "
                             "without an account. Try again later.")
                              .arg(repo);
            }
            emit checkFailed(resource, message, QUrl(QString("https://github.com/%1/releases").arg(repo)));
        });
        job->addTask(netJob);
    }

    connect(job.get(), &Task::finished, this, [this] { emitSucceeded(); });
    connect(job.get(), &Task::progress, this, &GitHubCheckUpdate::setProgress);
    connect(job.get(), &Task::stepProgress, this, &GitHubCheckUpdate::propagateStepProgress);

    m_job = job;
    job->start();
}

void GitHubCheckUpdate::checkReleases(Resource* resource, const QByteArray& response)
{
    const auto metadata = resource->metadata();
    const auto repo = metadata->projectId.toString();
    const auto releasesUrl = QUrl(QString("https://github.com/%1/releases").arg(repo));

    QJsonParseError err;
    auto doc = QJsonDocument::fromJson(response, &err);
    if (err.error != QJsonParseError::NoError || !doc.isArray()) {
        qWarning() << "Error while parsing GitHub releases of" << repo << ":" << err.errorString();
        emit checkFailed(resource, tr("GitHub returned an invalid list of releases."), releasesUrl);
        return;
    }

    const auto mcVersion = m_gameVersions.empty() ? QString() : m_gameVersions.front().toString();
    auto loaders = m_loadersList;
    loaders.unite(metadata->loaders);

    auto releaseTypes = m_releaseTypes;
    if (metadata->githubPrereleases) {
        // GitHub only knows releases and pre-releases; pre-releases count as beta versions
        for (auto type : { ModPlatform::IndexedVersionType::Release, ModPlatform::IndexedVersionType::Beta }) {
            if (std::ranges::find(releaseTypes, type) == releaseTypes.end()) {
                releaseTypes.push_back(type);
            }
        }
    }
    const auto choice = ModPlatform::pickGitHubRelease(doc.array(), metadata->filename, mcVersion, loaders, releaseTypes);
    if (!choice) {
        emit checkFailed(resource, tr("No GitHub release of %1 contains a file that matches '%2'.").arg(repo, metadata->filename),
                         releasesUrl);
        return;
    }
    const auto& release = choice->release;
    const auto& asset = choice->asset;
    const auto tag = release.value("tag_name").toString();

    // the newest release with a matching file is the one we already have
    if (tag == metadata->fileId.toString() && resource->status() != ResourceStatus::NotInstalled) {
        return;
    }

    ModPlatform::IndexedVersion version;
    version.addonId = repo;
    version.fileId = tag;
    version.version = release.value("name").toString();
    if (version.version.isEmpty()) {
        version.version = tag;
    }
    version.versionNumber = tag;
    version.versionType = choice->versionType;
    version.mcVersion = metadata->mcVersions.isEmpty() && !mcVersion.isEmpty() ? QStringList{ mcVersion } : metadata->mcVersions;
    version.downloadUrl = ModPlatform::gitHubAssetDownloadUrl(asset);
    version.date = release.value("published_at").toString();
    version.fileName = asset.value("name").toString();
    version.loaders = metadata->loaders;
    version.changelog = release.value("body").toString();
    // GitHub publishes a "sha256:<hex>" digest for assets uploaded since mid 2025
    if (auto digest = asset.value("digest").toString(); digest.startsWith("sha256:")) {
        version.hashType = "sha256";
        version.hash = digest.mid(QString("sha256:").size());
    }

    auto pack = std::make_shared<ModPlatform::IndexedPack>();
    pack->name = resource->name();
    pack->slug = metadata->slug;
    pack->addonId = repo;
    pack->provider = ModPlatform::ResourceProvider::GITHUB;

    auto downloadTask = makeShared<ResourceDownloadTask>(pack, version, m_resourceModel, true, "update");

    QString oldVersion = metadata->versionNumber;
    if (oldVersion.isEmpty()) {
        oldVersion = resource->status() == ResourceStatus::NotInstalled ? tr("Not installed") : tr("Unknown");
    }
    m_updates.emplace_back(pack->name, metadata->hash, oldVersion, version.versionNumber, version.versionType, version.changelog,
                           ModPlatform::ResourceProvider::GITHUB, downloadTask, resource->enabled());
}
