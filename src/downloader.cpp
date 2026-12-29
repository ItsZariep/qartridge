#include "mainwindow.h"
#include "logs.h"

#include <QHeaderView>
#include <QPainter>
#include <QStyledItemDelegate>
#include <QTimer>
#include <cmath>

static QString mib(double bytes)
{
	return QLocale().toString(bytes / (1024.0 * 1024.0), 'f', 1);
}

struct ProgressDelegate : QStyledItemDelegate
{
	using QStyledItemDelegate::QStyledItemDelegate;
	void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override
	{
		const int percent = index.data(Qt::UserRole).toInt();
		if (percent < 0) return QStyledItemDelegate::paint(painter, option, index);

		QStyleOptionViewItem item = option;
		initStyleOption(&item, index);
		item.text.clear();
		QStyle *style = option.widget ? option.widget->style() : QApplication::style();
		style->drawControl(QStyle::CE_ItemViewItem, &item, painter, option.widget);

		QStyleOptionProgressBar bar;
		bar.rect = option.rect.adjusted(2, 1, -2, -1);
		bar.state = option.state | QStyle::State_Horizontal;
		bar.palette = option.palette;
		bar.fontMetrics = option.fontMetrics;
		bar.minimum = 0; bar.maximum = 100; bar.progress = percent;
		bar.text = index.data().toString();
		bar.textVisible = true;
		bar.textAlignment = Qt::AlignCenter;
		style->drawControl(QStyle::CE_ProgressBar, &bar, painter, option.widget);
	}
	QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override
	{
		const QSize s = QStyledItemDelegate::sizeHint(option, index);
		return {s.width(), qMax(s.height(), option.fontMetrics.height() + 8)};
	}
};

// queue (common.h)

