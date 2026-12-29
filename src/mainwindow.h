#pragma once
#include "runners/plugin_registry.h"
#include "sgdb.h"
#include <QtNetwork>

struct MainWindow : QMainWindow
{
	Q_OBJECT
public:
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
	QMap<MenuId, QPair<QMenu *, QAction *>> menus;
	QList<QAction *> pluginActions;

	bool eventFilter(QObject *o, QEvent *e) override;

	QVariantList games() const { return db["games"].toList(); }
	int current() const;
	void store();
	QString add(QVariantMap g);
	void changed() { store(); fillPlatforms(); }
	void fillPlatforms();
	void compact();
	void fill();
	void reveal(const QList<QVariantMap> &added);

	Downloader *downloads = nullptr;
	const PluginInfo *launcher(const QVariantMap &g) const;
	bool needsInstall(const QVariantMap &g) const;
	QVariantMap withDefaults(const QVariantMap &g) const;
	QIcon itemIcon(const QVariantMap &g) const;
	void refreshItem(const QString &id);
	void install(const QVariantMap &g);

	QDialog *downloadDialog = nullptr;
	QTreeWidget *downloadList = nullptr;
	std::function<void()> downloadButtons; // enables them for the selected row
	void showDownloads();
	void updateDownloads();
	void recordDownload(const QString &id, const QString &title, const QString &status, const QString &error);

	void launch();
	void step(const QString &cmd, const QProcessEnvironment &env, const QString &log,
		std::function<void()> next);

	void edit(int n);

	void prefs(const QString &platform, const QString &plugin = {});

	PluginHost host();
	void buildPluginMenus();
	void importFrom(const PluginInfo &p);

	void fetchArt(const QVariantMap &g, bool overwrite);

	bool imported(const QVariantMap &g) const;
	void pick(const QList<QVariantMap> &found);

	void showAbout();

	MainWindow();
	void closeEvent(QCloseEvent *e) override;
};
