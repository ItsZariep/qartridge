#include "plugin_registry.h"

#include <algorithm>
#include <memory>

QString dataDir()
{
	const QString base = QCoreApplication::applicationDirPath();
	if (QFile::exists(base + "/portable.txt"))
	{
		return base + "/data";
	}
	return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
}

QString dataPath(const QString &name)
{
	return dataDir() + "/" + name;
}

QByteArray slurp(const QString &path)
{
	QFile f(path);
	return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

QJsonObject readJson(const QString &path)
{
	return QJsonDocument::fromJson(slurp(path)).object();
}

bool writeJson(const QString &path, const QJsonObject &o, bool ownerOnly)
{
	QDir().mkpath(QFileInfo(path).absolutePath());
	QSaveFile f(path);
	if (!f.open(QIODevice::WriteOnly) || f.write(QJsonDocument(o).toJson()) < 0 || !f.commit()) return false;
#ifdef Q_OS_UNIX
	if (ownerOnly) QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
#endif
	return true;
}

static QString executableFile(const QString &path)
{
	if (path.isEmpty()) return {};
	QFileInfo info(path);
	if (!info.exists() || !info.isFile()) return {};
	if (!info.isExecutable())
	{
		QFile::setPermissions(path, info.permissions()
			| QFileDevice::ExeOwner | QFileDevice::ExeGroup | QFileDevice::ExeOther);
		info.refresh();
	}
	return info.isExecutable() ? info.absoluteFilePath() : QString();
}

QString findProgram(const QString &name, const QStringList &fallbacks)
{
	if (auto p = QStandardPaths::findExecutable(name); !p.isEmpty()) return p;
	for (const auto &p : fallbacks)
	{
		if (auto found = executableFile(p); !found.isEmpty()) return found;
	}
	return {};
}

ProcResult runProcess(const QString &program, const QStringList &args, int timeoutMs,
	const QMap<QString, QString> &env)
{
	QProcess p;
	if (!env.isEmpty())
	{
		auto e = QProcessEnvironment::systemEnvironment();
		for (auto i = env.begin(); i != env.end(); ++i) e.insert(i.key(), i.value());
		p.setProcessEnvironment(e);
	}
	p.start(program, args);
	const bool finished = p.waitForFinished(timeoutMs);
	if (!finished)
	{
		p.kill();
		p.waitForFinished(2000);
	}
	ProcResult r;
	r.ok = finished && p.exitStatus() == QProcess::NormalExit && p.exitCode() == 0;
	r.out = p.readAllStandardOutput();
	r.err = p.readAllStandardError();
	return r;
}

QIcon namedIcon(const QString &s)
{
	return QFile::exists(s) ? QIcon(s) : QIcon::fromTheme(s);
}

QWidget *accountPanel(const AuthHooks &auth)
{
	auto *w = new QWidget;
	auto *outer = new QVBoxLayout(w);
	auto *l = new QHBoxLayout;
	outer->addLayout(l);
	auto *status = new QLabel;
	auto *button = new QPushButton;
	button->setAutoDefault(false);
	status->setWordWrap(true);
	l->addWidget(status, 1); l->addWidget(button);

	QWidget *extra = auth.manage ? auth.manage() : nullptr;
	if (extra)
	{
		auto *line = new QFrame;
		line->setFrameShape(QFrame::HLine);
		line->setFrameShadow(QFrame::Sunken);
		outer->addWidget(line);
		outer->addWidget(extra);
	}

	auto refresh = [=]
	{
		const bool in = auth.signedIn();
		status->setText(in ? QObject::tr("Signed in as %1").arg(auth.user()) : QObject::tr("Not signed in."));
		button->setText(in ? QObject::tr("Sign out") : QObject::tr("Sign in..."));
		if (extra) extra->setEnabled(in);
	};
	QObject::connect(button, &QPushButton::clicked, w, [=]
	{
		if (auth.signedIn()) auth.logout();
		else auth.login(w->window());
		refresh();
	});
	refresh();
	return w;
}


QIcon progressIcon(int percent, const QIcon &base)
{
	QSize size(256, 256);
	for (const QSize &s : base.availableSizes())
	{
		if (s.width() * s.height() > size.width() * size.height() || size == QSize(256, 256)) size = s;
	}
	QPixmap source = base.isNull() ? QPixmap() : base.pixmap(size);
	source.setDevicePixelRatio(1);

	// fix weird text when icons are tiny
	if (!source.isNull() && qMax(source.width(), source.height()) < 256)
	{
		source = source.scaled(256, 256, Qt::KeepAspectRatio, Qt::SmoothTransformation);
	}

	QPixmap pm(source.isNull() ? QSize(256, 256) : source.size());
	pm.fill(Qt::transparent);
	QPainter p(&pm);
	p.setRenderHint(QPainter::Antialiasing);
	p.drawPixmap(0, 0, source);

	const qreal d = qMin(pm.width(), pm.height()) * 0.6;
	const QRectF r((pm.width() - d) / 2, (pm.height() - d) / 2, d, d);
	p.setPen(Qt::NoPen);
	p.setBrush(QColor(0, 0, 0, 170)); // readable over any cover
	p.drawEllipse(r);

	const QRectF ring = r.adjusted(d * 0.08, d * 0.08, -d * 0.08, -d * 0.08);
	p.setBrush(Qt::NoBrush);
	p.setPen(QPen(QColor(255, 255, 255, 70), d * 0.07));
	p.drawEllipse(ring);
	if (percent > 0)
	{
		p.setPen(QPen(QApplication::palette().color(QPalette::Highlight), d * 0.07));
		p.drawArc(ring, 90 * 16, -percent * 16 * 360 / 100);
	}

	p.setPen(Qt::white);
	QFont f = p.font(); f.setPixelSize(qMax(1, int(d * 0.23))); p.setFont(f);
	p.drawText(r, Qt::AlignCenter, QString::number(percent) + "%");
	p.end();
	return QIcon(pm);
}

QIcon fadedIcon(const QIcon &icon)
{
	const QPixmap source = icon.pixmap(icon.availableSizes().value(0, QSize(256, 256)));
	if (source.isNull()) return icon;
	QPixmap pm(source.size());
	pm.setDevicePixelRatio(source.devicePixelRatio());
	pm.fill(Qt::transparent);
	QPainter p(&pm);
	p.setOpacity(0.35);
	p.drawPixmap(0, 0, source);
	p.end();
	return QIcon(pm);
}

// DLC and cloud saves //

static void runCalls(QWidget *parent, const QString &title, const QList<CliCall> &calls)
{
	if (calls.isEmpty()) return;

	QDialog d(parent);
	d.setWindowTitle(title);
	auto *layout = new QVBoxLayout(&d);
	auto *view = new QPlainTextEdit;
	view->setReadOnly(true);
	view->setMaximumBlockCount(2000);
	view->appendPlainText(QObject::tr("Working, please wait..."));
	auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
	layout->addWidget(view);
	layout->addWidget(buttons);
	QObject::connect(buttons, &QDialogButtonBox::rejected, &d, &QDialog::reject);
	d.resize(640, 400);

	QProcess *process = nullptr;
	QByteArray out, log;
	int index = 0;
	bool running = false;
	std::function<void()> next;

	auto collect = [&]
	{
		const QByteArray o = process->readAllStandardOutput();
		const QByteArray e = process->readAllStandardError();
		out += o;
		log += o + e;
		const QString text = QString::fromUtf8(o + e).trimmed();
		if (!text.isEmpty()) view->appendPlainText(text);
	};

	auto complete = [&](bool ok)
	{
		running = false;
		if (calls[index].finish)
		{
			const QString warning = calls[index].finish(ok, out, log);
			if (!warning.isEmpty()) view->appendPlainText("\n" + warning);
		}
		process->deleteLater();
		if (ok && ++index < calls.size()) return next();
		view->appendPlainText(ok ? QObject::tr("\nFinished.") : QObject::tr("\nFailed: %1").arg(process->errorString()));
		buttons->setStandardButtons(QDialogButtonBox::Close);
	};

	next = [&]
	{
		out.clear();
		log.clear();
		const CliCall &call = calls[index];
		process = new QProcess(&d);
		auto env = QProcessEnvironment::systemEnvironment();
		for (auto i = call.env.begin(); i != call.env.end(); ++i)
		{
			env.insert(i.key(), i.value());
		}

		env.insert("PYTHONUNBUFFERED", "1");
		process->setProcessEnvironment(env);
		QObject::connect(process, &QProcess::readyReadStandardOutput, &d, collect);
		QObject::connect(process, &QProcess::readyReadStandardError, &d, collect);
		QObject::connect(process, &QProcess::finished, &d, [&](int code, QProcess::ExitStatus status)
		{
			collect();
			complete(status == QProcess::NormalExit && code == 0);
		});

		QObject::connect(process, &QProcess::errorOccurred, &d, [&](QProcess::ProcessError error)
		{
			if (error == QProcess::FailedToStart) complete(false);
		});
		running = true;
		process->start(call.program, call.args);
		process->closeWriteChannel(); // never wait for a prompt
	};

	QTimer::singleShot(0, &d, [&] { next(); });
	d.exec();

	if (running)
	{
		process->disconnect();
		process->terminate();
		if (!process->waitForFinished(3000))
		{
			process->kill();
			process->waitForFinished(2000);
		}
		if (calls[index].finish) calls[index].finish(false, out, log);
	}
}

// library entries of one store, with global and platform defaults applied
static QList<QVariantMap> storeGames(const QString &idKey)
{
	const QVariantMap db = readJson(dataPath("data.json")).toVariantMap();
	QList<QVariantMap> found;
	for (const auto &v : db["games"].toList())
	{
		const QVariantMap g = v.toMap();
		if (g[idKey].toString().isEmpty()) continue;

		QVariantMap merged = g;
		const auto platform = db["platforms"].toMap()[g["platform"].toString()].toMap()["defaults"].toMap();
		for (const auto &layer : {db["global"].toMap(), platform, g})
		{
			for (auto i = layer.begin(); i != layer.end(); ++i)
			{
				if (!i.value().toString().isEmpty()) merged[i.key()] = i.value();
			}
		}
		found << merged;
	}
	std::sort(found.begin(), found.end(), [](const QVariantMap &a, const QVariantMap &b)
	{
		return a["title"].toString().compare(b["title"].toString(), Qt::CaseInsensitive) < 0;
	});
	return found;
}

// a sync can delete files. Refuse folders that hold more than saves
static bool safeSaveDir(const QString &dir, const QString &installPath)
{
	const QString path = QFileInfo(dir).canonicalFilePath();
	if (path.isEmpty() || !QFileInfo(path).isDir() || QDir(path).isRoot()) return false;

	const QString prefix = path + "/";
	for (const QString &keep : {QDir::homePath(), dataDir(), installPath})
	{
		if (keep.isEmpty()) continue;
		const QString other = QFileInfo(keep).canonicalFilePath();
		if (!other.isEmpty() && (other + "/").startsWith(prefix)) return false;
	}
	for (auto location : {QStandardPaths::DocumentsLocation, QStandardPaths::GenericDataLocation,
		QStandardPaths::GenericConfigLocation})
	{
		if (path == QFileInfo(QStandardPaths::writableLocation(location)).canonicalFilePath()) return false;
	}
	return true;
}

static bool copyTree(const QString &from, const QString &to)
{
	if (!QDir().mkpath(to)) return false;
	const QDir source(from);
	QDirIterator it(from, QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
	while (it.hasNext())
	{
		const QString path = it.next();
		const QFileInfo info = it.fileInfo();
		if (info.isSymLink()) continue;
		const QString target = to + "/" + source.relativeFilePath(path);
		if (info.isDir())
		{
			if (!QDir().mkpath(target)) return false;
		}
		else if (!QDir().mkpath(QFileInfo(target).absolutePath()) || !QFile::copy(path, target))
		{
			return false;
		}
	}
	return true;
}

static QString backupSaves(const QString &dir, const QString &key)
{
	QString safeKey = key;
	safeKey.replace(':', '_');
	const QDir root(dataPath("save-backups/" + safeKey));
	const QString target = root.filePath(QDateTime::currentDateTime().toString("yyyyMMdd-HHmmss-zzz"));
	if (!copyTree(dir, target))
	{
		return {};
	}

	QStringList old = root.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
	while (old.size() > 5)
	{
		QDir(root.filePath(old.takeFirst())).removeRecursively();
	}
	return target;
}

QWidget *storePanel(const StoreOps &ops, const QString &gameId)
{
	auto *w = new QWidget;
	auto *layout = new QVBoxLayout(w);
	layout->setContentsMargins(0, 0, 0, 0);

	auto *game = new QComboBox;
	layout->addWidget(game);

	auto *dlcBox = new QGroupBox(QObject::tr("DLC"));
	auto *dlcLayout = new QVBoxLayout(dlcBox);
	auto *dlcList = new QListWidget;
	dlcList->setMinimumHeight(100);
	auto *dlcRow = new QHBoxLayout;
	auto *load = new QPushButton(QObject::tr("Load list"));
	auto *apply = new QPushButton(QObject::tr("Apply changes"));
	dlcRow->addStretch(); dlcRow->addWidget(load); dlcRow->addWidget(apply);
	dlcLayout->addWidget(dlcList);
	dlcLayout->addLayout(dlcRow);
	layout->addWidget(dlcBox);

	auto *saveBox = new QGroupBox(QObject::tr("Cloud saves"));
	auto *form = new QFormLayout(saveBox);
	auto *folderRow = new QHBoxLayout;
	auto *folder = new QLineEdit;
	auto *browse = new QPushButton(QObject::tr("Browse..."));
	folderRow->addWidget(folder, 1); folderRow->addWidget(browse);
	form->addRow(QObject::tr("Save folder:"), folderRow);
	QLineEdit *name = nullptr;
	if (ops.namedSaves)
	{
		name = new QLineEdit;
		name->setPlaceholderText("__default");
		form->addRow(QObject::tr("Cloud save name:"), name);
	}
	auto *force = new QCheckBox(QObject::tr("Overwrite even if newer (download/upload only)"));
	form->addRow(force);
	auto *syncRow = new QHBoxLayout;
	auto *both = new QPushButton(QObject::tr("Sync"));
	auto *down = new QPushButton(QObject::tr("Download"));
	auto *up = new QPushButton(QObject::tr("Upload"));
	syncRow->addStretch(); syncRow->addWidget(both); syncRow->addWidget(down); syncRow->addWidget(up);
	form->addRow(syncRow);
	layout->addWidget(saveBox);

	for (auto *b : {load, apply, browse, both, down, up})
	{
		b->setAutoDefault(false);
	}

	const auto games = storeGames(ops.idKey);
	for (const auto &g : games)
	{
		game->addItem(g["title"].toString());
	}

	for (int i = 0; i < games.size(); ++i)
	{
		if (games[i]["id"].toString() == gameId)
		{
			game->setCurrentIndex(i);
		}
	}

	auto current = [=] { return games.value(game->currentIndex()); };
	auto key = [=] { return ops.idKey + ":" + current()[ops.idKey].toString(); };
	auto entries = std::make_shared<QList<DlcEntry>>();

	auto showGame = [=]
	{
		entries->clear();
		dlcList->clear();
		const bool any = !games.isEmpty();
		const bool installed = any && !ops.installedPath(current()).isEmpty();
		dlcBox->setEnabled(installed);
		dlcBox->setToolTip(installed ? QString() : QObject::tr("Install the game first."));
		apply->setEnabled(false);
		saveBox->setEnabled(any);
		const QJsonObject saved = readJson(dataPath("store_saves.json"))[key()].toObject();
		folder->setText(saved["dir"].toString());

		if (name)
		{
			name->setText(saved["name"].toString());
		}
	};

	auto loadDlc = [=]
	{
		QString error;
		QApplication::setOverrideCursor(Qt::WaitCursor);
		*entries = ops.dlcs(current(), &error);
		QApplication::restoreOverrideCursor();
		dlcList->clear();

		for (const auto &e : std::as_const(*entries))
		{
			auto *item = new QListWidgetItem(e.title, dlcList);
			item->setData(Qt::UserRole, e.id);
			item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsUserCheckable);
			item->setCheckState(e.installed ? Qt::Checked : Qt::Unchecked);
		}

		apply->setEnabled(!entries->isEmpty());
		if (!error.isEmpty())
		{
			QMessageBox::warning(w->window(), QObject::tr("DLC"), error);
		}
		else if (entries->isEmpty())
		{
			new QListWidgetItem(QObject::tr("No DLC found for this game."), dlcList);
		}
	};

	auto sync = [=](SyncMode mode)
	{
		const QString title = QObject::tr("Cloud saves");
		const QString dir = folder->text().trimmed();
		if (dir.isEmpty())
		{
			QMessageBox::warning(w->window(), title, QObject::tr("Choose the game's save folder first."));
			return;
		}

		QDir().mkpath(dir);
		if (!safeSaveDir(dir, ops.installedPath(current())))
		{
			QMessageBox::warning(w->window(), title,
				QObject::tr("This folder holds more than save files. Choose the game's own save folder:\n%1").arg(dir));
			return;
		}
		if (mode != SyncMode::Download
			&& QDir(dir).isEmpty(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot))
		{
			QMessageBox::warning(w->window(), title,
				QObject::tr("The folder is empty, which could erase the cloud save. Use Download instead."));
			return;
		}
		if (QMessageBox::question(w->window(), title,
			QObject::tr("This can overwrite or delete save files, locally or in the cloud.\n"
				"The local folder is backed up first. Close the game before continuing.\n\n%1").arg(dir))
			!= QMessageBox::Yes) return;

		const QString backup = backupSaves(dir, key());
		if (backup.isEmpty())
		{
			QMessageBox::warning(w->window(), title, QObject::tr("Could not back up the save folder, nothing was synced."));
			return;
		}

		QJsonObject all = readJson(dataPath("store_saves.json"));
		QJsonObject saved = all[key()].toObject();
		if (saved["dir"].toString() != dir) saved["timestamp"] = "0"; // never synced with this folder
		saved["dir"] = dir;
		if (name) saved["name"] = name->text().trimmed();
		all[key()] = saved;
		writeJson(dataPath("store_saves.json"), all);

		SaveState state{dir, saved["name"].toString(), saved["timestamp"].toString("0")};
		if (state.name.isEmpty()) state.name = "__default";

		QString error;
		const bool forced = mode != SyncMode::Both && force->isChecked();
		const CliCall call = ops.sync(current(), state, mode, forced, &error);
		if (call.program.isEmpty())
		{
			QMessageBox::warning(w->window(), title, error);
			return;
		}
		runCalls(w->window(), title + " - " + QObject::tr("backup: %1").arg(backup), {call});
	};

	QObject::connect(game, &QComboBox::currentIndexChanged, w, showGame);
	QObject::connect(load, &QPushButton::clicked, w, loadDlc);
	QObject::connect(apply, &QPushButton::clicked, w, [=]
	{
		QSet<QString> wanted;
		for (int i = 0; i < dlcList->count(); ++i)
		{
			auto *item = dlcList->item(i);
			if (item->checkState() == Qt::Checked)
			{
				wanted << item->data(Qt::UserRole).toString();
			}
		}
		bool removing = false, changed = false;
		for (const auto &e : std::as_const(*entries))
		{
			if (e.installed != wanted.contains(e.id)) changed = true;
			if (e.installed && !wanted.contains(e.id)) removing = true;
		}

		if (!changed) return;

		if (removing && QMessageBox::question(w->window(), QObject::tr("DLC"),
			QObject::tr("Unchecked DLC will be removed. Continue?")) != QMessageBox::Yes) return;

		QString error;
		const auto calls = ops.applyDlc(current(), *entries, wanted, &error);
		if (!error.isEmpty())
		{
			QMessageBox::warning(w->window(), QObject::tr("DLC"), error);
			return;
		}
		runCalls(w->window(), QObject::tr("DLC"), calls);
		loadDlc();
	});

	QObject::connect(browse, &QPushButton::clicked, w, [=]
	{
		const QString dir = QFileDialog::getExistingDirectory(w->window(), QObject::tr("Save folder"), folder->text());
		if (!dir.isEmpty())
		{
			folder->setText(dir);
		}
	});

	QObject::connect(both, &QPushButton::clicked, w, [=] { sync(SyncMode::Both); });
	QObject::connect(down, &QPushButton::clicked, w, [=] { sync(SyncMode::Download); });
	QObject::connect(up, &QPushButton::clicked, w, [=] { sync(SyncMode::Upload); });

	showGame();
	return w;
}

void showStoreDialog(QWidget *parent, const StoreOps &ops, const QString &gameId)
{
	QDialog d(parent);
	d.setWindowTitle(QObject::tr("DLC and cloud saves"));
	auto *layout = new QVBoxLayout(&d);

	layout->addWidget(storePanel(ops, gameId));
	auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close);
	layout->addWidget(buttons);
	QObject::connect(buttons, &QDialogButtonBox::rejected, &d, &QDialog::reject);
	d.resize(560, d.sizeHint().height());
	d.exec();
}
