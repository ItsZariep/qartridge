#include "mainwindow.h"
#include "gamepad.h"
#include "logs.h"

#include <QCollator>
#include <QCoreApplication>
#include <QDateTime>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QHash>
#include <QImageReader>
#include <QTimer>
#include <QToolButton>
#include <QPainter>
#include <QPen>
#include <QSet>
#include <QStyledItemDelegate>

#include <algorithm>

// games whose last launch failed
static QSet<QString> failedGames;

static bool showUninstalled = true;

static QString sortKey = "added";
static bool sortReverse = false;
static bool sortPlatform = false;

// display order
static QList<int> sortedOrder(const QVariantList &all)
{
	QList<int> order;
	for (int n = 0; n < all.size(); ++n) order << n;

	QCollator collator;
	collator.setCaseSensitivity(Qt::CaseInsensitive);
	collator.setNumericMode(true);
	auto text = [&](int n, const char *key) { return all[n].toMap()[key].toString(); };
	auto number = [&](int n, const char *key) { return all[n].toMap()[key].toLongLong(); };

	if (sortKey != "added")
	{
		std::stable_sort(order.begin(), order.end(), [&](int a, int b)
		{
			if (sortKey == "played")
			{
				return number(a, "lastPlayed") > number(b, "lastPlayed");
			}
			if (sortKey == "most")
			{
				return number(a, "playtime") > number(b, "playtime");
			}
			return collator.compare(text(a, "title"), text(b, "title")) < 0;
		});
	}

	if (sortReverse)
	{
		std::reverse(order.begin(), order.end());
	}

	if (sortPlatform)
	{
		QHash<QString, int> platformRank;
		int rank = 0;

		for (int n : order)
		{
			const QString p = text(n, "platform");
			if (!platformRank.contains(p))
			{
				platformRank.insert(p, rank++);
			}
		}

		std::stable_sort(order.begin(), order.end(), [&](int a, int b)
		{
			const int ra = platformRank.value(text(a, "platform"));
			const int rb = platformRank.value(text(b, "platform"));
			if (ra != rb) return ra < rb;
			return false;
		});
	}
	return order;
}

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

constexpr int HeaderRole = Qt::UserRole + 10;

// only resizes the views, the model is left alone
static void applyZoom(QListView *grid, QAbstractItemView *list, int z, const QString &mode)
{
	const QSize s = mode == "grid" ? QSize(z, z * 3 / 2) : mode == "hero" ? QSize(z * 3, z) : QSize(z / 2, z / 2);
	grid->setIconSize(s);

	const QSize cell = s + QSize(20, 40);
	grid->setProperty("cell", cell);
	grid->setGridSize(grid->property("split").toBool() ? QSize() : cell);
	grid->doItemsLayout();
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

	QSize sizeHint(const QStyleOptionViewItem &o, const QModelIndex &i) const override
	{
		if (auto *view = qobject_cast<QListView *>(parent()))
		{
			if (i.data(HeaderRole).toBool())
			{
				return {view->viewport()->width() - 4, o.fontMetrics.height() + 16};
			}
			if (view->property("split").toBool())
			{
				return view->property("cell").toSize();
			}
		}
		return QStyledItemDelegate::sizeHint(o, i);
	}

	void paint(QPainter *p, const QStyleOptionViewItem &o, const QModelIndex &i) const override
	{
		if (!i.data(HeaderRole).toBool())
		{
			return QStyledItemDelegate::paint(p, o, i);
		}

		if (i.column() != 0) return;

		p->save();
		QFont font = o.font;
		font.setBold(true);
		p->setFont(font);
		p->setPen(o.palette.color(QPalette::Active, QPalette::Text));

		const QRect r = o.rect.adjusted(8, 0, -8, 0);
		QRect text;
		p->drawText(r, Qt::AlignLeft | Qt::AlignVCenter, i.data().toString(), &text);
		p->setPen(o.palette.color(QPalette::Active, QPalette::Mid));
		p->drawLine(text.right() + 10, r.center().y(), r.right(), r.center().y());
		p->restore();
	}
};

static QIcon gameIcon(const QStyle *style)
{
	for (QString n : {"applications-games", "input-gaming", "input-gamepad"})
	{
		if (QIcon::hasThemeIcon(n)) return QIcon::fromTheme(n);
	}
	return style ? style->standardIcon(QStyle::SP_FileIcon) : QIcon();
}

