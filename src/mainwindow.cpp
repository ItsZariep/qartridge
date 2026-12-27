#include "mainwindow.h"
#include "gamepad.h"
#include "logs.h"

#include <QCoreApplication>
#include <QFileInfo>
#include <QHash>
#include <QImageReader>
#include <QTimer>
#include <QToolButton>
#include <QPainter>
#include <QPen>
#include <QSet>
#include <QStyledItemDelegate>

// games whose last launch failed
static QSet<QString> failedGames;

static bool showUninstalled = true;

// artwork scaled down once to the largest size the zoom can show, then reused
static QPixmap thumbnail(const QString &path, const QSize &max)
{
	static QHash<QString, QPair<QString, QPixmap>> cache;
	const QFileInfo info(path);
	if (!info.exists())
	{
		cache.remove(path);
		return {};
	}
	const QString stamp = QString("%1:%2:%3x%4").arg(info.lastModified().toMSecsSinceEpoch())
		.arg(info.size()).arg(max.width()).arg(max.height());
	if (const auto i = cache.constFind(path); i != cache.constEnd() && i->first == stamp) return i->second;

	QImageReader reader(path);
	const QSize full = reader.size();
	if (full.width() > max.width() || full.height() > max.height())
	{
		reader.setScaledSize(full.scaled(max, Qt::KeepAspectRatio));
	}
	const QPixmap pm = QPixmap::fromImage(reader.read());
	cache.insert(path, {stamp, pm});
	return pm;
}

// only resizes the views, the model is left alone
static void applyZoom(QListView *grid, QAbstractItemView *list, int z, const QString &mode)
{
	const QSize s = mode == "grid" ? QSize(z, z * 3 / 2) : mode == "hero" ? QSize(z * 3, z) : QSize(z / 2, z / 2);
	grid->setIconSize(s); grid->setGridSize(s + QSize(20, 40));
	list->setIconSize({z / 4, z / 4});
}

struct TitleDelegate : QStyledItemDelegate
{
	using QStyledItemDelegate::QStyledItemDelegate;
	void initStyleOption(QStyleOptionViewItem *o, const QModelIndex &i) const override
	{
		QStyledItemDelegate::initStyleOption(o, i);
		if (const QVariant c = i.data(Qt::ForegroundRole); c.isValid())
		{
			o->palette.setBrush(QPalette::HighlightedText, c.value<QBrush>());
		}
	}
};

static QList<Field> commonFields()
{
	return {{"env", QT_TRANSLATE_NOOP("QObject", "Environment (KEY=VALUE)"), true},
		{"pre", QT_TRANSLATE_NOOP("QObject", "Pre-run command")},
		{"post", QT_TRANSLATE_NOOP("QObject", "Post-run command")},
		{"override", QT_TRANSLATE_NOOP("QObject", "Command override (%command%)")}};
}

static QIcon namedIcon(const QString &s)
{
	return QFile::exists(s) ? QIcon(s) : QIcon::fromTheme(s);
}

static QIcon gameIcon(const QStyle *style)
{
	for (QString n : {"applications-games", "input-gaming", "input-gamepad"})
	{
		if (QIcon::hasThemeIcon(n)) return QIcon::fromTheme(n);
	}
	return style ? style->standardIcon(QStyle::SP_FileIcon) : QIcon();
}

static QStringList themeIcons()
{
	QStringList out{""};
	for (QString n : {"applications-games", "input-gaming", "input-gamepad", "applications-arcade", "steam",
		"retroarch", "wine", "computer", "media-optical", "folder-games"})
	{
		if (QIcon::hasThemeIcon(n)) out << n;
	}
	return out;
}

// form = entry options | platform/app defaults
struct Form : QWidget
{
	QMap<QString, std::function<QString()>> get;
	Form(const QList<Field> &fields, const QVariantMap &v)
	{
		auto *l = new QFormLayout(this);
		for (const Field &f : fields)
		{
			const QString s = v[f.key].toString();
			if (f.multi)
			{
				auto *w = new QPlainTextEdit(s);
				l->addRow(QObject::tr(f.label.toUtf8().constData()), w); get[f.key] = [w] { return w->toPlainText(); };
			}
			else if (f.choices)
			{
				auto *w = new QComboBox; w->setEditable(true);
				for (auto &c : f.choices()) w->addItem(namedIcon(c), c);
				w->setCurrentText(s);
				l->addRow(QObject::tr(f.label.toUtf8().constData()), w); get[f.key] = [w] { return w->currentText(); };
			}
			else
			{
				auto *w = new QLineEdit(s);
				l->addRow(QObject::tr(f.label.toUtf8().constData()), w); get[f.key] = [w] { return w->text(); };
			}
		}
	}

	void save(QVariantMap &m) const
	{
		for (auto i = get.begin(); i != get.end(); ++i)
		{
			m[i.key()] = i.value()();
		}
	}
};

static bool run(QDialog &d, QTabWidget *tabs, const QString &key)
{
	auto *l = new QVBoxLayout(&d);
	auto *b = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);

	l->addWidget(tabs); l->addWidget(b);
	QObject::connect(b, &QDialogButtonBox::accepted, &d, &QDialog::accept);
	QObject::connect(b, &QDialogButtonBox::rejected, &d, &QDialog::reject);

	d.resize(520, 440); d.restoreGeometry(QSettings().value(key).toByteArray());
	const bool ok = d.exec() == QDialog::Accepted;
	QSettings().setValue(key, d.saveGeometry());
	return ok;
}

static QWidget *artPage(const QString &id, QMap<QString, QByteArray> &pending)
{
	auto *page = new QWidget; auto *grid = new QGridLayout(page);
	int row = 0;
	const auto kinds = {QPair<QString, const char *>{"grid", QT_TRANSLATE_NOOP("QObject", "Grid")},
		{"hero", QT_TRANSLATE_NOOP("QObject", "Hero")}, {"icons", QT_TRANSLATE_NOOP("QObject", "Icon")}};
	for (auto &k : kinds)
	{
		const QString key = k.first;
		auto *preview = new QPushButton; preview->setAutoDefault(false);
		preview->setFixedSize(220, 100); preview->setCursor(Qt::PointingHandCursor);
		preview->setToolTip(QObject::tr("Click to change"));
		auto *menu = new QMenu(preview); preview->setMenu(menu);
		grid->addWidget(new QLabel(QObject::tr(k.second)), row, 0); grid->addWidget(preview, row++, 1);

		auto image = [=, &pending]
		{
			QPixmap pm;
			if (pending.contains(key)) pm.loadFromData(pending[key]);
			else if (!id.isEmpty()) pm.load(dataDir() + "/art/" + id + "_" + key);
			return pm;
		};
		auto refresh = [=]
		{
			const QPixmap pm = image();
			preview->setIcon(QIcon(pm)); preview->setIconSize({180, 84});
			preview->setText(pm.isNull() ? QObject::tr("No image") : QString());
		};
		menu->addAction(QObject::tr("From file..."), page, [=, &pending]
		{
			QFile f(QFileDialog::getOpenFileName(page, QObject::tr("Image"), {}, QObject::tr("Images (*.png *.jpg *.jpeg *.webp *.ico *.bmp)")));
			if (!f.open(QIODevice::ReadOnly)) return;
			const QByteArray data = f.readAll();
			if (QPixmap pm; pm.loadFromData(data)) pending[key] = data;
			else QMessageBox::warning(page, QObject::tr("Image"), QObject::tr("That image could not be read."));
			refresh();
		});
		menu->addAction(QObject::tr("Paste"), page, [=, &pending]
		{
			const QImage img = QApplication::clipboard()->image();
			if (img.isNull()) return;
			QByteArray data; QBuffer buf(&data); buf.open(QIODevice::WriteOnly);
			if (img.save(&buf, "PNG")) pending[key] = data;
			refresh();
		});

		auto *copy = menu->addAction(QObject::tr("Copy"), page, [=] { QApplication::clipboard()->setPixmap(image()); });
		auto *remove = menu->addAction(QObject::tr("Remove"), page, [=, &pending] { pending[key] = QByteArray(); refresh(); });
		QObject::connect(menu, &QMenu::aboutToShow, page, [=] {
			const bool has = !image().isNull(); copy->setEnabled(has); remove->setEnabled(has); });
		refresh();
	}
	return page;
}

