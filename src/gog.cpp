#include "gog.h"
#include <QtNetwork>

#include <memory>

namespace
{
constexpr auto clientId = "46899977096215655";
constexpr auto clientSecret = "9d85c43b1482497dbbce61f6e4aa173a433796eeae2ca8c5f6129f2dc4de46d9";
constexpr auto redirectUri = "https://embed.gog.com/on_login_success?origin=client";
constexpr auto authUrl = "https://auth.gog.com/auth?client_id=46899977096215655"
	"&redirect_uri=https%3A%2F%2Fembed.gog.com%2Fon_login_success%3Forigin%3Dclient"
	"&response_type=code&layout=client2";
constexpr auto tokenUrl = "https://auth.gog.com/token";

struct Account
{
	QString accessToken, refreshToken, userId, username;
	qint64 expiresAt = 0;
};

struct Response
{
	int status = 0;
	QByteArray body;
	QString error;
};

QString accountFile()
{
	return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/gog.json";
}

Account loadAccount()
{
	Account a;
	QFile f(accountFile());
	if (!f.open(QIODevice::ReadOnly)) return a;

	auto o = QJsonDocument::fromJson(f.readAll()).object();
	a.accessToken = o["access_token"].toString();
	a.refreshToken = o["refresh_token"].toString();
	a.userId = o["user_id"].toString();
	a.username = o["username"].toString();
	a.expiresAt = qint64(o["expires_at"].toDouble());
	return a;
}

void saveAccount(const Account &a)
{
	const QString path = accountFile();
	QDir().mkpath(QFileInfo(path).absolutePath());
	QJsonObject o{
		{"access_token", a.accessToken},
		{"refresh_token", a.refreshToken},
		{"user_id", a.userId},
		{"username", a.username},
		{"expires_at", double(a.expiresAt)},
	};
	QSaveFile f(path);
	if (f.open(QIODevice::WriteOnly) && f.write(QJsonDocument(o).toJson()) >= 0)
	{
		f.commit();
	}
#ifdef Q_OS_UNIX
	QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
#endif
}

QNetworkRequest apiRequest(const QString &url, const QString &token)
{
	QNetworkRequest r{QUrl(url)};
	r.setTransferTimeout(30000);
	r.setRawHeader("User-Agent", "Qartridge/" QARTRIDGE_VERSION_STRING);
	if (!token.isEmpty()) r.setRawHeader("Authorization", "Bearer " + token.toUtf8());
	return r;
}

Response request(const QNetworkRequest &req, const QByteArray &verb = "GET", const QByteArray &body = {})
{
	QNetworkAccessManager nam;
	QNetworkReply *reply = verb == "GET" ? nam.get(req) : nam.sendCustomRequest(req, verb, body);
	QEventLoop loop;
	QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
	QTimer::singleShot(30000, reply, &QNetworkReply::abort);
	loop.exec();

	Response out;
	out.status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
	out.body = reply->readAll();
	if (reply->error() != QNetworkReply::NoError && out.status == 0)
	{
		out.error = reply->errorString();
	}
	reply->deleteLater();
	return out;
}

QByteArray formBody(const QList<QPair<QString, QString>> &items)
{
	QUrlQuery q;
	for (const auto &i : items) q.addQueryItem(i.first, i.second);
	return q.toString().toUtf8();
}

bool applyToken(Account &a, const Response &r)
{
	if (r.status != 200) return false;

	auto o = QJsonDocument::fromJson(r.body).object();
	const QString token = o["access_token"].toString();
	if (token.isEmpty()) return false;

	a.accessToken = token;
	if (auto rt = o["refresh_token"].toString(); !rt.isEmpty()) a.refreshToken = rt;
	if (auto id = o["user_id"].toVariant().toString(); !id.isEmpty()) a.userId = id;
	const qint64 expires = o["expires_in"].toVariant().toLongLong();
	a.expiresAt = QDateTime::currentSecsSinceEpoch() + (expires > 0 ? expires : 3600);
	saveAccount(a);
	return true;
}

bool refreshToken(Account &a)
{
	if (a.refreshToken.isEmpty()) return false;

	QNetworkRequest req{QUrl(tokenUrl)};
	req.setHeader(QNetworkRequest::ContentTypeHeader, "application/x-www-form-urlencoded");
	req.setTransferTimeout(30000);
	const Response r = request(req, "POST", formBody({
		{"client_id", clientId},
		{"client_secret", clientSecret},
		{"grant_type", "refresh_token"},
		{"refresh_token", a.refreshToken},
	}));
	return applyToken(a, r);
}

bool ensureFresh(Account &a)
{
	if (a.accessToken.isEmpty()) return false;
	if (a.expiresAt > QDateTime::currentSecsSinceEpoch() + 60) return true;
	return refreshToken(a);
}

QString fetchUsername(Account &a)
{
	QNetworkRequest req{QUrl("https://users.gog.com/users/" + a.userId)};
	req.setTransferTimeout(30000);
	req.setRawHeader("User-Agent", "Qartridge/" QARTRIDGE_VERSION_STRING);
	req.setRawHeader("Authorization", "Bearer " + a.accessToken.toUtf8());
	const Response r = request(req);
	if (r.status != 200) return {};

	const QString name = QJsonDocument::fromJson(r.body).object()["username"].toString();
	if (!name.isEmpty())
	{
		a.username = name;
		saveAccount(a);
	}
	return name;
}

QString extractCode(QString input)
{
	input = input.trimmed();
	if (int p = input.indexOf("code="); p >= 0)
	{
		input = input.mid(p + 5);
		int end = input.length();
		for (QChar c : {'&', '#', ' '})
		{
			if (int q = input.indexOf(c); q >= 0 && q < end) end = q;
		}
		input = input.left(end);
		return QUrl::fromPercentEncoding(input.toUtf8());
	}
	return input;
}

QString gamesdbTitle(const QByteArray &body, bool &skip)
{
	skip = false;
	auto root = QJsonDocument::fromJson(body).object();
	const QString type = root["type"].toString();
	if (type == "dlc" || type == "spam")
	{
		skip = true;
		return {};
	}

	auto titleObject = root["title"].toObject();
	QString title = titleObject["*"].toString();
	if (title.isEmpty()) title = titleObject["en-US"].toString();
	if (title.isEmpty()) title = root["game"].toObject()["title"].toObject()["*"].toString();
	if (title.isEmpty())
	{
		for (auto i = titleObject.begin(); i != titleObject.end(); ++i)
		{
			if (auto t = i.value().toString(); !t.isEmpty()) { title = t; break; }
		}
	}
	return title.trimmed();
}

QString productTitle(const QByteArray &body, bool &skip)
{
	skip = false;
	auto root = QJsonDocument::fromJson(body).object();
	if (root["game_type"].toString() == "dlc")
	{
		skip = true;
		return {};
	}
	return root["title"].toString().trimmed();
}

QString formatArtUrl(const QJsonObject &o)
{
	QString url = o["url_format"].toString();
	if (url.isEmpty()) return url;
	url.replace("{formatter}", "");
	url.replace("{ext}", "jpg");
	return url;
}

QMap<QString, QString> gamesdbArt(const QByteArray &body)
{
	QMap<QString, QString> out;
	auto root = QJsonDocument::fromJson(body).object();
	auto game = root["game"].toObject();
	if (game.isEmpty()) game = root;

	auto pick = [&](std::initializer_list<const char *> keys)
	{
		for (auto k : keys)
		{
			if (auto u = formatArtUrl(game[k].toObject()); !u.isEmpty()) return u;
		}
		return QString();
	};

	const QString grid = pick({"vertical_cover", "cover", "logo"});
	const QString hero = pick({"background", "horizontal_artwork", "cover"});
	const QString icon = pick({"square_icon", "icon", "logo"});
	if (!grid.isEmpty()) out["grid"] = grid;
	if (!hero.isEmpty()) out["hero"] = hero;
	if (!icon.isEmpty()) out["icons"] = icon;
	return out;
}

QStringList gamesdbPlatforms(const QByteArray &body)
{
	QStringList out;
	auto root = QJsonDocument::fromJson(body).object();
	for (const auto &v : root["supported_operating_systems"].toArray())
	{
		if (auto slug = v.toObject()["slug"].toString(); !slug.isEmpty()) out << slug;
	}
	return out;
}

QString dataPath(const QString &name)
{
	return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/" + name;
}

QString gogdlAuthFile()
{
	return dataPath("gog_auth.json");
}

QString installedFile()
{
	return dataPath("gog_installed.json");
}

QString findGogdl()
{
	if (auto p = QStandardPaths::findExecutable("gogdl"); !p.isEmpty()) return p;

	const QStringList candidates{
		"/opt/Heroic/resources/app.asar.unpacked/build/bin/x64/linux/gogdl",
		"/opt/heroic/resources/app.asar.unpacked/build/bin/x64/linux/gogdl",
		"/usr/lib/heroic/resources/app.asar.unpacked/build/bin/x64/linux/gogdl",
		"/usr/share/heroic/resources/app.asar.unpacked/build/bin/x64/linux/gogdl",
		"/var/lib/flatpak/app/com.heroicgameslauncher.hgl/current/active/files/resources/app.asar.unpacked/build/bin/x64/linux/gogdl",
		QDir::homePath() + "/.local/share/flatpak/app/com.heroicgameslauncher.hgl/current/active/files/resources/app.asar.unpacked/build/bin/x64/linux/gogdl",
	};
	for (const auto &path : candidates)
	{
		if (QFileInfo(path).isExecutable()) return path;
	}
	return {};
}

QJsonObject heroicSettings()
{
	const QStringList configs{
		QDir::homePath() + "/.config/heroic/config.json",
		QDir::homePath() + "/.var/app/com.heroicgameslauncher.hgl/config/heroic/config.json",
	};
	for (const auto &path : configs)
	{
		QFile f(path);
		if (!f.open(QIODevice::ReadOnly)) continue;
		return QJsonDocument::fromJson(f.readAll()).object()["defaultSettings"].toObject();
	}
	return {};
}

QString defaultInstallPath()
{
	auto settings = heroicSettings();
	if (auto path = settings["defaultInstallPath"].toString(); !path.isEmpty())
	{
		return QDir::cleanPath(path);
	}
	return QDir::homePath() + "/Games/Qartridge";
}

struct WineInfo
{
	QString bin, prefix, prefixDir, steamPath;
	bool proton = false;
};

WineInfo findWine(const QString &preferred = {})
{
	auto settings = heroicSettings();
	WineInfo w;
	auto version = settings["wineVersion"].toObject();
	w.bin = version["bin"].toString();
	w.proton = version["type"].toString() == "proton" || QFileInfo(w.bin).fileName() == "proton";
	if (!preferred.isEmpty() && QFileInfo(preferred).isExecutable())
	{
		w.bin = preferred;
		w.proton = QFileInfo(preferred).fileName() == "proton"
			|| preferred.contains("proton", Qt::CaseInsensitive);
	}
	w.prefix = settings["winePrefix"].toString();
	w.prefixDir = settings["defaultWinePrefixDir"].toString();
	if (w.prefixDir.isEmpty()) w.prefixDir = settings["defaultWinePrefix"].toString();
	w.steamPath = settings["defaultSteamPath"].toString();
	if (w.steamPath.isEmpty()) w.steamPath = QDir::homePath() + "/.steam/steam";
	if (w.prefix.isEmpty()) w.prefix = dataPath("gog-prefix");
	if (w.prefixDir.isEmpty()) w.prefixDir = w.prefix;

	if (!w.bin.isEmpty() && QFileInfo(w.bin).isExecutable()) return w;

	w.proton = false;
	for (auto name : {"wine", "wine64"})
	{
		if (auto p = QStandardPaths::findExecutable(name); !p.isEmpty())
		{
			w.bin = p;
			break;
		}
	}
	return w;
}

bool writeGogdlAuth(Account &a)
{
	if (!ensureFresh(a)) return false;
	const qint64 now = QDateTime::currentSecsSinceEpoch();
	QJsonObject creds{
		{"access_token", a.accessToken},
		{"refresh_token", a.refreshToken},
		{"user_id", a.userId},
		{"expires_in", double(qMax<qint64>(60, a.expiresAt - now))},
		{"loginTime", double(now)},
		{"token_type", "Bearer"},
	};
	const QString path = gogdlAuthFile();
	QDir().mkpath(QFileInfo(path).absolutePath());
	QSaveFile f(path);
	if (!f.open(QIODevice::WriteOnly) || f.write(QJsonDocument(QJsonObject{{clientId, creds}}).toJson()) < 0)
	{
		return false;
	}
	if (!f.commit()) return false;
#ifdef Q_OS_UNIX
	QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
#endif
	return true;
}

void syncGogdlAuth(Account &a)
{
	QFile f(gogdlAuthFile());
	if (!f.open(QIODevice::ReadOnly)) return;
	auto creds = QJsonDocument::fromJson(f.readAll()).object()[clientId].toObject();
	if (creds.isEmpty()) return;

	const QString access = creds["access_token"].toString();
	const QString refresh = creds["refresh_token"].toString();
	if (access.isEmpty()) return;
	const bool changed = access != a.accessToken || refresh != a.refreshToken;
	a.accessToken = access;
	if (!refresh.isEmpty()) a.refreshToken = refresh;
	if (auto id = creds["user_id"].toVariant().toString(); !id.isEmpty()) a.userId = id;
	const qint64 expires = creds["expires_in"].toVariant().toLongLong();
	const qint64 loginTime = creds["loginTime"].toVariant().toLongLong();
	if (expires > 0)
	{
		a.expiresAt = (loginTime > 0 ? loginTime : QDateTime::currentSecsSinceEpoch()) + expires;
	}
	if (changed) saveAccount(a);
}

QJsonObject loadInstalled()
{
	QFile f(installedFile());
	if (!f.open(QIODevice::ReadOnly)) return {};
	return QJsonDocument::fromJson(f.readAll()).object();
}

void saveInstalled(const QJsonObject &o)
{
	const QString path = installedFile();
	QDir().mkpath(QFileInfo(path).absolutePath());
	QSaveFile f(path);
	if (f.open(QIODevice::WriteOnly)) f.write(QJsonDocument(o).toJson());
	f.commit();
}

struct Installed
{
	QString path, platform, folder;
};

Installed installedInfo(const QString &id)
{
	Installed out;
	auto o = loadInstalled()[id].toObject();
	out.path = o["path"].toString();
	out.platform = o["platform"].toString();
	out.folder = o["folder"].toString();
	return out;
}

Installed heroicInstalled(const QString &id)
{
	const QStringList files{
		QDir::homePath() + "/.config/heroic/gog_store/installed.json",
		QDir::homePath() + "/.var/app/com.heroicgameslauncher.hgl/config/heroic/gog_store/installed.json",
	};
	for (const auto &path : files)
	{
		QFile f(path);
		if (!f.open(QIODevice::ReadOnly)) continue;
		for (const auto &v : QJsonDocument::fromJson(f.readAll()).object()["installed"].toArray())
		{
			auto o = v.toObject();
			if (o["appName"].toString() != id || o["is_dlc"].toBool()) continue;
			const QString installPath = o["install_path"].toString();
			if (installPath.isEmpty()) continue;
			return {installPath, o["platform"].toString(), QFileInfo(installPath).fileName()};
		}
	}
	return {};
}

QString gogdlInfo(const QString &gogdl, const QString &auth, const QString &id, const QString &platform)
{
	QProcess p;
	p.start(gogdl, {"--auth-config-path", auth, "info", id, "--os", platform});
	if (!p.waitForFinished(30000))
	{
		p.kill();
		return {};
	}
	if (p.exitCode() != 0) return {};
	return QString::fromUtf8(p.readAllStandardOutput());
}

QString detectPlatform(const QVariantMap &g)
{
#if defined(Q_OS_WIN)
	return "windows";
#elif defined(Q_OS_MACOS)
	return "osx";
#else
	QStringList platforms = g["gogplatforms"].toStringList();
	if (platforms.isEmpty())
	{
		const Response r = request(apiRequest("https://api.gog.com/products/" + g["gogid"].toString() + "?locale=en-US", {}));
		if (r.status == 200)
		{
			auto compat = QJsonDocument::fromJson(r.body).object()["content_system_compatibility"].toObject();
			if (compat["linux"].toBool()) platforms << "linux";
		}
	}
	return platforms.contains("linux") ? "linux" : "windows";
#endif
}

bool runDownload(const QString &gogdl, const QString &auth, const QString &id, const QString &platform,
	const QString &root, const QString &support, const QString &title, QWidget *parent, QString *error)
{
	QProgressDialog progress(QObject::tr("Downloading %1...").arg(title), QObject::tr("Cancel"), 0, 100, parent);
	progress.setWindowTitle(QObject::tr("GOG download"));
	progress.setWindowModality(Qt::WindowModal);
	progress.setMinimumDuration(0);
	progress.setAutoClose(false);
	progress.setAutoReset(false);

	QProcess p;
	p.setProcessChannelMode(QProcess::MergedChannels);
	p.setProgram(gogdl);
	p.setArguments({"--auth-config-path", auth, "download", id, "--platform", platform,
		"--path", root, "--support", support, "--skip-dlcs"});

	QEventLoop loop;
	bool failedToStart = false;
	QByteArray output;
	const QRegularExpression re("(?i)progress:\\s*([0-9]+(?:\\.[0-9]+)?)");

	QObject::connect(&p, &QProcess::readyRead, &loop, [&]
	{
		const QByteArray chunk = p.readAll();
		output += chunk;
		if (output.size() > 8192) output = output.right(8192);
		for (const QString &line : QString::fromUtf8(chunk).split('\n'))
		{
			auto m = re.match(line);
			if (!m.hasMatch()) continue;
			const int value = qBound(0, int(m.captured(1).toDouble()), 100);
			progress.setValue(value);
			progress.setLabelText(QObject::tr("Downloading %1... (%2%)").arg(title).arg(value));
		}
	});
	QObject::connect(&p, &QProcess::errorOccurred, &loop, [&](QProcess::ProcessError err)
	{
		if (err == QProcess::FailedToStart)
		{
			failedToStart = true;
			loop.quit();
		}
	});
	QObject::connect(&p, &QProcess::finished, &loop, [&](int code, QProcess::ExitStatus status)
	{
		progress.setValue(100);
		progress.setLabelText(QObject::tr("Finishing %1...").arg(title));
		loop.exit(status == QProcess::NormalExit && code == 0 ? 0 : 1);
	});
	QObject::connect(&progress, &QProgressDialog::canceled, &p, &QProcess::kill);

	progress.show();
	QCoreApplication::processEvents();
	p.start();
	if (!p.waitForStarted(10000))
	{
		progress.close();
		QCoreApplication::processEvents();
		if (error) *error = p.errorString().isEmpty() ? QObject::tr("Could not start gogdl.") : p.errorString();
		return false;
	}

	const int result = loop.exec();
	const bool canceled = progress.wasCanceled();
	progress.close();
	QCoreApplication::processEvents();
	if (failedToStart)
	{
		if (error) *error = p.errorString();
		return false;
	}
	if (canceled)
	{
		p.kill();
		p.waitForFinished(2000);
		if (error) *error = QObject::tr("Download cancelled.");
		return false;
	}
	if (result != 0)
	{
		QString msg = QString::fromUtf8(output).trimmed();
		if (msg.size() > 600) msg = msg.right(600);
		if (error) *error = msg.isEmpty()
			? QObject::tr("gogdl failed to download the game.")
			: QObject::tr("gogdl failed to download the game:\n%1").arg(msg);
		return false;
	}
	return true;
}

QList<Response> batchGet(const QList<QNetworkRequest> &requests, int concurrency,
	std::function<void(int, int)> progress)
{
	QList<Response> out(requests.size());
	if (requests.isEmpty()) return out;

	QNetworkAccessManager nam;
	QEventLoop loop;
	int next = 0, active = 0, done = 0;
	const int total = requests.size();

	std::function<void()> pump = [&]
	{
		while (active < concurrency && next < total)
		{
			const int index = next++;
			QNetworkReply *reply = nam.get(requests[index]);
			++active;
			QObject::connect(reply, &QNetworkReply::finished, &loop, [&, reply, index]
			{
				out[index].status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
				out[index].body = reply->readAll();
				if (reply->error() != QNetworkReply::NoError && out[index].status == 0)
				{
					out[index].error = reply->errorString();
				}
				reply->deleteLater();
				--active;
				++done;
				if (progress) progress(done, total);
				if (done == total) loop.quit();
				pump();
			});
		}
	};

	pump();
	if (done < total) loop.exec();
	return out;
}

QList<QVariantMap> fetchLibrary(Account &a, QWidget *parent, QString *error)
{
	QList<QVariantMap> games;
	QList<QPair<QString, QString>> entries; // external id, certificate
	QSet<QString> seen;

	std::unique_ptr<QProgressDialog> progress;
	if (parent)
	{
		progress = std::make_unique<QProgressDialog>(QObject::tr("Loading GOG library..."), QString(), 0, 0, parent);
		progress->setWindowTitle(QObject::tr("Import from GOG"));
		progress->setWindowModality(Qt::WindowModal);
		progress->setMinimumDuration(0);
		progress->setCancelButton(nullptr);
		progress->setAutoClose(false);
		progress->setAutoReset(false);
		progress->show();
		QCoreApplication::processEvents();
	}

	auto closeProgress = [&]
	{
		if (!progress) return;
		progress->close();
		QCoreApplication::processEvents();
		progress.reset();
	};

	QString pageToken;
	do
	{
		QString url = "https://galaxy-library.gog.com/users/" + a.userId + "/releases";
		if (!pageToken.isEmpty()) url += "?page_token=" + QString::fromLatin1(QUrl::toPercentEncoding(pageToken));

		Response r = request(apiRequest(url, a.accessToken));
		if (r.status == 401 && refreshToken(a))
		{
			r = request(apiRequest(url, a.accessToken));
		}
		if (r.status != 200)
		{
			if (error)
			{
				*error = r.status
					? QObject::tr("Could not load your GOG library (HTTP %1).").arg(r.status)
					: QObject::tr("Could not reach GOG: %1").arg(r.error);
			}
			closeProgress();
			return {};
		}

		auto root = QJsonDocument::fromJson(r.body).object();
		for (const auto &value : root["items"].toArray())
		{
			auto item = value.toObject();
			if (item["platform_id"].toString() != "gog") continue;
			if (item.contains("owned") && !item["owned"].toBool()) continue;

			const QString id = item["external_id"].toVariant().toString();
			if (id.isEmpty() || seen.contains(id)) continue;
			seen << id;
			entries << qMakePair(id, item["certificate"].toString());
		}
		pageToken = root["next_page_token"].toString();
	} while (!pageToken.isEmpty());

	if (progress)
	{
		progress->setRange(0, entries.size());
		progress->setValue(0);
		progress->setLabelText(QObject::tr("Reading game details..."));
	}

	QList<QNetworkRequest> metadataRequests;
	for (const auto &entry : entries)
	{
		auto req = apiRequest("https://gamesdb.gog.com/platforms/gog/external_releases/" + entry.first, a.accessToken);
		if (!entry.second.isEmpty()) req.setRawHeader("X-GOG-Library-Cert", entry.second.toUtf8());
		metadataRequests << req;
	}

	const auto metadata = batchGet(metadataRequests, 8, [&](int done, int total)
	{
		if (progress && total > 0) progress->setValue(done);
	});

	QList<int> missing;
	QList<bool> skipped(entries.size(), false);
	QStringList titles(entries.size());
	QList<QMap<QString, QString>> art(entries.size());
	QList<QStringList> platforms(entries.size());
	for (int i = 0; i < metadata.size(); ++i)
	{
		if (metadata[i].status == 200)
		{
			bool skip = false;
			titles[i] = gamesdbTitle(metadata[i].body, skip);
			skipped[i] = skip;
			art[i] = gamesdbArt(metadata[i].body);
			platforms[i] = gamesdbPlatforms(metadata[i].body);
		}
		if (!skipped[i] && titles[i].isEmpty()) missing << i;
	}

	if (!missing.isEmpty())
	{
		QList<QNetworkRequest> fallbacks;
		for (int i : missing)
		{
			fallbacks << apiRequest("https://api.gog.com/products/" + entries[i].first + "?locale=en-US", a.accessToken);
		}
		if (progress)
		{
			progress->setRange(0, missing.size());
			progress->setValue(0);
			progress->setLabelText(QObject::tr("Reading game details..."));
		}
		const auto fallbackResponses = batchGet(fallbacks, 4, [&](int done, int total)
		{
			if (progress && total > 0) progress->setValue(done);
		});
		for (int n = 0; n < missing.size(); ++n)
		{
			const int i = missing[n];
			if (fallbackResponses[n].status == 200)
			{
				bool skip = false;
				titles[i] = productTitle(fallbackResponses[n].body, skip);
				skipped[i] = skip;
			}
		}
	}

	for (int i = 0; i < entries.size(); ++i)
	{
		if (skipped[i] || titles[i].isEmpty()) continue;
		QVariantMap game{
			{"title", titles[i]},
			{"runner", "native"},
			{"platform", "GOG"},
			{"gogid", entries[i].first},
		};
		for (auto a = art[i].begin(); a != art[i].end(); ++a)
		{
			game["gogart_" + a.key()] = a.value();
		}
		if (!platforms[i].isEmpty()) game["gogplatforms"] = platforms[i];
		games << game;
	}

	std::sort(games.begin(), games.end(), [](const QVariantMap &a, const QVariantMap &b)
	{
		return a["title"].toString().compare(b["title"].toString(), Qt::CaseInsensitive) < 0;
	});
	closeProgress();
	return games;
}
} // namespace

