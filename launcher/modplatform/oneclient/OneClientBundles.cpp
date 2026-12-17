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
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>

#include "Application.h"
#include "FileSystem.h"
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

QJsonObject PackState::toJson() const
{
    QJsonArray bundleArray;
    for (qsizetype i = 0; i < bundles.size(); i++) {
        bundleArray.append(QJsonObject{ { "path", bundles[i].remotePath }, { "sha1", bundles[i].sha1 }, { "name", bundleNames.value(i) } });
    }
    auto hashes = [](const QHash<QString, QString>& map) {
        QJsonObject obj;
        for (auto it = map.begin(); it != map.end(); ++it) {
            obj.insert(it.key(), it.value());
        }
        return obj;
    };
    return QJsonObject{
        { "formatVersion", 1 },
        { "channel", channel == Channel::Nightly ? "nightly" : "stable" },
        { "mcVersion", mcVersion },
        { "loader", loader },
        { "bundles", bundleArray },
        { "files", hashes(files) },
        { "overrides", hashes(overrides) },
        { "offeredOptional", QJsonArray::fromStringList(offeredOptional) },
        { "chosenOptional", QJsonArray::fromStringList(chosenOptional) },
    };
}

PackState PackState::fromJson(const QJsonObject& obj)
{
    PackState state;
    state.channel = obj.value("channel").toString() == "nightly" ? Channel::Nightly : Channel::Stable;
    state.mcVersion = obj.value("mcVersion").toString();
    state.loader = obj.value("loader").toString();
    for (const auto& value : obj.value("bundles").toArray()) {
        const auto bundle = value.toObject();
        state.bundles << BundleRef{ .mcVersion = state.mcVersion,
                                    .loader = state.loader,
                                    .remotePath = bundle.value("path").toString(),
                                    .sha1 = bundle.value("sha1").toString() };
        state.bundleNames << bundle.value("name").toString();
    }
    auto hashes = [](const QJsonObject& map) {
        QHash<QString, QString> out;
        for (auto it = map.begin(); it != map.end(); ++it) {
            out.insert(it.key(), it.value().toString());
        }
        return out;
    };
    state.files = hashes(obj.value("files").toObject());
    state.overrides = hashes(obj.value("overrides").toObject());
    for (const auto& value : obj.value("offeredOptional").toArray()) {
        state.offeredOptional << value.toString();
    }
    for (const auto& value : obj.value("chosenOptional").toArray()) {
        state.chosenOptional << value.toString();
    }
    return state;
}

Result<PackState> loadPackState(const QString& instanceRoot)
{
    QFile file(FS::PathCombine(instanceRoot, STATE_FILE));
    if (!file.open(QFile::ReadOnly)) {
        return std::unexpected(QCoreApplication::translate("OneClient", "This instance has no record of its OneClient bundles."));
    }
    QJsonParseError error;
    auto doc = QJsonDocument::fromJson(file.readAll(), &error);
    if (error.error != QJsonParseError::NoError || !doc.isObject()) {
        return std::unexpected(QCoreApplication::translate("OneClient", "The record of this instance's OneClient bundles is damaged: %1")
                                   .arg(error.errorString()));
    }
    return PackState::fromJson(doc.object());
}

bool savePackState(const QString& instanceRoot, const PackState& state)
{
    if (auto res = FS::write(FS::PathCombine(instanceRoot, STATE_FILE), QJsonDocument(state.toJson()).toJson()); !res) {
        qWarning() << "Could not save the OneClient state:" << res.error();
        return false;
    }
    return true;
}

BundleChanges compareBundles(const PackState& state, const QList<GameVersion>& catalog)
{
    BundleChanges changes;
    const GameVersion* version = nullptr;
    for (const auto& candidate : catalog) {
        if (candidate.mcVersion == state.mcVersion && normalizeLoader(candidate.loader) == normalizeLoader(state.loader)) {
            version = &candidate;
            break;
        }
    }
    QHash<QString, BundleRef> current;
    if (version) {
        for (const auto& ref : version->bundles) {
            current.insert(ref.remotePath, ref);
        }
    }
    QSet<QString> used;
    for (const auto& old : state.bundles) {
        used.insert(old.remotePath);
        auto it = current.find(old.remotePath);
        if (it == current.end()) {
            changes.removed << old.remotePath;
            continue;
        }
        if (!old.sha1.isEmpty() && it->sha1.compare(old.sha1, Qt::CaseInsensitive) != 0) {
            changes.changed << old.remotePath;
        }
        changes.latest << *it;
    }
    if (version) {
        for (const auto& ref : version->bundles) {
            if (!used.contains(ref.remotePath)) {
                changes.added << ref;
            }
        }
    }
    return changes;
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
