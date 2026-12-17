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

#include "GitHubEnsureMetadataTask.h"

#include <QCryptographicHash>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>

#include "Application.h"
#include "minecraft/mod/MetadataHandler.h"
#include "minecraft/mod/Mod.h"
#include "modplatform/helpers/GitHubHelpers.h"
#include "net/ApiRequest.h"
#include "net/NetJob.h"
#include "net/RawHeaderProxy.h"
#include "settings/SettingsObject.h"
#include "tasks/ConcurrentTask.h"

namespace {
QString sha256Of(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!hash.addData(&file)) {
        return {};
    }
    return QString::fromLatin1(hash.result().toHex());
}
}  // namespace

GitHubEnsureMetadataTask::GitHubEnsureMetadataTask(QHash<Resource*, QString> repos, const QDir& indexDir)
    : m_repos(std::move(repos)), m_indexDir(indexDir)
{}

bool GitHubEnsureMetadataTask::abort()
{
    if (m_job) {
        return m_job->abort();
    }
    return true;
}

void GitHubEnsureMetadataTask::executeTask()
{
    setStatus(tr("Looking for mods on GitHub..."));

    QSet<QString> repos;
    for (const auto& repo : std::as_const(m_repos)) {
        repos.insert(repo);
    }
    if (repos.isEmpty()) {
        emitSucceeded();
        return;
    }

    auto job = makeShared<ConcurrentTask>("GitHubEnsureMetadata", APPLICATION->settings()->get("NumberOfConcurrentTasks").toInt());
    for (const auto& repo : std::as_const(repos)) {
        auto netJob = makeShared<NetJob>(QString("GitHub releases of %1").arg(repo), APPLICATION->network());
        auto [action, response] =
            Net::ApiRequest::makeByteArray(QUrl(QString("https://api.github.com/repos/%1/releases?per_page=100").arg(repo)));
        action->addHeaderProxy(std::make_unique<Net::RawHeaderProxy>(QList<Net::HeaderPair>{
            { .headerName = "Accept", .headerValue = "application/vnd.github+json" },
            { .headerName = "X-GitHub-Api-Version", .headerValue = "2022-11-28" },
        }));
        netJob->addNetAction(action);
        // a repository that can't be reached just leaves its mods to the other providers
        netJob->setAskRetry(false);

        connect(netJob.get(), &NetJob::succeeded, this, [this, repo, response] { matchReleases(repo, *response); });
        connect(netJob.get(), &NetJob::failed, this, [this, repo](const QString& reason) {
            qWarning() << "Could not list the GitHub releases of" << repo << ":" << reason;
            failRepo(repo);
        });
        job->addTask(netJob);
    }

    connect(job.get(), &Task::finished, this, [this] { emitSucceeded(); });
    connect(job.get(), &Task::progress, this, &GitHubEnsureMetadataTask::setProgress);
    connect(job.get(), &Task::stepProgress, this, &GitHubEnsureMetadataTask::propagateStepProgress);

    m_job = job;
    job->start();
}

void GitHubEnsureMetadataTask::failRepo(const QString& repo)
{
    for (auto it = m_repos.cbegin(); it != m_repos.cend(); ++it) {
        if (it.value() == repo) {
            emit metadataFailed(it.key());
        }
    }
}

void GitHubEnsureMetadataTask::matchReleases(const QString& repo, const QByteArray& response)
{
    QJsonParseError err;
    const auto doc = QJsonDocument::fromJson(response, &err);
    if (err.error != QJsonParseError::NoError || !doc.isArray()) {
        qWarning() << "Error while parsing GitHub releases of" << repo << ":" << err.errorString();
        failRepo(repo);
        return;
    }
    const auto releases = doc.array();

    for (auto it = m_repos.cbegin(); it != m_repos.cend(); ++it) {
        if (it.value() != repo) {
            continue;
        }
        auto* resource = it.key();
        const auto file = resource->fileinfo();
        const auto sha256 = sha256Of(file.absoluteFilePath());

        QString version;
        QString displayName = resource->name();
        QStringList mcVersions;
        QSet<ModLoaderType> loaders;
        if (const auto* mod = dynamic_cast<const Mod*>(resource)) {
            const auto& details = mod->details();
            version = details.version;
            if (!details.mcversion.isEmpty()) {
                mcVersions << details.mcversion;
            }
            if (details.loader.isValid()) {
                loaders << details.loader;
            }
        }

        const auto asset = ModPlatform::findInstalledGitHubRelease(releases, repo, file.fileName(), sha256, version);
        if (!asset ||
            !ModPlatform::writeGitHubMetadata(m_indexDir, *asset, displayName, file.fileName(), "sha256", sha256, mcVersions, loaders)) {
            qDebug() << "No GitHub release of" << repo << "matches" << file.fileName();
            emit metadataFailed(resource);
            continue;
        }

        auto metadata = Metadata::get(m_indexDir, ModPlatform::slugFromFileName(file.fileName()));
        if (!metadata.isValid()) {
            emit metadataFailed(resource);
            continue;
        }
        resource->setMetadata(metadata);
        emit metadataReady(resource);
    }
}