bool gogLoggedIn()
{
	const auto a = loadAccount();
	return !a.accessToken.isEmpty() || !a.refreshToken.isEmpty();
}

void gogLogout()
{
	QFile::remove(accountFile());
}

bool gogLogin(QWidget *parent)
{
	QDialog d(parent);
	d.setWindowTitle(QObject::tr("Sign in to GOG"));
	auto *layout = new QVBoxLayout(&d);

	auto *info = new QLabel(QObject::tr(
		"Open the GOG login page in your browser, sign in, then paste the code "
		"shown in the address bar after redirect (or the full URL)."));
	info->setWordWrap(true);
	auto *open = new QPushButton(QObject::tr("Open GOG login page"));
	auto *code = new QLineEdit;
	code->setPlaceholderText(QObject::tr("Authorization code or redirect URL"));
	auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
	buttons->button(QDialogButtonBox::Ok)->setText(QObject::tr("Sign in"));

	layout->addWidget(info);
	layout->addWidget(open, 0, Qt::AlignLeft);
	layout->addWidget(new QLabel(QObject::tr("Code:")));
	layout->addWidget(code);
	layout->addWidget(buttons);
	d.resize(500, d.sizeHint().height());

	QObject::connect(open, &QPushButton::clicked, &d, []
	{
		QDesktopServices::openUrl(QUrl(authUrl));
	});
	QObject::connect(buttons, &QDialogButtonBox::accepted, &d, &QDialog::accept);
	QObject::connect(buttons, &QDialogButtonBox::rejected, &d, &QDialog::reject);

	while (true)
	{
		if (d.exec() != QDialog::Accepted) return false;
		const QString authCode = extractCode(code->text());
		if (authCode.isEmpty())
		{
			QMessageBox::warning(parent, QObject::tr("GOG login"), QObject::tr("Paste the authorization code first."));
			continue;
		}

		QNetworkRequest req{QUrl(tokenUrl)};
		req.setHeader(QNetworkRequest::ContentTypeHeader, "application/x-www-form-urlencoded");
		req.setTransferTimeout(30000);
		const Response r = request(req, "POST", formBody({
			{"client_id", clientId},
			{"client_secret", clientSecret},
			{"grant_type", "authorization_code"},
			{"redirect_uri", redirectUri},
			{"code", authCode},
		}));

		Account a;
		if (!applyToken(a, r))
		{
			const QString message = r.status
				? QObject::tr("GOG rejected the code (HTTP %1). Please try again.").arg(r.status)
				: QObject::tr("Could not reach GOG: %1").arg(r.error);
			QMessageBox::warning(parent, QObject::tr("GOG login"), message);
			continue;
		}

		fetchUsername(a);
		saveAccount(a);
		return true;
	}
}

