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

#include <QObject>
#include <QString>
#include <QVariantMap>
#include <qqmlintegration.h>

class Autostart : public QObject
{
	Q_OBJECT
	QML_NAMED_ELEMENT(Autostart)
	QML_SINGLETON

	Q_PROPERTY(bool enabled READ enabled NOTIFY enabledChanged)
	Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
	Q_PROPERTY(QString statusMessage READ statusMessage NOTIFY statusMessageChanged)
	Q_PROPERTY(bool startMinimized READ startMinimized CONSTANT)
	Q_PROPERTY(bool systemTrayAvailable READ systemTrayAvailable CONSTANT)

	bool enabled_ = false;
	bool busy_ = false;
	bool pending_target_ = false;
	QString status_message_;
	QString active_request_path_;

	static bool start_minimized_;
	static Autostart * instance_;

public:
	explicit Autostart(QObject * parent = nullptr);
	~Autostart() override;

	static void setStartMinimized(bool minimized);
	static bool tryActivateExistingInstance(bool minimized);

	bool enabled() const
	{
		return enabled_;
	}
	bool busy() const
	{
		return busy_;
	}
	QString statusMessage() const
	{
		return status_message_;
	}
	bool startMinimized() const
	{
		return start_minimized_;
	}
	bool systemTrayAvailable() const;

	Q_INVOKABLE void setEnabled(bool enable);

public Q_SLOTS:
	Q_SCRIPTABLE void Activate();

Q_SIGNALS:
	void enabledChanged();
	void busyChanged();
	void statusMessageChanged();
	void activateRequested();

private Q_SLOTS:
	void onPortalResponse(uint response, const QVariantMap & results);

private:
	void setBusy(bool b);
	void setStatusMessage(const QString & msg);
	void applyNativeAutostart(bool enable);
	void applyPortalAutostart(bool enable);
	static QString nativeAutostartPath();
};
