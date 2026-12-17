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

#include "OneClientBundles.h"

#include <QCoreApplication>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>

#include "Application.h"
#include "Version.h"
#include "archive/ArchiveReader.h"
#include "net/ChecksumValidator.h"

namespace OneClient {

QUrl catalogUrl(Channel channel)
{
    return QUrl(QString("%1/oneclient/bundles/%2/metadata.json").arg(META_BASE, channel == Channel::Nightly ? "nightly" : "stable"));
}

QUrl BundleRef::url() const
{
    auto path = remotePath;
    if (!path.startsWith('/')) {
        path.prepend('/');
    }
    return QUrl(QString(META_BASE) + path);
}

QString BundleRef::fileName() const
{
    return remotePath.section('/', -1);
}

QString BundleRef::guessedName() const
{
    auto name = QFileInfo(fileName()).completeBaseName();
    name.replace('_', ' ').replace('-', ' ');
    return name.isEmpty() ? remotePath : name;
}

QString GameVersion::displayName() const
{
    return QCoreApplication::translate("OneClient", "OneClient %1 (%2)").arg(mcVersion, loaderDisplayName(loader));
}

QString normalizeLoader(const QString& loader)
{
    auto key = loader.toLower();
    key.remove(QRegularExpression("[-_. ]"));
    if (key == "vanilla" || key == "minecraft") {
        return "vanilla";
    }
    if (key == "forge") {
        return "forge";
    }
    if (key == "neoforge" || key == "neo") {
        return "neoforge";
    }
    if (key == "quilt" || key == "quiltloader") {
        return "quilt";
    }
    if (key == "fabric" || key == "fabricloader") {
        return "fabric";
    }
    if (key == "ornithe") {
        return "ornithe";
    }
    return {};
}

QString loaderDisplayName(const QString& loader)
{
    const auto norm = normalizeLoader(loader);
    if (norm == "vanilla") {
        return "Vanilla";
    }
    if (norm == "forge") {
        return "Forge";
    }
    if (norm == "neoforge") {
        return "NeoForge";
    }
    if (norm == "quilt") {
        return "Quilt";
    }
    if (norm == "fabric") {
        return "Fabric";
    }
    if (norm == "ornithe") {
        return "Fabric (Ornithe)";
    }
    return loader;
}

Result<QList<GameVersion>> parseCatalog(const QByteArray& data)
{
    QJsonParseError err;
    const auto doc = QJsonDocument::fromJson(data, &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        return std::unexpected(QCoreApplication::translate("OneClient", "Invalid bundle catalog: %1").arg(err.errorString()));
    }
    const auto versions = doc.object().value("versions").toObject();

    QList<GameVersion> out;
    for (auto mcIt = versions.begin(); mcIt != versions.end(); ++mcIt) {
        const auto loaders = mcIt.value().toObject();
        for (auto loaderIt = loaders.begin(); loaderIt != loaders.end(); ++loaderIt) {
            GameVersion version{ .mcVersion = mcIt.key(), .loader = loaderIt.key(), .bundles = {} };
            for (const auto& entryValue : loaderIt.value().toArray()) {
                const auto entry = entryValue.toObject();
                BundleRef ref{ .mcVersion = mcIt.key(),
                               .loader = loaderIt.key(),
                               .remotePath = entry.value("path").toString(),
                               .sha1 = entry.value("sha1").toString().toLower() };
                if (!ref.remotePath.isEmpty()) {
                    version.bundles << ref;
                }
            }
            if (!version.bundles.isEmpty()) {
                out << version;
            }
        }
    }

    std::ranges::sort(out, [](const GameVersion& a, const GameVersion& b) {
        auto cmp = Version(a.mcVersion) <=> Version(b.mcVersion);
        if (cmp != std::strong_ordering::equal) {
            return cmp == std::strong_ordering::greater;
        }
        return a.loader < b.loader;
    });
    return out;
}

QString Bundle::displayName() const
{
    const auto trimmed = category.trimmed();
    if (!trimmed.isEmpty()) {
        return trimmed;
    }
    return name.isEmpty() ? ref.guessedName() : name;
}

Result<Bundle> readBundle(const QString& archivePath, const BundleRef& ref)
{
    MMCZip::ArchiveReader zip(archivePath);
    TRY_INTO(const auto data, zip.readFile("modrinth.index.json"))

    QJsonParseError err;
    const auto doc = QJsonDocument::fromJson(data, &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        return std::unexpected(
            QCoreApplication::translate("OneClient", "Invalid bundle manifest in %1: %2").arg(ref.fileName(), err.errorString()));
    }
    const auto obj = doc.object();

    Bundle bundle;
    bundle.ref = ref;
    bundle.archivePath = archivePath;
    bundle.name = obj.value("name").toString();
    bundle.versionId = obj.value("versionId").toString();
    bundle.category = obj.value("category").toString();
    bundle.enabledByDefault = obj.value("enabled").toBool(true);
    if (obj.contains("javaVersionOverride") && !obj.value("javaVersionOverride").isNull()) {
        bundle.javaVersionOverride = obj.value("javaVersionOverride").toInt();
    }

    const auto deps = obj.value("dependencies").toObject();
    for (auto it = deps.begin(); it != deps.end(); ++it) {
        auto key = it.key().toLower();
        key.remove(QRegularExpression("[-_. ]"));
        if (key == "minecraft") {
            bundle.mcVersion = it.value().toString();
        } else if (auto loader = normalizeLoader(it.key()); !loader.isEmpty() && loader != "vanilla") {
            bundle.loader = loader;
            bundle.loaderVersion = it.value().toString();
        }
    }
    if (bundle.mcVersion.isEmpty()) {
        bundle.mcVersion = ref.mcVersion;
    }
    // The catalog knows when Fabric Loader runs on Ornithe's mappings, the archive may just say "fabric-loader"
    if (normalizeLoader(ref.loader) == "ornithe" || bundle.loader.isEmpty()) {
        bundle.loader = normalizeLoader(ref.loader);
    }

    for (const auto& fileValue : obj.value("files").toArray()) {
        const auto fileObj = fileValue.toObject();
        BundleFile file;
        file.path = fileObj.value("path").toString().replace('\\', '/');
        const auto hashes = fileObj.value("hashes").toObject();
        file.sha1 = hashes.value("sha1").toString().toLower();
        file.sha512 = hashes.value("sha512").toString().toLower();
        for (const auto& dl : fileObj.value("downloads").toArray()) {
            if (auto url = dl.toString(); !url.isEmpty()) {
                file.downloads << url;
            }
        }
        file.size = fileObj.value("fileSize").toInteger();
        file.enabled = fileObj.value("enabled").toBool(true);
        file.hidden = fileObj.value("hidden").toBool(false);
        file.advanced = fileObj.value("type").toString().toLower() == "advanced";
        file.displayName = fileObj.value("overrides").toObject().value("name").toString().trimmed();

        // the "env" field of the normal mrpack format is honoured too
        if (const auto env = fileObj.value("env").toObject(); !env.isEmpty()) {
            const auto client = env.value("client").toString("required");
            if (client == "unsupported") {
                continue;
            }
            if (client == "optional") {
                file.enabled = false;
            }
        }

        if (file.path.isEmpty() || file.downloads.isEmpty()) {
            qWarning() << "Skipping invalid file entry in OneClient bundle" << ref.fileName() << file.path;
            continue;
        }
        bundle.files << file;
    }

    return bundle;
}

MetaEntryPtr cacheEntry(const BundleRef& ref)
{
    // the hash is part of the path, so a changed bundle never reuses an outdated archive
    auto entry =
        APPLICATION->metacache()->resolveEntry(CACHE_BASE, QString("%1/%2").arg(ref.sha1.isEmpty() ? "unknown" : ref.sha1, ref.fileName()));
    entry->makeEternal(true);
    return entry;
}

Net::Request::Ptr makeBundleDownload(const BundleRef& ref)
{
    auto entry = cacheEntry(ref);
    entry->setStale(true);
    auto dl = Net::Request::makeCached(ref.url(), entry);
    if (!ref.sha1.isEmpty()) {
        dl->addValidator(new Net::ChecksumValidator(QCryptographicHash::Sha1, QByteArray::fromHex(ref.sha1.toLatin1())));
    }
    return dl;
}

}  // namespace OneClient
