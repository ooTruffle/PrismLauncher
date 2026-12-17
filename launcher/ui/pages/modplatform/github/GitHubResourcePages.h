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

#include <QIcon>
#include <QString>

class BaseInstance;

namespace ResourceDownload {

class ModPage;
class ResourceDownloadDialog;

namespace GitHub {
static inline QString displayName()
{
    return "GitHub";
}
static inline QIcon icon()
{
    return QIcon::fromTheme("github");
}
static inline QString id()
{
    return "github";
}
static inline QString debugName()
{
    return "GitHub";
}
static inline QString metaEntryBase()
{
    return "GitHubPacks";
}

/** A "GitHub" tab for the mod download dialog: paste a repository link, or search GitHub. */
ModPage* createModPage(ResourceDownloadDialog* dialog, BaseInstance& instance);
}  // namespace GitHub

}  // namespace ResourceDownload
