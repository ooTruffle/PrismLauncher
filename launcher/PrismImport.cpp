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

#include "PrismImport.h"

#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>
#include <QtConcurrentRun>

#include <algorithm>

#include "Application.h"
#include "FileSystem.h"
#include "NullInstance.h"
#include "icons/IconList.h"
#include "icons/IconUtils.h"
#include "minecraft/auth/AccountList.h"
#include "settings/INIFile.h"
#include "settings/INISettingsObject.h"

namespace PrismImport {

namespace {
const QStringList s_configFiles = { "prismlauncher.cfg", "polymc.cfg", "multimc.cfg" };

QString configFile(const QString& dataDir)
{
    for (const auto& name : s_configFiles) {
        if (auto path = FS::PathCombine(dataDir, name); QFileInfo::exists(path)) {
            return path;
        }
    }
    return {};
}

QString instancesDir(const QString& dataDir)
{
    QString dir = "instances";
    if (auto config = configFile(dataDir); !config.isEmpty()) {
        INIFile ini;
        if (ini.loadFile(config)) {
            dir = ini.get("InstanceDir", dir).toString();
        }
    }
    return QDir::isAbsolutePath(dir) ? dir : FS::PathCombine(dataDir, dir);
}

// instance id -> group, from instgroups.json (kept next to the config, or in the instances folder by older versions)
QHash<QString, QString> readGroups(const QString& dataDir, const QString& instDir)
{
    QHash<QString, QString> groups;
    for (const auto& path : { FS::PathCombine(dataDir, "instgroups.json"), FS::PathCombine(instDir, "instgroups.json") }) {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) {
            continue;
        }
        const auto root = QJsonDocument::fromJson(file.readAll()).object();
        const auto mapping = root.value("groups").toObject();
        for (auto it = mapping.begin(); it != mapping.end(); ++it) {
            for (const auto& id : it.value().toObject().value("instances").toArray()) {
                groups.insert(id.toString(), it.key());
            }
        }
        if (!groups.isEmpty()) {
            break;
        }
    }
    return groups;
}
}  // namespace

QString sourceName(Source source)
{
    switch (source) {
        case Source::PolyMC:
            return "PolyMC";
        case Source::MultiMC:
            return "MultiMC";
        case Source::Prism:
        default:
            return "Prism Launcher";
    }
}

QString defaultDataDir(Source source)
{
    // this launcher keeps its data in <AppData>/<name>, so the others' are next to it
    const auto ours = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    auto sibling = [&ours](const QString& name) { return QDir::cleanPath(FS::PathCombine(ours, "..", "..", name)); };
    const auto home = QDir::homePath();

    QStringList candidates;
    switch (source) {
        case Source::Prism:
            candidates << sibling("PrismLauncher");
#if defined(Q_OS_LINUX)
            candidates << FS::PathCombine(home, ".var/app/org.prismlauncher.PrismLauncher/data/PrismLauncher");
#endif
            break;
        case Source::PolyMC:
            candidates << sibling("PolyMC");
#if defined(Q_OS_LINUX)
            candidates << FS::PathCombine(home, ".var/app/org.polymc.PolyMC/data/PolyMC");
#endif
            break;
        case Source::MultiMC:
            // MultiMC is portable on Windows: its data is next to MultiMC.exe, wherever that was unpacked
#if defined(Q_OS_LINUX)
            candidates << FS::PathCombine(home, ".local/share/multimc") << FS::PathCombine(home, ".multimc");
#elif defined(Q_OS_MACOS)
            candidates << sibling("MultiMC");
#endif
            break;
    }
    for (const auto& dir : candidates) {
        if (QDir::cleanPath(APPLICATION->dataRoot()) != dir && isDataDir(dir)) {
            return dir;
        }
    }
    return {};
}

bool isDataDir(const QString& dataDir)
{
    return !dataDir.isEmpty() && (!configFile(dataDir).isEmpty() || QDir(FS::PathCombine(dataDir, "instances")).exists());
}

