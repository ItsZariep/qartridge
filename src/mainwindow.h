#pragma once
#include "runners/plugin_registry.h"
#include "sgdb.h"
#include <QtNetwork>

QString dataDir();

struct MainWindow : QMainWindow
{
	QVariantMap db;
	QStandardItemModel model;
	QSplitter *split = new QSplitter;
	QListWidget *platforms = new QListWidget;
	QStackedWidget *views = new QStackedWidget;
	QListView *grid = new QListView;
	QTreeView *list = new QTreeView;
	QSlider *zoom = new QSlider(Qt::Horizontal);
	QNetworkAccessManager net;
	QString mode = "grid";
	QWidget *empty = new QWidget;
	bool showMenu = true;
	Sgdb *sgdb = nullptr;

	bool eventFilter(QObject *o, QEvent *e) override;

	QVariantList games() const { return db["games"].toList(); }
	int current() const;
	void store();
	QString add(QVariantMap g);
	void changed() { store(); fillPlatforms(); }
	void fillPlatforms();
	void compact();
	void fill();

	void launch();
	void step(const QString &cmd, const QProcessEnvironment &env, std::function<void()> next);

	void edit(int n);

	void prefs(const QString &platform);

	void fetchArt(const QVariantMap &g, bool overwrite);

	bool imported(const QVariantMap &g) const;
	void pick(const QList<QVariantMap> &found);

	void showAbout();

	MainWindow();
	void closeEvent(QCloseEvent *e) override;
};
