#include "plugin_registry.h"

#include <QCoreApplication>
#include <QtNetwork>

QStringList wines(); // wine.cpp

static QString legendaryAsset()
{
#if defined(Q_OS_WIN) && defined(Q_PROCESSOR_ARM_64)
	return "legendary_windows_arm64.exe";
#elif defined(Q_OS_WIN) && defined(Q_PROCESSOR_X86_64)
	return "legendary_windows_x64.exe";
#elif defined(Q_OS_LINUX) && defined(Q_PROCESSOR_ARM_64)
	return "legendary_linux_arm64";
#elif defined(Q_OS_LINUX) && defined(Q_PROCESSOR_X86_64)
	return "legendary_linux_x64";
#else
	return {};
#endif
}

static QString downloadedLegendary()
{
#ifdef Q_OS_WIN
	return dataPath("bin/legendary.exe");
#else
	return dataPath("bin/legendary");
#endif
}

static QString legendaryBin()
{
	const QString env = qEnvironmentVariable("LEGENDARY_BIN");
	if (!env.isEmpty()) return env;

	return findProgram("legendary",
	{
		"/usr/bin/legendary",
		"/usr/local/bin/legendary",
		QDir::homePath() + "/.local/bin/legendary",
		downloadedLegendary(),
	});
}

static QString downloadLegendary(const QString &asset, QString *error)
{
	QProgressDialog progress(QObject::tr("Downloading %1...").arg("legendary"), QObject::tr("Cancel"), 0, 100,
		QApplication::activeWindow());
	progress.setWindowTitle(QObject::tr("Epic Games"));
	progress.setWindowModality(Qt::WindowModal);
	progress.setMinimumDuration(0);
	progress.setAutoClose(false);
	progress.setAutoReset(false);

	QNetworkRequest req{QUrl("https://github.com/legendary-gl/legendary/releases/latest/download/" + asset)};
	req.setTransferTimeout(120000);
	req.setRawHeader("User-Agent", "Qartridge/" QARTRIDGE_VERSION_STRING);
	req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);

	QNetworkAccessManager nam;
	QNetworkReply *reply = nam.get(req);
	QEventLoop loop;
	bool canceled = false;

	QObject::connect(reply, &QNetworkReply::downloadProgress, &loop, [&](qint64 done, qint64 total)
	{
		if (total > 0)
		{
			progress.setRange(0, 100);
			progress.setValue(int(done * 100 / total));
		}
		else progress.setRange(0, 0);
	});
	QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
	QObject::connect(&progress, &QProgressDialog::canceled, &loop, [&]
	{
		canceled = true;
		reply->abort();
	});

	progress.show();
	QCoreApplication::processEvents();
	loop.exec();

	const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
	const QString replyError = reply->errorString();
	const QByteArray data = reply->readAll();
	const bool ok = !canceled && reply->error() == QNetworkReply::NoError && status == 200 && data.size() > 10000;
	reply->deleteLater();
	progress.close();
	QCoreApplication::processEvents();

	if (!ok)
	{
		*error = canceled
			? QObject::tr("%1 download cancelled.").arg("legendary")
			: QObject::tr("Could not download %1: %2").arg("legendary",
				status && status != 200 ? QString::number(status) : replyError);
		return {};
	}

	const QString target = downloadedLegendary();
	QDir().mkpath(QFileInfo(target).absolutePath());
	QSaveFile f(target);
	if (!f.open(QIODevice::WriteOnly) || f.write(data) < 0 || !f.commit())
	{
		*error = QObject::tr("Could not save %1 to %2").arg("legendary", target);
		return {};
	}
	// findProgram also sets the executable bit
	if (auto found = findProgram("legendary", {target}); !found.isEmpty()) return found;

	*error = QObject::tr("The downloaded %1 is not executable: %2").arg("legendary", target);
	return {};
}