bool MainWindow::eventFilter(QObject *o, QEvent *e)
{
	// Ctrl+Tab navigation
	if (e->type() == QEvent::KeyPress && o->isWindowType() && isActiveWindow() && !QApplication::activePopupWidget())
	{
		auto *k = static_cast<QKeyEvent *>(e);
		const bool tab = k->key() == Qt::Key_Tab || k->key() == Qt::Key_Backtab;

		if (const int count = platforms->count(); tab && count && (k->modifiers() & Qt::ControlModifier))
		{
			const bool back = k->key() == Qt::Key_Backtab || (k->modifiers() & Qt::ShiftModifier);
			platforms->setCurrentRow((platforms->currentRow() + (back ? count - 1 : 1)) % count);
			return true;
		}
	}

	if (!showMenu)
	{
		const int key = e->type() == QEvent::KeyPress && o->isWindowType() ? static_cast<QKeyEvent *>(e)->key() : 0;

		if (key == Qt::Key_Alt && isActiveWindow())
		{
			menuBar()->setVisible(!menuBar()->isVisible());
		}
		else if ((key == Qt::Key_Escape && !QApplication::activePopupWidget())
			|| e->type() == QEvent::ApplicationDeactivate
			|| (e->type() == QEvent::MouseButtonPress && o->isWidgetType()
			&& !qobject_cast<QMenu *>(o) && !qobject_cast<QMenuBar *>(o)))
		{
			menuBar()->hide();
		}
	}
	return QMainWindow::eventFilter(o, e);
}

int MainWindow::current() const
{
	auto i = list->selectionModel()->currentIndex();
	return i.isValid() ? i.siblingAtColumn(0).data(Qt::UserRole + 1).toInt() : -1;
}

void MainWindow::store()
{
	QDir().mkpath(dataDir());
	QSaveFile f(dataDir() + "/data.json");
	if (f.open(QIODevice::WriteOnly)) { f.write(QJsonDocument::fromVariant(db).toJson()); f.commit(); }
}

QString MainWindow::add(QVariantMap g)
{
	auto all = games();
	g["id"] = QUuid::createUuid().toString(QUuid::WithoutBraces);
	all << g; db["games"] = all;
	return g["id"].toString();
}

void MainWindow::fillPlatforms()
{
	const QString sel = platforms->currentItem() ? platforms->currentItem()->data(Qt::UserRole).toString() : "";
	QSignalBlocker block(platforms);
	platforms->clear();
	QStringList names{""};

	for (auto &v : games())
	{
		if (auto p = v.toMap()["platform"].toString(); !names.contains(p)) names << p;
	}

	for (auto &n : names)
	{
		QIcon icon = namedIcon(db["platforms"].toMap()[n].toMap()["icon"].toString());
		if (icon.isNull())
		{
			icon = QIcon::fromTheme(n.isEmpty() ? "folder-games" : "applications-games",
				style()->standardIcon(QStyle::SP_DirIcon));
		}
		auto *i = new QListWidgetItem(icon, n.isEmpty() ? tr("All games") : n, platforms);
		i->setData(Qt::UserRole, n); i->setToolTip(i->text());
		if (n == sel) platforms->setCurrentItem(i);
	}

	if (!platforms->currentItem()) platforms->setCurrentRow(0);
	compact(); fill();
}

void MainWindow::compact()
{
	const int iconWidth = QSettings().value("panelIcons", 16).toInt();
	int panelWidth = split->sizes().value(0, 16);
	const bool small = panelWidth < iconWidth;

	const int minWidth = small ? 40 : iconWidth;
	platforms->setMinimumWidth(minWidth);

	if (small && panelWidth > 0 && panelWidth < iconWidth)
	{
		const int total = split->width();
		split->setSizes({minWidth, total - minWidth});
	}

	for (int i = 0; i < platforms->count(); ++i)
	{
		platforms->item(i)->setText(small ? "" : platforms->item(i)->toolTip());
	}
}

void MainWindow::fill()
{
	const QString p = platforms->currentItem() ? platforms->currentItem()->data(Qt::UserRole).toString() : "";
	const QModelIndex index = grid->selectionModel()->currentIndex();
	const QString selected = index.isValid() ? index.siblingAtColumn(0).data(Qt::UserRole + 2).toString() : QString();
	model.clear(); model.setHorizontalHeaderLabels({tr("Title"), tr("Platform"), tr("Runner")});
	const auto all = games();

	if (sgdb) sgdb->setMode(mode);

	for (int n = 0; n < all.size(); ++n)
	{
		auto g = all[n].toMap();
		if (!p.isEmpty() && g["platform"] != p) continue;
		if (!showUninstalled && !downloads->contains(g["id"].toString()) && needsInstall(g)) continue;
		auto *t = new QStandardItem(itemIcon(g), g["title"].toString());
		if (needsInstall(g)) t->setToolTip(tr("Not installed"));

		t->setData(n); t->setData(g["id"], Qt::UserRole + 2);
		if (failedGames.contains(g["id"].toString())) t->setForeground(QBrush(Qt::red));
		model.appendRow({t, new QStandardItem(g["platform"].toString()), new QStandardItem(g["runner"].toString())});
	}

	applyZoom(grid, list, zoom->value(), mode);
	if (auto *hint = empty->findChild<QLabel *>())
	{
		hint->setText(all.isEmpty() ? tr("No games yet") : tr("No games to show"));
	}
	views->setCurrentWidget(!model.rowCount() ? empty : mode == "list" ? static_cast<QWidget *>(list) : grid);

	// keep the selection across rebuilds
	for (int r = 0; !selected.isEmpty() && r < model.rowCount(); ++r)
	{
		if (model.item(r)->data(Qt::UserRole + 2).toString() != selected) continue;
		grid->setCurrentIndex(model.index(r, 0));
		break;
	}
}