QList<InstanceEntry> listInstances(const QString& dataDir)
{
    QList<InstanceEntry> entries;
    const auto instDir = instancesDir(dataDir);
    const auto groups = readGroups(dataDir, instDir);

    const QDir dir(instDir);
    for (const auto& info : dir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden)) {
        const auto cfg = FS::PathCombine(info.absoluteFilePath(), "instance.cfg");
        if (info.fileName().startsWith('.') || !QFileInfo::exists(cfg)) {
            continue;  // .LAUNCHER_TEMP, .tmp and other folders that are not instances
        }
        INIFile ini;
        ini.loadFile(cfg);
        InstanceEntry entry;
        entry.path = info.absoluteFilePath();
        entry.id = info.fileName();
        entry.name = ini.get("name", entry.id).toString();
        entry.iconKey = ini.get("iconKey", "default").toString();
        entry.group = groups.value(entry.id);
        entries << entry;
    }
    std::sort(entries.begin(), entries.end(),
              [](const InstanceEntry& a, const InstanceEntry& b) { return a.name.compare(b.name, Qt::CaseInsensitive) < 0; });
    return entries;
}

void importIcon(const QString& dataDir, const QString& iconKey)
{
    auto* icons = APPLICATION->icons();
    if (iconKey.isEmpty() || icons->icon(iconKey)) {
        return;  // built in, or already here
    }
    QDirIterator it(FS::PathCombine(dataDir, "icons"), QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QFileInfo file(it.next());
        if (file.completeBaseName() == iconKey && IconUtils::isIconSuffix(file.suffix())) {
            icons->installIcon(file.absoluteFilePath(), file.fileName());
            return;
        }
    }
}

bool importAccounts(const QString& dataDir)
{
    const auto source = FS::PathCombine(dataDir, "accounts.json");
    auto accounts = APPLICATION->accounts();
    if (!QFileInfo::exists(source) || accounts->count() > 0) {
        return false;
    }
    const auto target = FS::PathCombine(APPLICATION->dataRoot(), "accounts.json");
    QFile::remove(target);
    if (!QFile::copy(source, target)) {
        qWarning() << "Could not copy the accounts from" << source;
        return false;
    }
    return accounts->loadList();
}

InstanceImportTask::InstanceImportTask(InstanceEntry entry, Source source) : m_entry(std::move(entry)), m_source(source)
{
    setName(m_entry.name);
    setIcon(m_entry.iconKey);
    setGroup(m_entry.group);
}

void InstanceImportTask::executeTask()
{
    setStatus(tr("Copying %1 from %2...").arg(m_entry.name, sourceName(m_source)));
    m_copyFuture = QtConcurrent::run(QThreadPool::globalInstance(), [this] {
        FS::copy copy(m_entry.path, m_stagingPath);
        copy(true);
        setProgress(0, copy.totalCopied());
        connect(&copy, &FS::copy::fileCopied, this, [this] { setProgress(m_progress + 1, m_progressTotal); });
        return copy();
    });
    connect(&m_copyWatcher, &QFutureWatcher<bool>::finished, this, &InstanceImportTask::copyFinished);
    m_copyWatcher.setFuture(m_copyFuture);
}

bool InstanceImportTask::abort()
{
    m_copyFuture.cancel();
    return Task::abort();
}

void InstanceImportTask::copyFinished()
{
    if (m_copyFuture.isCanceled()) {
        emitFailed(tr("Copying %1 was cancelled.").arg(m_entry.name));
        return;
    }
    if (!m_copyFuture.result()) {
        emitFailed(tr("Could not copy the instance folder %1.").arg(m_entry.path));
        return;
    }
    // the copy gets its own id, like a copied instance, and keeps its name, icon and play time
    auto settings = std::make_unique<INISettingsObject>(FS::PathCombine(m_stagingPath, "instance.cfg"));
    NullInstance inst(m_globalSettings, std::move(settings), m_stagingPath);
    inst.setName(name());
    inst.setIconKey(m_instIcon);
    inst.regenerateUuid();
    emitSucceeded();
}

}  // namespace PrismImport
