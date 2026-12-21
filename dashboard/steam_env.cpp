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

#include "steam_env.h"

#include "utils/flatpak.h"

#include <QCoroProcess>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QStandardPaths>
#include <QTextStream>
#include <QTimer>
#include <chrono>
#include <filesystem>

namespace
{
const QString kEnvFileName = QStringLiteral("90-fast-wivrn.conf");
const QString kOpenXrVar = QStringLiteral("PRESSURE_VESSEL_IMPORT_OPENXR_1_RUNTIMES");
const QString kFsRwVar = QStringLiteral("PRESSURE_VESSEL_FILESYSTEMS_RW");
const QString kFlatpakSteamId = QStringLiteral("com.valvesoftware.Steam");

bool canEscapeSandbox()
{
	return wivrn::flatpak_key(wivrn::flatpak::section::session_bus_policy, "org.freedesktop.Flatpak") == "talk";
}

std::unique_ptr<QProcess> makeHostProcess(const QString & program, const QStringList & args)
{
	auto proc = std::make_unique<QProcess>();
	if (canEscapeSandbox())
	{
		proc->setProgram(QStringLiteral("flatpak-spawn"));
		QStringList fullArgs;
		fullArgs << QStringLiteral("--host") << program << args;
		proc->setArguments(fullArgs);
	}
	else
	{
		proc->setProgram(program);
		proc->setArguments(args);
	}
	return proc;
}
} // namespace

SteamEnv::SteamEnv(QObject * parent) :
        QObject(parent)
{
	QTimer::singleShot(0, this, &SteamEnv::doRefresh);
}

QString SteamEnv::configFilePath() const
{
	if (wivrn::is_flatpak())
		return QDir::home().filePath(QStringLiteral(".config/environment.d/") + kEnvFileName);

	const QString configDir = QStandardPaths::writableLocation(QStandardPaths::ConfigLocation);
	return QDir(configDir).filePath(QStringLiteral("environment.d/") + kEnvFileName);
}

QString SteamEnv::systemFlatpakDir() const
{
	auto appPath = wivrn::flatpak_key(wivrn::flatpak::section::instance, "app-path");
	if (not appPath)
		return {};

	const QString home = QDir::homePath();
	const QString pathStr = QString::fromStdString(*appPath);
	if (not pathStr.startsWith(QStringLiteral("/var/")) or pathStr.startsWith(home))
		return {};

	std::filesystem::path p(*appPath);
	for (auto cur = p; cur != cur.parent_path(); cur = cur.parent_path())
	{
		if (cur.filename() == "io.github.david_kalbermatten.fastwivrn" or cur.filename() == "io.github.wivrn.wivrn")
			return QString::fromStdString(cur.string());
	}
	return pathStr;
}

QStringList SteamEnv::managedEnvEntries() const
{
	QStringList entries;
	entries << (kOpenXrVar + QStringLiteral("=1"));
	const QString sysDir = systemFlatpakDir();
	if (not sysDir.isEmpty())
		entries << (kFsRwVar + QStringLiteral("=") + sysDir);
	return entries;
}

QCoro::Task<bool> SteamEnv::runHostCommand(QString program, QStringList args, QString * stdoutOut, int timeoutMs)
{
	auto proc = makeHostProcess(program, args);
	auto co_proc = qCoro(*proc);
	if (not co_await co_proc.start())
		co_return false;
	if (not co_await co_proc.waitForFinished(std::chrono::milliseconds(timeoutMs)))
	{
		proc->kill();
		co_await co_proc.waitForFinished();
		co_return false;
	}
	if (stdoutOut)
		*stdoutOut = QString::fromUtf8(proc->readAllStandardOutput());
	co_return proc->exitStatus() == QProcess::NormalExit and proc->exitCode() == 0;
}

void SteamEnv::setBusy(bool b)
{
	if (busy_ == b)
		return;
	busy_ = b;
	Q_EMIT busyChanged();
}

void SteamEnv::setStatusMessage(const QString & msg)
{
	if (status_message_ == msg)
		return;
	status_message_ = msg;
	Q_EMIT statusMessageChanged();
}

