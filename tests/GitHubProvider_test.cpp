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

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QTest>

#include "minecraft/mod/tasks/LocalModParseTask.h"
#include "modplatform/ModIndex.h"
#include "modplatform/github/GitHubAPI.h"
#include "modplatform/helpers/GitHubHelpers.h"
#include "modplatform/oneclient/OneClientBundles.h"
#include "modplatform/packwiz/Packwiz.h"

namespace {
QJsonArray assets(const QStringList& names)
{
    QJsonArray out;
    for (const auto& name : names) {
        out.append(QJsonObject{ { "name", name } });
    }
    return out;
}
}  // namespace

class GitHubProviderTest : public QObject {
    Q_OBJECT

   private slots:
    void parseReleaseUrl()
    {
        auto asset =
            ModPlatform::parseGitHubReleaseUrl(QUrl("https://github.com/Polyfrost/OneConfig/releases/download/v1.0.0/OneConfig-1.0.0.jar"));
        QVERIFY(asset.has_value());
        QCOMPARE(asset->repo, "Polyfrost/OneConfig");
        QCOMPARE(asset->tag, "v1.0.0");
        QCOMPARE(asset->assetName, "OneConfig-1.0.0.jar");

        // tags and file names may contain escaped characters
        asset = ModPlatform::parseGitHubReleaseUrl(QUrl("https://github.com/a/b/releases/download/1.0%2Bmc1.8.9/b-1.0%2Bmc1.8.9.jar"));
        QVERIFY(asset.has_value());
        QCOMPARE(asset->tag, "1.0+mc1.8.9");
        QCOMPARE(asset->assetName, "b-1.0+mc1.8.9.jar");

        QVERIFY(!ModPlatform::parseGitHubReleaseUrl(QUrl("https://raw.githubusercontent.com/a/b/main/file.jar")).has_value());
        QVERIFY(!ModPlatform::parseGitHubReleaseUrl(QUrl("https://github.com/a/b/archive/refs/heads/main.zip")).has_value());
        QVERIFY(!ModPlatform::parseGitHubReleaseUrl(QUrl("https://cdn.modrinth.com/data/AANobbMI/versions/x/sodium.jar")).has_value());

        QVERIFY(ModPlatform::isGitHubUrl(QUrl("https://objects.githubusercontent.com/x")));
        QVERIFY(!ModPlatform::isGitHubUrl(QUrl("https://cdn.modrinth.com/x")));
    }

    void slugs()
    {
        QCOMPARE(ModPlatform::slugFromFileName("OneConfig-1.8.9-fabric-1.0.0.jar"), "oneconfig-1-8-9-fabric-1-0-0");
        QCOMPARE(ModPlatform::slugFromFileName("Some_Mod.jar.disabled"), "some-mod");
    }

    void pickAsset_data()
    {
        QTest::addColumn<QStringList>("names");
        QTest::addColumn<QString>("current");
        QTest::addColumn<int>("expected");

        QTest::newRow("same template") << QStringList{ "Mod-2.0.0-sources.jar", "Mod-2.0.0.jar" } << "Mod-1.0.0.jar" << 1;
        QTest::newRow("same name") << QStringList{ "mod.jar", "mod-dev.jar" } << "mod.jar" << 0;
        QTest::newRow("by minecraft version") << QStringList{ "Mod-1.20.1-2.0.jar", "Mod-1.8.9-2.0.jar" } << "Mod-1.8.9-1.0.jar" << 1;
        QTest::newRow("by loader") << QStringList{ "mod-forge-2.0.jar", "mod-fabric-2.0.jar" } << "mod-fabric-1.0.jar" << 1;
        QTest::newRow("disabled file") << QStringList{ "Mod-2.0.0.jar" } << "Mod-1.0.0.jar.disabled" << 0;
        QTest::newRow("only zip") << QStringList{ "Mod-2.0.0.zip" } << "Mod-1.0.0.jar" << -1;
        QTest::newRow("other minecraft version only") << QStringList{ "Mod-1.21.1-2.0.jar" } << "Mod-1.8.9-1.0.jar" << -1;
        QTest::newRow("similar version number") << QStringList{ "Mod-1.8.95-2.0.jar" } << "Mod-1.8.9-1.0.jar" << -1;
        QTest::newRow("ambiguous") << QStringList{ "a-2.jar", "b-2.jar" } << "c-1.jar" << -1;
    }

