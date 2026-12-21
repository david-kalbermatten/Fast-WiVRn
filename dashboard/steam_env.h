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

#pragma once

#include <QCoroCore>
#include <QCoroQmlTask>
#include <QObject>
#include <QString>
#include <QStringList>
#include <qqmlintegration.h>

class SteamEnv : public QObject
{
	Q_OBJECT
	QML_NAMED_ELEMENT(SteamEnv)
	QML_SINGLETON

	Q_PROPERTY(bool enabled READ enabled NOTIFY stateChanged)
	Q_PROPERTY(bool activeInSession READ activeInSession NOTIFY stateChanged)
	Q_PROPERTY(bool systemdAvailable READ systemdAvailable NOTIFY stateChanged)
	Q_PROPERTY(bool steamRunning READ steamRunning NOTIFY stateChanged)
	Q_PROPERTY(bool steamNeedsRestart READ steamNeedsRestart NOTIFY stateChanged)
	Q_PROPERTY(bool flatpakSteamInstalled READ flatpakSteamInstalled NOTIFY stateChanged)
	Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
	Q_PROPERTY(QString statusMessage READ statusMessage NOTIFY statusMessageChanged)
	Q_PROPERTY(QString configFilePath READ configFilePath CONSTANT)

	bool enabled_ = false;
	bool active_in_session_ = false;
	bool systemd_available_ = false;
	bool steam_running_ = false;
	bool steam_needs_restart_ = false;
	bool flatpak_steam_installed_ = false;
	bool busy_ = false;
	QString status_message_;

public:
	explicit SteamEnv(QObject * parent = nullptr);

	bool enabled() const
	{
		return enabled_;
	}
	bool activeInSession() const
	{
		return active_in_session_;
	}
	bool systemdAvailable() const
	{
		return systemd_available_;
	}
	bool steamRunning() const
	{
		return steam_running_;
	}
	bool steamNeedsRestart() const
	{
		return steam_needs_restart_;
	}
	bool flatpakSteamInstalled() const
	{
		return flatpak_steam_installed_;
	}
	bool busy() const
	{
		return busy_;
	}
	QString statusMessage() const
	{
		return status_message_;
	}
	QString configFilePath() const;

	Q_INVOKABLE QCoro::QmlTask refresh()
	{
		return doRefresh();
	}
	Q_INVOKABLE QCoro::QmlTask setEnabled(bool enable)
	{
		return doSetEnabled(enable);
	}
	Q_INVOKABLE void restartSteam();

Q_SIGNALS:
	void stateChanged();
	void busyChanged();
	void statusMessageChanged();

private:
	void setBusy(bool b);
	void setStatusMessage(const QString & msg);
	QStringList managedEnvEntries() const;
	QString systemFlatpakDir() const;
	QCoro::Task<> doRefresh();
	QCoro::Task<> doSetEnabled(bool enable);
	QCoro::Task<> finishRestartSteam();
	static QCoro::Task<bool> runHostCommand(QString program, QStringList args, QString * stdoutOut = nullptr, int timeoutMs = 5000);
};
