#include "plugin_registry.h"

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

QWidget *accountPanel(const AuthHooks &auth)
{
	auto *w = new QWidget;
	auto *l = new QHBoxLayout(w);
	auto *status = new QLabel;
	auto *button = new QPushButton;
	button->setAutoDefault(false);
	status->setWordWrap(true);
	l->addWidget(status, 1); l->addWidget(button);

	auto refresh = [=]
	{
		const bool in = auth.signedIn();
		status->setText(in ? QObject::tr("Signed in as %1").arg(auth.user()) : QObject::tr("Not signed in."));
		button->setText(in ? QObject::tr("Sign out") : QObject::tr("Sign in..."));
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

void Downloader::add(const QString &id, const Maker &make)
{
	if (contains(id)) return;
	queue << qMakePair(id, make);
	if (changed) changed(id);
	next();
}

bool Downloader::contains(const QString &id) const
{
	if (id == current) return !id.isEmpty();
	for (const auto &q : queue)
	{
		if (q.first == id) return true;
	}
	return false;
}

QStringList Downloader::ids() const
{
	QStringList out;
	if (!current.isEmpty()) out << current;
	for (const auto &q : queue) out << q.first;
	return out;
}

bool Downloader::canPause(const QString &id) const
{
	if (!isRunning(id)) return contains(id);
#ifdef Q_OS_UNIX
	return !cancelled && process && process->processId() > 0;
#else
	return false;
#endif
}

void Downloader::setPaused(const QString &id, bool on)
{
	if (!canPause(id) || isPaused(id) == on) return;
	if (isRunning(id))
	{
#ifdef Q_OS_UNIX
		::kill(-pid_t(process->processId()), on ? SIGSTOP : SIGCONT);
		paused = on;
#endif
	}
	else if (on) held.insert(id);
	else held.remove(id);

	if (changed) changed(id);
	if (!on) next();
}

void Downloader::next()
{
	if (!current.isEmpty()) return;
	int index = 0; // first job that is not held
	while (index < queue.size() && held.contains(queue[index].first)) ++index;
	if (index == queue.size()) return;
	const auto [id, make] = queue.takeAt(index);

	current = id; value = 0;
	cancelled = false;
	paused = false;
	output.clear();
	if (logFile)
	{
		log.setFileName(logFile(id));
		if (!log.open(QIODevice::WriteOnly | QIODevice::Append)) log.setFileName({});
	}
	if (changed) changed(id);

	QString error;
	const InstallJob job = make(&error);
	finish = job.finish;
	if (cancelled || job.program.isEmpty()) return end(error);

	process = new QProcess(this);
	process->setProcessChannelMode(QProcess::MergedChannels);
	auto env = QProcessEnvironment::systemEnvironment();
	env.insert("PYTHONUNBUFFERED", "1");
	for (auto i = job.env.begin(); i != job.env.end(); ++i) env.insert(i.key(), i.value());
	process->setProcessEnvironment(env);
#ifdef Q_OS_UNIX
	process->setChildProcessModifier([] { ::setpgid(0, 0); });
#endif

	connect(process, &QProcess::readyRead, this, [this] { drain(); });
	connect(process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError e)
	{
		if (e == QProcess::FailedToStart) end(process->errorString());
	});
	connect(process, &QProcess::finished, this, [this](int code, QProcess::ExitStatus status)
	{
		drain();
		const bool ok = status == QProcess::NormalExit && code == 0;
		end(ok ? QString() : "Download failed:\n" + QString::fromUtf8(output).trimmed().right(600));
	});
	process->start(job.program, job.args);
}

void Downloader::drain()
{
	const QByteArray chunk = process->readAll();
	if (chunk.isEmpty()) return;
	if (log.isOpen()) { log.write(chunk); log.flush(); }
	output = (output + chunk).right(4096);
	static const QRegularExpression re("progress:\\s*([0-9]+(?:\\.[0-9]+)?)",
		QRegularExpression::CaseInsensitiveOption);
	auto m = re.globalMatch(QString::fromUtf8(chunk));
	const int before = value;
	while (m.hasNext()) value = qBound(0, int(m.next().captured(1).toDouble()), 100);
	if (value != before && changed) changed(current);
}

void Downloader::end(const QString &error)
{
	const QString id = current;
	const bool stopped = cancelled;
	if (finish) finish(error.isEmpty() && !stopped);
	finish = {};
	if (log.isOpen())
	{
		const QString result = stopped ? QString("Cancelled") : error.isEmpty() ? QString("Finished") : error.section('\n', 0, 0).remove(QRegularExpression(":$"));
		log.write("[qartridge] " + result.toUtf8() + "\n");
		log.close();
	}
	if (process) process->deleteLater();
	process = nullptr;
	current.clear();
	paused = false;
	QTimer::singleShot(0, this, [this] { next(); });
	if (done) done(id, stopped ? QString() : error, stopped);
}

void Downloader::interrupt(QProcess *p)
{
#ifdef Q_OS_UNIX
	const qint64 pid = p->processId();
	if (pid <= 0) return;
	::kill(-pid_t(pid), SIGINT);
	::kill(-pid_t(pid), SIGCONT); // a paused group cannot act on SIGINT until resumed

	// force whatever is left in the group
	QTimer::singleShot(5000, qApp, [pid] { ::kill(-pid_t(pid), SIGKILL); });
#else
	p->kill();
#endif
}

void Downloader::cancel(const QString &id)
{
	if (id == current)
	{
		cancelled = true;
		paused = false;
		if (process) interrupt(process);
		return;
	}
	for (int i = 0; i < queue.size(); ++i)
	{
		if (queue[i].first != id) continue;
		queue.removeAt(i);
		held.remove(id);
		if (done) done(id, {}, true);
		return;
	}
}

void Downloader::stopAll()
{
	queue.clear();
	held.clear();
	paused = false;
	if (!process) return;
	process->disconnect(this);
	const qint64 pid = process->processId();
	interrupt(process);
	process->waitForFinished(3000);
#ifdef Q_OS_UNIX
	if (pid > 0) ::kill(-pid_t(pid), SIGKILL);
#endif
	if (process->state() != QProcess::NotRunning)
	{
		process->kill();
		process->waitForFinished(1000);
	}
	if (finish) finish(false);
	finish = {};
	delete process;
	process = nullptr;
	log.close();
	current.clear();
}