void Downloader::add(const QString &id, const Maker &make)
{
	if (contains(id)) return;
	if (statsId == id) statsId.clear(); // drop the previous attempt's numbers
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
		samples.clear(); // do not average across the pause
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
	partial.clear();
	stats = {};
	statsId = id;
	samples.clear();
	sizeSeen = false;
	reportedSpeed = 0;
	clock.start();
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
	parseLines(chunk);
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
static double toBytes(const QString &number, const QString &unit)
{
	const double n = number.toDouble();
	if (unit.isEmpty()) return n;
	const int power = QString("BKMGT").indexOf(unit.at(0).toUpper());
	return n * std::pow(unit.contains('i', Qt::CaseInsensitive) ? 1024.0 : 1000.0, qMax(0, power));
}

// sizes and speed are read from whole lines only, a chunk can end in the middle of a number
void Downloader::parseLines(const QByteArray &chunk)
{
	partial += chunk;
	qsizetype start = 0;
	for (qsizetype i = 0; i < partial.size(); ++i)
	{
		if (partial[i] != '\n' && partial[i] != '\r') continue;
		if (i > start) parseLine(QString::fromUtf8(partial.mid(start, i - start)));
		start = i + 1;
	}
	partial = partial.mid(start).right(4096);
}

void Downloader::parseLine(const QString &line)
{
#define NUM "([0-9]+(?:\\.[0-9]+)?)"
#define UNIT "([KMGT]i?B|B)"
	constexpr auto ci = QRegularExpression::CaseInsensitiveOption;
	// steamcmd style: "progress: 0.30 (7340032 / 2444757998)"
	static const QRegularExpression counted("progress:\\s*[0-9.]+\\s*%?(?:\\s+|\\s*\\()\\(?\\s*"
		NUM "\\s*" UNIT "?\\s*/\\s*" NUM "\\s*" UNIT "?", ci);
	// "50.0 MiB / 100.0 MiB"
	static const QRegularExpression sized(NUM "\\s*" UNIT "\\s*/\\s*" NUM "\\s*" UNIT "(?!/s)", ci);
	// size so far, with no total
	static const QRegularExpression soFar("downloaded:?\\s*" NUM "\\s*" UNIT "(?!/s)", ci);
	// speed printed by the tool itself
	static const QRegularExpression rate(NUM "\\s*" UNIT "/s", ci);
	static const QRegularExpression notNetwork("verifying|validating|preallocating|committing|staging|disk", ci);
#undef NUM
#undef UNIT

	if (line.contains(notNetwork))
	{
		samples.clear(); // these bytes are not being downloaded
		reportedSpeed = 0;
		return;
	}

	auto m = counted.match(line);
	if (!m.hasMatch()) m = sized.match(line);
	if (m.hasMatch())
	{
		const double got = toBytes(m.captured(1), m.captured(2));
		const double total = toBytes(m.captured(3), m.captured(4));
		// small unitless pairs are file or chunk counts, not bytes
		if (total >= 1024 * 1024 && got <= total)
		{
			stats.done = qint64(got);
			stats.total = qint64(total);
			sizeSeen = true;
			sample();
		}
	}
	else if (!sizeSeen)
	{
		if (const auto d = soFar.match(line); d.hasMatch())
		{
			stats.done = qint64(toBytes(d.captured(1), d.captured(2)));
			sample();
		}
	}

	if (const auto s = rate.match(line); s.hasMatch() && line.contains("download", Qt::CaseInsensitive))
	{
		reportedSpeed = toBytes(s.captured(1), s.captured(2));
		reportedAt = clock.elapsed();
	}
}

// keep a few seconds of byte counts to average the speed over
void Downloader::sample()
{
	const qint64 now = clock.elapsed();
	if (!samples.isEmpty() && stats.done < samples.last().second) samples.clear(); // a new phase
	samples.append({now, stats.done});
	while (samples.size() > 2 && now - samples.at(1).first >= 5000) samples.removeFirst();
}

Downloader::Progress Downloader::progress(const QString &id) const
{
	if (id.isEmpty() || id != statsId) return {};
	Progress p = stats;
	if (id != current || paused) return p;

	const qint64 now = clock.elapsed();
	constexpr qint64 stale = 10000; // quiet for this long means no known speed
	if (reportedSpeed > 0 && now - reportedAt < stale) p.speed = reportedSpeed;
	else if (samples.size() > 1 && now - samples.last().first < stale)
	{
		if (const qint64 ms = samples.last().first - samples.first().first; ms >= 500)
		{
			p.speed = (samples.last().second - samples.first().second) * 1000.0 / ms;
		}
	}
	return p;
}

// ---- download manager (MainWindow)

void MainWindow::install(const QVariantMap &g)
{
	const PluginInfo *p = launcher(g);
	const QVariantMap o = withDefaults(g);
	downloads->add(g["id"].toString(), [p, o](QString *error) { return p->install(o, error); });
}

void MainWindow::recordDownload(const QString &id, const QString &title, const QString &status,
	const QString &error)
{
	auto history = db["downloads"].toList();
	history.removeIf([&](const QVariant &v) { return v.toMap()["id"] == id; }); // keep the latest attempt
	// a finished download got everything, even if the last progress line came early
	const auto p = downloads->progress(id);
	const qint64 bytes = status == tr("Completed") ? qMax(p.done, p.total) : p.done;
	history.prepend(QVariantMap{{"id", id}, {"title", title}, {"status", status}, {"error", error},
		{"time", QDateTime::currentDateTime().toString(Qt::ISODate)}, {"bytes", bytes}});
	db["downloads"] = history.mid(0, 100);
	store();
}

void MainWindow::updateDownloads()
{
	if (!downloadList) return;
	const auto *old = downloadList->currentItem();
	const QString selected = old ? old->data(0, Qt::UserRole).toString() : QString();
	QSignalBlocker block(downloadList);
	int count = 0;

	// rows are reused so the once a second refresh does not move the scroll position
	auto row = [&](const QString &id, const QString &title, const QString &status, const QString &tip,
		int percent, const QString &size, const QString &speed)
	{
		auto *i = downloadList->topLevelItem(count++);
		if (!i) i = new QTreeWidgetItem(downloadList);
		i->setData(0, Qt::UserRole, id);
		i->setText(0, title); i->setText(1, status); i->setText(2, size); i->setText(3, speed);
		i->setData(2, Qt::UserRole, percent); // below 0 draws no bar
		i->setToolTip(0, title); i->setToolTip(1, tip);
		i->setTextAlignment(3, Qt::AlignRight | Qt::AlignVCenter);
		if (id == selected && downloadList->currentItem() != i) downloadList->setCurrentItem(i);
	};

	QHash<QString, QString> titles;
	for (const auto &v : games()) titles[v.toMap()["id"].toString()] = v.toMap()["title"].toString();

	for (const QString &id : downloads->ids())
	{
		const bool running = downloads->isRunning(id), held = downloads->isPaused(id);
		const auto p = running ? downloads->progress(id) : Downloader::Progress();
		int percent = running ? downloads->percent(id) : -1;
		if (running && !percent && p.total > 0) percent = int(p.done * 100 / p.total);

		QString size;
		if (p.total > 0) size = tr("%1 / %2 MiB").arg(mib(p.done), mib(p.total));
		else if (p.done > 0) size = tr("%1 MiB").arg(mib(p.done));
		else if (running) size = QString::number(percent) + "%";

		row(id, titles.value(id), held ? tr("Paused") : running ? tr("Downloading") : tr("Queued"), {},
			percent, size, p.speed > 0 ? tr("%1 MiB/s").arg(mib(p.speed)) : QString());
	}
	for (const auto &v : db["downloads"].toList())
	{
		const auto h = v.toMap();
		const QString id = h["id"].toString();
		if (downloads->contains(id)) continue;
		const QString time = QDateTime::fromString(h["time"].toString(), Qt::ISODate)
			.toString("yyyy-MM-dd HH:mm");
		const qint64 bytes = h["bytes"].toLongLong();
		row(id, h["title"].toString(), h["status"].toString(),
			h["error"].toString().isEmpty() ? time : time + "\n" + h["error"].toString(),
			-1, bytes > 0 ? tr("%1 MiB").arg(mib(bytes)) : QString(), {});
	}
	while (downloadList->topLevelItemCount() > count) delete downloadList->takeTopLevelItem(count);
	downloadButtons();
}

void MainWindow::showDownloads()
{
	if (!downloadDialog)
	{
		// not modal, so the library stays usable while it is open
		downloadDialog = new QDialog(this);
		downloadDialog->setWindowTitle(tr("Download manager"));
		auto *l = new QVBoxLayout(downloadDialog);
		downloadList = new QTreeWidget;
		downloadList->setHeaderLabels({tr("Title"), tr("Status"), tr("Progress"), tr("Speed")});
		downloadList->setRootIsDecorated(false);
		downloadList->header()->setStretchLastSection(false);
		downloadList->header()->setSectionResizeMode(0, QHeaderView::Stretch);
		downloadList->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
		downloadList->header()->resizeSection(2, 220);
		downloadList->header()->resizeSection(3, 100);
		downloadList->setItemDelegateForColumn(2, new ProgressDelegate(downloadList));

		// speed changes even when the percentage does not
		auto *tick = new QTimer(downloadDialog);
		connect(tick, &QTimer::timeout, downloadDialog, [this]
		{
			if (downloadDialog->isVisible() && downloads->busy()) updateDownloads();
		});
		tick->start(1000);

		auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close);
		auto *pause = buttons->addButton(tr("Pause"), QDialogButtonBox::ActionRole);
		auto *cancel = buttons->addButton(tr("Cancel"), QDialogButtonBox::ActionRole);
		auto *clean = buttons->addButton(tr("Clean completed"), QDialogButtonBox::ActionRole);
		for (auto *b : buttons->buttons()) static_cast<QPushButton *>(b)->setAutoDefault(false);
		l->addWidget(downloadList); l->addWidget(buttons);

		auto selected = [this]
		{
			const auto *i = downloadList->currentItem();
			return i ? i->data(0, Qt::UserRole).toString() : QString();
		};
		downloadButtons = [this, selected, pause, cancel, clean]
		{
			const QString id = selected();
			pause->setText(downloads->isPaused(id) ? tr("Resume") : tr("Pause"));
			pause->setEnabled(downloads->canPause(id));
			cancel->setEnabled(downloads->contains(id));
			clean->setEnabled(!db["downloads"].toList().isEmpty());
		};

		connect(downloadList, &QTreeWidget::currentItemChanged, downloadDialog, [this] { downloadButtons(); });
		connect(pause, &QPushButton::clicked, downloadDialog, [this, selected]
		{
			const QString id = selected();
			downloads->setPaused(id, !downloads->isPaused(id));
		});
		connect(cancel, &QPushButton::clicked, downloadDialog, [this, selected] { downloads->cancel(selected()); });
		connect(clean, &QPushButton::clicked, downloadDialog, [this]
		{
			db.remove("downloads"); store(); updateDownloads();
		});
		connect(buttons, &QDialogButtonBox::rejected, downloadDialog, &QDialog::close);
		connect(downloadDialog, &QDialog::finished, this,
			[this] { QSettings().setValue("dlg/downloads", downloadDialog->saveGeometry()); });

		downloadDialog->resize(720, 360);
		downloadDialog->restoreGeometry(QSettings().value("dlg/downloads").toByteArray());
	}
	updateDownloads();
	downloadDialog->show(); downloadDialog->raise(); downloadDialog->activateWindow();
}