void gogAccountDialog(QWidget *parent)
{
	const auto a = loadAccount();
	const bool logged = gogLoggedIn();

	QDialog d(parent);
	d.setWindowTitle(QObject::tr("GOG account"));
	auto *layout = new QVBoxLayout(&d);
	auto *status = new QLabel(logged
		? QObject::tr("Signed in as %1").arg(a.username.isEmpty() ? a.userId : a.username)
		: QObject::tr("Not signed in."));
	status->setWordWrap(true);
	auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close);
	layout->addWidget(status);
	layout->addWidget(buttons);

	if (logged)
	{
		auto *signOut = buttons->addButton(QObject::tr("Sign out"), QDialogButtonBox::DestructiveRole);
		QObject::connect(signOut, &QPushButton::clicked, &d, [&]
		{
			gogLogout();
			d.accept();
		});
	}
	else
	{
		auto *signIn = buttons->addButton(QObject::tr("Sign in..."), QDialogButtonBox::ActionRole);
		QObject::connect(signIn, &QPushButton::clicked, &d, [&]
		{
			if (gogLogin(&d)) d.accept();
		});
	}

	QObject::connect(buttons, &QDialogButtonBox::rejected, &d, &QDialog::reject);
	d.exec();
}

QList<QVariantMap> importGog(QWidget *parent, QString *error)
{
	if (error) error->clear();

	Account a = loadAccount();
	if (!gogLoggedIn())
	{
		if (error) *error = QObject::tr("Not signed in to GOG.");
		return {};
	}
	if (!ensureFresh(a))
	{
		if (error) *error = QObject::tr("Your GOG session expired. Sign in again from Tools > GOG account.");
		return {};
	}
	return fetchLibrary(a, parent, error);
}