QCoro::Task<> SteamEnv::doRefresh()
{
	// 1. Check ~/.config/environment.d/90-fast-wivrn.conf
	bool fileEnabled = false;
	{
		QFile f(configFilePath());
		if (f.open(QIODevice::ReadOnly | QIODevice::Text))
		{
			const QString content = QString::fromUtf8(f.readAll());
			fileEnabled = content.contains(kOpenXrVar + QStringLiteral("=1"));
		}
	}

	// 2. Check live systemd --user environment
	QString sysEnv;
	const bool hasSystemd = co_await runHostCommand(QStringLiteral("systemctl"), {QStringLiteral("--user"), QStringLiteral("show-environment")}, &sysEnv, 3000);
	bool inSession = qEnvironmentVariable(kOpenXrVar.toUtf8().constData()) == QStringLiteral("1");
	if (hasSystemd)
	{
		for (const QString & line: sysEnv.split('\n'))
		{
			if (line.trimmed() == kOpenXrVar + QStringLiteral("=1"))
			{
				inSession = true;
				break;
			}
		}
	}

	// 3. Check Flatpak Steam presence
	const bool flatpakSteam = QDir(QDir::home().filePath(QStringLiteral(".var/app/") + kFlatpakSteamId)).exists();

	// 4. Check whether Steam is currently running and whether its process already has the env var
	QString steamCheck;
	bool running = false;
	bool needsRestart = false;
	const QString probeScript = QStringLiteral(
	        "pid=$(pgrep -x steam | head -n 1); "
	        "if [ -n \"$pid\" ]; then "
	        "  if tr '\\0' '\\n' < \"/proc/$pid/environ\" 2>/dev/null | grep -qx 'PRESSURE_VESSEL_IMPORT_OPENXR_1_RUNTIMES=1'; then "
	        "    echo 'RUNNING_OK'; "
	        "  else "
	        "    echo 'RUNNING_STALE'; "
	        "  fi; "
	        "elif command -v flatpak >/dev/null 2>&1 && flatpak ps --columns=application 2>/dev/null | grep -qx 'com.valvesoftware.Steam'; then "
	        "  echo 'RUNNING_FLATPAK'; "
	        "else "
	        "  echo 'STOPPED'; "
	        "fi");
	if (co_await runHostCommand(QStringLiteral("sh"), {QStringLiteral("-c"), probeScript}, &steamCheck, 3000))
	{
		const QString state = steamCheck.trimmed();
		if (state == QStringLiteral("RUNNING_OK"))
		{
			running = true;
			needsRestart = false;
		}
		else if (state == QStringLiteral("RUNNING_STALE") or state == QStringLiteral("RUNNING_FLATPAK"))
		{
			running = true;
			needsRestart = fileEnabled and inSession;
		}
	}

	enabled_ = fileEnabled;
	systemd_available_ = hasSystemd;
	active_in_session_ = inSession;
	flatpak_steam_installed_ = flatpakSteam;
	steam_running_ = running;
	steam_needs_restart_ = needsRestart;
	Q_EMIT stateChanged();
}

