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

#include "GitHubResourcePages.h"

#include <QCoreApplication>

#include "minecraft/MinecraftInstance.h"
#include "minecraft/PackProfile.h"
#include "modplatform/github/GitHubAPI.h"
#include "ui/dialogs/ResourceDownloadDialog.h"
#include "ui/pages/modplatform/ModPage.h"
#include "ui/widgets/ModFilterWidget.h"

namespace ResourceDownload {

ModPage* GitHub::createModPage(ResourceDownloadDialog* dialog, BaseInstance& instance)
{
    auto& minecraft = static_cast<MinecraftInstance&>(instance);
    auto* profile = minecraft.getPackProfile();
    // releases don't say what they are made for, so the API picks the jar that suits this instance. The loaders must be
    // the ones the filter starts with (which honour the instance's loader override, e.g. Ornithe), or every version a jar
    // name doesn't tie to a loader would be filtered out
    auto* api = new GitHubAPI(profile->getComponentVersion("net.minecraft"), profile->getSupportedModLoadersOrOverride());

    ResourceProviderData data{
        .displayName = GitHub::displayName(),
        .icon = GitHub::icon(),
        .id = GitHub::id(),
        .metaEntryBase = GitHub::metaEntryBase(),
        .debugName = GitHub::debugName(),
    };
    auto* page = new ModPage(dialog, instance, std::move(data), api, ModFilterWidget::create(&minecraft, false, api));
    // freed once the page (and the models it owns, which use the API while they go) is completely gone
    QObject::connect(page, &QObject::destroyed, QCoreApplication::instance(),
                     [api] { QMetaObject::invokeMethod(QCoreApplication::instance(), [api] { delete api; }, Qt::QueuedConnection); });
    page->setSearchPlaceholder(QObject::tr("Paste a GitHub repository link, or search GitHub"));
    return page;
}

}  // namespace ResourceDownload
