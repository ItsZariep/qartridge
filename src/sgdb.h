#pragma once

#include <QObject>
#include <QVariantMap>
#include <QNetworkAccessManager>
#include <QQueue>
#include <QStandardItemModel>

class QStatusBar;
class QStyle;

class Sgdb : public QObject
{
	Q_OBJECT
public:
	explicit Sgdb(QStatusBar *status, QObject *parent = nullptr);

	void setModel(QStandardItemModel *model) { this->model = model; }

	void setMode(const QString &mode) { this->mode = mode; }

	void setApiKey(const QString &key) { apiKey = key; }

	void fetch(const QVariantMap &game, bool overwrite);
	void fetchUrls(const QVariantMap &game, const QMap<QString, QString> &urls, bool overwrite);

	QIcon progressIcon(int percent, const QStyle *style) const;

	bool busy() const { return active > 0 || !queue.isEmpty(); }

signals:
	void artworkUpdated(const QString &gameId, const QString &kind, const QString &path);

private:
	void api(const QString &url, std::function<void(QByteArray)> done);
	void downloadArt(const QString &gid, const QString &key, const QString &url, bool overwrite);
	void pump();

	QStatusBar *status;
	QStandardItemModel *model = nullptr;
	QNetworkAccessManager net;
	QQueue<std::function<void()>> queue;
	int active = 0;
	QString mode = "grid";
	QString apiKey;
};