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

#include "GitHubAPI.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QUrlQuery>

#include "Application.h"
#include "modplatform/helpers/GitHubHelpers.h"
#include "net/NetJob.h"

namespace {
const QString s_api = "https://api.github.com";

Result<QJsonDocument> parseJson(const QByteArray& response)
{
    QJsonParseError err;
    auto doc = QJsonDocument::fromJson(response, &err);
    if (err.error != QJsonParseError::NoError) {
        return std::unexpected(QObject::tr("GitHub returned invalid data: %1").arg(err.errorString()));
    }
    return doc;
}
}  // namespace

QString GitHubAPI::repoFromSearch(const QString& search)
{
    const auto text = search.trimmed();
    if (auto repo = ModPlatform::gitHubRepoFromUrl(text); !repo.isEmpty()) {
        return repo;
    }
    // "github.com/owner/name" without the scheme
    if (text.startsWith("github.com/", Qt::CaseInsensitive) || text.startsWith("www.github.com/", Qt::CaseInsensitive)) {
        return ModPlatform::gitHubRepoFromUrl("https://" + text);
    }
    static const QRegularExpression s_ownerName("^[A-Za-z0-9](?:[A-Za-z0-9-]{0,38})/[A-Za-z0-9._-]{1,100}$");
    if (s_ownerName.match(text).hasMatch()) {
        auto repo = text;
        if (repo.endsWith(".git")) {
            repo.chop(4);
        }
        return repo;
    }
    return {};
}

ModPlatform::IndexedPack GitHubAPI::loadPack(const QJsonObject& repo)
{
    ModPlatform::IndexedPack pack;
    const auto owner = repo.value("owner").toObject();
    pack.addonId = repo.value("full_name").toString();
    pack.provider = ModPlatform::ResourceProvider::GITHUB;
    pack.name = repo.value("name").toString();
    pack.slug = ModPlatform::slugFromFileName(pack.name + ".jar");
    pack.description = repo.value("description").toString();
    pack.authors = { { .name = owner.value("login").toString(), .url = owner.value("html_url").toString() } };
    pack.logoUrl = owner.value("avatar_url").toString();
    pack.logoName = "github-" + owner.value("login").toString() + ".png";
    pack.websiteUrl = repo.value("html_url").toString();
    pack.resourceType = ModPlatform::ResourceType::Mod;
    pack.extraDataLoaded = true;
    pack.extraData.sourceUrl = pack.websiteUrl;
    pack.extraData.issuesUrl = pack.websiteUrl + "/issues";
    pack.extraData.body = pack.description;
    return pack;
}

auto GitHubAPI::getSortingMethods() const -> QList<SortingMethod>
{
    return {
        { 0, "", QObject::tr("Best Match") },
        { 1, "stars", QObject::tr("Stars") },
        { 2, "updated", QObject::tr("Recently Updated") },
    };
}

std::pair<Task::Ptr, QByteArray*> GitHubAPI::getProjects(QStringList) const
{
    // only used to look up several projects at once for other providers; GitHub has no such request
    static QByteArray s_none = "[]";
    return { makeShared<NetJob>("GitHub::GetProjects", APPLICATION->network()), &s_none };
}

std::pair<Task::Ptr, QByteArray*> GitHubAPI::getModCategories() const
{
    static QByteArray s_none;
    return { makeShared<NetJob>("GitHub::Categories", APPLICATION->network()), &s_none };
}

Net::RPC::Spec<ModPlatform::IndexedPack> GitHubAPI::getProject(const QString& id) const
{
    return { { .url = QUrl(QString("%1/repos/%2").arg(s_api, id)) }, [](const QByteArray& response) -> Result<ModPlatform::IndexedPack> {
                TRY_INTO(auto doc, parseJson(response))
                return loadPack(doc.object());
            } };
}