    void pickAsset()
    {
        QFETCH(QStringList, names);
        QFETCH(QString, current);
        QFETCH(int, expected);
        QCOMPARE(ModPlatform::pickGitHubReleaseAsset(assets(names), current, "1.8.9", { ModLoaderType::Fabric }), expected);
    }

    void pickRelease()
    {
        // trimmed down response of https://api.github.com/repos/<owner>/<repo>/releases, newest first
        QFile file(QFINDTESTDATA("testdata/GitHub/releases.json"));
        QVERIFY(file.open(QFile::ReadOnly));
        auto releases = QJsonDocument::fromJson(file.readAll()).array();
        QCOMPARE(releases.size(), 4);
        const QSet<ModLoaderType> loaders{ ModLoaderType::Fabric };

        // the draft is skipped, the beta is picked when betas are allowed
        auto choice = ModPlatform::pickGitHubRelease(releases, "autotext-0.1.2+1.8.9.jar", "1.8.9", loaders, {});
        QVERIFY(choice.has_value());
        QCOMPARE(choice->release.value("tag_name").toString(), "1.2.0-beta.1");
        QCOMPARE(choice->versionType, ModPlatform::IndexedVersionType(ModPlatform::IndexedVersionType::Beta));

        // releases only: 1.1.0 is newer but only ships a file for another Minecraft version, so 1.0.0 is picked
        choice = ModPlatform::pickGitHubRelease(releases, "autotext-0.1.2+1.8.9.jar", "1.8.9", loaders,
                                                { ModPlatform::IndexedVersionType(ModPlatform::IndexedVersionType::Release) });
        QVERIFY(choice.has_value());
        QCOMPARE(choice->release.value("tag_name").toString(), "1.0.0");
        QCOMPARE(choice->asset.value("name").toString(), "autotext-1.0.0+1.8.9.jar");
        QCOMPARE(choice->asset.value("digest").toString(), "sha256:abcd");

        // a file nothing matches
        QVERIFY(!ModPlatform::pickGitHubRelease(releases, "other.zip", "1.8.9", loaders, {}).has_value());
    }

    void repoFromUrl_data()
    {
        QTest::addColumn<QString>("url");
        QTest::addColumn<QString>("repo");
        QTest::newRow("repository") << "https://github.com/ooTruffle/ClientTag" << "ooTruffle/ClientTag";
        QTest::newRow("trailing slash and .git") << "https://github.com/Owner/Some.Mod.git/" << "Owner/Some.Mod";
        QTest::newRow("deep link") << "https://www.github.com/owner/repo/issues/12" << "owner/repo";
        QTest::newRow("user page only") << "https://github.com/owner" << "";
        QTest::newRow("github page") << "https://github.com/sponsors/owner" << "";
        QTest::newRow("other host") << "https://gitlab.com/owner/repo" << "";
        QTest::newRow("not a url") << "see the readme" << "";
    }

    void repoFromUrl()
    {
        QFETCH(QString, url);
        QFETCH(QString, repo);
        QCOMPARE(ModPlatform::gitHubRepoFromUrl(url), repo);
    }

    void repoOfMod()
    {
        // the sources link comes first, then the home page, then the issue tracker
        QCOMPARE(ModPlatform::gitHubRepoOfMod("https://github.com/a/src", "https://github.com/a/home", ""), "a/src");
        QCOMPARE(ModPlatform::gitHubRepoOfMod("", "https://modrinth.com/mod/x", "https://github.com/a/x/issues"), "a/x");
        QCOMPARE(ModPlatform::gitHubRepoOfMod("", "https://modrinth.com/mod/x", ""), "");
    }

