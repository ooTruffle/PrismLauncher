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

#include <QFuture>
#include <QFutureWatcher>
#include <QList>
#include <QString>

#include "InstanceTask.h"

/**
 * Bringing data over from an existing Prism Launcher installation: its instances, their icons and its accounts.
 * Nothing in the Prism Launcher folder is changed; everything is copied.
 */
namespace PrismImport {

/** The usual data folder of Prism Launcher for this user, or an empty string when there is none. */
QString defaultDataDir();

/** True if the folder looks like the data folder of Prism Launcher (or a launcher like it). */
bool isDataDir(const QString& dataDir);

struct InstanceEntry {
    QString path;     // folder of the instance
    QString id;       // name of that folder
    QString name;     // name shown in the launcher
    QString iconKey;  // icon of the instance
    QString group;    // group the instance is in, if any
};

/** The instances in a Prism Launcher data folder, sorted by name. */
QList<InstanceEntry> listInstances(const QString& dataDir);

/** Copies the icon of an instance into this launcher's icons, unless it is a built-in one or already there. */
void importIcon(const QString& dataDir, const QString& iconKey);

/**
 * Copies the accounts of Prism Launcher, but only when there are no accounts here yet, so none are lost.
 * Returns false (and leaves the accounts alone) otherwise or when there is nothing to copy.
 */
bool importAccounts(const QString& dataDir);

/** Copies one instance folder of Prism Launcher as a new instance. */
class InstanceImportTask : public InstanceTask {
    Q_OBJECT
   public:
    explicit InstanceImportTask(InstanceEntry entry);

   protected:
    void executeTask() override;
    bool abort() override;

   private:
    void copyFinished();

    InstanceEntry m_entry;
    QFuture<bool> m_copyFuture;
    QFutureWatcher<bool> m_copyWatcher;
};

}  // namespace PrismImport
