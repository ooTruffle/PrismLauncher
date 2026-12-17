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

#include "OneClientPage.h"

#include <QComboBox>
#include <QCryptographicHash>
#include <QFile>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QSplitter>
#include <QTextBrowser>
#include <QVBoxLayout>

#include "Application.h"
#include "modplatform/oneclient/OneClientInstanceCreationTask.h"
#include "net/Request.h"
#include "ui/dialogs/NewInstanceDialog.h"

namespace {
bool cachedArchiveIsValid(const OneClient::BundleRef& ref)
{
    QFile file(OneClient::cacheEntry(ref)->getFullPath());
    if (!file.open(QFile::ReadOnly)) {
        return false;
    }
    if (ref.sha1.isEmpty()) {
        return true;
    }
    QCryptographicHash hash(QCryptographicHash::Sha1);
    hash.addData(&file);
    return hash.result().toHex() == ref.sha1.toLatin1();
}
}  // namespace

OneClientPage::OneClientPage(NewInstanceDialog* dialog, QWidget* parent) : QWidget(parent), m_dialog(dialog), m_progress(this, false)
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);

    auto* top = new QHBoxLayout();
    m_info = new QLabel(this);
    m_info->setWordWrap(true);
    top->addWidget(m_info, 1);
    m_channel = new QComboBox(this);
    m_channel->addItem(tr("Stable"), static_cast<int>(OneClient::Channel::Stable));
    m_channel->addItem(tr("Nightly"), static_cast<int>(OneClient::Channel::Nightly));
    top->addWidget(m_channel);
    layout->addLayout(top);

    m_progress.hideIfInactive(true);
    m_progress.setFixedHeight(24);
    m_progress.progressFormat("");
    layout->addWidget(&m_progress);

    auto* splitter = new QSplitter(Qt::Horizontal, this);
    m_versionList = new QListWidget(splitter);
    auto* right = new QSplitter(Qt::Vertical, splitter);
    m_bundleList = new QListWidget(right);
    m_details = new QTextBrowser(right);
    m_details->setOpenExternalLinks(true);
    splitter->setStretchFactor(0, 1);
    splitter->setStretchFactor(1, 2);
    layout->addWidget(splitter, 1);

    connect(m_channel, &QComboBox::currentIndexChanged, this, [this] {
        m_catalogLoaded = false;
        loadCatalog();
    });
    connect(m_versionList, &QListWidget::currentRowChanged, this, &OneClientPage::onVersionChanged);
    connect(m_bundleList, &QListWidget::itemChanged, this, &OneClientPage::onBundleItemChanged);
    connect(m_bundleList, &QListWidget::currentRowChanged, this, &OneClientPage::updateDetails);

    retranslate();
}

void OneClientPage::retranslate()
{
    m_info->setText(
        tr("Create an instance from <a href=\"https://polyfrost.org/projects/oneclient\">OneClient</a>'s bundles. "
           "Pick a Minecraft version, then the bundles to put in the instance."));
    m_info->setOpenExternalLinks(true);
}

void OneClientPage::openedImpl()
{
    if (!m_catalogLoaded) {
        loadCatalog();
    }
    suggestCurrent();
}

void OneClientPage::loadCatalog()
{
    if (m_catalogJob) {
        m_catalogJob->abort();
    }
    if (m_bundleJob) {
        m_bundleJob->abort();
    }
    m_versionList->clear();
    m_bundleList->clear();
    m_details->clear();
    m_versions.clear();
    m_bundles.clear();
    m_loadedVersion = -1;
    suggestCurrent();

    const auto channel = static_cast<OneClient::Channel>(m_channel->currentData().toInt());
    m_catalogJob = makeShared<NetJob>(tr("OneClient bundle catalog"), APPLICATION->network());
    auto [action, response] = Net::Request::makeByteArray(OneClient::catalogUrl(channel));
    m_catalogJob->addNetAction(action);
    connect(m_catalogJob.get(), &NetJob::succeeded, this, [this, response] {
        auto data = *response;
        m_catalogJob.reset();
        onCatalogLoaded(data);
    });
    connect(m_catalogJob.get(), &NetJob::failed, this, [this](const QString& reason) {
        m_catalogJob.reset();
        m_details->setText(tr("Could not get the OneClient bundle catalog:\n%1").arg(reason));
    });
    m_progress.watch(m_catalogJob.get());
    m_catalogJob->start();
}

void OneClientPage::onCatalogLoaded(const QByteArray& data)
{
    auto versions = OneClient::parseCatalog(data);
    if (!versions) {
        m_details->setText(versions.error());
        return;
    }
    m_catalogLoaded = true;
    m_versions = versions.value();

    QSignalBlocker blocker(m_versionList);
    for (const auto& version : m_versions) {
        auto* item = new QListWidgetItem(version.displayName(), m_versionList);
        item->setToolTip(tr("%n bundle(s)", "", static_cast<int>(version.bundles.size())));
    }
    blocker.unblock();
    if (!m_versions.isEmpty()) {
        m_versionList->setCurrentRow(0);
    }
}