const PluginInfo *MainWindow::launcher(const QVariantMap &g) const
{
	const PluginInfo *source = sourcePlugin(g);
	const PluginInfo *runner = findPlugin(g["runner"].toString());

	// a store entry uses its store unless another runner was chosen for a local target
	const bool useSource = source && (!runner || runner->required || runner == source
		|| g["target"].toString().isEmpty());
	return useSource ? source : runner;
}

bool MainWindow::needsInstall(const QVariantMap &g) const
{
	const PluginInfo *p = launcher(g);
	return p && p->install && p->installedPath && pluginEnabled(*p) && p->installedPath(g).isEmpty();
}

QVariantMap MainWindow::withDefaults(const QVariantMap &g) const
{
	QVariantMap o = g;
	const auto plat = db["platforms"].toMap()[g["platform"].toString()].toMap()["defaults"].toMap();
	for (const auto &layer : {db["global"].toMap(), plat, g})
	{
		for (auto i = layer.begin(); i != layer.end(); ++i)
		{
			if (!i.value().toString().isEmpty()) o[i.key()] = i.value();
		}
	}
	return o;
}

QIcon MainWindow::itemIcon(const QVariantMap &g) const
{
	const QString id = g["id"].toString();
	const QSize max = mode == "grid" ? QSize(256, 384) : mode == "hero" ? QSize(768, 256) : QSize(128, 128);
	const QPixmap pm = thumbnail(dataDir() + "/art/" + id + "_" + (mode == "list" ? "icons" : mode),
		max * devicePixelRatioF());
	const QIcon icon = pm.isNull() ? gameIcon(style()) : QIcon(pm);
	if (downloads->contains(id)) return progressIcon(downloads->percent(id), icon);
	return needsInstall(g) ? fadedIcon(icon) : icon;
}

void MainWindow::refreshItem(const QString &id)
{
	for (int r = 0; r < model.rowCount(); ++r)
	{
		auto *item = model.item(r);
		if (item->data(Qt::UserRole + 2).toString() != id) continue;
		const auto g = games()[item->data().toInt()].toMap();
		item->setIcon(itemIcon(g));
		item->setData(failedGames.contains(id) ? QVariant(QBrush(Qt::red)) : QVariant(), Qt::ForegroundRole);
		item->setData(QVariant(), Qt::UserRole + 3); // drop any icon saved by the artwork loader
		item->setToolTip(downloads->contains(id) ? tr("Downloading") : needsInstall(g) ? tr("Not installed") : QString());
	}
}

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
	history.prepend(QVariantMap{{"id", id}, {"title", title}, {"status", status}, {"error", error},
		{"time", QDateTime::currentDateTime().toString(Qt::ISODate)}});
	db["downloads"] = history.mid(0, 100);
	store();
}

void MainWindow::updateDownloads()
{
	if (!downloadList) return;
	const auto *old = downloadList->currentItem();
	const QString selected = old ? old->data(0, Qt::UserRole).toString() : QString();
	QSignalBlocker block(downloadList);
	downloadList->clear();

	auto row = [&](const QString &id, const QString &title, const QString &status, const QString &tip)
	{
		auto *i = new QTreeWidgetItem(downloadList, {title, status});
		i->setData(0, Qt::UserRole, id);
		i->setToolTip(0, title); i->setToolTip(1, tip);
		if (id == selected) downloadList->setCurrentItem(i);
	};

	QHash<QString, QString> titles;
	for (const auto &v : games()) titles[v.toMap()["id"].toString()] = v.toMap()["title"].toString();

	for (const QString &id : downloads->ids())
	{
		const QString percent = QString::number(downloads->percent(id)) + "%";
		row(id, titles.value(id), downloads->isPaused(id)
			? (downloads->isRunning(id) ? tr("Paused at %1%").arg(downloads->percent(id)) : tr("Paused"))
			: downloads->isRunning(id) ? tr("Downloading %1%").arg(downloads->percent(id)) : tr("Queued"), {});
	}
	for (const auto &v : db["downloads"].toList())
	{
		const auto h = v.toMap();
		const QString id = h["id"].toString();
		if (downloads->contains(id)) continue;
		const QString time = QDateTime::fromString(h["time"].toString(), Qt::ISODate)
			.toString("yyyy-MM-dd HH:mm");
		row(id, h["title"].toString(), h["status"].toString(),
			h["error"].toString().isEmpty() ? time : time + "\n" + h["error"].toString());
	}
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
		downloadList->setHeaderLabels({tr("Title"), tr("Status")});
		downloadList->setRootIsDecorated(false);
		downloadList->header()->setStretchLastSection(false);
		downloadList->header()->setSectionResizeMode(0, QHeaderView::Stretch);
		downloadList->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);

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

		downloadDialog->resize(520, 360);
		downloadDialog->restoreGeometry(QSettings().value("dlg/downloads").toByteArray());
	}
	updateDownloads();
	downloadDialog->show(); downloadDialog->raise(); downloadDialog->activateWindow();
}