// finds legendary, downloading it first if this platform allows
static QString ensureLegendary(QString *error)
{
	if (auto found = legendaryBin(); !found.isEmpty()) return found;

	const QString asset = legendaryAsset();
	if (asset.isEmpty())
	{
		*error = "legendary was not found.";
		return {};
	}
	return downloadLegendary(asset, error);
}

static QString legendaryDir()
{
	QString dir = qEnvironmentVariable("LEGENDARY_CONFIG_PATH");
	if (dir.isEmpty())
	{
		dir = qEnvironmentVariable("XDG_CONFIG_HOME", QDir::homePath() + "/.config") + "/legendary";
	}
	return dir;
}

static QJsonObject legendaryUser()
{
	return readJson(legendaryDir() + "/user.json");
}

static Command epic(const QMap<QString, QVariant> &o, QProcessEnvironment env)
{
	const QString id = o["epicid"].toString();
	QString error;
	const QString bin = ensureLegendary(&error);
	if (bin.isEmpty()) return {{}, {}, env, error};

	QStringList args{ "launch", id };

#ifndef Q_OS_WIN
	// Epic games on Linux are Windows builds
	QStringList wrapper;
	const PluginInfo *winePlugin = findPlugin("wine");
	if (winePlugin && (!o["wine"].toString().isEmpty() || !findProgram("wine", {}).isEmpty()))
	{
		auto v = o;
		v["target"] = "GAME";
		v["args"] = QString();
		auto [program, wineArgs, wineEnv, unused] = winePlugin->build(v, env);
		wineArgs.removeLast();
		wrapper = QStringList{program} + wineArgs;
		env = wineEnv;
	}
	else
	{
		const QString umu = findProgram("umu-run", {QDir::homePath() + "/.local/bin/umu-run"});
		if (umu.isEmpty())
		{
			return {"sh", {"-c", "echo 'Wine not found. Choose Wine / Proton for this game, or install umu-launcher.' >&2; exit 1"}, env};
		}
		wrapper = QStringList{umu};
		const QString pfx = o["prefix"].toString();
		if (!pfx.isEmpty()) env.insert("WINEPREFIX", pfx);
		if (!env.contains("GAMEID")) env.insert("GAMEID", "umu-default");
	}

	for (QString &part : wrapper)
	{
		part = "'" + part.replace("'", "'\\''") + "'";
	}
	args << "--no-wine" << "--wrapper" << wrapper.join(' ');
#endif

	// no "--" here, so legendary options (--wine-prefix) works
	args << QProcess::splitCommand(o["epicargs"].toString());
	return {bin, args, env};
}


static QList<Field> epicFields()
{
	return
	{
		{"epicid", QT_TRANSLATE_NOOP("QObject", "Epic app name (from legendary list)"), false, {}},
		{"epicargs", QT_TRANSLATE_NOOP("QObject", "Extra legendary args"), false, {}},
#ifndef Q_OS_WIN
		{"wine", QT_TRANSLATE_NOOP("QObject", "Wine / Proton"), false, wines},
		{"prefix", QT_TRANSLATE_NOOP("QObject", "Prefix")},
#endif
	};
}


static QString epicInstalledPath(const QVariantMap &g)
{
	const QJsonObject all = readJson(legendaryDir() + "/installed.json");
	const QString path = all[g["epicid"].toString()].toObject()["install_path"].toString();
	return !path.isEmpty() && QDir(path).exists() ? path : QString();
}

static InstallJob epicInstall(const QVariantMap &g, QString *error)
{
	const QString bin = ensureLegendary(error);
	if (bin.isEmpty()) return {};
	QStringList args{ "-y", "install", g["epicid"].toString(), "--skip-sdl", "--skip-dlcs" };
	const QString dir = g["epicdir"].toString();
	if (!dir.isEmpty()) args << "--base-path" << dir;
	return {bin, args};
}

static bool epicUninstall(const QVariantMap &g, QString *error)
{
	const ProcResult r = runProcess(legendaryBin(), {"-y", "uninstall", g["epicid"].toString()}, 600000);
	if (r.ok && epicInstalledPath(g).isEmpty()) return true;
	*error = "legendary could not uninstall the game:\n" + QString::fromUtf8(r.err).right(600);
	return false;
}

