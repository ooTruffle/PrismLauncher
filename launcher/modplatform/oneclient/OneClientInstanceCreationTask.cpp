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

#include "OneClientInstanceCreationTask.h"

#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>

#include "Application.h"
#include "BuildConfig.h"
#include "FileSystem.h"
#include "MMCZip.h"
#include "Version.h"
#include "minecraft/MinecraftInstance.h"
#include "minecraft/PackProfile.h"
#include "minecraft/mod/Mod.h"
#include "minecraft/mod/tasks/LocalModParseTask.h"
#include "modplatform/EnsureMetadataTask.h"
#include "modplatform/github/GitHubEnsureMetadataTask.h"
#include "modplatform/helpers/GitHubHelpers.h"
#include "modplatform/packwiz/Packwiz.h"
#include "net/ChecksumValidator.h"
#include "net/NetJob.h"
#include "net/Request.h"
#include "settings/INISettingsObject.h"
#include "tasks/SequentialTask.h"
#include "ui/pages/modplatform/OptionalModDialog.h"

namespace OneClient {

namespace {
constexpr auto ORNITHE_META = "https://meta.ornithemc.net";
constexpr auto ORNITHE_MAVEN = "https://maven.ornithemc.net/releases/";
constexpr auto ROOT = "minecraft";
constexpr auto JAVA_COMPONENT = "org.polyfrost.oneclient.java";

const QStringList s_indexedFolders = { "mods", "resourcepacks", "shaderpacks" };

QString componentForLoader(const QString& loader)
{
    if (loader == "fabric" || loader == "ornithe") {
        return "net.fabricmc.fabric-loader";
    }
    if (loader == "quilt") {
        return "org.quiltmc.quilt-loader";
    }
    if (loader == "forge") {
        return "net.minecraftforge";
    }
    if (loader == "neoforge") {
        return "net.neoforged";
    }
    return {};
}

QString sha1OfFile(const QString& path)
{
    QFile file(path);
    if (!file.open(QFile::ReadOnly)) {
        return {};
    }
    QCryptographicHash hash(QCryptographicHash::Sha1);
    hash.addData(&file);
    return hash.result().toHex();
}
}  // namespace

InstanceCreationTask::InstanceCreationTask(GameVersion version, QList<Bundle> bundles, QWidget* parent, Channel channel)
    : m_version(std::move(version)), m_bundles(std::move(bundles)), m_parent(parent), m_channel(channel)
{}

void InstanceCreationTask::setUpdateOf(MinecraftInstance* instance)
{
    m_oldInstance = instance;
    m_oldState.reset();
    if (instance) {
        if (auto state = loadPackState(instance->instanceRoot())) {
            m_oldState = state.value();
            m_channel = state->channel;
        }
    }
}

InstanceCreationTask::~InstanceCreationTask()
{
    qDeleteAll(m_modrinthResources);
    qDeleteAll(m_githubResources);
}

bool InstanceCreationTask::abort()
{
    if (!canAbort()) {
        return false;
    }
    if (m_task) {
        m_task->abort();
    }
    return InstanceTask::abort();
}

void InstanceCreationTask::executeTask()
{
    if (m_bundles.isEmpty()) {
        emitFailed(tr("No OneClient bundle was selected."));
        return;
    }

    m_mcVersion = m_version.mcVersion;
    m_loader = normalizeLoader(m_version.loader);
    for (const auto& bundle : m_bundles) {
        if (!bundle.mcVersion.isEmpty() && bundle.mcVersion != m_mcVersion) {
            logWarning(tr("Bundle '%1' is made for Minecraft %2, not %3.").arg(bundle.displayName(), bundle.mcVersion, m_mcVersion));
        }
        // if the bundles disagree on the loader version, use the newest one
        if (!bundle.loaderVersion.isEmpty() && (m_loaderVersion.isEmpty() || Version(bundle.loaderVersion) > Version(m_loaderVersion))) {
            m_loaderVersion = bundle.loaderVersion;
        }
    }
    if (m_loader != "vanilla" && m_loaderVersion.isEmpty()) {
        emitFailed(tr("The OneClient bundles don't say which %1 version to use.").arg(loaderDisplayName(m_loader)));
        return;
    }
    if (m_loader.isEmpty()) {
        emitFailed(tr("Unsupported mod loader: %1").arg(m_version.loader));
        return;
    }

    if (!collectFiles() || !extractOverrides()) {
        return;
    }
    recordOverrides();
    if (m_oldInstance) {
        prepareUpdate();
    }

    if (m_loader == "ornithe") {
        fetchOrnitheSetup();
    } else {
        createInstance();
    }
}

bool InstanceCreationTask::collectFiles()
{
    // several bundles can ship the same file: the first one wins, but it's installed if any bundle enables it
    QHash<QString, qsizetype> byPath;
    QList<BundleFile> optional;
    QHash<QString, QString> optionalNames;

    for (const auto& bundle : m_bundles) {
        for (const auto& file : bundle.files) {
            if (auto it = byPath.find(file.path); it != byPath.end()) {
                if (file.enabled) {
                    m_files[*it].disabled = false;
                }
                continue;
            }
            if (!file.enabled && file.hidden) {
                continue;
            }
            byPath.insert(file.path, m_files.size());
            m_files << File{
                .path = file.path, .sha1 = file.sha1, .sha512 = file.sha512, .downloads = file.downloads, .disabled = !file.enabled
            };
            if (file.isOptional()) {
                optional << file;
            }
        }
    }

    // ask about the optional files that are still optional after merging the bundles; when updating, only about new ones
    QStringList optionalPaths;
    for (const auto& file : optional) {
        if (!m_files[byPath[file.path]].disabled) {
            continue;
        }
        m_state.offeredOptional << file.path;
        if (m_oldState && m_oldState->offeredOptional.contains(file.path)) {
            m_files[byPath[file.path]].disabled = !m_oldState->chosenOptional.contains(file.path);
        } else {
            optionalPaths << file.path;
        }
    }
    if (!optionalPaths.isEmpty()) {
        OptionalModDialog dialog(m_parent, optionalPaths);
        if (dialog.exec() == QDialog::Rejected) {
            emitAborted();
            return false;
        }
        for (const auto& path : dialog.getResult()) {
            m_files[byPath[path]].disabled = false;
        }
    }
    for (const auto& path : m_state.offeredOptional) {
        if (!m_files[byPath[path]].disabled) {
            m_state.chosenOptional << path;
        }
    }

    return true;
}

bool InstanceCreationTask::extractOverrides()
{
    setStatus(tr("Extracting bundle files..."));
    const auto mcPath = FS::PathCombine(m_stagingPath, ROOT);
    for (const auto& bundle : m_bundles) {
        MMCZip::ArchiveReader zip(bundle.archivePath);
        if (auto res = zip.collectFiles(); !res) {
            emitFailed(tr("Could not read bundle '%1': %2").arg(bundle.displayName(), res.error()));
            return false;
        }
        for (const auto& folder : { QString("overrides"), QString("client-overrides") }) {
            bool hasFolder = std::ranges::any_of(zip.getFiles(), [&folder](const QString& f) { return f.startsWith(folder + '/'); });
            if (!hasFolder) {
                continue;
            }
            if (auto res = MMCZip::extractDir(bundle.archivePath, folder, mcPath); !res) {
                emitFailed(tr("Could not extract the %1 of bundle '%2': %3").arg(folder, bundle.displayName(), res.error()));
                return false;
            }
        }
    }
    return true;
}

void InstanceCreationTask::recordOverrides()
{
    const QDir root(FS::PathCombine(m_stagingPath, ROOT));
    QDirIterator it(root.absolutePath(), QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const auto path = it.next();
        m_state.overrides.insert(root.relativeFilePath(path), sha1OfFile(path));
    }
}

void InstanceCreationTask::prepareUpdate()
{
    const auto oldRoot = m_oldInstance->gameRoot();
    const QDir oldDir(oldRoot);
    const QDir stagingRoot(FS::PathCombine(m_stagingPath, ROOT));
    auto existsInOld = [&oldDir](const QString& path) {
        return QFile::exists(oldDir.absoluteFilePath(path)) || QFile::exists(oldDir.absoluteFilePath(path + ".disabled"));
    };

    QSet<QString> unchangedPaths;
    for (auto& file : m_files) {
        // keep bundle files the user turned off turned off
        if (QFile::exists(oldDir.absoluteFilePath(file.path + ".disabled")) && !QFile::exists(oldDir.absoluteFilePath(file.path))) {
            file.disabled = true;
        }
        const auto oldSha1 = m_oldState ? m_oldState->files.value(file.path) : QString();
        if (!oldSha1.isEmpty() && oldSha1.compare(file.sha1, Qt::CaseInsensitive) == 0 && existsInOld(file.path)) {
            file.unchanged = true;
            unchangedPaths.insert(file.path);
        }
    }

    // bundle files that are gone or changed go away, with their metadata
    if (m_oldState) {
        for (auto it = m_oldState->files.begin(); it != m_oldState->files.end(); ++it) {
            if (unchangedPaths.contains(it.key())) {
                continue;
            }
            scheduleToDelete(m_parent, oldDir, it.key(), true);
            scheduleMetadataRemoval(oldRoot, it.key());
        }
    }

    // overrides (mostly configs) only replace the user's copy when the bundle changed them
    for (auto it = m_state.overrides.begin(); it != m_state.overrides.end(); ++it) {
        if (!QFile::exists(oldDir.absoluteFilePath(it.key()))) {
            continue;
        }
        const auto oldSha1 = m_oldState ? m_oldState->overrides.value(it.key()) : QString();
        if (oldSha1.isEmpty() || oldSha1 == it.value()) {
            QFile::remove(stagingRoot.absoluteFilePath(it.key()));
        }
    }

    setOverride(true, m_oldInstance->id());
}

void InstanceCreationTask::scheduleMetadataRemoval(const QString& gameRoot, const QString& relPath)
{
    const auto folder = relPath.section('/', 0, 0);
    if (!s_indexedFolders.contains(folder)) {
        return;
    }
    const auto fileName = relPath.section('/', -1);
    const QDir indexDir(FS::PathCombine(gameRoot, folder, ".index"));
    for (const auto& entry : indexDir.entryList({ "*.pw.toml" }, QDir::Files)) {
        auto slug = entry.chopped(QString(".pw.toml").size());
        auto mod = Packwiz::V1::getIndexForMod(indexDir, slug);
        auto name = mod.filename;
        if (name.endsWith(".disabled")) {
            name.chop(QString(".disabled").size());
        }
        if (mod.isValid() && name == fileName) {
            m_filesToRemove << indexDir.absoluteFilePath(entry);
        }
    }
}

// --- Ornithe -----------------------------------------------------------------------------------------------------
// Prism has no Ornithe component in its metadata, so it is set up the same way the Ornithe installer does for
// Prism / MultiMC: Fabric Loader from Prism's metadata, plus local patches for Ornithe's intermediary mappings
// and the extra libraries Ornithe needs for this Minecraft version.

void InstanceCreationTask::fetchOrnitheSetup()
{
    setStatus(tr("Getting Ornithe information..."));
    auto job = makeShared<NetJob>("Ornithe generations", APPLICATION->network());
    auto [action, response] = Net::Request::makeByteArray(QUrl(QString("%1/v3/versions/intermediary_generations").arg(ORNITHE_META)));
    job->addNetAction(action);
    connect(job.get(), &Task::succeeded, this, [this, response] {
        auto obj = QJsonDocument::fromJson(*response).object();
        m_ornitheGeneration = obj.value("stableIntermediaryGeneration").toInt(m_ornitheGeneration);
        fetchOrnitheIntermediary();
    });
    connect(job.get(), &Task::failed, this, [this](const QString& reason) {
        logWarning(tr("Could not get Ornithe's intermediary generations, assuming generation %1: %2").arg(m_ornitheGeneration).arg(reason));
        fetchOrnitheIntermediary();
    });
    connect(job.get(), &Task::aborted, this, &InstanceCreationTask::emitAborted);
    m_task = job;
    job->start();
}

void InstanceCreationTask::fetchOrnitheIntermediary()
{
    auto job = makeShared<NetJob>("Ornithe intermediary", APPLICATION->network());
    auto [action, response] = Net::Request::makeByteArray(
        QUrl(QString("%1/v3/versions/gen%2/intermediary/%3").arg(ORNITHE_META).arg(m_ornitheGeneration).arg(m_mcVersion)));
    job->addNetAction(action);
    connect(job.get(), &Task::succeeded, this, [this, response] {
        for (const auto& value : QJsonDocument::fromJson(*response).array()) {
            const auto obj = value.toObject();
            const auto version = obj.value("version").toString();
            if (version != m_mcVersion && version != m_mcVersion + "-client") {
                continue;
            }
            auto maven = obj.value("maven").toString();
            if (maven.endsWith(':' + version)) {
                maven.chop(version.size() + 1);
            }
            m_intermediaryMaven = maven;
            m_intermediaryVersion = version;
            break;
        }
        if (m_intermediaryMaven.isEmpty()) {
            emitFailed(tr("Ornithe has no intermediary mappings for Minecraft %1.").arg(m_mcVersion));
            return;
        }
        fetchOrnitheLibraries();
    });
    connect(job.get(), &Task::failed, this,
            [this](const QString& reason) { emitFailed(tr("Could not get Ornithe's intermediary mappings: %1").arg(reason)); });
    connect(job.get(), &Task::aborted, this, &InstanceCreationTask::emitAborted);
    m_task = job;
    job->start();
}

void InstanceCreationTask::fetchOrnitheLibraries()
{
    auto job = makeShared<NetJob>("Ornithe libraries", APPLICATION->network());
    auto [action, response] = Net::Request::makeByteArray(
        QUrl(QString("%1/v3/versions/gen%2/libraries/%3").arg(ORNITHE_META).arg(m_ornitheGeneration).arg(m_mcVersion)));
    job->addNetAction(action);
    connect(job.get(), &Task::succeeded, this, [this, response] {
        m_ornitheLibraries = QJsonDocument::fromJson(*response).array();
        fetchOrnitheProfile();
    });
    connect(job.get(), &Task::failed, this, [this](const QString& reason) {
        logWarning(tr("Could not get Ornithe's library upgrades: %1").arg(reason));
        fetchOrnitheProfile();
    });
    connect(job.get(), &Task::aborted, this, &InstanceCreationTask::emitAborted);
    m_task = job;
    job->start();
}

void InstanceCreationTask::fetchOrnitheProfile()
{
    auto job = makeShared<NetJob>("Ornithe profile", APPLICATION->network());
    auto [action, response] = Net::Request::makeByteArray(QUrl(QString("%1/v3/versions/gen%2/fabric-loader/%3/%4/profile/json")
                                                                   .arg(ORNITHE_META)
                                                                   .arg(m_ornitheGeneration)
                                                                   .arg(m_intermediaryVersion, m_loaderVersion)));
    job->addNetAction(action);
    connect(job.get(), &Task::succeeded, this, [this, response] {
        m_ornitheJvmArgs = QJsonDocument::fromJson(*response).object().value("arguments").toObject().value("jvm").toArray();
        createInstance();
    });
    connect(job.get(), &Task::failed, this, [this](const QString& reason) {
        logWarning(tr("Could not get Ornithe's launch profile: %1").arg(reason));
        createInstance();
    });
    connect(job.get(), &Task::aborted, this, &InstanceCreationTask::emitAborted);
    m_task = job;
    job->start();
}

bool InstanceCreationTask::writeOrnithePatches()
{
    auto* components = m_instance->getPackProfile();

    auto writePatch = [components](const QString& uid, const QJsonObject& patch) {
        const auto path = components->patchFilePathForUid(uid);
        FS::ensureFilePathExists(path);
        QFile file(path);
        if (!file.open(QFile::WriteOnly)) {
            return false;
        }
        return file.write(QJsonDocument(patch).toJson()) > 0;
    };

    QJsonObject intermediary{
        { "formatVersion", 1 },
        { "name", "Intermediary Mappings" },
        { "uid", "net.fabricmc.intermediary" },
        { "version", m_intermediaryVersion },
        { "type", "release" },
        { "libraries",
          QJsonArray{ QJsonObject{ { "name", m_intermediaryMaven + ':' + m_intermediaryVersion }, { "url", ORNITHE_MAVEN } } } },
        { "requires", QJsonArray{ QJsonObject{ { "uid", "net.minecraft" }, { "equals", m_mcVersion } } } },
    };
    QJsonArray jvmArgs;
    for (const auto& arg : m_ornitheJvmArgs) {
        if (arg.isString()) {  // conditional arguments aren't supported in patches
            jvmArgs.append(arg);
        }
    }
    if (!jvmArgs.isEmpty()) {
        intermediary.insert("+jvmArgs", jvmArgs);
    }
    if (!writePatch("net.fabricmc.intermediary", intermediary)) {
        return false;
    }
    components->setComponentVersion("net.fabricmc.intermediary", m_intermediaryVersion);

    // extra libraries (e.g. newer LWJGL natives or fixes) as their own components, named after their maven group/artifact
    for (const auto& value : m_ornitheLibraries) {
        const auto lib = value.toObject();
        const auto name = lib.value("name").toString();
        const auto parts = name.split(':');
        if (parts.size() < 3) {
            continue;
        }
        const auto uid = parts[0] + '.' + parts[1];
        QJsonObject patch{
            { "formatVersion", 1 },
            { "name", parts[1] },
            { "uid", uid },
            { "version", parts[2] },
            { "type", "release" },
            { "libraries", QJsonArray{ QJsonObject{ { "name", name }, { "url", lib.value("url").toString(ORNITHE_MAVEN) } } } },
        };
        if (!writePatch(uid, patch)) {
            return false;
        }
        components->setComponentVersion(uid, parts[2]);
    }
    return true;
}

// OneClient bundles can require a newer Java than Minecraft itself (Java 25 for 1.8.9, for OneConfig).
// A small local component lists it, so automatic Java selection / download picks it before Minecraft's own choice.
bool InstanceCreationTask::writeJavaRequirement()
{
    int javaMajor = 0;
    for (const auto& bundle : m_bundles) {
        if (bundle.javaVersionOverride) {
            javaMajor = std::max(javaMajor, *bundle.javaVersionOverride);
        }
    }
    if (javaMajor <= 0) {
        return true;
    }

    // names of Mojang's Java runtimes, used as the folder name for downloaded Java
    static const QHash<int, QString> s_runtimeNames = {
        { 8, "jre-legacy" },          { 16, "java-runtime-alpha" },   { 17, "java-runtime-gamma" },
        { 21, "java-runtime-delta" }, { 25, "java-runtime-epsilon" },
    };

    QJsonObject patch{
        { "formatVersion", 1 },    { "name", "OneClient Java requirement" },
        { "uid", JAVA_COMPONENT }, { "version", QString::number(javaMajor) },
        { "type", "release" },     { "compatibleJavaMajors", QJsonArray{ javaMajor } },
    };
    if (auto name = s_runtimeNames.value(javaMajor); !name.isEmpty()) {
        patch.insert("compatibleJavaName", name);
    }

    auto* components = m_instance->getPackProfile();
    const auto path = components->patchFilePathForUid(JAVA_COMPONENT);
    FS::ensureFilePathExists(path);
    QFile file(path);
    if (!file.open(QFile::WriteOnly) || file.write(QJsonDocument(patch).toJson()) <= 0) {
        return false;
    }
    // appended last, so it is applied after Minecraft and takes priority
    components->setComponentVersion(JAVA_COMPONENT, QString::number(javaMajor));
    return true;
}

// --- Instance ----------------------------------------------------------------------------------------------------

void InstanceCreationTask::createInstance()
{
    setStatus(tr("Creating instance..."));

    const auto configPath = FS::PathCombine(m_stagingPath, "instance.cfg");
    if (m_oldInstance) {
        // keep the instance's settings (Java, memory, ...)
        QFile::copy(FS::PathCombine(m_oldInstance->instanceRoot(), "instance.cfg"), configPath);
    }
    auto instanceSettings = std::make_unique<INISettingsObject>(configPath);
    m_instance = std::make_unique<MinecraftInstance>(m_globalSettings, std::move(instanceSettings), m_stagingPath);

    auto* components = m_instance->getPackProfile();
    components->buildingFromScratch();
    components->setComponentVersion("net.minecraft", m_mcVersion, true);

    if (m_loader == "ornithe" && !writeOrnithePatches()) {
        emitFailed(tr("Could not write the Ornithe patches."));
        return;
    }
    if (const auto uid = componentForLoader(m_loader); !uid.isEmpty()) {
        components->setComponentVersion(uid, m_loaderVersion);
    }

    if (!writeJavaRequirement()) {
        emitFailed(tr("Could not write the Java requirement of the bundles."));
        return;
    }

    if (m_instIcon != "default") {
        m_instance->setIconKey(m_instIcon);
    }
    m_instance->setName(name());

    QStringList versionNames;
    QCryptographicHash versionHash(QCryptographicHash::Sha1);
    for (const auto& bundle : m_bundles) {
        versionHash.addData(bundle.ref.remotePath.toUtf8());
        versionHash.addData(bundle.ref.sha1.toUtf8());
        if (!bundle.versionId.isEmpty() && !versionNames.contains(bundle.versionId)) {
            versionNames << bundle.versionId;
        }
    }
    const auto packId = QString("%1/%2").arg(m_mcVersion, m_version.loader);
    const auto packName = QString("OneClient %1").arg(m_mcVersion);
    const auto versionId = QString(versionHash.result().toHex().left(12));
    m_instance->setManagedPack("oneclient", packId, packName, versionId, versionNames.join(", "));
    if (m_oldInstance) {
        // the instance already loaded in the launcher shows the new version right away
        m_oldInstance->setManagedPack("oneclient", packId, packName, versionId, versionNames.join(", "));
    }
    m_instance->saveNow();

    downloadMods();
}

void InstanceCreationTask::downloadMods()
{
    auto job = makeShared<NetJob>(tr("OneClient mod download"), APPLICATION->network());

    const auto root = FS::PathCombine(m_stagingPath, ROOT);
    const auto rootUrl = QUrl::fromLocalFile(root);
    for (auto& file : m_files) {
        if (file.unchanged) {
            continue;
        }
        auto relPath = FS::RemoveInvalidPathChars(file.path);
        if (file.disabled) {
            relPath += ".disabled";
        }
        const auto target = FS::PathCombine(root, relPath);
        if (!rootUrl.isParentOf(QUrl::fromLocalFile(target))) {
            // the path leads outside of the instance, refuse it
            emitFailed(
                tr("One of the files has a path that leads to an arbitrary location (%1). This is a security risk and isn't allowed.")
                    .arg(file.path));
            return;
        }

        auto dl = Net::Request::makeFile(QUrl(file.downloads.first()), target);
        if (!file.sha512.isEmpty()) {
            dl->addValidator(new Net::ChecksumValidator(QCryptographicHash::Sha512, file.sha512));
        } else if (!file.sha1.isEmpty()) {
            dl->addValidator(new Net::ChecksumValidator(QCryptographicHash::Sha1, file.sha1));
        }
        job->addNetAction(dl);
    }

    connect(job.get(), &NetJob::succeeded, this, &InstanceCreationTask::writeMetadata);
    connect(job.get(), &NetJob::failed, this, &InstanceCreationTask::emitFailed);
    connect(job.get(), &NetJob::aborted, this, &InstanceCreationTask::emitAborted);
    connect(job.get(), &NetJob::progress, this, [this](qint64 current, qint64 total) {
        setDetails(tr("%1 out of %2 complete").arg(current).arg(total));
        setProgress(current, total);
    });
    connect(job.get(), &NetJob::stepProgress, this, &InstanceCreationTask::propagateStepProgress);

    setStatus(tr("Downloading mods..."));
    setAbortable(true);
    m_task = job;
    job->start();
}

void InstanceCreationTask::writeMetadata()
{
    setStatus(tr("Writing mod metadata..."));
    const auto root = FS::PathCombine(m_stagingPath, ROOT);

    QSet<ModLoaderType> loaders;
    if (m_loader == "ornithe") {
        loaders = { ModLoaderType::Ornithe, ModLoaderType::Fabric };
    } else if (auto loader = ModLoaderType::fromString(m_loader); loader.isValid()) {
        loaders = { loader };
    }

    for (const auto& file : m_files) {
        const auto folder = file.path.section('/', 0, 0);
        if (file.unchanged || !s_indexedFolders.contains(folder)) {
            continue;
        }
        auto fileName = file.path.section('/', -1);
        if (file.disabled) {
            fileName += ".disabled";
        }
        const QDir indexDir(FS::PathCombine(root, folder, ".index"));

        // GitHub releases: write GitHub metadata so the launcher can look for newer releases
        const auto url = QUrl(file.downloads.first());
        if (auto asset = ModPlatform::parseGitHubReleaseUrl(url)) {
            ModPlatform::writeGitHubMetadata(indexDir, *asset, {}, fileName, "sha1", file.sha1, { m_mcVersion }, loaders);
            continue;
        }
        // Modrinth CDN: let Modrinth fill in the metadata, as for Modrinth packs
        if (folder == "mods" && url.host() == BuildConfig.MODRINTH_DOWNLOAD_HOST) {
            auto* mod = new Mod(QFileInfo(FS::PathCombine(root, folder, fileName)));
            ModDetails details;
            details.mod_id = mod->fileinfo().absoluteFilePath();
            mod->setDetails(details);
            m_modrinthResources << mod;
            continue;
        }
        // anything else: use the GitHub repository the mod names in its own metadata ("sources" in fabric.mod.json)
        if (folder == "mods") {
            auto* mod = new Mod(QFileInfo(FS::PathCombine(root, folder, fileName)));
            ModUtils::process(*mod);
            const auto& details = mod->details();
            if (auto repo = ModPlatform::gitHubRepoOfMod(details.source_url, details.homeurl, details.issue_tracker); !repo.isEmpty()) {
                m_githubRepos.insert(mod, repo);
                m_githubResources << mod;
            } else {
                delete mod;
            }
        }
    }

    if (m_modrinthResources.isEmpty() && m_githubRepos.isEmpty()) {
        finish();
        return;
    }

    const QDir modsIndex(FS::PathCombine(root, "mods", ".index"));
    auto seq = makeShared<SequentialTask>(tr("Mod metadata"));
    if (!m_modrinthResources.isEmpty()) {
        auto ensureMetadata = makeShared<EnsureMetadataTask>(m_modrinthResources, modsIndex, ModPlatform::ResourceProvider::MODRINTH);
        if (auto hashing = ensureMetadata->getHashingTask()) {
            seq->addTask(hashing);
        }
        seq->addTask(ensureMetadata);
    }
    if (!m_githubRepos.isEmpty()) {
        seq->addTask(makeShared<GitHubEnsureMetadataTask>(m_githubRepos, modsIndex));
    }
    // metadata is a convenience, a failure here must not fail the whole instance
    connect(seq.get(), &Task::finished, this, &InstanceCreationTask::finish);
    connect(seq.get(), &Task::progress, this, &InstanceCreationTask::setProgress);
    connect(seq.get(), &Task::stepProgress, this, &InstanceCreationTask::propagateStepProgress);
    m_task = seq;
    seq->start();
}

void InstanceCreationTask::finish()
{
    if (!isRunning()) {
        return;
    }
    setAbortable(false);

    m_state.channel = m_channel;
    m_state.mcVersion = m_mcVersion;
    m_state.loader = m_version.loader;
    m_state.bundles.clear();
    m_state.bundleNames.clear();
    for (const auto& bundle : m_bundles) {
        m_state.bundles << bundle.ref;
        m_state.bundleNames << bundle.displayName();
    }
    for (const auto& file : m_files) {
        m_state.files.insert(file.path, file.sha1);
    }
    savePackState(m_stagingPath, m_state);

    if (shouldOverride()) {
        setStatus(tr("Removing old bundle files..."));
        for (const auto& path : m_filesToRemove) {
            if (QFile::exists(path) && !QFile::remove(path)) {
                logWarning(tr("Could not remove %1").arg(path));
            }
        }
    }
    downloadFiles(m_instance.get());
}

}  // namespace OneClient
