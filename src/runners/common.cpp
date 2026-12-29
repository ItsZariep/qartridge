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

QIcon namedIcon(const QString &s)
{
	return QFile::exists(s) ? QIcon(s) : QIcon::fromTheme(s);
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
