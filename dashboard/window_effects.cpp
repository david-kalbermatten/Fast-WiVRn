#include "window_effects.h"

#include <KWindowEffects>
#include <QQuickWindow>
#include <QRegion>

void WindowEffects::set_window(QQuickWindow * window)
{
	m_window = window;
	emit windowReady();
}

void WindowEffects::apply_transparency(bool translucent)
{
	if (!m_window)
		return;
	KWindowEffects::enableBlurBehind(m_window, translucent, QRegion());
}