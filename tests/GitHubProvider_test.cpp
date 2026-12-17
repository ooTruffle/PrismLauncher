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