void MainWindow::launch()
{
	const int n = current(); if (n < 0) return;
	const auto g = games()[n].toMap();
	if (downloads->contains(g["id"].toString()))
	{
		statusBar()->showMessage(tr("%1 is still downloading").arg(g["title"].toString()), 5000);
		return;
	}
	if (needsInstall(g)) return install(g);

	const QVariantMap o = withDefaults(g);
	QStringList env;
	const auto plat = db["platforms"].toMap()[g["platform"].toString()].toMap()["defaults"].toMap();
	for (const auto &layer : {db["global"].toMap(), plat, g})
	{
		env << layer["env"].toString().split('\n', Qt::SkipEmptyParts);
	}

	auto e = QProcessEnvironment::systemEnvironment();

	for (auto &line : env)
	{
		if (int q = line.indexOf('='); q > 0)
		{
			e.insert(line.left(q).trimmed(), line.mid(q + 1));
		}
	}

	const PluginInfo *source = sourcePlugin(g);
	const PluginInfo *plugin = launcher(g);
	const QString id = g["id"].toString();
	const QString failedMessage = tr("game failed to launch, see logs (Ctrl+L) for more info");

	// clear the mark left by a previous attempt
	if (failedGames.remove(id)) refreshItem(id);
	if (statusBar()->currentMessage() == failedMessage) statusBar()->clearMessage();

	auto markFailed = [this, id, failedMessage]
	{
		failedGames.insert(id);
		refreshItem(id);
		statusBar()->showMessage(failedMessage);
	};
	auto fail = [this, g, markFailed](const QString &title, const QString &text)
	{
		Logs::write(Logs::create(g["title"].toString()), "Failed to launch: " + text);
		markFailed();
		QMessageBox::warning(this, title, text);
	};

	if (!plugin || !plugin->build)
	{
		return fail(tr("Launch failed"), tr("No plugin can launch this entry."));
	}
	if (!pluginEnabled(*plugin))
	{
		return fail(tr("Launch failed"), tr("%1 is disabled. Enable it under Preferences > Plugins.").arg(QObject::tr(plugin->name.toUtf8().constData())));
	}

	Command c = plugin->build(o, e);
	if (c.program.isEmpty())
	{
		return fail(QObject::tr(plugin->name.toUtf8().constData()), c.error.isEmpty() ? tr("Nothing to run. Set an executable for this entry.") : c.error);
	}

	const bool managed = source && source->managed;
	if (auto ov = o["override"].toString(); !ov.isEmpty() && !managed)
	{
		QStringList out;
		for (auto &tok : QProcess::splitCommand(ov))
		{
			if (tok == "%command%") out << c.program << c.args; else out << tok;
		}
		if (!out.isEmpty())
		{
			c.program = out.takeFirst();
			c.args = out;
		}
	}
	const QString dir = managed ? QString() : QFileInfo(g["target"].toString()).absolutePath();
	const QString post = o["post"].toString();

	const QString log = Logs::create(g["title"].toString());
	Logs::write(log, "Launching: " + (QStringList{c.program} + c.args).join(' '));

	step(o["pre"].toString(), c.env, log, [=]
	{
		auto *p = new QProcess(this);
		p->setProcessEnvironment(c.env); p->setWorkingDirectory(dir);
		p->setProcessChannelMode(QProcess::MergedChannels);
		p->setStandardOutputFile(log, QIODevice::Append);

		auto done = [=] { p->deleteLater(); step(post, c.env, log, [] {}); };
		connect(p, &QProcess::finished, this, [=](int code, QProcess::ExitStatus status)
		{
			Logs::write(log, status == QProcess::NormalExit
				? "Exited with code " + QString::number(code) : QString("The process crashed or was killed"));
			if (status != QProcess::NormalExit || code != 0) markFailed();
			done();
		});
		connect(p, &QProcess::errorOccurred, this, [=](QProcess::ProcessError err)
		{
			if (err != QProcess::FailedToStart) return;
			Logs::write(log, "Failed to start: " + p->errorString());
			markFailed();
			QMessageBox::warning(this, tr("Launch failed"), p->errorString());
			done();
		});
		p->start(c.program, c.args);
	});
}

void MainWindow::step(const QString &cmd, const QProcessEnvironment &env, const QString &log,
	std::function<void()> next)
{
	if (cmd.isEmpty()) return next();
	auto *p = new QProcess(this);
	p->setProcessEnvironment(env);
	p->setProcessChannelMode(QProcess::MergedChannels);
	p->setStandardOutputFile(log, QIODevice::Append);
	Logs::write(log, "Running: " + cmd);
	connect(p, &QProcess::finished, this, [=] { p->deleteLater(); next(); });

#ifdef Q_OS_WIN
	p->setProgram("cmd"); p->setNativeArguments("/c " + cmd); p->start();
#else
	p->start("/bin/sh", {"-c", cmd});
#endif
}

void MainWindow::edit(int n)
{
	auto all = games();
	QVariantMap g = n < 0 ? QVariantMap{{"runner", "native"}} : all[n].toMap();
	QDialog d(this); d.setWindowTitle(tr("Game properties"));
	auto *tabs = new QTabWidget; auto *page = new QWidget; auto *l = new QFormLayout(page);
	auto *title = new QLineEdit(g["title"].toString()), *plat = new QLineEdit(g["platform"].toString()),
		*target = new QLineEdit(g["target"].toString());
	auto *runner = new QComboBox; auto *stack = new QStackedWidget; QList<Form *> forms;

	for (auto &r : registry())
	{
		// keep a disabled runner listed for entries that already use it
		const bool used = g["runner"] == r.id;
		if (!r.runner || (!pluginEnabled(r) && !used)) continue;
		runner->addItem(pluginEnabled(r) ? QObject::tr(r.name.toUtf8().constData()) : QObject::tr("%1 (disabled)").arg(QObject::tr(r.name.toUtf8().constData())), r.id);
		forms << new Form(r.fields, g); stack->addWidget(forms.last());
	}

	connect(runner, &QComboBox::currentIndexChanged, stack, &QStackedWidget::setCurrentIndex);
	runner->setCurrentIndex(qMax(0, runner->findData(g["runner"]))); stack->setCurrentIndex(runner->currentIndex());
	auto *browse = new QPushButton(tr("Browse..."));

	connect(browse, &QPushButton::clicked, &d, [&]
	{
		if (auto f = QFileDialog::getOpenFileName(&d); !f.isEmpty()) target->setText(f);
	});

	l->addRow(tr("Title"), title); l->addRow(tr("Platform"), plat); l->addRow(tr("Runner"), runner);
	l->addRow(tr("Executable / ROM"), target); l->addRow(QString(), browse);

	const PluginInfo *source = sourcePlugin(g);
	const QList<Field> common = commonFields();
	auto *opts = new Form(source && source->managed ? common.mid(0, 3) : common, g);
	tabs->addTab(page, tr("Game")); tabs->addTab(stack, tr("Runner")); tabs->addTab(opts, tr("Launch"));
	QMap<QString, QByteArray> art;

	tabs->addTab(artPage(g["id"].toString(), art), tr("Artwork"));
	if (!run(d, tabs, "dlg/game") || title->text().isEmpty()) return;

	g["title"] = title->text();
	g["target"] = target->text();
	g["runner"] = runner->currentData();
	g["platform"] = plat->text().isEmpty() ? runner->currentText() : plat->text();
	forms[runner->currentIndex()]->save(g); opts->save(g);

	QString id = g["id"].toString();

	if (n < 0)
	{
		id = add(g);
	}
	else
	{
		all[n] = g; db["games"] = all;
	}

	if (!id.isEmpty())
	{
		QDir().mkpath(dataDir() + "/art");
		for (auto i = art.begin(); i != art.end(); ++i)
		{
			const QString path = dataDir() + "/art/" + id + "_" + i.key();
			if (i.value().isEmpty())
			{
				QFile::remove(path);
				continue;
			}
			QSaveFile out(path);
			if (!out.open(QIODevice::WriteOnly) || out.write(i.value()) < 0 || !out.commit())
			{
				QMessageBox::warning(this, tr("Artwork"), tr("Could not save %1").arg(path));
			}
		}
	}
	changed();
	if (n < 0) { g["id"] = id; fetchArt(g, false); }
}

