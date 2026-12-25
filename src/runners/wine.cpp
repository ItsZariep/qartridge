#include "plugin_registry.h"

QStringList wines() // other plugins can use it
{
	QStringList out{""};
	for (auto n : {"wine", "wine64"})
	{
		if (auto p = QStandardPaths::findExecutable(n); !p.isEmpty()) out << p;
	}
	for (auto rel : {"/.steam/steam/steamapps/common", "/.steam/steam/compatibilitytools.d",
		"/.local/share/Steam/compatibilitytools.d"})
	{
		QDir d(QDir::homePath() + rel);
		for (auto &n : d.entryList(QDir::Dirs | QDir::NoDotAndDotDot))
		{
			if (QFile::exists(d.filePath(n + "/proton")))
			{
				out << d.filePath(n + "/proton");
			}
		}
	}
	return out;
}

static Command wine(const QVariantMap &o, QProcessEnvironment env)
{
	auto t = o["target"].toString(), bin = o["wine"].toString(), pfx = o["prefix"].toString();
	auto args = QStringList{t} + QProcess::splitCommand(o["args"].toString());
#ifdef Q_OS_WIN
	return {t, args.mid(1), env};
#else
	if (bin.isEmpty()) bin = "wine";
	if (QFileInfo(bin).fileName() == "proton")
	{
		if (pfx.isEmpty())
		{
			pfx = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/proton";
		}

		QDir().mkpath(pfx);
		env.insert("STEAM_COMPAT_DATA_PATH", pfx);
		env.insert("STEAM_COMPAT_CLIENT_INSTALL_PATH", QDir::homePath() + "/.steam/steam");
		args.prepend("run");
	}
	else if (!pfx.isEmpty()) env.insert("WINEPREFIX", pfx);
	return {bin, args, env};
#endif
}

static void protonManager(const PluginHost &host, const QVariantMap &)
{
	auto a = QProcess::splitCommand(host.settings()["protonmgr"].toString());
	if (a.isEmpty()) return host.openSettings("wine");
	const auto program = a.takeFirst();
	if (!QProcess::startDetached(program, a)) QMessageBox::warning(host.window, "Error", "Could not start " + program);
}

static QList<Field> wineFields()
{
#ifdef Q_OS_WIN
	return {{"args", "Arguments"}};
#else
	return {{"wine", "Wine / Proton", false, wines}, {"prefix", "Prefix"}, {"args", "Arguments"}};
#endif
}

REGISTER_PLUGIN(wine,
	.id = "wine", .name = "Wine",
	.fields = wineFields(),
	.build = wine,
	.settings = {{"protonmgr", "Proton manager command"}},
	.actions = {{MenuId::Tools, "Launch &Proton Manager", protonManager}})