bool MainWindow::eventFilter(QObject *o, QEvent *e)
{
	if (sortPlatform && o == grid && e->type() == QEvent::KeyPress)
	{
		auto *k = static_cast<QKeyEvent *>(e);
		const int key = k->key();
		const bool nav = key == Qt::Key_Left || key == Qt::Key_Right || key == Qt::Key_Up
			|| key == Qt::Key_Down || key == Qt::Key_Home || key == Qt::Key_End;

		if (nav && !(k->modifiers() & ~Qt::KeypadModifier))
		{
			auto isGame = [this](int r)
			{
				return !model.item(r)->data(HeaderRole).toBool();
			};

			auto rect = [this](int r) { return grid->visualRect(model.index(r, 0)); };
			const QModelIndex cur = grid->currentIndex();
			const int count = model.rowCount();
			int target = -1;

			if (!cur.isValid() || !isGame(cur.row()) || key == Qt::Key_Home || key == Qt::Key_End)
			{
				const int step = key == Qt::Key_End ? -1 : 1;
				for (int r = step > 0 ? 0 : count - 1; r >= 0 && r < count; r += step)
				{
					if (isGame(r))
					{
						target = r;
						break;
					}
				}
			}
			else if (key == Qt::Key_Left || key == Qt::Key_Right)
			{
				const int step = key == Qt::Key_Right ? 1 : -1;
				for (int r = cur.row() + step; r >= 0 && r < count; r += step)
				{
					if (isGame(r))
					{
						target = r;
						break;
					}
				}
			}
			else
			{
				const QRect from = rect(cur.row());
				const int dir = key == Qt::Key_Down ? 1 : -1;
				int bestY = 0, bestX = 0;

				for (int r = 0; r < count; ++r)
				{
					if (!isGame(r)) continue;

					const int dy = (rect(r).top() - from.top()) * dir;
					const int dx = qAbs(rect(r).center().x() - from.center().x());

					if (dy <= 0) continue;

					if (target < 0 || dy < bestY || (dy == bestY && dx < bestX))
					{
						target = r; bestY = dy; bestX = dx;
					}
				}
			}

			if (target >= 0)
			{
				grid->setCurrentIndex(model.index(target, 0));

				// reveal the section title when entering its first row
				int first = target;
				while (first > 0 && isGame(first - 1) && rect(first - 1).top() == rect(target).top())
				{
					--first;
				}
				if (first > 0 && !isGame(first - 1))
				{
					grid->scrollTo(model.index(first - 1, 0));
				}
				grid->scrollTo(model.index(target, 0));
			}
			return true;
		}
	}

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
	if (!i.isValid()) return -1;

	const QVariant n = i.siblingAtColumn(0).data(Qt::UserRole + 1);
	return n.isValid() ? n.toInt() : -1;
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

	const bool sections = sortPlatform && p.isEmpty();
	QString section;
	bool split = false;

	for (int n : sortedOrder(all))
	{
		auto g = all[n].toMap();
		if (!p.isEmpty() && g["platform"] != p) continue;
		if (!showUninstalled && !downloads->contains(g["id"].toString()) && needsInstall(g)) continue;

		const QString platform = g["platform"].toString();
		if (sections && (!split || section.compare(platform, Qt::CaseInsensitive) != 0))
		{
			section = platform;
			split = true;
			QList<QStandardItem *> row{new QStandardItem(platform.isEmpty() ? tr("No platform") : platform),
				new QStandardItem, new QStandardItem};

			for (auto *item : row)
			{
				item->setFlags(Qt::NoItemFlags);
			}

			row[0]->setData(true, HeaderRole);
			model.appendRow(row);
			list->setFirstColumnSpanned(model.rowCount() - 1, {}, true);
		}

		auto *t = new QStandardItem(itemIcon(g), g["title"].toString());
		if (needsInstall(g)) t->setToolTip(tr("Not installed"));

		t->setData(n); t->setData(g["id"], Qt::UserRole + 2);
		if (failedGames.contains(g["id"].toString())) t->setForeground(QBrush(Qt::red));
		model.appendRow({t, new QStandardItem(g["platform"].toString()), new QStandardItem(g["runner"].toString())});
	}

	grid->setProperty("split", split);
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

void MainWindow::reveal(const QList<QVariantMap> &added)
{
	if (added.isEmpty()) return;

	QString platform = added.first()["platform"].toString();
	QSet<QString> ids;

	for (const auto &g : added)
	{
		ids << g["id"].toString();
		if (g["platform"].toString() != platform)
		{
			platform.clear();
		}
	}

	for (int r = 0; r < platforms->count(); ++r)
	{
		if (platforms->item(r)->data(Qt::UserRole).toString() != platform) continue;
		platforms->setCurrentRow(r); // rebuilds the view if tab changes
		break;
	}

	for (int r = 0; r < model.rowCount(); ++r)
	{
		if (!ids.contains(model.item(r)->data(Qt::UserRole + 2).toString())) continue;

		auto *view = mode == "list" ? static_cast<QAbstractItemView *>(list) : grid;
		const QPersistentModelIndex index = model.index(r, 0);
		view->setCurrentIndex(index);
		view->setFocus();

		QTimer::singleShot(0, view, [view, index]
		{
			if (index.isValid())
			{
				view->scrollTo(index, QAbstractItemView::PositionAtCenter);
			}
		});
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

	// saves when it was last played and session length
	auto record = [this, id](qint64 seconds)
	{
		auto all = games();
		for (auto &v : all)
		{
			auto entry = v.toMap();
			if (entry["id"] != id) continue;
			entry["lastPlayed"] = QDateTime::currentMSecsSinceEpoch();
			entry["playtime"] = entry["playtime"].toLongLong() + seconds;
			v = entry; db["games"] = all;
			store();
			if (sortKey == "played" || sortKey == "most") fill();
			return;
		}
	};

	const QString log = Logs::create(g["title"].toString());
	Logs::write(log, "Launching: " + (QStringList{c.program} + c.args).join(' '));

	step(o["pre"].toString(), c.env, log, [=]
	{
		auto *p = new QProcess(this);
		p->setProcessEnvironment(c.env); p->setWorkingDirectory(dir);
		p->setProcessChannelMode(QProcess::MergedChannels);
		p->setStandardOutputFile(log, QIODevice::Append);

		auto done = [=] { p->deleteLater(); step(post, c.env, log, [=] { if (plugin && plugin->onExit) plugin->onExit({this}, g); }); };
		QElapsedTimer timer; timer.start();
		connect(p, &QProcess::started, this, [=] { record(0); });
		connect(p, &QProcess::finished, this, [=](int code, QProcess::ExitStatus status)
		{
			Logs::write(log, status == QProcess::NormalExit
				? "Exited with code " + QString::number(code) : QString("The process crashed or was killed"));
			// not while the launcher itself is closing
			if (isVisible()) record(timer.elapsed() / 1000);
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
	reveal(added);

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
	grid->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
	grid->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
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
		if (box.exec() == QMessageBox::Yes)
		{
			g["id"] = add(g);
			changed();
			reveal({g});
			fetchArt(g, false);
		}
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

	sortKey = QSettings().value("sort", "added").toString();
	sortReverse = QSettings().value("sortReverse", false).toBool();
	sortPlatform = QSettings().value("sortPlatform", false).toBool();

	auto *sortMenu = view->addMenu(tr("&Sort by"));
	auto *sortGroup = new QActionGroup(this);

	struct SortMode { const char *id; const char *label; };
	const SortMode sorts[] = {
		{"name", QT_TRANSLATE_NOOP("MainWindow", "Name")},
		{"played", QT_TRANSLATE_NOOP("MainWindow", "Last played")},
		{"most", QT_TRANSLATE_NOOP("MainWindow", "Most played")},
		{"added", QT_TRANSLATE_NOOP("MainWindow", "Date added")},
	};

	for (const SortMode &sm : sorts)
	{
		const QString key = QString::fromLatin1(sm.id);
		auto *a = sortMenu->addAction(tr(sm.label), this, [this, key]
		{
			sortKey = key;
			QSettings().setValue("sort", key);
			fill();
		});
		a->setCheckable(true); a->setChecked(key == sortKey); sortGroup->addAction(a);
	}
	sortMenu->addSeparator();

	auto addSortToggle = [this, sortMenu](const QString &text, const QString &setting, bool *value)
	{
		auto *a = sortMenu->addAction(text);
		a->setCheckable(true); a->setChecked(*value);
		connect(a, &QAction::toggled, this, [this, setting, value](bool on)
		{
			*value = on;
			QSettings().setValue(setting, on);
			fill();
		});
	};
	addSortToggle(tr("&Reverse order"), "sortReverse", &sortReverse);
	addSortToggle(tr("Split by &platform"), "sortPlatform", &sortPlatform);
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

	auto *sortButton = new QToolButton;
	sortButton->setMenu(sortMenu);
	sortButton->setPopupMode(QToolButton::InstantPopup);
	sortButton->setAutoRaise(true);
	sortButton->setIcon(QIcon::fromTheme("view-sort-ascending"));
	sortButton->setText(tr("Sort"));
	auto showSort = [sortButton, sortGroup]
	{
		if (const QAction *a = sortGroup->checkedAction()) sortButton->setToolTip(tr("Sort by: %1").arg(a->iconText()));
	};
	showSort();
	connect(sortGroup, &QActionGroup::triggered, sortButton, showSort);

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
	statusBar()->addPermanentWidget(sortButton);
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
