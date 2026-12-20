/*
 * WiVRn VR streaming
 * Copyright (C) 2024 Guillaume Meunier <guillaume.meunier@centraliens.net>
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

class QQuickWindow;

// Owns the compositor blur-behind hint for the dashboard window. The
// window pointer arrives from main after the QML load; QML then pushes
// the initial transparency state once windowReady fires, and every
// settings change re-applies it, so the hint always matches the painted
// background (see Main.qml).
class WindowEffects : public QObject
{
	Q_OBJECT

public:
	using QObject::QObject;

	Q_INVOKABLE void set_window(QQuickWindow * window);
	Q_INVOKABLE void apply_transparency(bool translucent);

signals:
	void windowReady();

private:
	QQuickWindow * m_window = nullptr;
};