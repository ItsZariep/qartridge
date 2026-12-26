#include "plugin_registry.h"

#include <QCoreApplication>

static Command steam(const QVariantMap &o, QProcessEnvironment env)
{
	const QString url = "steam://rungameid/" + o["steamid"].toString();
#if defined(Q_OS_WIN)
	return {"cmd", {"/c", "start", "", url}, env};
#elif defined(Q_OS_MACOS)
	return {"open", {url}, env};
#else
	return {"steam", {url}, env};
#endif
}

static QList<QVariantMap> importSteam(const PluginHost &, QString *)
{
	const QString h = QDir::homePath();
	QStringList roots{h + "/.steam/steam", h + "/.local/share/Steam",
		h + "/.var/app/com.valvesoftware.Steam/.local/share/Steam",
		h + "/Library/Application Support/Steam"};

#ifdef Q_OS_WIN
	roots << QSettings("HKEY_CURRENT_USER\\Software\\Valve\\Steam", QSettings::NativeFormat).value("SteamPath").toString();
#endif

	QStringList libs = roots;
	QRegularExpression path("\"path\"\\s+\"([^\"]+)\""), id("\"appid\"\\s+\"(\\d+)\""), name("\"name\"\\s+\"([^\"]+)\"");
	for (auto &r : roots)
	{
		auto it = path.globalMatch(QString::fromUtf8(slurp(r + "/steamapps/libraryfolders.vdf")));
		while (it.hasNext()) libs << it.next().captured(1).replace("\\\\", "/");
	}

	QList<QVariantMap> out;
	QSet<QString> seen;

	for (auto &l : libs)
	{
		QDir d(l + "/steamapps");
		for (auto &f : d.entryList({"appmanifest_*.acf"}))
		{
			auto text = QString::fromUtf8(slurp(d.filePath(f)));
			auto i = id.match(text).captured(1), n = name.match(text).captured(1);
			if (i.isEmpty() || seen.contains(i) || n.startsWith("Proton") || n.startsWith("Steam")) continue;
			seen << i;
			out << QVariantMap{{"title", n}, {"runner", "native"}, {"platform", "Steam"}, {"steamid", i}};
		}
	}
	return out;
}

REGISTER_PLUGIN(steam,
	.id = "steam", .name = QT_TRANSLATE_NOOP("QObject", "Steam"),
	.build = steam,
	.runner = false,
	.idKey = "steamid",
	.managed = true,
	.importer = importSteam)
