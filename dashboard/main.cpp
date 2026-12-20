#include "autostart.h"
#include "version.h"
#include "wivrn_config.h"
#include <KAboutData>
#include <KIconTheme>
#include <KLocalizedQmlContext>
#include <KLocalizedString>
#include <KWindowEffects>
#include <QApplication>
#include <QColor>
#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QCoroQml>
#include <QCoroQmlTask>
#include <QDebug>
#include <QQmlApplicationEngine>
#include <QQuickStyle>
#include <QSettings>
#include <QStandardPaths>
#include <QUrl>
#include <QtQml>

#include <QQuickWindow>
#include <QStringLiteral>

int main(int argc, char * argv[])
{
	KIconTheme::initTheme();
	QApplication app(argc, argv);
	KLocalizedString::setApplicationDomain("wivrn-dashboard");
	app.setOrganizationName(QStringLiteral(WIVRN_APP_DIR));

	KAboutData aboutData(
	        QStringLiteral("wivrn-dashboard"),
	        QStringLiteral("Fast WiVRn"),
	        wivrn::display_version(),
	        QStringLiteral("Play your PC VR games on a standalone headset"),
	        KAboutLicense::GPL_V3,
	        i18n("(c) 2022-2026 WiVRn development team & Fast WiVRn contributors"));

	aboutData.setDesktopFileName(QStringLiteral("io.github.david_kalbermatten.fastwivrn"));
	aboutData.setOrganizationDomain("github.com");

	aboutData.setHomepage("https://github.com/david-kalbermatten/Fast-WiVRn");
	aboutData.setBugAddress("https://github.com/david-kalbermatten/Fast-WiVRn/issues");
	aboutData.setProgramLogo(QIcon(":/qml/wivrn.svg"));

	aboutData.addComponent(
	        i18n("Monado"),
	        i18n("OpenXR runtime"),
	        "",
	        "https://monado.dev/",
	        KAboutLicense::BSL_V1);

	// Set aboutData as information about the app
	KAboutData::setApplicationData(aboutData);

	QCommandLineParser parser;
	aboutData.setupCommandLine(&parser);
	QCommandLineOption minimizedOption(
	        QStringList{QStringLiteral("m"), QStringLiteral("minimized"), QStringLiteral("background")},
	        QStringLiteral("Start minimized in the system tray."));
	parser.addOption(minimizedOption);
	// Use parse() instead of process() so server-specific CLI flags still forward to wivrn-server.
	parser.parse(app.arguments());
	if (parser.isSet(QStringLiteral("help")) or parser.isSet(QStringLiteral("version")) or
	    parser.isSet(QStringLiteral("author")) or parser.isSet(QStringLiteral("license")))
	{
		parser.process(app);
		aboutData.processCommandLine(&parser);
	}

	const bool startMinimized = parser.isSet(minimizedOption);
	if (Autostart::tryActivateExistingInstance(startMinimized))
		return 0;

	Autostart::setStartMinimized(startMinimized);
	app.setQuitOnLastWindowClosed(false);

	QCoro::Qml::registerTypes();

	// Work around QTBUG-45105, QTBUG-46074, QTBUG-51112: flicker when resizing
	QQuickWindow::setSceneGraphBackend(QString::fromLatin1("software"));

	QApplication::setStyle(QStringLiteral("breeze"));
	if (qEnvironmentVariableIsEmpty("QT_QUICK_CONTROLS_STYLE"))
	{
		QQuickStyle::setStyle(QStringLiteral("org.kde.desktop"));
	}

	QColor kvWindowBackground;

	// Kvantum themes can define translucent window backgrounds (Layan's
	// kvconfig, for example, sets translucent_windows=true and blurring=true).
	// Widgets apps get that treatment from the Kvantum widget style, but Qt
	// Quick apps never go through a widget style, so read the active
	// kvconfig here and expose its window color as a context property:
	// QML then paints the page background with it (see Main.qml) and the
	// window becomes an explicitly translucent window, which is what makes
	// the compositor blur behind it just like for Kvantum-styled apps.
	{
		const QString configRoot = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation);
		QSettings kvantumCfg(configRoot + QStringLiteral("/Kvantum/kvantum.kvconfig"),
		                     QSettings::IniFormat);
		// QSettings folds a KConfig-style [General] section into the
		// default group, so the theme key resolves both ways depending
		// on the reader.
		QString theme = kvantumCfg.value(QStringLiteral("General/theme")).toString();
		if (theme.isEmpty())
			theme = kvantumCfg.value(QStringLiteral("theme")).toString();
		if (!theme.isEmpty())
		{
			QSettings themeCfg(configRoot + QStringLiteral("/Kvantum/%1/%1.kvconfig").arg(theme),
			                   QSettings::IniFormat);
			const bool translucent = themeCfg.value(QStringLiteral("General/translucent_windows"),
			                                        false)
			                                 .toBool();
			const QString windowColor = themeCfg.value(QStringLiteral("GeneralColors/window.color")).toString();
			if (translucent && !windowColor.isEmpty())
			{
				QColor c(windowColor);
				if (c.isValid())
				{
					// The kvconfig carries no translucency strength,
					// so apply a fixed one to the theme's own color.
					c.setAlphaF(0.8);
					kvWindowBackground = c;
					qInfo() << "kvantum: translucent window background from theme" << windowColor;
				}
			}
		}
	}

	QQmlApplicationEngine engine;

	KLocalization::setupLocalizedContext(&engine);
	engine.rootContext()->setContextProperty(QStringLiteral("KvWindowBackground"), kvWindowBackground);
	// QColor arrives in QML as a color primitive without .valid, so expose
	// validity separately for the QML binding to guard on.
	engine.rootContext()->setContextProperty(QStringLiteral("KvWindowBackgroundValid"),
	                                         kvWindowBackground.isValid());
	engine.loadFromModule("io.github.wivrn.wivrn", "Main");

	if (engine.rootObjects().isEmpty())
	{
		return -1;
	}

	// Ask the compositor to blur the desktop behind the window (frosted
	// glass), but only when the window actually is translucent: with an
	// opaque theme the blur-behind hint is invisible and just wasted
	// compositing work. This is the hint KF6 widgets apps get out of the
	// box; requesting it here keeps the window consistent with them
	// without compositor-side window rules.
	if (kvWindowBackground.isValid())
	{
		if (auto * rootWindow = qobject_cast<QQuickWindow *>(engine.rootObjects().first()))
		{
			KWindowEffects::enableBlurBehind(rootWindow, true, QRegion());
		}
	}

	return app.exec();
}