void MainWindow::prefs(const QString &platform, const QString &plugin)
{
	auto plats = db["platforms"].toMap(); auto pm = plats[platform].toMap();
	const bool global = platform.isEmpty();

	QVariantMap v = global ? db["global"].toMap() : pm["defaults"].toMap();
	if (global) v["panelicons"] = QSettings().value("panelIcons", 16).toString();
	QDialog d(this); d.setWindowTitle(global ? tr("Preferences") : tr("%1 preferences").arg(platform));

	auto *tabs = new QTabWidget; QList<Form *> forms;
	auto page = [&](const QString &name, const QList<Field> &f, const QVariantMap &val)
	{
		forms << new Form(f, val); tabs->addTab(forms.last(), name); return forms.last();
	};

	Form *general = global
		? page(tr("General"), {{"sgdb", QT_TRANSLATE_NOOP("QObject", "SteamGridDB API key")}, {"panelicons", QT_TRANSLATE_NOOP("QObject", "Icon-only panel below (px)")}}, v)
		: page(tr("Appearance"), {{"icon", QT_TRANSLATE_NOOP("QObject", "Icon (theme name or file)"), false, themeIcons}}, pm);

	page(tr("Launch defaults"), commonFields(), v);

	QListWidget *toggles = nullptr;
	if (global)
	{
		toggles = new QListWidget;
		for (auto &r : registry())
		{
			if (r.required) continue;
			auto *i = new QListWidgetItem(QObject::tr(r.name.toUtf8().constData()), toggles);
			i->setData(Qt::UserRole, r.id);
			i->setCheckState(pluginEnabled(r) ? Qt::Checked : Qt::Unchecked);
		}
		tabs->addTab(toggles, tr("Plugins"));

		for (auto &r : registry())
		{
			const QList<Field> fields = r.fields + r.settings;
			if (!pluginEnabled(r) || (fields.isEmpty() && !r.auth.login)) continue;

			auto *w = new QWidget; auto *l = new QVBoxLayout(w);
			if (r.auth.login) l->addWidget(accountPanel(r.auth));
			forms << new Form(fields, v); l->addWidget(forms.last());
			l->addStretch();
			const int index = tabs->addTab(w, QObject::tr(r.name.toUtf8().constData()));
			if (r.id == plugin) tabs->setCurrentIndex(index);
		}
	}

	if (!run(d, tabs, "dlg/prefs")) return;

	// Runners share keys such as "args"
	QVariantMap out = v;
	for (auto *f : forms) if (global || f != general)
	{
		QVariantMap m; f->save(m);
		for (auto i = m.begin(); i != m.end(); ++i)
		{
			if (i.value() != v[i.key()].toString())
			{
				out[i.key()] = i.value();
			}
		}
	}
	if (global)
	{
		db["global"] = out;
		QSettings().setValue("panelIcons", out["panelicons"].toString());
		if (sgdb) sgdb->setApiKey(out["sgdb"].toString());
		for (int r = 0; r < toggles->count(); ++r)
		{
			auto *i = toggles->item(r);
			setPluginEnabled(i->data(Qt::UserRole).toString(), i->checkState() == Qt::Checked);
		}
		buildPluginMenus();
	}
	else
	{
		general->save(pm);
		pm["defaults"] = out;
		plats[platform] = pm;
		db["platforms"] = plats;
	}
	changed();
}

void MainWindow::fetchArt(const QVariantMap &g, bool overwrite)
{
	if (!sgdb) return;
	const QString apiKey = db["global"].toMap()["sgdb"].toString();
	sgdb->setApiKey(apiKey);
	if (!apiKey.isEmpty())
	{
		sgdb->fetch(g, overwrite);
		return;
	}
	if (const PluginInfo *p = sourcePlugin(g); p && p->artUrls && pluginEnabled(*p))
	{
		sgdb->fetchUrls(g, p->artUrls(g), overwrite);
	}
}

bool MainWindow::imported(const QVariantMap &g) const
{
	QStringList idKeys;
	for (const auto &p : std::as_const(registry()))
	{
		if (!p.idKey.isEmpty()) idKeys << p.idKey;
	}
	const QString title = g["title"].toString();
	const QString platform = g["platform"].toString();
	const QString target = g["target"].toString();

	for (const auto &v : games())
	{
		const auto o = v.toMap();
		bool hasId = false;
		for (const QString &key : idKeys)
		{
			const QString id = g[key].toString();
			if (id.isEmpty()) continue;
			hasId = true;
			if (o[key].toString() == id) return true;
		}
		if (hasId) continue;

		if (!target.isEmpty())
		{
			if (o["platform"] == platform && o["target"] == target) return true;
		}
		else if (o["platform"] == platform && o["title"] == title)
		{
			return true;
		}
	}
	return false;
}

void MainWindow::pick(const QList<QVariantMap> &found)
{
	if (found.isEmpty())
	{
		QMessageBox::information(this, tr("Import"), tr("No games found."));
		return;
	}

	QDialog d(this); d.setWindowTitle(tr("Import games"));
	auto *l = new QVBoxLayout(&d);
	auto *search = new QLineEdit; search->setPlaceholderText(tr("Search...")); search->setClearButtonEnabled(true);
	auto *items = new QListWidget;

	for (int n = 0; n < found.size(); ++n)
	{
		const bool have = imported(found[n]);
		auto *i = new QListWidgetItem(found[n]["title"].toString() + "  [" + found[n]["platform"].toString() + "]"
			+ (have ? tr("  ✓ already imported") : ""), items);
		i->setData(Qt::UserRole, n); i->setData(Qt::UserRole + 1, have);
		i->setCheckState(Qt::Unchecked);
	}

	auto *all = new QPushButton(tr("Select all")); all->setAutoDefault(false);
	auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
	buttons->button(QDialogButtonBox::Ok)->setText(tr("Import"));
	buttons->addButton(all, QDialogButtonBox::ActionRole);
	l->addWidget(search); l->addWidget(items); l->addWidget(buttons);

	connect(search, &QLineEdit::textChanged, &d, [=](const QString &t)
	{
		for (int r = 0; r < items->count(); ++r)
		{
			items->item(r)->setHidden(!items->item(r)->text().contains(t, Qt::CaseInsensitive));
		}
	});

	connect(all, &QPushButton::clicked, &d, [=]
	{
		for (int r = 0; r < items->count(); ++r)
		{
			if (auto *i = items->item(r); !i->isHidden() && !i->data(Qt::UserRole + 1).toBool())
			{
				i->setCheckState(Qt::Checked);
			}
		}
	});

	connect(buttons, &QDialogButtonBox::accepted, &d, &QDialog::accept);
	connect(buttons, &QDialogButtonBox::rejected, &d, &QDialog::reject);

	d.resize(520, 440); d.restoreGeometry(QSettings().value("dlg/import").toByteArray());
	const bool ok = d.exec() == QDialog::Accepted;

	QSettings().setValue("dlg/import", d.saveGeometry());

	if (!ok) return;

	QList<QVariantMap> added;
	for (int r = 0; r < items->count(); ++r)
		if (items->item(r)->checkState() == Qt::Checked)
		{
			auto g = found[items->item(r)->data(Qt::UserRole).toInt()];
			g["id"] = add(g); added << g;
		}

	changed();
	if (!added.isEmpty())
	{
		// Make sure imported games are visible even if a platform filter was active
		for (int r = 0; r < platforms->count(); ++r)
		{
			if (platforms->item(r)->data(Qt::UserRole).toString().isEmpty())
			{
				platforms->setCurrentRow(r);
				break;
			}
		}
		fill();
	}
	for (auto &g : added)
	{
		fetchArt(g, false);
	}
}

