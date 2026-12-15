/*
 * WiVRn VR streaming
 * Copyright (C) 2026  Fast WiVRn contributors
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

#include "autostart.h"

#include "utils/flatpak.h"

#include <QCoreApplication>
#include <QDBusConnection>
#include <QDBusInterface>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusPendingCall>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRandomGenerator>
#include <QSettings>
#include <QStandardPaths>
#include <QSystemTrayIcon>
#include <QTextStream>

namespace
{
const QString kDashboardDbusService = QStringLiteral("io.github.david_kalbermatten.fastwivrn.Dashboard");
const QString kDashboardDbusPath = QStringLiteral("/Dashboard");
const QString kDesktopFileName = QStringLiteral("io.github.david_kalbermatten.fastwivrn.desktop");
const QString kSettingsKey = QStringLiteral("autostart_enabled");

QString quoteDesktopExec(const QString & path)
{
	if (path.contains(' ') or path.contains('"') or path.contains('\\'))
	{
		QString escaped = path;
		escaped.replace('\\', QStringLiteral("\\\\"));
		escaped.replace('"', QStringLiteral("\\\""));
		return '"' + escaped + '"';
	}
	return path;
}
} // namespace

bool Autostart::start_minimized_ = false;
Autostart * Autostart::instance_ = nullptr;

Autostart::Autostart(QObject * parent) :
        QObject(parent)
{
	instance_ = this;
	if (wivrn::is_flatpak())
	{
		QSettings settings;
		enabled_ = settings.value(kSettingsKey, false).toBool();
	}
	else
	{
		enabled_ = QFileInfo::exists(nativeAutostartPath());
	}

	QDBusConnection bus = QDBusConnection::sessionBus();
	if (bus.isConnected())
		bus.registerObject(kDashboardDbusPath, this, QDBusConnection::ExportScriptableSlots);
}

Autostart::~Autostart()
{
	if (instance_ == this)
		instance_ = nullptr;
}

void Autostart::setStartMinimized(bool minimized)
{
	start_minimized_ = minimized;
}

bool Autostart::tryActivateExistingInstance(bool minimized)
{
	QDBusConnection bus = QDBusConnection::sessionBus();
	if (not bus.isConnected())
		return false;

	if (bus.registerService(kDashboardDbusService))
		return false;

	// Another instance already owns the service; ask it to raise its window unless --minimized.
	if (not minimized)
	{
		QDBusMessage msg = QDBusMessage::createMethodCall(
		        kDashboardDbusService,
		        kDashboardDbusPath,
		        QString(),
		        QStringLiteral("Activate"));
		bus.call(msg, QDBus::BlockWithGui, 1500);
	}
	return true;
}

bool Autostart::systemTrayAvailable() const
{
	return QSystemTrayIcon::isSystemTrayAvailable();
}

void Autostart::Activate()
{
	Q_EMIT activateRequested();
}

void Autostart::setBusy(bool b)
{
	if (busy_ == b)
		return;
	busy_ = b;
	Q_EMIT busyChanged();
}

void Autostart::setStatusMessage(const QString & msg)
{
	if (status_message_ == msg)
		return;
	status_message_ = msg;
	Q_EMIT statusMessageChanged();
}

QString Autostart::nativeAutostartPath()
{
	const QString configDir = QStandardPaths::writableLocation(QStandardPaths::ConfigLocation);
	return QDir(configDir).filePath(QStringLiteral("autostart/") + kDesktopFileName);
}

void Autostart::setEnabled(bool enable)
{
	if (busy_)
		return;

	setStatusMessage(QString());

	if (wivrn::is_flatpak())
		applyPortalAutostart(enable);
	else
		applyNativeAutostart(enable);
}

void Autostart::applyNativeAutostart(bool enable)
{
	const QString path = nativeAutostartPath();
	if (enable)
	{
		QDir().mkpath(QFileInfo(path).absolutePath());
		QFile file(path);
		if (not file.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text))
		{
			setStatusMessage(QStringLiteral("Failed to write autostart file: %1").arg(path));
			Q_EMIT enabledChanged();
			return;
		}
		QTextStream out(&file);
		out << "[Desktop Entry]\n"
		    << "Type=Application\n"
		    << "Name=Fast WiVRn\n"
		    << "Comment=Play your PC VR games on a standalone headset\n"
		    << "Exec=" << quoteDesktopExec(QCoreApplication::applicationFilePath()) << " --minimized\n"
		    << "Icon=io.github.david_kalbermatten.fastwivrn\n"
		    << "Terminal=false\n"
		    << "Categories=Game;Network;\n"
		    << "X-GNOME-Autostart-enabled=true\n";
		file.close();
		enabled_ = true;
	}
	else
	{
		if (QFile::exists(path) and not QFile::remove(path))
		{
			setStatusMessage(QStringLiteral("Failed to remove autostart file: %1").arg(path));
			Q_EMIT enabledChanged();
			return;
		}
		enabled_ = false;
	}
	Q_EMIT enabledChanged();
}

void Autostart::applyPortalAutostart(bool enable)
{
	QDBusConnection bus = QDBusConnection::sessionBus();
	if (not bus.isConnected())
	{
		setStatusMessage(QStringLiteral("Session D-Bus unavailable. Add 'flatpak run io.github.david_kalbermatten.fastwivrn --minimized' to your desktop startup."));
		Q_EMIT enabledChanged();
		return;
	}

	const QString token = QStringLiteral("fast_wivrn_bg_%1").arg(QRandomGenerator::global()->generate());
	QString sender = bus.baseService();
	sender.remove(0, 1); // drop leading ':'
	sender.replace('.', '_');
	const QString expectedPath = QStringLiteral("/org/freedesktop/portal/desktop/request/%1/%2").arg(sender, token);

	if (not active_request_path_.isEmpty())
	{
		bus.disconnect(
		        QStringLiteral("org.freedesktop.portal.Desktop"),
		        active_request_path_,
		        QStringLiteral("org.freedesktop.portal.Request"),
		        QStringLiteral("Response"),
		        this,
		        SLOT(onPortalResponse(uint, QVariantMap)));
	}
	active_request_path_ = expectedPath;
	pending_target_ = enable;

	bus.connect(
	        QStringLiteral("org.freedesktop.portal.Desktop"),
	        active_request_path_,
	        QStringLiteral("org.freedesktop.portal.Request"),
	        QStringLiteral("Response"),
	        this,
	        SLOT(onPortalResponse(uint, QVariantMap)));

	QVariantMap options;
	options.insert(QStringLiteral("handle_token"), token);
	options.insert(QStringLiteral("reason"), QStringLiteral("Start Fast WiVRn in the system tray at login"));
	options.insert(QStringLiteral("autostart"), enable);
	if (enable)
		options.insert(QStringLiteral("commandline"), QStringList{QStringLiteral("wivrn-dashboard"), QStringLiteral("--minimized")});

	QDBusMessage msg = QDBusMessage::createMethodCall(
	        QStringLiteral("org.freedesktop.portal.Desktop"),
	        QStringLiteral("/org/freedesktop/portal/desktop"),
	        QStringLiteral("org.freedesktop.portal.Background"),
	        QStringLiteral("RequestBackground"));
	msg << QString() << options;

	setBusy(true);
	QDBusPendingCall call = bus.asyncCall(msg);
	auto * watcher = new QDBusPendingCallWatcher(call, this);
	connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, watcher]() {
		QDBusPendingReply<QDBusObjectPath> reply = *watcher;
		watcher->deleteLater();
		if (reply.isError())
		{
			setBusy(false);
			setStatusMessage(QStringLiteral("Autostart portal unavailable in this desktop environment. Add 'flatpak run io.github.david_kalbermatten.fastwivrn --minimized' to your session startup."));
			Q_EMIT enabledChanged();
		}
	});
}

void Autostart::onPortalResponse(uint response, const QVariantMap & results)
{
	QDBusConnection bus = QDBusConnection::sessionBus();
	if (not active_request_path_.isEmpty())
	{
		bus.disconnect(
		        QStringLiteral("org.freedesktop.portal.Desktop"),
		        active_request_path_,
		        QStringLiteral("org.freedesktop.portal.Request"),
		        QStringLiteral("Response"),
		        this,
		        SLOT(onPortalResponse(uint, QVariantMap)));
		active_request_path_.clear();
	}

	setBusy(false);

	if (response == 0)
	{
		const bool granted = results.value(QStringLiteral("autostart"), pending_target_).toBool();
		enabled_ = granted;
		QSettings settings;
		settings.setValue(kSettingsKey, enabled_);
		setStatusMessage(QString());
	}
	else if (response == 1)
	{
		// User cancelled permission dialog: silently revert switch to previous state
		setStatusMessage(QString());
	}
	else
	{
		setStatusMessage(QStringLiteral("Desktop portal rejected the autostart request."));
	}
	Q_EMIT enabledChanged();
}
