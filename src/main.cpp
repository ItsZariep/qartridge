#include "mainwindow.h"

#include <QLibraryInfo>
#include <QLocale>
#include <QTranslator>

int main(int argc, char **argv)
{
	QApplication app(argc, argv);
	app.setOrganizationName("qartridge"); app.setApplicationName("qartridge");

	const QLocale locale;

	QTranslator qtTranslator;
	if (qtTranslator.load(locale, QStringLiteral("qtbase"), QStringLiteral("_"),
		QLibraryInfo::path(QLibraryInfo::LibraryPath::TranslationsPath)))
	{
		app.installTranslator(&qtTranslator);
	}

	QTranslator appTranslator;
	if (appTranslator.load(locale, QStringLiteral("qartridge"), QStringLiteral("_"), QStringLiteral(":/i18n")))
	{
		app.installTranslator(&appTranslator);
	}

	// carry over the library from the old name
	const QString targetDir = dataDir();
	if (!QDir(targetDir).exists())
	{
		QDir().mkpath(targetDir);
	}

	QIcon icon;
#if defined(Q_OS_LINUX) || defined(Q_OS_FREEBSD) || defined(Q_OS_OPENBSD) || defined(Q_OS_NETBSD)
	for (const char *name : {"qartridge", "applications-games", "input-gaming", "input-gamepad", "package_games"})
	{
		icon = QIcon::fromTheme(name);
		if (!icon.isNull()) break;
	}
#else
	const QString iconPath = QCoreApplication::applicationDirPath() + "/qartridge.svg";
	if (QFileInfo::exists(iconPath)) icon = QIcon(iconPath);
#endif
	if (!icon.isNull()) app.setWindowIcon(icon);
	else qWarning() << "No suitable icon found!";
	MainWindow w;
	w.show();
	return app.exec();
}