QMap<QString, QString> gogArtUrls(const QVariantMap &g)
{
	QMap<QString, QString> out;
	for (const auto &f : {QPair<QString, QString>{"grid", "gogart_grid"}, {"hero", "gogart_hero"}, {"icons", "gogart_icons"}})
	{
		if (auto url = g[f.second].toString(); !url.isEmpty()) out[f.first] = url;
	}

	const QString id = g["gogid"].toString();
	if (id.isEmpty() || out.size() == 3) return out;

	const Response r = request(apiRequest("https://gamesdb.gog.com/platforms/gog/external_releases/" + id, {}));
	if (r.status == 200)
	{
		const auto art = gamesdbArt(r.body);
		for (auto i = art.begin(); i != art.end(); ++i)
		{
			if (!out.contains(i.key())) out[i.key()] = i.value();
		}
	}
	return out;
}

bool gogEnsureInstalled(const QVariantMap &g, QWidget *parent, QString *error)
{
	if (error) error->clear();
	const QString id = g["gogid"].toString();
	if (id.isEmpty())
	{
		if (error) *error = QObject::tr("This entry has no GOG id.");
		return false;
	}

	Installed installed = installedInfo(id);
	if (installed.path.isEmpty() || !QDir(installed.path).exists())
	{
		installed = heroicInstalled(id);
		if (!installed.path.isEmpty() && QDir(installed.path).exists())
		{
			auto all = loadInstalled();
			all[id] = QJsonObject{
				{"path", installed.path},
				{"platform", installed.platform},
				{"folder", installed.folder},
			};
			saveInstalled(all);
		}
	}
	if (!installed.path.isEmpty() && QDir(installed.path).exists()) return true;

	const QString gogdl = findGogdl();
	if (gogdl.isEmpty())
	{
		if (error) *error = QObject::tr("gogdl was not found. Install Heroic Games Launcher or gogdl to download GOG games.");
		return false;
	}

	Account a = loadAccount();
	if (!writeGogdlAuth(a))
	{
		if (error) *error = QObject::tr("Your GOG session expired. Sign in again from Tools > GOG account.");
		return false;
	}

	const QString platform = detectPlatform(g);
	const QString root = defaultInstallPath();
	const QString support = dataPath("gog-support") + "/" + id;
	QDir().mkpath(root);
	QDir().mkpath(support);

	QString folder;
	const QString info = gogdlInfo(gogdl, gogdlAuthFile(), id, platform);
	if (!info.isEmpty())
	{
		folder = QJsonDocument::fromJson(info.trimmed().toUtf8()).object()["folder_name"].toString();
	}

	const QString title = g["title"].toString().isEmpty() ? id : g["title"].toString();
	if (!runDownload(gogdl, gogdlAuthFile(), id, platform, root, support, title, parent, error))
	{
		syncGogdlAuth(a);
		return false;
	}
	syncGogdlAuth(a);

	if (folder.isEmpty())
	{
		const QDir dir(root);
		for (const auto &name : dir.entryList(QDir::Dirs | QDir::NoDotAndDotDot))
		{
			if (QFile::exists(dir.filePath(name + "/goggame-" + id + ".info")))
			{
				folder = name;
				break;
			}
		}
	}
	if (folder.isEmpty()) folder = id;

	auto all = loadInstalled();
	all[id] = QJsonObject{
		{"path", QDir(root).filePath(folder)},
		{"platform", platform},
		{"folder", folder},
	};
	saveInstalled(all);
	return true;
}

