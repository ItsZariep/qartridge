#include "mainwindow.h"

#include <QImageReader>
#include <QPalette>
#include <QStandardPaths>
#include <QStyle>
#include <QStyleFactory>

static QList<Field> commonFields()
{
	return {{"env", QT_TRANSLATE_NOOP("QObject", "Environment (KEY=VALUE)"), true},
		{"pre", QT_TRANSLATE_NOOP("QObject", "Pre-run command")},
		{"post", QT_TRANSLATE_NOOP("QObject", "Post-run command")},
		{"override", QT_TRANSLATE_NOOP("QObject", "Command override (%command%)")}};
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

// display name -> file, for KDE (.colors) and qt6ct (.conf) color schemes
static QMap<QString, QString> colorSchemes()
{
	QMap<QString, QString> out;
	auto scan = [&out](QStandardPaths::StandardLocation where, const QString &sub, const QString &filter)
	{
		for (const QString &dir : QStandardPaths::locateAll(where, sub, QStandardPaths::LocateDirectory))
		{
			for (const QFileInfo &file : QDir(dir).entryInfoList({filter}, QDir::Files))
			{
				const bool kde = file.suffix() == "colors";
				QString name = file.completeBaseName();
				if (kde)
				{
					name = QSettings(file.filePath(), QSettings::IniFormat).value("Name", name).toString();
				}
				else
				{
					name += " (qt6ct)";
				}

				// user directories come first
				if (!out.contains(name)) out[name] = file.filePath();
			}
		}
	};
	scan(QStandardPaths::GenericDataLocation, "color-schemes", "*.colors");
	scan(QStandardPaths::GenericConfigLocation, "qt6ct/colors", "*.conf");
	scan(QStandardPaths::GenericDataLocation, "qt6ct/colors", "*.conf");
	return out;
}

static QPalette kdePalette(QSettings &f)
{
	auto color = [&f](const QString &group, const QString &key)
	{
		const QStringList rgb = f.value("Colors:" + group + "/" + key).toStringList();
		return rgb.size() < 3 ? QColor() : QColor(rgb[0].toInt(), rgb[1].toInt(), rgb[2].toInt());
	};

	const QColor window = color("Window", "BackgroundNormal"), button = color("Button", "BackgroundNormal");
	if (!window.isValid() || !button.isValid()) return {};

	QPalette p(button, window);
	auto set = [&](QPalette::ColorRole role, const QString &group, const QString &key)
	{
		if (const QColor c = color(group, key); c.isValid()) p.setColor(role, c);
	};
	set(QPalette::WindowText, "Window", "ForegroundNormal");
	set(QPalette::Base, "View", "BackgroundNormal");
	set(QPalette::AlternateBase, "View", "BackgroundAlternate");
	set(QPalette::Text, "View", "ForegroundNormal");
	set(QPalette::PlaceholderText, "View", "ForegroundInactive");
	set(QPalette::Link, "View", "ForegroundLink");
	set(QPalette::LinkVisited, "View", "ForegroundVisited");
	set(QPalette::ButtonText, "Button", "ForegroundNormal");
	set(QPalette::Highlight, "Selection", "BackgroundNormal");
	set(QPalette::HighlightedText, "Selection", "ForegroundNormal");
	set(QPalette::ToolTipBase, "Tooltip", "BackgroundNormal");
	set(QPalette::ToolTipText, "Tooltip", "ForegroundNormal");

	for (auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText})
	{
		const QColor a = p.color(QPalette::Active, role);
		p.setColor(QPalette::Disabled, role, QColor((a.red() + window.red()) / 2,
			(a.green() + window.green()) / 2, (a.blue() + window.blue()) / 2));
	}
	return p;
}

static QPalette qt6ctPalette(QSettings &f)
{
	QPalette p;
	const QPair<QPalette::ColorGroup, const char *> groups[] = {{QPalette::Active, "ColorScheme/active_colors"},
		{QPalette::Inactive, "ColorScheme/inactive_colors"}, {QPalette::Disabled, "ColorScheme/disabled_colors"}};
	for (const auto &[group, key] : groups)
	{
		// one color per QPalette::ColorRole, in order
		const QStringList colors = f.value(key).toStringList();
		for (int i = 0; i < qMin<int>(colors.size(), QPalette::NColorRoles); ++i)
		{
			p.setColor(group, QPalette::ColorRole(i), QColor(colors[i].trimmed()));
		}
	}
	return p;
}

void applyAppearance()
{
	static const QString systemStyle = QApplication::style()->name();

	QString style = QSettings().value("appStyle").toString();
	if (!QStyleFactory::keys().contains(style, Qt::CaseInsensitive)) style = systemStyle;
	if (style.compare(QApplication::style()->name(), Qt::CaseInsensitive) != 0)
	{
		if (QStyle *s = QStyleFactory::create(style)) QApplication::setStyle(s);
	}

	QPalette palette;
	const QString path = QSettings().value("colorScheme").toString();
	if (QFile::exists(path))
	{
		QSettings file(path, QSettings::IniFormat);
		palette = path.endsWith(".colors") ? kdePalette(file) : qt6ctPalette(file);
	}
	QApplication::setPalette(palette);
}