    void fabricSources()
    {
        const auto details = ModUtils::ReadFabricModInfo(
            "{\"schemaVersion\": 1, \"id\": \"clienttag\", \"version\": \"1.2.14\", \"contact\": "
            "{\"homepage\": \"https://modrinth.com/mod/clienttag\", \"sources\": \"https://github.com/ooTruffle/ClientTag\"}}");
        QCOMPARE(details.source_url, "https://github.com/ooTruffle/ClientTag");
        QCOMPARE(ModPlatform::gitHubRepoOfMod(details.source_url, details.homeurl, details.issue_tracker), "ooTruffle/ClientTag");
    }

    void findInstalledRelease()
    {
        QFile file(QFINDTESTDATA("testdata/GitHub/releases.json"));
        QVERIFY(file.open(QFile::ReadOnly));
        const auto releases = QJsonDocument::fromJson(file.readAll()).array();

        // by digest, whatever the file is called now
        auto asset = ModPlatform::findInstalledGitHubRelease(releases, "o/autotext", "renamed.jar", "ABCD", "");
        QVERIFY(asset.has_value());
        QCOMPARE(asset->tag, "1.0.0");
        QCOMPARE(asset->assetName, "autotext-1.0.0+1.8.9.jar");

        // by exact name, also when the mod is disabled; drafts don't count
        asset = ModPlatform::findInstalledGitHubRelease(releases, "o/autotext", "autotext-1.2.0-beta.1+1.8.9.jar.disabled", "ff", "");
        QVERIFY(asset.has_value());
        QCOMPARE(asset->tag, "1.2.0-beta.1");
        QVERIFY(!ModPlatform::findInstalledGitHubRelease(releases, "o/autotext", "autotext-2.0.0+1.8.9.jar", "", "").has_value());

        // by version: the release tagged with the mod's version, with a file named like the installed one
        asset = ModPlatform::findInstalledGitHubRelease(releases, "o/autotext", "AutoText-1.0.0.jar", "", "1.0.0");
        QVERIFY(asset.has_value());
        QCOMPARE(asset->tag, "1.0.0");
        QCOMPARE(asset->assetName, "autotext-1.0.0+1.8.9.jar");

        // nothing to go by
        QVERIFY(!ModPlatform::findInstalledGitHubRelease(releases, "o/autotext", "AutoText-1.0.0.jar", "", "").has_value());
        QVERIFY(!ModPlatform::findInstalledGitHubRelease(releases, "o/autotext", "AutoText-3.0.jar", "", "3.0").has_value());
    }

    void metadataRoundTrip()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QDir indexDir(dir.path());

        ModPlatform::GitHubReleaseAsset asset{ .repo = "Polyfrost/OneConfig", .tag = "v1.0.0", .assetName = "OneConfig-1.0.0.jar" };
        QVERIFY(ModPlatform::writeGitHubMetadata(indexDir, asset, "OneConfig", "OneConfig-1.0.0.jar", "sha1", "abc", { "1.8.9" },
                                                 { ModLoaderType::Fabric }));

        auto metadata = Packwiz::V1::getIndexForMod(indexDir, ModPlatform::slugFromFileName("OneConfig-1.0.0.jar"));
        QVERIFY(metadata.isValid());
        QCOMPARE(metadata.provider, ModPlatform::ResourceProvider::GITHUB);
        QCOMPARE(metadata.projectId.toString(), "Polyfrost/OneConfig");
        QCOMPARE(metadata.fileId.toString(), "v1.0.0");
        QCOMPARE(metadata.filename, "OneConfig-1.0.0.jar");
        QCOMPARE(metadata.url, QUrl("https://github.com/Polyfrost/OneConfig/releases/download/v1.0.0/OneConfig-1.0.0.jar"));
        QCOMPARE(metadata.hashFormat, "sha1");
        QCOMPARE(metadata.mcVersions, QStringList{ "1.8.9" });
        QVERIFY(metadata.loaders.contains(ModLoaderType::Fabric));

