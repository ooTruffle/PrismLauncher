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

#include "GitHubHelpers.h"

#include <QFile>
#include <QFileInfo>

#include <algorithm>

#if defined(Q_OS_MACOS) || defined(Q_OS_LINUX)
#include <sys/xattr.h>
#endif
#include <QJsonObject>
#include <QRegularExpression>

#include "Application.h"
#include "DesktopServices.h"
#include "modplatform/ModIndex.h"

namespace ModPlatform {

bool isGitHubUrl(const QUrl& url)
{
    const auto host = url.host().toLower();
    return host == "github.com" || host.endsWith(".github.com") || host.endsWith(".githubusercontent.com");
}

std::optional<GitHubReleaseAsset> parseGitHubReleaseUrl(const QUrl& url)
{
    if (url.host().toLower() != "github.com") {
        return std::nullopt;
    }
    // /<owner>/<repo>/releases/download/<tag>/<asset>
    const auto segments = url.path(QUrl::FullyDecoded).split('/', Qt::SkipEmptyParts);
    if (segments.size() != 6 || segments[2] != "releases" || segments[3] != "download") {
        return std::nullopt;
    }
    return GitHubReleaseAsset{ .repo = segments[0] + '/' + segments[1], .tag = segments[4], .assetName = segments[5] };
}

QString slugFromFileName(const QString& fileName)
{
    auto base = QFileInfo(fileName).completeBaseName().toLower();
    if (base.endsWith(".jar")) {  // "mod.jar.disabled"
        base.chop(4);
    }
    static const QRegularExpression s_nonSlugChars("[^a-z0-9]+");
    base.replace(s_nonSlugChars, "-");
    while (base.startsWith('-')) {
        base.remove(0, 1);
    }
    while (base.endsWith('-')) {
        base.chop(1);
    }
    return base.isEmpty() ? QStringLiteral("github-resource") : base;
}

bool writeGitHubMetadata(const QDir& indexDir,
                         const GitHubReleaseAsset& asset,
                         const QString& displayName,
                         const QString& fileName,
                         const QString& hashFormat,
                         const QString& hash,
                         const QStringList& mcVersions,
                         const QSet<ModLoaderType>& loaders)
{
    if (asset.repo.isEmpty() || asset.tag.isEmpty()) {
        return false;
    }
    Packwiz::V1::Mod mod;
    mod.slug = slugFromFileName(fileName);
    mod.name = displayName.isEmpty() ? QFileInfo(fileName).completeBaseName() : displayName;
    mod.filename = fileName;
    mod.side = SideType::ClientSide;
    mod.loaders = loaders;
    mod.mcVersions = mcVersions;
    mod.releaseType = IndexedVersionType(IndexedVersionType::Release);
    mod.mode = "url";
    mod.url = QUrl(QString("https://github.com/%1/releases/download/%2/%3").arg(asset.repo, asset.tag, asset.assetName));
    mod.hashFormat = hashFormat;
    mod.hash = hash;
    mod.provider = ResourceProvider::GITHUB;
    mod.projectId = asset.repo;
    mod.fileId = asset.tag;
    mod.versionNumber = asset.tag;
    mod.lockUpdate = false;
    Packwiz::V1::updateModIndex(indexDir, mod);
    return true;
}

namespace {
// "OneConfig-1.8.9-fabric-1.0.0-alpha.12.jar" -> "oneconfig fabric alpha"
QString fileNameTemplate(const QString& fileName)
{
    static const QRegularExpression s_separators("[-_+. ]+");
    QStringList kept;
    const auto tokens = QFileInfo(fileName).completeBaseName().toLower().split(s_separators, Qt::SkipEmptyParts);
    for (const auto& token : tokens) {
        bool hasDigit = std::ranges::any_of(token, [](QChar c) { return c.isDigit(); });
        if (!hasDigit && token != "v" && token != "mc") {
            kept << token;
        }
    }
    return kept.join(' ');
}

// "mod-1.8.9.jar" contains 1.8.9, "mod-1.8.95.jar" and "mod-11.8.9.jar" don't
bool containsMcVersion(const QString& name, const QString& mcVersion)
{
    const QRegularExpression re(QString("(^|[^0-9.])%1($|[^0-9])").arg(QRegularExpression::escape(mcVersion)));
    return re.match(name).hasMatch();
}

bool isSecondaryArtifact(const QString& name)
{
    static const QRegularExpression s_secondary("[-_.](sources|source|dev|javadoc|api|slim|shadow|all)([-_.]|$)",
                                                QRegularExpression::CaseInsensitiveOption);
    return s_secondary.match(QFileInfo(name).completeBaseName()).hasMatch();
}
}  // namespace

QSet<ModLoaderType> gitHubLoadersInName(const QString& fileName)
{
    auto name = fileName.toLower();
    QSet<ModLoaderType> loaders;
    if (name.contains("neoforge")) {
        loaders << ModLoaderType::NeoForge;
        name.remove("neoforge");
    }
    if (name.contains("forge")) {
        loaders << ModLoaderType::Forge;
    }
    if (name.contains("fabric")) {
        loaders << ModLoaderType::Fabric;
    }
    if (name.contains("quilt")) {
        loaders << ModLoaderType::Quilt;
    }
    return loaders;
}

int pickGitHubInstallAsset(const QJsonArray& assets, const QString& mcVersion, const QSet<ModLoaderType>& loaders)
{
    QList<int> candidates;
    for (int i = 0; i < assets.size(); i++) {
        const auto name = assets[i].toObject().value("name").toString();
        if (QFileInfo(name).suffix().toLower() == "jar" && !isSecondaryArtifact(name)) {
            candidates << i;
        }
    }
    auto filter = [&assets](const QList<int>& from, auto&& pred) {
        QList<int> out;
        for (auto i : from) {
            if (pred(assets[i].toObject().value("name").toString())) {
                out << i;
            }
        }
        return out;
    };

    // jars named for another mod loader can't be used; jars naming none could be for any
    candidates = filter(candidates, [&loaders](const QString& n) {
        const auto named = gitHubLoadersInName(n);
        return named.isEmpty() || loaders.isEmpty() || named.intersects(loaders);
    });
    if (candidates.isEmpty()) {
        return -1;
    }
    if (!mcVersion.isEmpty()) {
        if (auto forVersion = filter(candidates, [&mcVersion](const QString& n) { return containsMcVersion(n, mcVersion); });
            !forVersion.isEmpty()) {
            candidates = forVersion;
        }
    }
    if (auto forLoader = filter(candidates, [&loaders](const QString& n) { return gitHubLoadersInName(n).intersects(loaders); });
        !forLoader.isEmpty()) {
        candidates = forLoader;
    }
    // the plainest name is the most likely to be the mod itself
    return *std::ranges::min_element(candidates, [&assets](int a, int b) {
        return assets[a].toObject().value("name").toString().size() < assets[b].toObject().value("name").toString().size();
    });
}

int pickGitHubReleaseAsset(const QJsonArray& assets,
                           const QString& currentFileName,
                           const QString& mcVersion,
                           const QSet<ModLoaderType>& loaders)
{
    auto current = currentFileName;
    if (current.endsWith(".disabled")) {
        current.chop(QString(".disabled").size());
    }
    const auto suffix = QFileInfo(current).suffix().toLower();
    const bool currentIsSecondary = isSecondaryArtifact(current);
    const auto currentTemplate = fileNameTemplate(current);
    // a file named after its Minecraft version must only be replaced by a file for the same version
    const bool versionInName = !mcVersion.isEmpty() && containsMcVersion(current, mcVersion);

    QList<int> candidates;
    for (int i = 0; i < assets.size(); i++) {
        const auto name = assets[i].toObject().value("name").toString();
        if (QFileInfo(name).suffix().toLower() != suffix) {
            continue;
        }
        if (!currentIsSecondary && isSecondaryArtifact(name)) {
            continue;
        }
        if (versionInName && !containsMcVersion(name, mcVersion)) {
            continue;
        }
        // the exact same file name (e.g. assets that don't carry a version) is always the best match
        if (name == current) {
            return i;
        }
        candidates << i;
    }
    if (candidates.isEmpty()) {
        return -1;
    }

    auto narrow = [&assets](const QList<int>& from, auto&& pred) {
        QList<int> out;
        for (auto i : from) {
            if (pred(assets[i].toObject().value("name").toString())) {
                out << i;
            }
        }
        return out.isEmpty() ? from : out;
    };

    // same name once the version numbers are stripped
    auto byTemplate = narrow(candidates, [&currentTemplate](const QString& n) { return fileNameTemplate(n) == currentTemplate; });
    if (byTemplate.size() == 1) {
        return byTemplate.first();
    }
    // made for the same Minecraft version
    auto byVersion =
        mcVersion.isEmpty() ? byTemplate : narrow(byTemplate, [&mcVersion](const QString& n) { return n.contains(mcVersion); });
    if (byVersion.size() == 1) {
        return byVersion.first();
    }
    // made for one of our mod loaders
    auto byLoader = narrow(byVersion, [&loaders](const QString& n) {
        for (const auto& loader : loaders) {
            if (n.contains(loader.toString(), Qt::CaseInsensitive)) {
                return true;
            }
        }
        return false;
    });
    if (byLoader.size() == 1) {
        return byLoader.first();
    }
    return -1;
}

std::optional<GitHubReleaseChoice> pickGitHubRelease(const QJsonArray& releases,
                                                     const QString& currentFileName,
                                                     const QString& mcVersion,
                                                     const QSet<ModLoaderType>& loaders,
                                                     const std::vector<IndexedVersionType>& releaseTypes)
{
    for (const auto& releaseValue : releases) {
        const auto release = releaseValue.toObject();
        if (release.value("draft").toBool()) {
            continue;
        }
        const auto versionType =
            IndexedVersionType(release.value("prerelease").toBool() ? IndexedVersionType::Beta : IndexedVersionType::Release);
        if (!releaseTypes.empty() && std::ranges::find(releaseTypes, versionType) == releaseTypes.end()) {
            continue;
        }
        const auto assets = release.value("assets").toArray();
        const auto index = pickGitHubReleaseAsset(assets, currentFileName, mcVersion, loaders);
        if (index < 0) {
            continue;  // this release doesn't ship a file we recognize, try an older one
        }
        return GitHubReleaseChoice{ .release = release, .asset = assets[index].toObject(), .versionType = versionType };
    }
    return std::nullopt;
}

QString gitHubRepoFromUrl(const QString& url)
{
    const QUrl parsed(url.trimmed());
    if (!parsed.isValid() || !parsed.scheme().startsWith("http")) {
        return {};
    }
    const auto host = parsed.host().toLower();
    if (host != "github.com" && host != "www.github.com") {
        return {};
    }
    const auto parts = parsed.path().split('/', Qt::SkipEmptyParts);
    if (parts.size() < 2) {
        return {};
    }
    // first path parts that are pages of GitHub itself, not users or organizations
    static const QStringList s_reserved = { "orgs",          "sponsors", "settings", "topics",     "features", "marketplace",
                                            "apps",          "about",    "login",    "search",     "explore",  "collections",
                                            "notifications", "pulls",    "issues",   "codespaces", "users" };
    static const QRegularExpression s_owner("^[A-Za-z0-9](?:[A-Za-z0-9-]*[A-Za-z0-9])?$");
    static const QRegularExpression s_name("^[A-Za-z0-9._-]+$");
    const auto& owner = parts.at(0);
    auto name = parts.at(1);
    if (name.endsWith(".git", Qt::CaseInsensitive)) {
        name.chop(4);
    }
    if (s_reserved.contains(owner.toLower()) || !s_owner.match(owner).hasMatch() || !s_name.match(name).hasMatch() || name == "." ||
        name == "..") {
        return {};
    }
    return owner + '/' + name;
}

QString gitHubRepoOfMod(const QString& sourceUrl, const QString& homeUrl, const QString& issueTracker)
{
    for (const auto& url : { sourceUrl, homeUrl, issueTracker }) {
        if (auto repo = gitHubRepoFromUrl(url); !repo.isEmpty()) {
            return repo;
        }
    }
    return {};
}

std::optional<GitHubReleaseAsset> findInstalledGitHubRelease(const QJsonArray& releases,
                                                             const QString& repo,
                                                             const QString& fileName,
                                                             const QString& sha256,
                                                             const QString& version)
{
    auto installedName = fileName;
    if (installedName.endsWith(".disabled")) {
        installedName.chop(QString(".disabled").size());
    }
    const auto digest = sha256.isEmpty() ? QString() : "sha256:" + sha256.toLower();

    // the exact file: same digest, or same name
    for (const auto& releaseValue : releases) {
        const auto release = releaseValue.toObject();
        if (release.value("draft").toBool()) {
            continue;
        }
        for (const auto& assetValue : release.value("assets").toArray()) {
            const auto asset = assetValue.toObject();
            const auto name = asset.value("name").toString();
            if ((!digest.isEmpty() && asset.value("digest").toString().toLower() == digest) || name == installedName) {
                return GitHubReleaseAsset{ repo, release.value("tag_name").toString(), name };
            }
        }
    }

    // a release named after the installed version, with a file like the installed one
    if (version.isEmpty()) {
        return std::nullopt;
    }
    for (const auto& releaseValue : releases) {
        const auto release = releaseValue.toObject();
        if (release.value("draft").toBool()) {
            continue;
        }
        const auto tag = release.value("tag_name").toString();
        if (!containsMcVersion(tag, version) && !containsMcVersion(release.value("name").toString(), version)) {
            continue;
        }
        const auto assets = release.value("assets").toArray();
        const int index = pickGitHubReleaseAsset(assets, installedName, {}, {});
        if (index >= 0) {
            return GitHubReleaseAsset{ repo, tag, assets.at(index).toObject().value("name").toString() };
        }
    }
    return std::nullopt;
}

QStringList urlsFromZoneIdentifier(const QString& content)
{
    QString host;
    QString referrer;
    for (auto line : content.split('\n')) {
        line = line.trimmed();
        if (line.startsWith("HostUrl=", Qt::CaseInsensitive)) {
            host = line.mid(QString("HostUrl=").size());
        } else if (line.startsWith("ReferrerUrl=", Qt::CaseInsensitive)) {
            referrer = line.mid(QString("ReferrerUrl=").size());
        }
    }
    QStringList urls;
    for (const auto& url : { host, referrer }) {
        if (!url.isEmpty() && url != "about:internet") {
            urls << url;
        }
    }
    return urls;
}

QStringList urlsInBytes(const QByteArray& data)
{
    static const QRegularExpression s_url("https?://[\\x21-\\x7e]+");
    QStringList urls;
    auto it = s_url.globalMatch(QString::fromLatin1(data));
    while (it.hasNext()) {
        urls << it.next().captured();
    }
    return urls;
}

QStringList downloadUrlsOfFile(const QString& path)
{
#if defined(Q_OS_WIN)
    // the "Mark of the Web" browsers leave on downloads, in an alternate data stream of the file
    QFile zone(path + ":Zone.Identifier");
    if (!zone.open(QIODevice::ReadOnly)) {
        return {};
    }
    return urlsFromZoneIdentifier(QString::fromUtf8(zone.readAll()));
#elif defined(Q_OS_MACOS) || defined(Q_OS_LINUX)
    auto read = [&path](const char* name) -> QByteArray {
        const auto native = QFile::encodeName(path);
        QByteArray value(64 * 1024, Qt::Uninitialized);
#if defined(Q_OS_MACOS)
        auto size = getxattr(native.constData(), name, value.data(), value.size(), 0, 0);
#else
        auto size = getxattr(native.constData(), name, value.data(), value.size());
#endif
        if (size <= 0) {
            return {};
        }
        value.truncate(size);
        return value;
    };
#if defined(Q_OS_MACOS)
    return urlsInBytes(read("com.apple.metadata:kMDItemWhereFroms"));
#else
    QStringList urls;
    for (const auto* name : { "user.xdg.origin.url", "user.xdg.referrer.url" }) {
        if (auto value = QString::fromUtf8(read(name)).trimmed(); !value.isEmpty()) {
            urls << value;
        }
    }
    return urls;
#endif
#else
    Q_UNUSED(path)
    return {};
#endif
}

QString gitHubRepoFromDownloadUrls(const QStringList& urls)
{
    // a release download link names the repository; failing that, the page it was downloaded from might
    for (const auto& url : urls) {
        if (auto asset = parseGitHubReleaseUrl(QUrl(url))) {
            return asset->repo;
        }
    }
    for (const auto& url : urls) {
        if (auto repo = gitHubRepoFromUrl(url); !repo.isEmpty()) {
            return repo;
        }
    }
    return {};
}

QString gitHubRepoOfDownloadedFile(const QString& path)
{
    return gitHubRepoFromDownloadUrls(downloadUrlsOfFile(path));
}

QString gitHubAssetDownloadUrl(const QJsonObject& asset)
{
    const auto apiUrl = asset.value("url").toString();
    if (auto* app = APPLICATION_DYN; app && !app->getGitHubToken().isEmpty() && !apiUrl.isEmpty()) {
        return apiUrl;
    }
    return asset.value("browser_download_url").toString();
}

bool openGitHubReleasesPage(const Packwiz::V1::Mod* metadata)
{
    if (!metadata || metadata->provider != ResourceProvider::GITHUB) {
        return false;
    }
    DesktopServices::openUrl(QUrl(QString("https://github.com/%1/releases").arg(metadata->projectId.toString())));
    return true;
}

}  // namespace ModPlatform