struct Form : QWidget
{
	QMap<QString, std::function<QString()>> get;
	Form(const QList<Field> &fields, const QVariantMap &v)
	{
		auto *l = new QFormLayout(this);
		for (const Field &f : fields)
		{
			const QString s = v[f.key].toString();
			if (f.toggle)
			{
				auto *w = new QCheckBox(QObject::tr(f.label.toUtf8().constData()));
				w->setChecked(v[f.key].toBool());
				l->addRow(QString(), w); get[f.key] = [w] { return w->isChecked() ? QStringLiteral("true") : QStringLiteral("false"); };
			}
			else if (f.multi)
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
				get[f.key] = [w] { return w->text(); };
				const QString label = QObject::tr(f.label.toUtf8().constData());

				if (f.key == "sgdb")
				{
					w->setEchoMode(QLineEdit::Password);

					// visible only while the button is held down
					auto *show = new QPushButton(QObject::tr("Show"));
					show->setAutoDefault(false);
					QObject::connect(show, &QPushButton::pressed, w, [w] { w->setEchoMode(QLineEdit::Normal); });
					QObject::connect(show, &QPushButton::released, w, [w] { w->setEchoMode(QLineEdit::Password); });

					auto *row = new QHBoxLayout;
					row->addWidget(w); row->addWidget(show);
					l->addRow(label, row);
				}
				else l->addRow(label, w);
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

	all = games();
	if (n >= 0)
	{
		const auto latest = all[n].toMap();
		for (const QString &key : {"lastPlayed", "playtime"})
		{
			if (latest.contains(key))
			{
				g[key] = latest[key];
			}
		}
	}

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

	if (n < 0)
	{
		g["id"] = id;
		reveal({g});
		fetchArt(g, false);
	}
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

	QVariantMap appearance = pm;
	appearance["name"] = platform;

	const QString systemDefault = QObject::tr("System default");
	const auto schemes = global ? colorSchemes() : QMap<QString, QString>();

	Form *general = nullptr;
	if (global)
	{
		// Available Qt styles and color schemes
		const QStringList styles = QStringList{systemDefault} + QStyleFactory::keys();
		const QStringList schemeNames = QStringList{systemDefault} + schemes.keys();
		v["appStyle"] = QSettings().value("appStyle", systemDefault).toString();
		v["colorScheme"] = schemes.key(QSettings().value("colorScheme").toString(), systemDefault);

		QList<Field> generalFields{
			{"sgdb", QT_TRANSLATE_NOOP("QObject", "SteamGridDB API key")},
			{"panelicons", QT_TRANSLATE_NOOP("QObject", "Icon-only panel below (px)")},
			{"appStyle", QT_TRANSLATE_NOOP("QObject", "Application Style"), false, [styles] { return styles; }},
			{"colorScheme", QT_TRANSLATE_NOOP("QObject", "Color scheme"), false, [schemeNames] { return schemeNames; }}};

		general = page(tr("General"), generalFields, v);
	}
	else
	{
		general = page(tr("Appearance"), {{"icon", QT_TRANSLATE_NOOP("QObject", "Icon (theme name or file)"), false, themeIcons},
			{"name", QT_TRANSLATE_NOOP("QObject", "Platform name")}}, appearance);
	}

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

	QString renamed;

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
		const QString style = out.take("appStyle").toString();
		const QString scheme = out.take("colorScheme").toString();
		if (style == systemDefault)
		{
			QSettings().remove("appStyle");
		}
		else if (QStyleFactory::keys().contains(style, Qt::CaseInsensitive))
		{
			QSettings().setValue("appStyle", style);
		}

		if (scheme == systemDefault)
		{
			QSettings().remove("colorScheme");
		}
		else if (schemes.contains(scheme))
		{
			QSettings().setValue("colorScheme", schemes[scheme]);
		}
		applyAppearance();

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
		const QString name = pm.take("name").toString().trimmed();
		pm["defaults"] = out;

		auto all = games();
		QString key = platform;
		bool merge = false;


		if (!name.isEmpty() && name != platform)
		{
			for (const auto &v : std::as_const(all))
			{
				if (v.toMap()["platform"].toString() == name)
				{
					merge = true;
				}
			}
			if (merge && QMessageBox::question(this, tr("Rename platform"),
				tr("%1 already exists. Move the games of %2 into it? The settings of %1 will be kept.").arg(name, platform),
				QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes)
			{
				return;
			}

			for (auto &v : all)
			{
				auto g = v.toMap();
				if (g["platform"].toString() != platform) continue;
				g["platform"] = name;
				v = g;
			}
			db["games"] = all;
			plats.remove(platform);
			key = renamed = name;
		}

		if (!merge) plats[key] = pm;
		db["platforms"] = plats;
	}

	// keep the renamed platform selected
	const bool reselect = !renamed.isEmpty() && platforms->currentItem()
		&& platforms->currentItem()->data(Qt::UserRole).toString() == platform;
	changed();

	for (int r = 0; reselect && r < platforms->count(); ++r)
	{
		if (platforms->item(r)->data(Qt::UserRole).toString() == renamed)
		{
			platforms->setCurrentRow(r);
			break;
		}
	}
}