        QCOMPARE(ModPlatform::ProviderCapabilities::name(ModPlatform::ResourceProvider::GITHUB), "github");
        QCOMPARE(ModPlatform::getMetaURL(ModPlatform::ResourceProvider::GITHUB, "Polyfrost/OneConfig"),
                 "https://github.com/Polyfrost/OneConfig");
    }

    static QJsonArray assetsNamed(const QStringList& names)
    {
        QJsonArray assets;
        for (const auto& name : names) {
            assets.append(QJsonObject{ { "name", name },
                                       { "browser_download_url", "https://github.com/o/r/releases/download/v1/" + name },
                                       { "url", "https://api.github.com/repos/o/r/releases/assets/1" } });
        }
        return assets;
    }

    void installAsset_data()
    {
        QTest::addColumn<QStringList>("names");
        QTest::addColumn<QString>("mcVersion");
        QTest::addColumn<QString>("loader");
        QTest::addColumn<QString>("expected");

        QTest::newRow("single jar") << QStringList{ "Mod-1.0.jar", "Mod-1.0-sources.jar", "checksums.txt" } << "1.21.1" << "fabric"
                                    << "Mod-1.0.jar";
        QTest::newRow("by loader") << QStringList{ "mod-forge-1.0.jar", "mod-fabric-1.0.jar", "mod-neoforge-1.0.jar" } << "1.21.1"
                                   << "neoforge" << "mod-neoforge-1.0.jar";
        QTest::newRow("forge is not neoforge") << QStringList{ "mod-neoforge-1.0.jar", "mod-forge-1.0.jar" } << "1.20.1" << "forge"
                                               << "mod-forge-1.0.jar";
        QTest::newRow("by mc version") << QStringList{ "mod-1.20.1-2.0.jar", "mod-1.21.1-2.0.jar" } << "1.21.1" << "fabric"
                                       << "mod-1.21.1-2.0.jar";
        QTest::newRow("other loaders only") << QStringList{ "mod-forge-1.0.jar" } << "1.21.1" << "fabric" << "";
        QTest::newRow("no jar") << QStringList{ "mod.zip" } << "1.21.1" << "fabric" << "";
    }

    void installAsset()
    {
        QFETCH(QStringList, names);
        QFETCH(QString, mcVersion);
        QFETCH(QString, loader);
        QFETCH(QString, expected);
        const auto assets = assetsNamed(names);
        const auto index = ModPlatform::pickGitHubInstallAsset(assets, mcVersion, { ModLoaderType::fromString(loader) });
        QCOMPARE(index < 0 ? QString() : assets[index].toObject().value("name").toString(), expected);
    }

    void repoFromSearch()
    {
        QCOMPARE(GitHubAPI::repoFromSearch("https://github.com/Polyfrost/OneConfig/releases"), "Polyfrost/OneConfig");
        QCOMPARE(GitHubAPI::repoFromSearch("  github.com/Polyfrost/OneConfig "), "Polyfrost/OneConfig");
        QCOMPARE(GitHubAPI::repoFromSearch("Polyfrost/OneConfig.git"), "Polyfrost/OneConfig");
        QCOMPARE(GitHubAPI::repoFromSearch("sodium"), "");
        QCOMPARE(GitHubAPI::repoFromSearch("fabric api"), "");
    }

    void releaseAsVersion()
    {
        GitHubAPI api("1.21.1", { ModLoaderType::Fabric });
        auto assets = assetsNamed({ "mod-forge-2.0.jar", "mod-fabric-2.0.jar" });
        auto fabric = assets[1].toObject();
        fabric["digest"] = "sha256:abcd";
        assets[1] = fabric;
        QJsonObject release{ { "tag_name", "v2.0" }, { "name", "Mod 2.0" }, { "prerelease", true },
                             { "draft", false },     { "body", "Changes" }, { "published_at", "2026-01-02T03:04:05Z" },
                             { "assets", assets } };
        auto version = api.loadIndexedPackVersion(release, ModPlatform::ResourceType::Mod);
        QVERIFY(version.has_value());
        QCOMPARE(version->fileName, "mod-fabric-2.0.jar");
        QCOMPARE(version->fileId.toString(), "v2.0");
        QCOMPARE(version->version, "Mod 2.0");
        QCOMPARE(version->versionType, ModPlatform::IndexedVersionType::Beta);
        QCOMPARE(version->mcVersion, QStringList{ "1.21.1" });
        QCOMPARE(version->loaders, QSet<ModLoaderType>{ ModLoaderType::Fabric });
        QCOMPARE(version->downloadUrl, "https://github.com/o/r/releases/download/v1/mod-fabric-2.0.jar");
        QCOMPARE(version->hash, "abcd");

        QJsonObject draft = release;
        draft["draft"] = true;
        QVERIFY(!api.loadIndexedPackVersion(draft, ModPlatform::ResourceType::Mod).has_value());

        GitHubAPI quilt("1.21.1", { ModLoaderType::Quilt });
        QJsonObject forgeOnly = release;
        forgeOnly["assets"] = assetsNamed({ "mod-forge-2.0.jar" });
        QVERIFY(!quilt.loadIndexedPackVersion(forgeOnly, ModPlatform::ResourceType::Mod).has_value());
    }

    void ornitheRelease()
    {
        GitHubAPI api("1.8.9", { ModLoaderType::Fabric, ModLoaderType::Ornithe });
        QJsonObject release{ { "tag_name", "v1.1.1" },
                             { "name", "v1.1.1" },
                             { "prerelease", false },
                             { "draft", false },
                             { "assets", assetsNamed({ "polymenus-1.1.1+1.8.9.jar", "polymenus-1.1.1+1.8.9-sources.jar" }) } };
        auto version = api.loadIndexedPackVersion(release, ModPlatform::ResourceType::Mod);
        if (!version)
            qWarning() << version.error();
        QVERIFY(version.has_value());
        QCOMPARE(version->fileName, "polymenus-1.1.1+1.8.9.jar");
    }

    void repoAsPack()
    {
        QJsonObject repo{ { "full_name", "Polyfrost/OneConfig" },
                          { "name", "OneConfig" },
                          { "description", "A config library" },
                          { "html_url", "https://github.com/Polyfrost/OneConfig" },
                          { "owner", QJsonObject{ { "login", "Polyfrost" }, { "avatar_url", "https://avatars.example/1" } } } };
        auto pack = GitHubAPI::loadPack(repo);
        QCOMPARE(pack.addonId.toString(), "Polyfrost/OneConfig");
        QCOMPARE(pack.provider, ModPlatform::ResourceProvider::GITHUB);
        QCOMPARE(pack.name, "OneConfig");
        QCOMPARE(pack.slug, "oneconfig");
        QCOMPARE(pack.authors.first().name, "Polyfrost");
        QCOMPARE(pack.websiteUrl, "https://github.com/Polyfrost/OneConfig");
    }

    void prereleasesKeptOnUpdate()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QDir indexDir(dir.path());

        ModPlatform::GitHubReleaseAsset asset{ .repo = "Polyfrost/OneConfig", .tag = "v1.0.0", .assetName = "OneConfig-1.0.0.jar" };
        QVERIFY(ModPlatform::writeGitHubMetadata(indexDir, asset, "OneConfig", "OneConfig-1.0.0.jar", "sha1", "abc", { "1.8.9" },
                                                 { ModLoaderType::Fabric }));
        const auto slug = ModPlatform::slugFromFileName("OneConfig-1.0.0.jar");
        auto metadata = Packwiz::V1::getIndexForMod(indexDir, slug);
        QVERIFY(!metadata.githubPrereleases);

        metadata.githubPrereleases = true;
        Packwiz::V1::updateModIndex(indexDir, metadata);
        QVERIFY(Packwiz::V1::getIndexForMod(indexDir, slug).githubPrereleases);

        // an update writes the metadata anew from the release it installs
        ModPlatform::IndexedPack pack;
        pack.slug = slug;
        pack.name = "OneConfig";
        pack.addonId = "Polyfrost/OneConfig";
        pack.provider = ModPlatform::ResourceProvider::GITHUB;
        ModPlatform::IndexedVersion version;
        version.fileId = "v1.1.0-beta";
        version.fileName = "OneConfig-1.1.0-beta.jar";
        version.downloadUrl = "https://github.com/Polyfrost/OneConfig/releases/download/v1.1.0-beta/OneConfig-1.1.0-beta.jar";
        auto updated = Packwiz::V1::createModFormat(indexDir, pack, version);
        QVERIFY(updated.githubPrereleases);
        Packwiz::V1::updateModIndex(indexDir, updated);
        auto reread = Packwiz::V1::getIndexForMod(indexDir, slug);
        QVERIFY(reread.githubPrereleases);
        QCOMPARE(reread.fileId.toString(), "v1.1.0-beta");
    }

    void downloadOrigin()
    {
        auto zone = QString(
            "[ZoneTransfer]\r\nZoneId=3\r\nReferrerUrl=https://github.com/Owner/CoolMod/releases\r\n"
            "HostUrl=https://objects.githubusercontent.com/github-production-release-asset/1/abc?x=y\r\n");
        QCOMPARE(ModPlatform::urlsFromZoneIdentifier(zone),
                 QStringList({ "https://objects.githubusercontent.com/github-production-release-asset/1/abc?x=y",
                               "https://github.com/Owner/CoolMod/releases" }));
        QCOMPARE(ModPlatform::urlsFromZoneIdentifier("[ZoneTransfer]\nZoneId=3\nHostUrl=about:internet\n"), QStringList());

        // the CDN link names no repository, so the referrer decides
        QCOMPARE(ModPlatform::gitHubRepoFromDownloadUrls(ModPlatform::urlsFromZoneIdentifier(zone)), QString("Owner/CoolMod"));
        QCOMPARE(ModPlatform::gitHubRepoFromDownloadUrls(
                     { "https://github.com/Owner/CoolMod/releases/download/v2.0/coolmod-2.0.jar", "https://example.com/" }),
                 QString("Owner/CoolMod"));
        QCOMPARE(ModPlatform::gitHubRepoFromDownloadUrls({ "https://cdn.modrinth.com/data/x/y.jar", "https://modrinth.com/mod/x" }),
                 QString());

        // macOS stores a binary plist; the links are plain ASCII inside it
        static const char raw[] =
            "bplist00\xa2\x01\x02_\x10"
            "https://github.com/Owner/CoolMod/releases/download/v2/a.jar\x00_\x10\x05"
            "junk";
        QByteArray plist(raw, sizeof(raw) - 1);
        auto urls = ModPlatform::urlsInBytes(plist);
        QVERIFY(!urls.isEmpty());
        QCOMPARE(ModPlatform::gitHubRepoFromDownloadUrls(urls), QString("Owner/CoolMod"));
    }

    void oneClientUpdates()
    {
        OneClient::PackState state;
        state.channel = OneClient::Channel::Nightly;
        state.mcVersion = "1.8.9";
        state.loader = "ornithe";
        state.bundles = { { "1.8.9", "ornithe", "/b/PvP.mrpack", "aaa" },
                          { "1.8.9", "ornithe", "/b/QoL.mrpack", "bbb" },
                          { "1.8.9", "ornithe", "/b/Old.mrpack", "ccc" } };
        state.bundleNames = { "PvP", "QoL", "Old" };
        state.files = { { "mods/a.jar", "111" } };
        state.overrides = { { "config/a.cfg", "222" } };
        state.offeredOptional = { "mods/opt.jar", "mods/opt2.jar" };
        state.chosenOptional = { "mods/opt.jar" };

        auto copy = OneClient::PackState::fromJson(state.toJson());
        QCOMPARE(copy.channel, OneClient::Channel::Nightly);
        QCOMPARE(copy.mcVersion, QString("1.8.9"));
        QCOMPARE(copy.bundles.size(), 3);
        QCOMPARE(copy.bundles[1].remotePath, QString("/b/QoL.mrpack"));
        QCOMPARE(copy.bundles[1].sha1, QString("bbb"));
        QCOMPARE(copy.bundleNames, state.bundleNames);
        QCOMPARE(copy.files, state.files);
        QCOMPARE(copy.overrides, state.overrides);
        QCOMPARE(copy.offeredOptional, state.offeredOptional);
        QCOMPARE(copy.chosenOptional, state.chosenOptional);

        QList<OneClient::GameVersion> catalog = {
            { "1.21.1", "fabric", { { "1.21.1", "fabric", "/b/PvP.mrpack", "zzz" } } },
            { "1.8.9",
              "ornithe",
              { { "1.8.9", "ornithe", "/b/PvP.mrpack", "AAA" },
                { "1.8.9", "ornithe", "/b/QoL.mrpack", "bbb2" },
                { "1.8.9", "ornithe", "/b/New.mrpack", "ddd" } } },
        };
        auto changes = OneClient::compareBundles(state, catalog);
        QVERIFY(changes.hasUpdate());
        QCOMPARE(changes.changed, QStringList({ "/b/QoL.mrpack" }));  // the checksum's case doesn't matter
        QCOMPARE(changes.removed, QStringList({ "/b/Old.mrpack" }));
        QCOMPARE(changes.latest.size(), 2);
        QCOMPARE(changes.latest[1].sha1, QString("bbb2"));
        QCOMPARE(changes.added.size(), 1);
        QCOMPARE(changes.added[0].remotePath, QString("/b/New.mrpack"));

        state.bundles.removeLast();
        state.bundles[1].sha1 = "bbb2";
        QVERIFY(!OneClient::compareBundles(state, catalog).hasUpdate());
    }

    void oneClientCatalog()
    {
        auto data = R"({"versions": {
            "1.8.9": { "ornithe": [ { "path": "/oneclient/bundles/stable/1.8.9/ornithe/PvP.mrpack", "sha1": "AB" } ] },
            "1.21.1": { "fabric": [ { "path": "/oneclient/bundles/stable/1.21.1/fabric/QoL.mrpack", "sha1": "cd" },
                                    { "path": "/oneclient/bundles/stable/1.21.1/fabric/PvP.mrpack", "sha1": "ef" } ] }
        }})";
        auto catalog = OneClient::parseCatalog(QByteArray(data));
        QVERIFY(catalog.has_value());
        QCOMPARE(catalog->size(), 2);
        QCOMPARE(catalog->at(0).mcVersion, "1.21.1");  // newest first
        QCOMPARE(catalog->at(0).bundles.size(), 2);
        QCOMPARE(catalog->at(1).loader, "ornithe");
        QCOMPARE(catalog->at(1).bundles[0].sha1, "ab");
        QCOMPARE(catalog->at(1).bundles[0].url(), QUrl("https://data-v2.polyfrost.org/oneclient/bundles/stable/1.8.9/ornithe/PvP.mrpack"));
        QCOMPARE(catalog->at(1).bundles[0].guessedName(), "PvP");

        QVERIFY(!OneClient::parseCatalog("not json").has_value());

        QCOMPARE(OneClient::normalizeLoader("fabric-loader"), "fabric");
        QCOMPARE(OneClient::normalizeLoader("Neo"), "neoforge");
        QCOMPARE(OneClient::normalizeLoader("quilt_loader"), "quilt");
        QCOMPARE(OneClient::normalizeLoader("Ornithe"), "ornithe");
        QCOMPARE(OneClient::normalizeLoader("rift"), "");
    }
};

QTEST_GUILESS_MAIN(GitHubProviderTest)

#include "GitHubProvider_test.moc"
