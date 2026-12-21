/*
 * WiVRn VR streaming
 * Copyright (C) 2025  Guillaume Meunier <guillaume.meunier@centraliens.net>
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#include "apk_installer.h"
#include "escape_sandbox.h"
#include "version.h"
#include "version_compare.h"
#include <KLocalization>
#include <KNotification>
#include <QCoroNetworkReply>
#include <QCoroProcess>
#include <QDesktopServices>
#include <QSettings>
#include <nlohmann/json.hpp>

using namespace std::chrono_literals;

namespace
{
// GitHub API endpoint with the latest release metadata
const QUrl latest_release_api_url{"https://api.github.com/repos/david-kalbermatten/Fast-WiVRn/releases/latest"};

// Parses a GitHub API reply. A rate-limited or error body must not crash the
// process, so malformed or non-object JSON yields an empty object and the
// callers fail closed on the missing fields.
nlohmann::json parse_reply(QNetworkReply & reply, const QUrl & url)
{
	try
	{
		auto json = nlohmann::json::parse(reply.readAll());
		if (not json.is_object())
		{
			qWarning() << "Unexpected reply from" << url.toString();
			return {};
		}
		return json;
	}
	catch (nlohmann::json::exception & e)
	{
		qWarning() << "Cannot parse reply from" << url.toString() << ":" << e.what();
		return {};
	}
}

QString apk_cache_path(const QString & version)
{
	return QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + "/wivrn-" + version + ".apk";
}
} // namespace

apk_installer::apk_installer()
{
	m_apkFile.setFileName(apk_cache_path(QString::fromStdString(wivrn::git_commit)));
}

bool apk_installer::isTagged() const
{
	return wivrn::is_tag;
}

QString apk_installer::currentVersion() const
{
	return wivrn::display_version();
}

bool apk_installer::isUpdateAvailable(const QString & installedVersion) const
{
	if (m_latestVersion.isEmpty() or installedVersion.isEmpty())
		return false;
	return wivrn::compare_versions(installedVersion.toStdString(), m_latestVersion.toStdString()) < 0;
}

QCoro::Task<> apk_installer::doRefreshLatestVersion()
{
	assert(not m_busy);

	// Keep a previously cached version and APK URL when this refresh fails:
	// a rate-limited or offline lookup must not turn the install page into
	// "No APK is available for this version" on a later opening
	busyChanged(m_busy = true);

	std::unique_ptr<QNetworkReply> reply{co_await manager.get(QNetworkRequest{latest_release_api_url})};

	if (auto error = reply->error(); error != QNetworkReply::NetworkError::NoError)
	{
		qWarning() << "Cannot get version information from" << latest_release_api_url.toString() << ":" << error;
	}
	else
	{
		auto json = parse_reply(*reply, latest_release_api_url);
		if (json.contains("tag_name") and json["tag_name"].is_string())
		{
			m_latestVersion = QString::fromStdString(json["tag_name"]);
			if (m_latestVersion.startsWith('v'))
				m_latestVersion = m_latestVersion.mid(1);

			if (not isTagged() and not m_latestVersion.isEmpty())
			{
				m_apkFile.setFileName(apk_cache_path(m_latestVersion));
				filePathChanged(m_apkFile.fileName());
			}

			latestVersionChanged(m_latestVersion);
			qDebug() << "Latest version is" << m_latestVersion;
		}

		qDebug() << "Getting release metadata";
	}

	QUrl metadata_url;
	if (isTagged())
		metadata_url = QString{"https://api.github.com/repos/david-kalbermatten/Fast-WiVRn/releases/tags/"} + wivrn::git_commit;
	else
		metadata_url = latest_release_api_url;

	reply.reset(co_await manager.get(QNetworkRequest{metadata_url}));

	if (auto error = reply->error(); error != QNetworkReply::NoError)
	{
		qWarning() << "Cannot get release metadata from" << metadata_url.toString() << ":" << error;
	}
	else
	{
		auto json = parse_reply(*reply, metadata_url);
		bool apk_found = false;
		if (json.contains("assets") and json["assets"].is_array())
		{
			for (auto & i: json["assets"])
			{
				if (not i.is_object() or not i.contains("name") or not i["name"].is_string() or not i.contains("browser_download_url") or not i["browser_download_url"].is_string())
					continue;

				std::string name = i["name"];

				if (name.ends_with("-release.apk"))
				{
					m_apkUrl = QString::fromStdString(i["browser_download_url"]);
					apk_found = true;
					break;
				}
			}
		}

		// A release without an APK asset supersedes a cached URL from an
		// older release; a failed lookup keeps the cache instead
		if (not apk_found)
			m_apkUrl = QUrl{};
	}

	if (apkAvailable())
	{
		apkAvailableChanged(true);
		qDebug() << "APK URL is" << m_apkUrl.toString();
	}
	else
	{
		apkAvailableChanged(false);
		qDebug() << "No APK is available for this version";
	}

	busyChanged(m_busy = false);
}

QCoro::Task<> apk_installer::doCheckForUpdate()
{
	// Dev builds and empty versions have nothing meaningful to compare
	if (not isTagged() or currentVersion().isEmpty())
		co_return;

	std::unique_ptr<QNetworkReply> reply{co_await manager.get(QNetworkRequest{latest_release_api_url})};

	if (auto error = reply->error(); error != QNetworkReply::NoError)
	{
		// Offline or rate limited: the banner is a nicety, skip quietly
		qWarning() << "Cannot check for updates from" << latest_release_api_url.toString() << ":" << error;
		co_return;
	}

	auto json = parse_reply(*reply, latest_release_api_url);
	if (not json.contains("tag_name") or not json["tag_name"].is_string())
		co_return;

	QString latest = QString::fromStdString(json["tag_name"]);
	if (latest.startsWith('v'))
		latest = latest.mid(1);

	if (latest.isEmpty() or wivrn::compare_versions(currentVersion().toStdString(), latest.toStdString()) >= 0)
		co_return;

	qDebug() << "Update available:" << latest << "(installed" << currentVersion() << ")";
	updateLatestVersionChanged(m_updateLatestVersion = latest);

	const QUrl release_url{QString{"https://github.com/david-kalbermatten/Fast-WiVRn/releases/tag/v"} + latest};

	// Desktop notification, at most once per version across launches
	QSettings settings;
	if (settings.value("update_notified_version").toString() != latest)
	{
		auto * notification = new KNotification(QStringLiteral("update-available"));
		notification->setTitle(i18n("Fast WiVRn update available"));
		notification->setText(i18n("%1 is out, you have %2", latest, currentVersion()));
		notification->setIconName(QStringLiteral("software-update-available-symbolic"));
		auto * action = notification->addAction(i18n("Release page"));
		connect(action, &KNotificationAction::activated, this, [release_url] {
			QDesktopServices::openUrl(release_url);
		});
		notification->sendEvent();
		settings.setValue("update_notified_version", latest);
	}

	// Keep the banner hidden when this version was dismissed before
	if (settings.value("update_dismissed_version").toString() != latest)
		updateAvailableChanged(m_updateAvailable = true);
}

void apk_installer::dismissUpdate()
{
	QSettings settings;
	settings.setValue("update_dismissed_version", m_updateLatestVersion);
	updateAvailableChanged(m_updateAvailable = false);
}

QCoro::Task<> apk_installer::doInstallApk(QString serial)
{
	assert(not m_apkFile.isOpen());
	assert(not m_busy);
	assert(m_apkUrl != QUrl{});

	busyChanged(m_busy = true);

	if (QFile::exists(m_apkFile.fileName()))
	{
		qDebug() << "Already downloaded";
	}
	else
	{
		cancellableChanged(m_cancellable = true);

		auto apk_dir = std::filesystem::path(m_apkFile.fileName().toStdString()).parent_path();
		std::filesystem::create_directories(apk_dir);
		if (not m_apkFile.open(QIODeviceBase::WriteOnly | QIODeviceBase::Truncate))
		{
			qDebug() << "Cannot save APK file " << m_apkFile.fileName() << ": " << m_apkFile.errorString();
			installStatusChanged(m_installStatus = i18n("Cannot save APK file: %1", m_apkFile.errorString()));
			cancellableChanged(m_cancellable = false);
			busyChanged(m_busy = false);
			co_return;
		}

		qDebug() << "Downloading from" << m_apkUrl.toString() << "to" << m_apkFile.fileName();

		std::unique_ptr<QNetworkReply> reply{manager.get(QNetworkRequest{m_apkUrl})};
		m_reply = reply.get();

		auto co_reply = qCoro(*reply);
		int64_t size_total = -1;

		m_bytesReceived = 0;
		m_bytesTotal = -1;
		bytesReceivedChanged(m_bytesReceived);
		bytesTotalChanged(m_bytesTotal);

		while ((reply->bytesAvailable() > 0 or not reply->isFinished()) and m_apkFile.isOpen())
		{
			m_apkFile.write(co_await co_reply.read(100'000, 250ms));

			if (QVariant content_length = reply->header(QNetworkRequest::KnownHeaders::ContentLengthHeader); content_length.isValid())
			{
				int64_t new_total_size = content_length.toLongLong();
				if (size_total != new_total_size)
					size_total = new_total_size;
			}

			m_bytesReceived = m_apkFile.size();
			m_bytesTotal = size_total;
			bytesReceivedChanged(m_bytesReceived);
			bytesTotalChanged(m_bytesTotal);

			if (m_bytesTotal > 0)
				installStatusChanged(m_installStatus = ki18n("Downloading APK: %1 MB / %2 MB").subs(m_bytesReceived / 1'000'000., 0, 'f', 1).subs(m_bytesTotal / 1'000'000., 0, 'f', 1).toString());
			else
				installStatusChanged(m_installStatus = ki18n("Downloading APK: %1 MB").subs(m_bytesReceived / 1'000'000., 0, 'f', 1).toString());
		};

		m_reply = nullptr;

		if (not m_apkFile.isOpen())
		{
			qDebug() << "Download cancelled";
			m_bytesReceived = 0;
			m_bytesTotal = -1;

			installStatusChanged(m_installStatus = i18n("Download cancelled"));
			bytesReceivedChanged(m_bytesReceived);
			bytesTotalChanged(m_bytesTotal);
			cancellableChanged(m_cancellable = false);
			busyChanged(m_busy = false);
			co_return;
		}
		else if (auto error = reply->error(); error != QNetworkReply::NoError)
		{
			qDebug() << "Cannot download APK" << error;

			// Cancel and commit to close without saving the already written data, so that it can be reopened
			m_apkFile.cancelWriting();
			m_apkFile.commit();
			m_bytesReceived = 0;
			m_bytesTotal = -1;

			installStatusChanged(m_installStatus = i18n("Cannot download APK: %1", reply->errorString()));
			bytesReceivedChanged(m_bytesReceived);
			bytesTotalChanged(m_bytesTotal);
			cancellableChanged(m_cancellable = false);
			busyChanged(m_busy = false);
			co_return;
		}
		else
		{
			qDebug() << "Download successful";
			auto last_modified = reply->header(QNetworkRequest::LastModifiedHeader).value<QDateTime>();
			m_apkFile.setFileTime(last_modified, QFileDevice::FileModificationTime);
			m_apkFile.commit();
		}
	}

	cancellableChanged(m_cancellable = false);
	bytesTotalChanged(m_bytesTotal = -1); // Make the progress bar indeterminate

	QSettings settings;
	const QString adb_path = settings.value("adb_custom").toBool() ? settings.value("adb_location").toString() : QStringLiteral("adb");
	auto adb_install = escape_sandbox(adb_path, "-s", serial, "install", "-r", m_apkFile.fileName());
	adb_install->setProcessChannelMode(QProcess::ForwardedChannels);

	auto co_adb_install = qCoro(*adb_install);

	installStatusChanged(m_installStatus = i18n("Installing APK"));
	if (not co_await co_adb_install.start())
	{
		qDebug() << "adb failed to start:" << adb_install->error();
		installStatusChanged(m_installStatus = i18n("adb failed to start: %1", adb_install->error()));
		busyChanged(m_busy = false);
		co_return;
	}

	co_await co_adb_install.waitForFinished();

	if (adb_install->exitStatus() != QProcess::NormalExit)
	{
		qDebug() << "adb exited abnormally" << adb_install->error();
		installStatusChanged(m_installStatus = i18n("adb exited abnormally: %1", adb_install->error()));
		busyChanged(m_busy = false);
		co_return;
	}

	if (adb_install->exitCode() != 0)
	{
		qDebug() << "The 'adb install' command failed: exit code" << adb_install->exitCode();
		installStatusChanged(m_installStatus = i18n("The 'adb install' command failed: exit code %1", adb_install->exitCode()));
		busyChanged(m_busy = false);
		co_return;
	}

	installStatusChanged(m_installStatus = i18n("Installation successful"));
	busyChanged(m_busy = false);
}

void apk_installer::cancelInstallApk()
{
	qDebug() << "Cancelling download";
	if (m_reply)
		m_reply->abort();
	m_apkFile.cancelWriting();
	m_apkFile.commit();
}
