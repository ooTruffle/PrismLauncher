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

/*
 * OneClient (Polyfrost's launcher, https://github.com/Polyfrost/OneLauncher) builds its instances out of "bundles".
 *
 * The catalog at <META_BASE>/oneclient/bundles/<channel>/metadata.json lists, for every Minecraft version and mod loader,
 * the bundle archives that make up a OneClient instance:
 *
 *   { "versions": { "1.8.9": { "ornithe": [ { "path": "/oneclient/bundles/...", "sha1": "..." } ] } } }
 *
 * Every bundle is a ".mrpack"-style zip ("polymrpack") whose modrinth.index.json carries a few extra fields:
 * a category, whether the bundle is enabled by default, and per file whether it is enabled / hidden / "advanced".
 * Files come either from the Modrinth CDN or from elsewhere, mostly GitHub releases.
 */

#pragma once

#include <QHash>
#include <QList>
#include <QString>
#include <QStringList>
#include <QUrl>

#include <optional>

#include <QJsonObject>

#include "Result.h"
#include "net/HttpMetaCache.h"
#include "net/Request.h"

namespace OneClient {

/** Base URL of Polyfrost's data server, which serves the OneClient bundle catalog and archives. */
inline constexpr auto META_BASE = "https://data-v2.polyfrost.org";

/** Name of the metacache base the bundle archives are stored under. */
inline constexpr auto CACHE_BASE = "OneClientBundles";

enum class Channel { Stable, Nightly };

QUrl catalogUrl(Channel channel = Channel::Stable);

/** A bundle archive, as listed in the catalog. */
struct BundleRef {
    QString mcVersion;
    QString loader;      // loader key as written in the catalog, e.g. "fabric" or "ornithe"
    QString remotePath;  // path on the data server, e.g. "/oneclient/bundles/stable/1.8.9/ornithe/PvP.mrpack"
    QString sha1;

    QUrl url() const;
    /** File name of the archive, without the directories */
    QString fileName() const;
    /** Name to show before the archive is read, derived from the file name */
    QString guessedName() const;
};

/** One OneClient instance flavour: a Minecraft version + mod loader, with the bundles that can go in it. */
struct GameVersion {
    QString mcVersion;
    QString loader;
    QList<BundleRef> bundles;

    QString displayName() const;
};

/** Normalizes the loader names used by OneClient ("fabric-loader", "Fabric", "neo", ...) to Prism's loader names. */
QString normalizeLoader(const QString& loader);
/** Human readable loader name. Ornithe is shown as "Fabric (Ornithe)", since it runs Fabric Loader on old versions. */
QString loaderDisplayName(const QString& loader);

/** Parses metadata.json, newest Minecraft version first. */
Result<QList<GameVersion>> parseCatalog(const QByteArray& data);

/** A file of a bundle */
struct BundleFile {
    QString path;
    QString sha1;
    QString sha512;
    QStringList downloads;
    qint64 size = 0;
    bool enabled = true;    // installed unless the user opts out
    bool hidden = false;    // never offered to the user unless enabled
    bool advanced = false;  // "advanced" files are only offered to people who look for them
    QString displayName;    // optional pretty name from the "overrides" block

    /** Optional files are offered in a dialog; the user picks whether to install them. */
    bool isOptional() const { return !enabled && !hidden; }
};

/** The contents of a bundle archive */
struct Bundle {
    BundleRef ref;
    QString archivePath;

    QString name;
    QString versionId;
    QString category;
    bool enabledByDefault = true;
    QString mcVersion;
    QString loader;  // normalized
    QString loaderVersion;
    std::optional<int> javaVersionOverride;
    QList<BundleFile> files;

    QString displayName() const;
};

/** Reads the modrinth.index.json of a downloaded bundle archive. */
Result<Bundle> readBundle(const QString& archivePath, const BundleRef& ref);

/** File, in the instance root, that remembers what a OneClient instance was made from, so it can be updated. */
inline constexpr auto STATE_FILE = "oneclient.json";

/** What a OneClient instance was made from. */
struct PackState {
    Channel channel = Channel::Stable;
    QString mcVersion;
    QString loader;  // as written in the catalog
    QList<BundleRef> bundles;
    QStringList bundleNames;  // shown while the catalog loads
    /** Files downloaded for the bundles (path relative to the game directory -> SHA-1). */
    QHash<QString, QString> files;
    /** Files extracted from the bundles' overrides (path relative to the game directory -> SHA-1). */
    QHash<QString, QString> overrides;
    /** Optional files that were offered, and those of them that were picked. */
    QStringList offeredOptional;
    QStringList chosenOptional;

    QJsonObject toJson() const;
    static PackState fromJson(const QJsonObject& obj);
};

Result<PackState> loadPackState(const QString& instanceRoot);
bool savePackState(const QString& instanceRoot, const PackState& state);

/** How the bundles of an instance compare to the catalog. */
struct BundleChanges {
    QList<BundleRef> latest;  // the instance's bundles as the catalog has them now (removed ones left out)
    QStringList changed;      // remote paths of bundles that have a new archive
    QStringList removed;      // remote paths of bundles that are no longer in the catalog
    QList<BundleRef> added;   // bundles in the catalog that the instance doesn't use

    bool hasUpdate() const { return !changed.isEmpty() || !removed.isEmpty(); }
};

BundleChanges compareBundles(const PackState& state, const QList<GameVersion>& catalog);

/** Metacache entry of a bundle archive (validated by its SHA-1 before use). */
MetaEntryPtr cacheEntry(const BundleRef& ref);

/** A cached download request for a bundle archive. */
Net::Request::Ptr makeBundleDownload(const BundleRef& ref);

}  // namespace OneClient
