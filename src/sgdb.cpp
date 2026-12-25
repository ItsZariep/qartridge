#include "sgdb.h"

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPainter>
#include <QPalette>
#include <QPen>
#include <QPixmap>
#include <QStandardPaths>
#include <QStatusBar>
#include <QStyle>
#include <QUrl>

static QString dataDir()
{
	return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
}

static QMap<QString, int> artProgress;

static QJsonValue dataField(const QByteArray &b)
{
	return QJsonDocument::fromJson(b)["data"];
}

Sgdb::Sgdb(QStatusBar *status, QObject *parent)
	: QObject(parent), status(status)
{
}

QIcon Sgdb::progressIcon(int percent, const QStyle *) const
{
	// Temporary placeholder shown while artwork is downloading
	const QPalette pal = QApplication::palette();
	QPixmap pm(64, 64);
	pm.fill(Qt::transparent);
	QPainter p(&pm);
	p.setRenderHint(QPainter::Antialiasing);
	const QRectF r(6, 6, 52, 52);
	p.setPen(QPen(pal.color(QPalette::Disabled, QPalette::Text), 3));
	p.drawEllipse(r);
	if (percent > 0)
	{
		p.setPen(QPen(pal.color(QPalette::Highlight), 3));
		p.drawArc(r, 90 * 16, -percent * 16 * 360 / 100);
	}
	p.setPen(pal.color(QPalette::Text));
	QFont f = p.font(); f.setPixelSize(14); p.setFont(f);
	p.drawText(pm.rect(), Qt::AlignCenter, QString::number(percent) + "%");
	p.end();
	return QIcon(pm);
}

void Sgdb::api(const QString &url, std::function<void(QByteArray)> done)
{
	queue << [=] {
		QNetworkRequest r{QUrl(url)};
		r.setTransferTimeout(30000);
		if (url.contains("/api/v2/"))
		{
			r.setRawHeader("Authorization", "Bearer " + apiKey.toUtf8());
		}
		auto *reply = net.get(r);
		connect(reply, &QNetworkReply::finished, this, [=]
		{
			reply->deleteLater(); --active;
			if (reply->error())
			{
				if (status) status->showMessage("SteamGridDB: " + reply->errorString(), 8000);
			}
			else
			{
				done(reply->readAll());
			}
			pump();
		});
	};
	pump();
}

void Sgdb::pump()
{
	while (active < 4 && !queue.isEmpty())
	{
		++active;
		queue.dequeue()();
	}
}

void Sgdb::downloadArt(const QString &gid, const QString &key, const QString &url, bool overwrite)
{
	if (url.isEmpty()) return;
	const QString path = dataDir() + "/art/" + gid + "_" + key;
	if (!overwrite && QFile::exists(path)) return;

	// Only the artwork kind shown in the current view may touch the item icon
	const bool visible = key == (mode == "list" ? "icons" : mode);
	const QString pid = gid + "_" + key;

	auto setIcon = [=](const QIcon &icon)
	{
		if (!visible || !model) return;
		for (int r = 0; r < model->rowCount(); ++r)
		{
			auto *item = model->item(r);
			if (item->data(Qt::UserRole + 2) != gid) continue;
			if (!item->data(Qt::UserRole + 3).isValid())
			{
				item->setData(QVariant::fromValue(item->icon()), Qt::UserRole + 3);
			}
			item->setIcon(icon);
		}
	};

	auto restoreIcon = [=](const QString &imagePath)
	{
		if (!visible || !model) return;
		for (int r = 0; r < model->rowCount(); ++r)
		{
			auto *item = model->item(r);
			if (item->data(Qt::UserRole + 2) != gid) continue;
			const QVariant original = item->data(Qt::UserRole + 3);
			if (!imagePath.isEmpty()) item->setIcon(QIcon(QPixmap(imagePath)));
			else if (original.isValid()) item->setIcon(original.value<QIcon>());
			item->setData(QVariant(), Qt::UserRole + 3);
		}
	};

	queue << [=]
	{
		QNetworkRequest r{QUrl(url)};
		r.setTransferTimeout(30000);
		auto *reply = net.get(r);
		artProgress[pid] = 0;
		setIcon(progressIcon(0, QApplication::style()));
		connect(reply, &QNetworkReply::downloadProgress, this, [=](qint64 done, qint64 total)
		{
			if (total <= 0) return;
			const int pct = int(done * 100 / total);
			if (pct != artProgress[pid])
			{
				artProgress[pid] = pct;
				setIcon(progressIcon(pct, QApplication::style()));
			}
		});
		connect(reply, &QNetworkReply::finished, this, [=]
		{
			reply->deleteLater(); --active;
			const QByteArray img = reply->error() ? QByteArray() : reply->readAll();
			artProgress.remove(pid);
			if (img.isEmpty())
			{
				restoreIcon(QFile::exists(path) ? path : QString());
				pump();
				return;
			}
			if (!overwrite && QFile::exists(path))
			{
				restoreIcon(path);
				pump();
				return;
			}

			QDir().mkpath(dataDir() + "/art");
			QFile f(path);
			if (f.open(QIODevice::WriteOnly)) f.write(img);
			restoreIcon(path);
			emit artworkUpdated(gid, key, path);
			pump();
		});
	};
	pump();
}

void Sgdb::fetchUrls(const QVariantMap &g, const QMap<QString, QString> &urls, bool overwrite)
{
	const QString gid = g["id"].toString();
	for (const QString &key : {"grid", "hero", "icons"})
	{
		if (urls.contains(key)) downloadArt(gid, key, urls[key], overwrite);
	}
}

void Sgdb::fetch(const QVariantMap &g, bool overwrite)
{
	if (apiKey.isEmpty())
	{
		if (status) status->showMessage("Set a SteamGridDB API key in Preferences to fetch artwork", 8000);
		return;
	}

	const QString base = "https://www.steamgriddb.com/api/v2/", gid = g["id"].toString(),
		steam = g["steamid"].toString();

	auto fetch = [=](int game)
	{
		if (!game) return;
		for (auto &k : {QPair<QString, QString>{"grid", "grids"}, {"hero", "heroes"}, {"icons", "icons"}})
		{
			const QString key = k.first, path = dataDir() + "/art/" + gid + "_" + key;
			if (!overwrite && QFile::exists(path)) continue;

			api(base + k.second + "/game/" + QString::number(game)
				+ (key == "grid" ? "?dimensions=600x900" : ""), [=](QByteArray b)
			{
				const QString url = dataField(b)[0]["url"].toString();
				if (!url.isEmpty()) downloadArt(gid, key, url, overwrite);
			});
		}
	};

	if (!steam.isEmpty())
	{
		api(base + "games/steam/" + steam, [=](QByteArray b)
		{
			fetch(dataField(b)["id"].toInt());
		});
	}
	else
	{
		api(base + "search/autocomplete/" + QUrl::toPercentEncoding(g["title"].toString()),
			[=](QByteArray b)
			{
				fetch(dataField(b)[0]["id"].toInt());
			});
	}
}