PluginHost MainWindow::host()
{
	return {this,
		[this] { return db["global"].toMap(); },
		[this](const QString &id) { prefs("", id); }};
}

void MainWindow::importFrom(const PluginInfo &p)
{
	if (p.auth.login && !p.auth.signedIn() && !p.auth.login(this)) return;

	QString error;
	const auto found = p.importer(host(), &error);
	if (!error.isEmpty())
	{
		QMessageBox::warning(this, QObject::tr(p.name.toUtf8().constData()) + " - " + tr("Import"), error);
		return;
	}
	pick(found);
}

void MainWindow::buildPluginMenus()
{
	for (auto *a : std::as_const(pluginActions))
	{
		static_cast<QMenu *>(a->parent())->removeAction(a);
		a->deleteLater(); // may be the action that is running now
	}
	pluginActions.clear();

	auto insert = [this](MenuId id, const QString &text)
	{
		const auto [menu, before] = menus[id];
		auto *a = new QAction(text, menu);
		menu->insertAction(before, a);
		pluginActions << a;
		return a;
	};
	auto selected = [this] { return current() < 0 ? QVariantMap() : games()[current()].toMap(); };

	for (const auto &p : std::as_const(registry()))
	{
		if (!pluginEnabled(p)) continue;
		const PluginInfo *info = &p;

		if (p.importer)
		{
			connect(insert(MenuId::Import, tr("From %1").arg(QObject::tr(p.name.toUtf8().constData()))), &QAction::triggered, this,
				[this, info] { importFrom(*info); });
		}
		for (const MenuAction &m : p.actions)
		{
			QAction *a = insert(m.menu, QObject::tr(m.text.toUtf8().constData()));
			connect(a, &QAction::triggered, this, [this, run = m.run, selected] { run(host(), selected()); });
			if (m.visible)
			{
				connect(menus[m.menu].first, &QMenu::aboutToShow, a,
					[a, visible = m.visible, selected] { a->setVisible(visible(selected())); });
			}
		}
	}
}

void MainWindow::showAbout()
{
	QString text = QString("<h2>Qartridge</h2><p>%1</p><p>%2</p>").arg(
		tr("Version %1").arg(QARTRIDGE_VERSION_STRING),
		tr("A Qt-based game launcher for native, Steam, GOG, RetroArch and Wine games"));
	text += "<p>© 2026 ItsZariep</p>";
	text += "<p><a href=\"https://github.com/ItsZariep/Qartridge\">Source Code</a></p>";
	QMessageBox::about(this, tr("About Qartridge"), text);
}