static QList<DlcEntry> epicDlcs(const QVariantMap &g, QString *error)
{
	QList<DlcEntry> out;
	const QString bin = ensureLegendary(error);
	if (bin.isEmpty()) return out;

	const ProcResult list = runProcess(bin, {"list", "--json"}, 180000);
	const ProcResult have = runProcess(bin, {"list-installed", "--json"});
	if (!list.ok || !have.ok)
	{
		*error = "legendary could not list DLC:\n" + QString::fromUtf8(list.ok ? have.err : list.err).right(600);
		return out;
	}

	QSet<QString> installed;
	for (const auto &v : QJsonDocument::fromJson(have.out).array())
	{
		installed << v.toObject()["app_name"].toString();
	}

	for (const auto &v : QJsonDocument::fromJson(list.out).array())
	{
		const QJsonObject game = v.toObject();
		if (game["app_name"].toString() != g["epicid"].toString()) continue;
		for (const auto &d : game["dlcs"].toArray())
		{
			const QJsonObject dlc = d.toObject();
			const QString id = dlc["app_name"].toString();
			if (id.isEmpty()) continue;
			out << DlcEntry{id, dlc["app_title"].toString(id), installed.contains(id)};
		}
	}
	return out;
}

static QList<CliCall> epicApplyDlc(const QVariantMap &, const QList<DlcEntry> &current,
	const QSet<QString> &wanted, QString *error)
{
	QList<CliCall> calls;
	const QString bin = ensureLegendary(error);
	if (bin.isEmpty()) return calls;

	for (const auto &e : current)
	{
		if (e.installed && !wanted.contains(e.id))
		{
			calls << CliCall{bin, {"-y", "uninstall", e.id}};
		}
		else if (!e.installed && wanted.contains(e.id))
		{
			calls << CliCall{bin, {"-y", "install", e.id, "--skip-sdl"}};
		}
	}
	return calls;
}

static CliCall epicSync(const QVariantMap &g, const SaveState &state, SyncMode mode, bool force, QString *error)
{
	const QString bin = ensureLegendary(error);
	if (bin.isEmpty()) return {};

	QStringList args{"-y", "sync-saves", g["epicid"].toString(), "--save-path", state.dir};
	if (mode == SyncMode::Download)
	{
		args << "--skip-upload";
		if (force) args << "--force-download";
	}
	else if (mode == SyncMode::Upload)
	{
		args << "--skip-download";
		if (force) args << "--force-upload";
	}
	return {bin, args};
}

static StoreOps epicStore()
{
	return {"epicid", false, epicInstalledPath, epicDlcs, epicApplyDlc, epicSync};
}

static QList<QVariantMap> importEpic(const PluginHost &, QString *error)
{
	QList<QVariantMap> out;
	const QString bin = ensureLegendary(error);
	if (bin.isEmpty()) return out;

	const ProcResult result = runProcess(bin, {"list", "--json"});
	const QByteArray raw = result.out;
	if (!result.ok || raw.isEmpty())
	{
		*error = "legendary could not list your library:\n" + QString::fromUtf8(result.err).right(600);
		return out;
	}

	QJsonParseError parseErr{};
	const QJsonDocument doc = QJsonDocument::fromJson(raw, &parseErr);
	if (parseErr.error != QJsonParseError::NoError || !doc.isArray()) {
		qWarning() << "importEpic: failed to parse JSON array:" << parseErr.errorString();
		return out;
	}

	for (const QJsonValue &val : doc.array())
	{
		if (!val.isObject()) continue;
		const QJsonObject obj = val.toObject();

		const QString app = obj.value("app_name").toString();
		if (app.isEmpty()) continue;

		QString title = obj.value("app_title").toString();
		if (title.isEmpty()) title = obj.value("title").toString();
		if (title.isEmpty()) title = app;

		out << QVariantMap{
			{"title", title},
			{"runner", "epic"},
			{"platform", "Epic Games"},
			{"epicid", app},
		};
	}
	return out;
}