Net::RPC::Spec<QList<ModPlatform::IndexedPack>> GitHubAPI::searchProjects(const SearchArgs& args) const
{
    const auto search = args.search.value_or(QString()).trimmed();

    // a link to a repository (or "owner/name") shows that repository alone
    if (auto repo = repoFromSearch(search); !repo.isEmpty()) {
        if (args.offset > 0) {  // nothing past the first "page"
            return { { .url = QUrl(QString("%1/repos/%2").arg(s_api, repo)) },
                     [](const QByteArray&) -> Result<QList<ModPlatform::IndexedPack>> { return QList<ModPlatform::IndexedPack>{}; } };
        }
        return { { .url = QUrl(QString("%1/repos/%2").arg(s_api, repo)) },
                 [](const QByteArray& response) -> Result<QList<ModPlatform::IndexedPack>> {
                     TRY_INTO(auto doc, parseJson(response))
                     return QList<ModPlatform::IndexedPack>{ loadPack(doc.object()) };
                 } };
    }

    QUrlQuery query;
    query.addQueryItem("q", search.isEmpty() ? "topic:minecraft-mod" : search + " fork:false");
    if (args.sorting && !args.sorting->name.isEmpty()) {
        query.addQueryItem("sort", args.sorting->name);
        query.addQueryItem("order", "desc");
    }
    query.addQueryItem("per_page", QString::number(SearchPageSize));
    query.addQueryItem("page", QString::number(args.offset / SearchPageSize + 1));
    QUrl url(s_api + "/search/repositories");
    url.setQuery(query);

    return { { .url = url }, [](const QByteArray& response) -> Result<QList<ModPlatform::IndexedPack>> {
                TRY_INTO(auto doc, parseJson(response))
                QList<ModPlatform::IndexedPack> packs;
                for (const auto& item : doc.object().value("items").toArray()) {
                    packs << loadPack(item.toObject());
                }
                return packs;
            } };
}

auto GitHubAPI::getVersionsURL(const VersionSearchArgs& args) const -> std::optional<QString>
{
    return QString("%1/repos/%2/releases?per_page=100").arg(s_api, args.pack->addonId.toString());
}

Result<ModPlatform::IndexedVersion> GitHubAPI::loadIndexedPackVersion(QJsonObject& release, ModPlatform::ResourceType) const
{
    if (release.value("draft").toBool()) {
        return std::unexpected(QString("draft release"));
    }
    const auto assets = release.value("assets").toArray();
    const auto index = ModPlatform::pickGitHubInstallAsset(assets, m_mcVersion, m_loaders);
    if (index < 0) {
        return std::unexpected(QString("release %1 has no jar for this instance").arg(release.value("tag_name").toString()));
    }
    const auto asset = assets[index].toObject();
    const auto tag = release.value("tag_name").toString();

    ModPlatform::IndexedVersion version;
    version.fileId = tag;
    version.version = release.value("name").toString();
    if (version.version.isEmpty()) {
        version.version = tag;
    }
    version.versionNumber = tag;
    version.versionType =
        release.value("prerelease").toBool() ? ModPlatform::IndexedVersionType::Beta : ModPlatform::IndexedVersionType::Release;
    // releases don't say which Minecraft version they are for: the jar was picked for this instance's
    if (!m_mcVersion.isEmpty()) {
        version.mcVersion = { m_mcVersion };
    }
    const auto named = ModPlatform::gitHubLoadersInName(asset.value("name").toString());
    version.loaders = named.isEmpty() ? m_loaders : (named & m_loaders);
    version.downloadUrl = ModPlatform::gitHubAssetDownloadUrl(asset);
    version.date = release.value("published_at").toString();
    version.fileName = asset.value("name").toString();
    version.changelog = release.value("body").toString();
    if (const auto digest = asset.value("digest").toString(); digest.startsWith("sha256:")) {
        version.hashType = "sha256";
        version.hash = digest.mid(QString("sha256:").size());
    }
    return version;
}