MainWindow::MainWindow()
{
	QFile f(dataDir() + "/data.json");

	if (f.open(QIODevice::ReadOnly)) db = QJsonDocument::fromJson(f.readAll()).toVariant().toMap();
	grid->setModel(&model); list->setModel(&model); list->setSelectionModel(grid->selectionModel());
	grid->setViewMode(QListView::IconMode); grid->setResizeMode(QListView::Adjust);
	grid->setMovement(QListView::Static); grid->setWordWrap(true);
	list->setRootIsDecorated(false);
	grid->setItemDelegate(new TitleDelegate(grid));
	list->setItemDelegate(new TitleDelegate(list));

	// SteamGridDB helper
	sgdb = new Sgdb(statusBar(), this);
	sgdb->setModel(&model);
	sgdb->setApiKey(db["global"].toMap()["sgdb"].toString());
	connect(sgdb, &Sgdb::artworkUpdated, this, [this](const QString &id) { refreshItem(id); });

	downloads = new Downloader(this);
	auto title = [this](const QString &id)
	{
		for (const auto &v : games())
		{
			if (v.toMap()["id"] == id) return v.toMap();
		}
		return QVariantMap();
	};
	downloads->logFile = [title](const QString &id) { return Logs::create(title(id)["title"].toString() + " (download)"); };
	downloads->changed = [this, title](const QString &id)
	{
		refreshItem(id);
		updateDownloads();
		const QString name = title(id)["title"].toString();
		if (downloads->isPaused(id)) statusBar()->showMessage(tr("Paused: %1").arg(name), 5000);
		else if (downloads->isRunning(id))
		{
			statusBar()->showMessage(tr("Downloading %1: %2%").arg(name).arg(downloads->percent(id)));
		}
	};
	downloads->done = [this, title](const QString &id, const QString &error, bool cancelled)
	{
		const auto g = title(id);
		const QString name = g["title"].toString();
		refreshItem(id);
		QString problem = error;

		// fix: tool exit success without actually installing
		if (problem.isEmpty() && !cancelled && needsInstall(g)) problem = tr("The game was not installed.");
		statusBar()->showMessage(cancelled ? tr("Download cancelled: %1").arg(name)
			: problem.isEmpty() ? tr("%1 installed").arg(name) : tr("Download failed: %1").arg(name), 8000);
		recordDownload(id, name, cancelled ? tr("Cancelled") : problem.isEmpty() ? tr("Completed") : tr("Failed"), problem);
		updateDownloads();
		if (!showUninstalled) fill(); // hide it again if it was not installed
		if (!problem.isEmpty()) QMessageBox::warning(this, name, problem);
	};

	for (QAbstractItemView *v : {static_cast<QAbstractItemView *>(grid), static_cast<QAbstractItemView *>(list)})
	{
		v->setEditTriggers(QAbstractItemView::NoEditTriggers);
		connect(v, &QAbstractItemView::activated, this, [this] { launch(); });
		views->addWidget(v);
	}

	split->addWidget(platforms); split->addWidget(views); split->setStretchFactor(1, 1);
	setCentralWidget(split);
	zoom->setRange(64, 256); zoom->setMaximumWidth(160);
	zoom->setValue(QSettings().value("zoom", 128).toInt());
	showUninstalled = QSettings().value("showUninstalled", true).toBool();

	auto *file = menuBar()->addMenu(tr("&File"));
	file->addAction(tr("&New entry..."), QKeySequence::New, this, [this] { edit(-1); });
	auto *imp = file->addMenu(tr("&Import entry"));

	imp->addAction(tr("From file..."), this, [this]
	{
		QFile in(QFileDialog::getOpenFileName(this, tr("Import"), {}, tr("JSON (*.json)")));

		if (!in.open(QIODevice::ReadOnly)) return;
		auto g = QJsonDocument::fromJson(in.readAll()).toVariant().toMap();
		if (g["title"].toString().isEmpty()) return;

		QMessageBox box(QMessageBox::Warning, tr("Import entry"),
			tr("This entry can run commands. Import only if you trust it."),
			QMessageBox::Yes | QMessageBox::No, this);
		box.button(QMessageBox::Yes)->setText(tr("Import"));
		box.button(QMessageBox::No)->setText(tr("Cancel"));
		box.setDetailedText(QJsonDocument::fromVariant(g).toJson());
		if (box.exec() == QMessageBox::Yes) { g["id"] = add(g); changed(); fetchArt(g, false); }
	});

	auto *quit = file->addAction(tr("E&xit"), QKeySequence::Quit, this, &QWidget::close);

	auto *ed = menuBar()->addMenu(tr("&Edit"));
	auto *play = ed->addAction(tr("&Launch selected"), this, [this]
	{
		if (current() < 0) return;
		const QString id = games()[current()].toMap()["id"].toString();
		if (downloads->contains(id)) downloads->cancel(id);
		else launch();
	});
	connect(ed, &QMenu::aboutToShow, this, [this, play]
	{
		const auto g = current() < 0 ? QVariantMap() : games()[current()].toMap();
		play->setText(downloads->contains(g["id"].toString()) ? tr("&Cancel selected download")
			: needsInstall(g) ? tr("&Install selected") : tr("&Launch selected"));
	});
	ed->addAction(tr("&Edit selected..."), this, [this] { if (current() >= 0) edit(current()); });
	ed->addAction(tr("&Remove selected"), QKeySequence::Delete, this, [this]
	{
		const int n = current(); if (n < 0) return;
		const auto g = games()[n].toMap();
		if (downloads->contains(g["id"].toString()))
		{
			statusBar()->showMessage(tr("Cancel the download before removing this entry"), 5000);
			return;
		}
		const PluginInfo *source = sourcePlugin(g);
		const bool removable = source && source->installedPath && source->uninstall && pluginEnabled(*source);
		const QString path = removable ? source->installedPath(g) : QString();
		bool deleteFiles = false;

		if (!path.isEmpty())
		{
			QMessageBox box(QMessageBox::Question, tr("Remove"),
				tr("Remove selected entry and delete its downloaded files?\n\n%1").arg(path),
				QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel, this);
			box.button(QMessageBox::Yes)->setText(tr("Remove"));
			box.button(QMessageBox::No)->setText(tr("Keep files"));
			box.button(QMessageBox::Cancel)->setText(tr("Cancel"));
			box.setDefaultButton(QMessageBox::Cancel);
			const int answer = box.exec();
			if (answer == QMessageBox::Cancel) return;
			deleteFiles = answer == QMessageBox::Yes;
		}
		else
		{
			QMessageBox box(QMessageBox::Question, tr("Remove"), tr("Remove selected entry?"),
				QMessageBox::Yes | QMessageBox::No, this);
			box.button(QMessageBox::Yes)->setText(tr("Remove"));
			box.button(QMessageBox::No)->setText(tr("Cancel"));
			if (box.exec() != QMessageBox::Yes) return;
		}

		if (deleteFiles)
		{
			QString error;
			if (!source->uninstall(g, &error))
			{
				QMessageBox::warning(this, tr("Remove"), error);
				return;
			}
		}

		const QString gameId = g["id"].toString();
		for (const QString &kind : {"grid", "hero", "icons"})
		{
			QFile::remove(dataDir() + "/art/" + gameId + "_" + kind);
		}

		auto all = games(); all.removeAt(n); db["games"] = all;
		changed();
	});

	ed->addAction(tr("E&xport selected..."), this, [this]
	{
		const int n = current(); if (n < 0) return;
		QFile out(QFileDialog::getSaveFileName(this, tr("Export"), tr("entry.json"), tr("JSON (*.json)")));
		if (out.open(QIODevice::WriteOnly)) out.write(QJsonDocument::fromVariant(games()[n]).toJson());
	});
	ed->addAction(tr("Fetch &artwork for selected"), this, [this] { if (current() >= 0) fetchArt(games()[current()].toMap(), true); });
	auto *editEnd = ed->addSeparator();
	auto *preferences = ed->addAction(tr("&Preferences..."), this, [this] { prefs(""); });

	auto *view = menuBar()->addMenu(tr("&View"));
	auto *group = new QActionGroup(this);
	mode = QSettings().value("mode", "grid").toString();

	struct ViewMode { const char *id; const char *label; };
	const ViewMode modes[] = {
		{"grid", QT_TRANSLATE_NOOP("MainWindow", "Grid")},
		{"hero", QT_TRANSLATE_NOOP("MainWindow", "Hero")},
		{"icons", QT_TRANSLATE_NOOP("MainWindow", "Icons")},
		{"list", QT_TRANSLATE_NOOP("MainWindow", "List")},
	};

	const char *modeIcons[] = {"view-grid", "view-preview", "view-list-icons", "view-list-details"};
	int iconIndex = 0;

	for (const ViewMode &vm : modes)
	{
		const QString m = QString::fromLatin1(vm.id);
		auto *a = view->addAction(tr(vm.label), this, [this, m] { mode = m; fill(); });
		a->setCheckable(true); a->setChecked(m == mode); group->addAction(a);
		a->setIcon(QIcon::fromTheme(modeIcons[iconIndex++]));
		a->setIconVisibleInMenu(false);
	}

	view->addSeparator();
	auto *installedToggle = view->addAction(tr("Show &non-installed"));
	installedToggle->setCheckable(true); installedToggle->setChecked(showUninstalled);
	installedToggle->setIcon(QIcon::fromTheme("folder-download"));
	installedToggle->setIconVisibleInMenu(false);
	connect(installedToggle, &QAction::toggled, this, [this](bool on)
	{
		showUninstalled = on;
		QSettings().setValue("showUninstalled", on);
		fill();
	});
	view->addSeparator();

	auto *zoomIn = view->addAction(tr("Zoom in"), this, [this] { zoom->setValue(zoom->value() + 16); });
	auto zoomKeys = QKeySequence::keyBindings(QKeySequence::ZoomIn);
	if (const QKeySequence equal("Ctrl+="); !zoomKeys.contains(equal)) zoomKeys << equal;
	zoomIn->setShortcuts(zoomKeys);
	view->addAction(tr("Zoom out"), QKeySequence::ZoomOut, this, [this] { zoom->setValue(zoom->value() - 16); });

	// Statusbar/View type
	auto *installedButton = new QToolButton;
	installedButton->setDefaultAction(installedToggle);
	installedButton->setAutoRaise(true);

	auto *modeButton = new QToolButton;
	auto *modeMenu = new QMenu(modeButton);
	modeMenu->addActions(group->actions());
	modeButton->setMenu(modeMenu);
	modeButton->setPopupMode(QToolButton::InstantPopup);
	modeButton->setAutoRaise(true);
	auto showMode = [modeButton](const QAction *a)
	{
		if (!a) return;
		modeButton->setIcon(a->icon());
		modeButton->setText(a->iconText());
		modeButton->setToolTip(tr("View: %1").arg(a->iconText()));
	};
	showMode(group->checkedAction());
	connect(group, &QActionGroup::triggered, modeButton, showMode);

	statusBar()->addPermanentWidget(installedButton);
	statusBar()->addPermanentWidget(modeButton);
	statusBar()->addPermanentWidget(zoom);

	auto *tools = menuBar()->addMenu(tr("&Tools"));

	auto *dataFolder = tools->addAction(tr("&Open data folder"), this, []
	{
		QDir().mkpath(dataDir()); QDesktopServices::openUrl(QUrl::fromLocalFile(dataDir()));
	});

	tools->addAction(tr("Download &manager..."), this, [this] { showDownloads(); });
	tools->addAction(tr("Show &logs..."), QKeySequence("Ctrl+L"), this, [this] { Logs::show(this); });

	auto *help = menuBar()->addMenu(tr("&Help"));
	auto *about = help->addAction(tr("&About"), this, [this] { showAbout(); });
	help->addAction(tr("About &Qt"), qApp, &QApplication::aboutQt);

	// right click on empty space
	auto background = [this, ed, preferences](QPoint globalPos)
	{
		QMenu popup;
		for (QAction *a : menuBar()->actions())
		{
			if (a == ed->menuAction())
			{
				popup.addMenu(a->text())->addAction(preferences);
			}
			else
			{
				popup.addAction(a);
			}
		}
		popup.exec(globalPos);
	};

	for (QAbstractItemView *v : {static_cast<QAbstractItemView *>(grid), static_cast<QAbstractItemView *>(list)})
	{
		v->setContextMenuPolicy(Qt::CustomContextMenu);
		connect(v, &QWidget::customContextMenuRequested, this, [v, ed, background](QPoint pt)
		{
			const auto i = v->indexAt(pt);
			if (!i.isValid())
			{
				background(v->viewport()->mapToGlobal(pt));
				return;
			}
			v->setCurrentIndex(i);
			ed->exec(v->viewport()->mapToGlobal(pt));
		});
	}

	// empty library
	auto *box = new QVBoxLayout(empty);
	auto *hint = new QLabel(tr("No games yet"));
	auto *addButton = new QPushButton(tr("Add / Import..."));
	addButton->setMenu(file);
	box->addStretch();
	box->addWidget(hint, 0, Qt::AlignHCenter);
	box->addWidget(addButton, 0, Qt::AlignHCenter);
	box->addStretch();
	views->addWidget(empty);
	empty->setContextMenuPolicy(Qt::CustomContextMenu);
	connect(empty, &QWidget::customContextMenuRequested, this,
		[this, background](QPoint pt)
		{
			background(empty->mapToGlobal(pt));
		});

	auto *viewEnd = view->addSeparator();
	showMenu = QSettings().value("menubar", true).toBool();
	auto *toggle = view->addAction(tr("Show &menubar"));
	toggle->setShortcut(QKeySequence("Ctrl+M"));
	toggle->setCheckable(true); toggle->setChecked(showMenu);

	connect(toggle, &QAction::toggled, this, [this](bool on) { showMenu = on; menuBar()->setVisible(on); });

	menus = {
		{MenuId::File, {file, quit}}, {MenuId::Import, {imp, nullptr}}, {MenuId::Edit, {ed, editEnd}},
		{MenuId::View, {view, viewEnd}}, {MenuId::Tools, {tools, dataFolder}}, {MenuId::Help, {help, about}},
	};
	buildPluginMenus();

	// keep shortcuts working while the menubar is hidden
	for (auto *m : {file, ed, view, tools, help})
	{
		addActions(m->actions());
	}

	connect(menuBar(), &QMenuBar::triggered, this, [this] { if (!showMenu) menuBar()->hide(); });
	menuBar()->setNativeMenuBar(false);
	menuBar()->setVisible(showMenu);
	qApp->installEventFilter(this);

	connect(zoom, &QSlider::valueChanged, this, [this](int z) { applyZoom(grid, list, z, mode); });
	connect(platforms, &QListWidget::currentRowChanged, this, [this] { fill(); });
	connect(split, &QSplitter::splitterMoved, this, [this]
	{
		compact();
		QSettings().setValue("panelWidth", split->sizes().value(0));
	});

	platforms->setContextMenuPolicy(Qt::CustomContextMenu);
	connect(platforms, &QWidget::customContextMenuRequested, this, [this](QPoint pt)
	{
		auto *i = platforms->itemAt(pt);
		if (!i || i->data(Qt::UserRole).toString().isEmpty()) return;
		const QString name = i->data(Qt::UserRole).toString();
		QMenu m; if (m.addAction(tr("Preferences...")) == m.exec(platforms->mapToGlobal(pt))) prefs(name);
	});

	resize(900, 600); split->setSizes({180, 720});
	QSettings s;
	restoreGeometry(s.value("geometry").toByteArray());
	split->restoreState(s.value("split").toByteArray());
	list->header()->restoreState(s.value("header").toByteArray());
	const int panelWidth = s.value("panelWidth", -1).toInt();
	fillPlatforms();

	if (panelWidth >= 0) QTimer::singleShot(0, this, [this, panelWidth]
	{
		const int threshold = QSettings().value("panelIcons", 16).toInt();
		platforms->setMinimumWidth(panelWidth < threshold ? 40 : threshold);
		split->setSizes({panelWidth, qMax(0, split->width() - panelWidth)});
		compact();
	});

	for (const auto &v : games())
	{
		auto g = v.toMap();
		if (const PluginInfo *p = sourcePlugin(g); p && p->artUrls
			&& !QFile::exists(dataDir() + "/art/" + g["id"].toString() + "_grid"))
		{
			fetchArt(g, false);
		}
	}

	// start gamepad (gamepad.cpp)
	new Gamepad(this, platforms, views, [this] { Logs::show(this); });
}

void MainWindow::closeEvent(QCloseEvent *e)
{
	if (downloads->busy())
	{
		QMessageBox box(QMessageBox::Question, tr("Quit"), tr("Downloads are still running. Stop them and quit?"),
			QMessageBox::Yes | QMessageBox::No, this);
		box.button(QMessageBox::Yes)->setText(tr("Quit"));
		box.button(QMessageBox::No)->setText(tr("Cancel"));
		if (box.exec() != QMessageBox::Yes)
		{
			e->ignore();
			return;
		}
		downloads->stopAll();
	}
	QSettings s;
	s.setValue("geometry", saveGeometry()); s.setValue("split", split->saveState());
	s.setValue("header", list->header()->saveState());
	s.setValue("panelWidth", split->sizes().value(0));
	s.setValue("menubar", showMenu);
	s.setValue("mode", mode); s.setValue("zoom", zoom->value());
	QMainWindow::closeEvent(e);
}