static bool epicLogin(QWidget *parent)
{
	QDialog d(parent);
	d.setWindowTitle(QObject::tr("Epic Games login (legendary)"));

	auto *l = new QVBoxLayout(&d);
	auto *info = new QLabel(QObject::tr(
		"legendary will print a URL. Open it in your browser, log in to Epic, "
		"then copy the authorization code Epic gives you and paste it below."));
	info->setWordWrap(true);

	auto *urlBox = new QPlainTextEdit;
	urlBox->setReadOnly(true);
	urlBox->setPlaceholderText(QObject::tr("Waiting for legendary auth..."));

	auto *code = new QLineEdit;
	code->setPlaceholderText(QObject::tr("Paste authorization code here"));

	auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
	l->addWidget(info);
	l->addWidget(urlBox);
	l->addWidget(new QLabel(QObject::tr("Authorization code:")));
	l->addWidget(code);
	l->addWidget(buttons);

	QString error;
	const QString bin = ensureLegendary(&error);
	if (bin.isEmpty())
	{
		urlBox->setPlainText(error);
		buttons->button(QDialogButtonBox::Ok)->setEnabled(false);
		d.resize(560, 240);
		d.exec();
		return false;
	}

	QProcess *p = new QProcess(&d);
	p->setProcessChannelMode(QProcess::MergedChannels);

	QObject::connect(p, &QProcess::readyRead, &d, [=]
	{
		const QString text = QString::fromUtf8(p->readAll());
		if (!text.trimmed().isEmpty())
		{
			urlBox->appendPlainText(text.trimmed());
		}
	});

	p->start(bin, {"auth"});

	QObject::connect(buttons, &QDialogButtonBox::accepted, &d, [&d, p, code, urlBox]
	{
		const QByteArray authCode = code->text().trimmed().toUtf8();
		if (authCode.isEmpty()) return;

		if (p->state() == QProcess::Running)
		{
			p->write(authCode + "\n");
			p->closeWriteChannel();
			p->waitForFinished(30000);
		}

		if (p->state() == QProcess::NotRunning && p->exitStatus() == QProcess::NormalExit
			&& p->exitCode() == 0)
		{
			d.accept();
		}
		else
		{
			urlBox->appendPlainText(QObject::tr("Auth exited with code %1.").arg(p->exitCode()));
		}
	});

	QObject::connect(buttons, &QDialogButtonBox::rejected, &d, [&d, p]
	{
		if (p->state() != QProcess::NotRunning)
		{
			p->kill();
			p->waitForFinished(2000);
		}
		d.reject();
	});

	d.resize(560, 400);
	return d.exec() == QDialog::Accepted;
}

REGISTER_PLUGIN(epic,
	.id = "epic",
	.name = QT_TRANSLATE_NOOP("QObject", "Epic Games (legendary)"),
	.fields = epicFields(),
	.build = epic,
	.settings = {{"epicdir", QT_TRANSLATE_NOOP("QObject", "Games folder (empty = legendary default)")}},
	.idKey = "epicid",
	.importer = importEpic,
	.auth = {
		.signedIn = [] { return !legendaryUser().isEmpty(); },
		.user = [] { return legendaryUser()["displayName"].toString(); },
		.login = epicLogin,
		.logout = [] { runProcess(legendaryBin(), {"auth", "--delete"}, 30000); },
		.manage = [] { return storePanel(epicStore()); },
	},

	.actions = {{MenuId::Edit, QT_TRANSLATE_NOOP("QObject", "DLC && cloud saves..."),
		[](const PluginHost &host, const QVariantMap &g) { showStoreDialog(host.window, epicStore(), g["id"].toString()); },
		[](const QVariantMap &g) { return !g["epicid"].toString().isEmpty(); }}},
	.install = epicInstall,
	.installedPath = epicInstalledPath,
	.uninstall = epicUninstall)
