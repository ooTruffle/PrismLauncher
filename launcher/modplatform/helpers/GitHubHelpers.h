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
#include <QJsonArray>
#include <QJsonObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QUrl>

#include <optional>
#include <vector>

#include "minecraft/ModLoaderType.h"
#include "modplatform/ModIndex.h"
#include "modplatform/packwiz/Packwiz.h"

namespace ModPlatform {

/** A file published as an asset of a GitHub release. */
struct GitHubReleaseAsset {
    QString repo;       // "owner/name"
    QString tag;        // release tag
    QString assetName;  // file name of the asset
};

/**
 * Parses a GitHub release download link of the form
 * https://github.com/<owner>/<repo>/releases/download/<tag>/<asset>.
 * Returns nothing for any other URL (raw files, archives of a branch, ...), since those can't be tracked for updates.
 */
std::optional<GitHubReleaseAsset> parseGitHubReleaseUrl(const QUrl& url);

/** True if the URL points to github.com or one of its download hosts. */
bool isGitHubUrl(const QUrl& url);

/** Builds a packwiz-style slug from a file name, e.g. "Some_Mod-1.2.jar" -> "some-mod-1-2". */
QString slugFromFileName(const QString& fileName);

/**
 * Writes GitHub metadata (.index/<slug>.pw.toml) for a resource downloaded from a GitHub release,
 * so it can later be checked for updates through the GitHub releases API.
 */
bool writeGitHubMetadata(const QDir& indexDir,
                         const GitHubReleaseAsset& asset,
                         const QString& displayName,
                         const QString& fileName,
                         const QString& hashFormat,
                         const QString& hash,
                         const QStringList& mcVersions,
                         const QSet<ModLoaderType>& loaders);

/**
 * Picks the asset of a release that most likely replaces the currently installed file.
 * Returns the index of the asset in the array, or -1 if no single asset could be chosen.
 */
int pickGitHubReleaseAsset(const QJsonArray& assets,
                           const QString& currentFileName,
                           const QString& mcVersion,
                           const QSet<ModLoaderType>& loaders);

/** The mod loaders a file name mentions, e.g. "mod-fabric-1.0.jar" -> Fabric. */
QSet<ModLoaderType> gitHubLoadersInName(const QString& fileName);

/**
 * Picks the jar of a release to install into an instance that doesn't have the mod yet: one made for the instance's
 * Minecraft version if the names tell, and for one of its mod loaders. Returns -1 if every jar is for other loaders.
 */
int pickGitHubInstallAsset(const QJsonArray& assets, const QString& mcVersion, const QSet<ModLoaderType>& loaders);

/** The release (and its asset) that should replace an installed file. */
struct GitHubReleaseChoice {
    QJsonObject release;
    QJsonObject asset;
    IndexedVersionType versionType;
};

/**
 * Picks the newest release (in the order the GitHub API lists them) that is of an accepted type and has an asset
 * matching the installed file. Draft releases are skipped; pre-releases count as beta versions.
 */
std::optional<GitHubReleaseChoice> pickGitHubRelease(const QJsonArray& releases,
                                                     const QString& currentFileName,
                                                     const QString& mcVersion,
                                                     const QSet<ModLoaderType>& loaders,
                                                     const std::vector<IndexedVersionType>& releaseTypes);

/**
 * The "owner/name" of the GitHub repository a link points into (https://github.com/<owner>/<name>/...),
 * or an empty string when it is not a link to a repository on github.com.
 */
QString gitHubRepoFromUrl(const QString& url);

/**
 * The GitHub repository named in a mod's own metadata: its "sources" link first, then its home page and issue tracker.
 * Empty when none of them is on github.com.
 */
QString gitHubRepoOfMod(const QString& sourceUrl, const QString& homeUrl, const QString& issueTracker);

/**
 * Finds the release an installed file was downloaded from, so GitHub metadata can be written for it.
 * An asset matches by its sha256 digest or its exact file name; failing that, a release whose tag holds the mod's version
 * matches if one of its assets has a name like the installed file's.
 */
std::optional<GitHubReleaseAsset> findInstalledGitHubRelease(const QJsonArray& releases,
                                                             const QString& repo,
                                                             const QString& fileName,
                                                             const QString& sha256,
                                                             const QString& version);

/**
 * The links a browser recorded for a downloaded file, most specific first: where it was downloaded from, then the page
 * it was downloaded on. Read from the file's Zone.Identifier on Windows, its "where from" attribute on macOS and the
 * user.xdg.origin.url / user.xdg.referrer.url attributes elsewhere. Empty when nothing was recorded.
 */
QStringList downloadUrlsOfFile(const QString& path);

/** The HostUrl and ReferrerUrl of a Windows Zone.Identifier stream, in that order. */
QStringList urlsFromZoneIdentifier(const QString& content);

/** The links found in raw attribute data, such as macOS's binary "where from" list. */
QStringList urlsInBytes(const QByteArray& data);

/** The GitHub repository a downloaded file came from, judged by the links recorded for it; empty if none is on GitHub. */
QString gitHubRepoFromDownloadUrls(const QStringList& urls);

/** Shorthand for gitHubRepoFromDownloadUrls(downloadUrlsOfFile(path)). */
QString gitHubRepoOfDownloadedFile(const QString& path);

/**
 * The link to download a release asset from. With a GitHub token set this is the asset's API link, which works for private
 * repositories too; otherwise the public download link.
 */
QString gitHubAssetDownloadUrl(const QJsonObject& asset);

/**
 * If the metadata belongs to the GitHub provider, opens the releases page of its repository and returns true.
 * Used for "Change version", since there is no in-launcher browser for GitHub.
 */
bool openGitHubReleasesPage(const Packwiz::V1::Mod* metadata);

}  // namespace ModPlatform