void OneClientPage::onVersionChanged()
{
    const auto row = m_versionList->currentRow();
    if (row < 0 || row >= m_versions.size()) {
        return;
    }
    loadBundles(row);
}

void OneClientPage::loadBundles(int versionIndex)
{
    if (m_bundleJob) {
        m_bundleJob->abort();
        m_bundleJob.reset();
    }
    m_bundleList->clear();
    m_bundles.clear();
    m_loadedVersion = -1;
    m_details->clear();
    suggestCurrent();

    // bundles are small zip archives, they are downloaded once and kept in the cache
    m_bundleJob = makeShared<NetJob>(tr("OneClient bundles"), APPLICATION->network());
    for (const auto& ref : m_versions[versionIndex].bundles) {
        if (!cachedArchiveIsValid(ref)) {
            m_bundleJob->addNetAction(OneClient::makeBundleDownload(ref));
        }
    }
    if (m_bundleJob->size() == 0) {
        m_bundleJob.reset();
        onBundlesDownloaded(versionIndex);
        return;
    }
    connect(m_bundleJob.get(), &NetJob::succeeded, this, [this, versionIndex] {
        m_bundleJob.reset();
        onBundlesDownloaded(versionIndex);
    });
    connect(m_bundleJob.get(), &NetJob::failed, this, [this](const QString& reason) {
        m_bundleJob.reset();
        m_details->setText(tr("Could not download the OneClient bundles:\n%1").arg(reason));
    });
    m_progress.watch(m_bundleJob.get());
    m_bundleJob->start();
}

void OneClientPage::onBundlesDownloaded(int versionIndex)
{
    if (versionIndex != m_versionList->currentRow()) {
        return;
    }
    QStringList errors;
    QSignalBlocker blocker(m_bundleList);
    for (const auto& ref : m_versions[versionIndex].bundles) {
        auto bundle = OneClient::readBundle(OneClient::cacheEntry(ref)->getFullPath(), ref);
        if (!bundle) {
            errors << bundle.error();
            continue;
        }
        auto* item = new QListWidgetItem(bundle->displayName(), m_bundleList);
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(bundle->enabledByDefault ? Qt::Checked : Qt::Unchecked);
        item->setToolTip(bundle->name);
        m_bundles << bundle.value();
    }
    blocker.unblock();
    m_loadedVersion = versionIndex;

    if (!errors.isEmpty()) {
        m_details->setText(errors.join('\n'));
    } else if (m_bundleList->count() > 0) {
        m_bundleList->setCurrentRow(0);
    }
    updateDetails();
    suggestCurrent();
}

void OneClientPage::onBundleItemChanged(QListWidgetItem* /*item*/)
{
    updateDetails();
    suggestCurrent();
}

QList<OneClient::Bundle> OneClientPage::checkedBundles() const
{
    QList<OneClient::Bundle> out;
    for (int i = 0; i < m_bundleList->count() && i < m_bundles.size(); i++) {
        if (m_bundleList->item(i)->checkState() == Qt::Checked) {
            out << m_bundles[i];
        }
    }
    return out;
}

void OneClientPage::updateDetails()
{
    const auto row = m_bundleList->currentRow();
    if (row < 0 || row >= m_bundles.size()) {
        return;
    }
    const auto& bundle = m_bundles[row];

    QString html = QString("<h3>%1</h3>").arg(bundle.displayName().toHtmlEscaped());
    html += tr("<p>Minecraft %1, %2 %3</p>")
                .arg(bundle.mcVersion.toHtmlEscaped(), OneClient::loaderDisplayName(bundle.loader).toHtmlEscaped(),
                     bundle.loaderVersion.toHtmlEscaped());
    html += "<ul>";
    for (const auto& file : bundle.files) {
        if (file.hidden) {  // libraries and other files OneClient doesn't list either
            continue;
        }
        auto name = file.displayName.isEmpty() ? file.path.section('/', -1) : file.displayName;
        auto line = name.toHtmlEscaped();
        if (!file.enabled) {
            line += ' ' + tr("<i>(optional)</i>");
        }
        html += "<li>" + line + "</li>";
    }
    html += "</ul>";
    const auto checked = checkedBundles();
    html += tr("<p>%n bundle(s) selected.</p>", "", static_cast<int>(checked.size()));
    m_details->setHtml(html);
}

void OneClientPage::suggestCurrent()
{
    if (!isOpened) {
        return;
    }
    if (m_loadedVersion < 0 || m_loadedVersion >= m_versions.size()) {
        m_dialog->setSuggestedPack();
        return;
    }
    auto bundles = checkedBundles();
    if (bundles.isEmpty()) {
        m_dialog->setSuggestedPack();
        return;
    }
    const auto& version = m_versions[m_loadedVersion];
    m_dialog->setSuggestedPack(
        QString("OneClient %1").arg(version.mcVersion), version.mcVersion,
        new OneClient::InstanceCreationTask(version, bundles, this, static_cast<OneClient::Channel>(m_channel->currentData().toInt())));
}
