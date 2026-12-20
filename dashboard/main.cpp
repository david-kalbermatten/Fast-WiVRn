#include "autostart.h"
#include "version.h"
#include "window_effects.h"
#include "wivrn_config.h"
#include <KAboutData>
#include <KIconTheme>
#include <KLocalizedQmlContext>
#include <KLocalizedString>
#include <QApplication>
#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QCoroQml>
#include <QCoroQmlTask>
#include <QQmlApplicationEngine>
#include <QQuickStyle>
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

	QQmlApplicationEngine engine;

	KLocalization::setupLocalizedContext(&engine);
	WindowEffects effects;
	engine.rootContext()->setContextProperty(QStringLiteral("WindowEffects"), &effects);
	engine.loadFromModule("io.github.wivrn.wivrn", "Main");

	if (engine.rootObjects().isEmpty())
	{
		return -1;
	}

	// Hand the window to the blur helper; QML pushes the initial
	// transparency state when it hears windowReady, and every settings
	// change re-applies the hint so it always matches the painted
	// background.
	if (auto * rootWindow = qobject_cast<QQuickWindow *>(engine.rootObjects().first()))
	{
		effects.set_window(rootWindow);
	}

	return app.exec();
}