Command gogLaunch(const QVariantMap &o, const QProcessEnvironment &env)
{
	const QString id = o["gogid"].toString();
	Installed installed = installedInfo(id);
	if (installed.path.isEmpty() || !QDir(installed.path).exists()) installed = heroicInstalled(id);
	const QString gogdl = findGogdl();
	if (installed.path.isEmpty() || !QDir(installed.path).exists() || gogdl.isEmpty()) return {};

	QStringList args{"launch", installed.path, id, "--platform", installed.platform.isEmpty() ? "windows" : installed.platform};
	QProcessEnvironment e = env;
#ifndef Q_OS_WIN
	if (installed.platform == "windows")
	{
		const WineInfo w = findWine(o["wine"].toString());
		if (!w.bin.isEmpty())
		{
			// ProtonFixes derives the game id from STEAM_COMPAT_DATA_PATH, so use
			// a per-game prefix folder that contains the numeric GOG id.
			const QString prefix = QDir(w.prefixDir).filePath(id);
			QDir().mkpath(prefix);
			if (w.proton)
			{
				args << "--no-wine" << "--wrapper" << ("\"" + w.bin + "\" waitforexitandrun");
				e.insert("STEAM_COMPAT_DATA_PATH", prefix);
				e.insert("STEAM_COMPAT_CLIENT_INSTALL_PATH", w.steamPath);
				e.insert("STEAM_COMPAT_APP_ID", "0");
				e.insert("SteamAppId", "0");
				e.insert("SteamGameId", "heroic-" + id);
				e.insert("WINEPREFIX", prefix);
				e.insert("PROTONPATH", QFileInfo(w.bin).absolutePath());
			}
			else
			{
				args << "--wine" << w.bin << "--wine-prefix" << prefix;
			}
		}
	}
#endif
	return {gogdl, args, e};
}

