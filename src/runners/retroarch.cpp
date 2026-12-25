#include "plugin_registry.h"

static Command retro(const QVariantMap &o, QProcessEnvironment env)
{
	Command c{o["retroarch"].toString(), {}, env};

	if (c.program.isEmpty())
	{
		c.program = QStandardPaths::findExecutable("retroarch");
	}

	if (c.program.isEmpty())
	{
		c.program = "flatpak";
		c.args = {"run", "org.libretro.RetroArch"};
	}
	if (!o["core"].toString().isEmpty())
	{
		c.args << "-L" << o["core"].toString();
	}

	c.args << o["target"].toString();
	return c;
}

QList<QVariantMap> importRetroArch() {
	const QString h = QDir::homePath();
	QStringList dirs{h + "/.config/retroarch/playlists",
		h + "/.var/app/org.libretro.RetroArch/config/retroarch/playlists",
		h + "/Library/Application Support/RetroArch/playlists", "C:/RetroArch-Win64/playlists"};

	bool found = false;
	for (auto &d : dirs)
	{
		found |= QDir(d).exists();
	}

	if (!found)
	{
		dirs = {QFileDialog::getExistingDirectory(nullptr, "RetroArch playlists folder")};
	}

	QList<QVariantMap> out;
	for (auto &dir : dirs)
	{
		if (dir.isEmpty()) continue;

		QDir d(dir);
		for (auto &f : d.entryList({"*.lpl"}))
		{
			auto root = QJsonDocument::fromJson(slurp(d.filePath(f))).object();
			for (const auto &v : root["items"].toArray())
			{
				auto o = v.toObject();
				auto core = o["core_path"].toString();
				if (core.isEmpty() || core == "DETECT") core = root["default_core_path"].toString();

				out << QVariantMap{{"title", o["label"].toString()}, {"runner", "retroarch"},
					{"platform", QFileInfo(f).completeBaseName()}, {"target", o["path"].toString()},
					{"core", core == "DETECT" ? QString() : core}};
			}
		}
	}
	return out;
}

REGISTER_PLUGIN(retro, "retroarch", "RetroArch",
				{{"retroarch", "RetroArch binary"}, {"core", "Libretro core"}}, retro)