QCoro::Task<> SteamEnv::doSetEnabled(bool enable)
{
	if (busy_)
		co_return;

	setBusy(true);
	setStatusMessage(QString());

	const QString path = configFilePath();
	const QStringList entries = managedEnvEntries();

	if (enable)
	{
		QDir().mkpath(QFileInfo(path).absolutePath());
		QFile f(path);
		if (not f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text))
		{
			setBusy(false);
			setStatusMessage(QStringLiteral("Failed to write %1").arg(path));
			Q_EMIT stateChanged();
			co_return;
		}
		QTextStream out(&f);
		out << "# Managed by Fast WiVRn (safe alongside SteamVR / Steam Link VR)\n";
		for (const QString & entry: entries)
			out << entry << "\n";
		f.close();

		QStringList setArgs{QStringLiteral("--user"), QStringLiteral("set-environment")};
		setArgs << entries;
		const bool systemdOk = co_await runHostCommand(QStringLiteral("systemctl"), setArgs, nullptr, 5000);

		QStringList dbusArgs{QStringLiteral("--systemd")};
		dbusArgs << entries;
		co_await runHostCommand(QStringLiteral("dbus-update-activation-environment"), dbusArgs, nullptr, 3000);

		if (QDir(QDir::home().filePath(QStringLiteral(".var/app/") + kFlatpakSteamId)).exists())
		{
			QStringList ovArgs{QStringLiteral("override"), QStringLiteral("--user")};
			for (const QString & entry: entries)
				ovArgs << (QStringLiteral("--env=") + entry);
			const QString sysDir = systemFlatpakDir();
			if (not sysDir.isEmpty())
				ovArgs << (QStringLiteral("--filesystem=") + sysDir + QStringLiteral(":ro"));
			ovArgs << kFlatpakSteamId;
			co_await runHostCommand(QStringLiteral("flatpak"), ovArgs, nullptr, 5000);
		}

		if (not systemdOk)
			setStatusMessage(QStringLiteral("Saved to %1. Your session does not use systemd --user; log out and back in to activate.").arg(path));
	}
	else
	{
		// Collect keys we previously wrote so we only unset our own entries.
		QStringList keysToUnset{kOpenXrVar};
		{
			QFile f(path);
			if (f.open(QIODevice::ReadOnly | QIODevice::Text))
			{
				const QString content = QString::fromUtf8(f.readAll());
				if (content.contains(kFsRwVar + QStringLiteral("=")))
					keysToUnset << kFsRwVar;
			}
		}

		if (QFile::exists(path) and not QFile::remove(path))
		{
			setBusy(false);
			setStatusMessage(QStringLiteral("Failed to remove %1").arg(path));
			Q_EMIT stateChanged();
			co_return;
		}

		QStringList unsetArgs{QStringLiteral("--user"), QStringLiteral("unset-environment")};
		unsetArgs << keysToUnset;
		co_await runHostCommand(QStringLiteral("systemctl"), unsetArgs, nullptr, 5000);

		if (QDir(QDir::home().filePath(QStringLiteral(".var/app/") + kFlatpakSteamId)).exists())
		{
			QStringList ovArgs{QStringLiteral("override"), QStringLiteral("--user")};
			for (const QString & key: keysToUnset)
				ovArgs << (QStringLiteral("--unset-env=") + key);
			const QString sysDir = systemFlatpakDir();
			if (not sysDir.isEmpty())
				ovArgs << (QStringLiteral("--nofilesystem=") + sysDir);
			ovArgs << kFlatpakSteamId;
			co_await runHostCommand(QStringLiteral("flatpak"), ovArgs, nullptr, 5000);
		}
	}

	co_await doRefresh();
	setBusy(false);
}

void SteamEnv::restartSteam()
{
	if (busy_)
		return;

	setBusy(true);
	setStatusMessage(QStringLiteral("Restarting Steam..."));

	const QString restartScript = QStringLiteral(
	        "if command -v flatpak >/dev/null 2>&1 && flatpak ps --columns=application 2>/dev/null | grep -qx 'com.valvesoftware.Steam'; then "
	        "  flatpak kill com.valvesoftware.Steam 2>/dev/null || true; "
	        "  sleep 1; "
	        "  if command -v systemd-run >/dev/null 2>&1; then "
	        "    systemd-run --user --collect -- flatpak run com.valvesoftware.Steam >/dev/null 2>&1; "
	        "  else "
	        "    nohup flatpak run com.valvesoftware.Steam >/dev/null 2>&1 </dev/null & "
	        "  fi; "
	        "else "
	        "  steam -shutdown >/dev/null 2>&1 || true; "
	        "  for i in $(seq 1 20); do pgrep -x steam >/dev/null || break; sleep 0.5; done; "
	        "  if command -v systemd-run >/dev/null 2>&1; then "
	        "    systemd-run --user --collect -- steam >/dev/null 2>&1; "
	        "  else "
	        "    nohup steam >/dev/null 2>&1 </dev/null & "
	        "  fi; "
	        "fi");

	auto * proc = makeHostProcess(QStringLiteral("sh"), {QStringLiteral("-c"), restartScript}).release();
	proc->setParent(this);
	connect(proc, &QProcess::finished, this, [this, proc](int, QProcess::ExitStatus) {
		proc->deleteLater();
		QTimer::singleShot(2500, this, &SteamEnv::finishRestartSteam);
	});
	connect(proc, &QProcess::errorOccurred, this, [this, proc](QProcess::ProcessError) {
		proc->deleteLater();
		setStatusMessage(QStringLiteral("Could not restart Steam automatically. Please restart Steam manually."));
		setBusy(false);
	});
	proc->start();
}

QCoro::Task<> SteamEnv::finishRestartSteam()
{
	co_await doRefresh();
	setStatusMessage(QString());
	setBusy(false);
}