QString gogInstalledPath(const QString &id)
{
	Installed installed = installedInfo(id);
	if (installed.path.isEmpty() || !QDir(installed.path).exists()) installed = heroicInstalled(id);
	return installed.path;
}

bool gogUninstall(const QString &id, QString *error)
{
	if (error) error->clear();

	auto all = loadInstalled();
	const QString path = all[id].toObject()["path"].toString();
	if (!path.isEmpty())
	{
		const QString home = QDir::homePath();
		const QFileInfo info(path);
		if (path == "/" || path == home || !info.isAbsolute())
		{
			if (error) *error = QObject::tr("Refusing to delete an unsafe path: %1").arg(path);
			return false;
		}
		if (info.exists())
		{
			const bool ok = info.isDir() ? QDir(path).removeRecursively() : QFile::remove(path);
			if (!ok)
			{
				if (error) *error = QObject::tr("Could not delete the game files at %1").arg(path);
				return false;
			}
		}
	}

	const QString support = dataPath("gog-support") + "/" + id;
	if (QDir(support).exists()) QDir(support).removeRecursively();

	const WineInfo w = findWine();
	const QString prefix = QDir(w.prefixDir).filePath(id);
	if (prefix != QDir::homePath() && QDir(prefix).exists()) QDir(prefix).removeRecursively();

	all.remove(id);
	saveInstalled(all);
	return true;
}
