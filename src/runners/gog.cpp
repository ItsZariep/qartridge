#include "../logs.h"
#include "runners/plugin_registry.h"
#include <QtNetwork>

#include <memory>

QStringList wines(); // wine.cpp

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
	return dataPath("gog.json");
}

Account loadAccount()
{
	Account a;
	const auto o = readJson(accountFile());
	a.accessToken = o["access_token"].toString();
	a.refreshToken = o["refresh_token"].toString();
	a.userId = o["user_id"].toString();
	a.username = o["username"].toString();
	a.expiresAt = qint64(o["expires_at"].toDouble());
	return a;
}

void saveAccount(const Account &a)
{
	writeJson(accountFile(), {
		{"access_token", a.accessToken},
		{"refresh_token", a.refreshToken},
		{"user_id", a.userId},
		{"username", a.username},
		{"expires_at", double(a.expiresAt)},
	}, true);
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
	const Response r = request(apiRequest("https://users.gog.com/users/" + a.userId, a.accessToken));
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

QString gogdlAuthFile()
{
	return dataPath("gog_auth.json");
}

QString installedFile()
{
	return dataPath("gog_installed.json");
}

QString executableFile(const QString &path)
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

QMap<QString, QString> gogdlEnv()
{
	return {{"APPIMAGE_EXTRACT_AND_RUN", "1"}};
}

struct GogdlSource
{
	QString name;
	QString target;
	QString asset;
	QString baseUrl;
};

QList<GogdlSource> gogdlSources()
{
	const QString heroicUrl = "https://github.com/Heroic-Games-Launcher/heroic-gogdl/releases/latest/download/";
	const QString cGogdlUrl = "https://github.com/javiercplus/c-gogdl/releases/download/latest/";
	QList<GogdlSource> out;
#if defined(Q_OS_WIN)
#if defined(Q_PROCESSOR_ARM_64) || defined(__aarch64__)
	out << GogdlSource{"gogdl", dataPath("bin/gogdl.exe"), "gogdl_windows_arm64.exe", heroicUrl};
	out << GogdlSource{"c-gogdl", dataPath("bin/c-gogdl.exe"), "c-gogdl-aarch64.exe", cGogdlUrl};
#else
	out << GogdlSource{"gogdl", dataPath("bin/gogdl.exe"), "gogdl_windows_x86_64.exe", heroicUrl};
	out << GogdlSource{"c-gogdl", dataPath("bin/c-gogdl.exe"), "c-gogdl-x86_64.exe", cGogdlUrl};
#endif
#elif defined(Q_OS_MACOS)
#if defined(Q_PROCESSOR_ARM_64) || defined(__aarch64__)
	out << GogdlSource{"gogdl", dataPath("bin/gogdl"), "gogdl_macos_arm64", heroicUrl};
	out << GogdlSource{"c-gogdl", dataPath("bin/c-gogdl"), "c-gogdl-aarch64", cGogdlUrl};
#else
	out << GogdlSource{"gogdl", dataPath("bin/gogdl"), "gogdl_macos_x86_64", heroicUrl};
	out << GogdlSource{"c-gogdl", dataPath("bin/c-gogdl"), "c-gogdl-x86_64", cGogdlUrl};
#endif
#else
#if defined(Q_PROCESSOR_ARM_64) || defined(__aarch64__)
	out << GogdlSource{"gogdl", dataPath("bin/gogdl"), "gogdl_linux_arm64", heroicUrl};
	out << GogdlSource{"c-gogdl", dataPath("bin/c-gogdl.AppImage"), "c-gogdl-aarch64.AppImage", cGogdlUrl};
#else
	out << GogdlSource{"gogdl", dataPath("bin/gogdl"), "gogdl_linux_x86_64", heroicUrl};
	out << GogdlSource{"c-gogdl", dataPath("bin/c-gogdl.AppImage"), "c-gogdl-x86_64.AppImage", cGogdlUrl};
#endif
#endif
	return out;
}

QString resolveCustomBinary(const QString &custom)
{
	if (custom.isEmpty()) return {};
	QString path = custom;
	if (path.startsWith('~')) path = QDir::homePath() + path.mid(1);
	if (auto p = executableFile(path); !p.isEmpty()) return p;
	if (auto p = QStandardPaths::findExecutable(path); !p.isEmpty()) return p;
	return {};
}

QString findGogdl(const QString &custom)
{
	if (auto p = resolveCustomBinary(custom); !p.isEmpty()) return p;

	const QString localBin = QDir::homePath() + "/.local/bin/";
	const QString binDir = dataPath("bin/");
#ifdef Q_OS_WIN
	const QString exeSuffix = ".exe";
#else
	const QString exeSuffix;
#endif

	for (const QString &name : {QString("gogdl"), QString("c-gogdl")})
	{
		QStringList candidates{
			binDir + name + exeSuffix,
			localBin + name + exeSuffix,
		};
		if (name == "c-gogdl")
		{
			candidates << binDir + "c-gogdl.AppImage" << localBin + "c-gogdl.AppImage";
		}
		if (auto p = findProgram(name, candidates); !p.isEmpty()) return p;
	}

	for (const auto &source : gogdlSources())
	{
		if (auto p = executableFile(source.target); !p.isEmpty()) return p;
	}
	return {};
}

QString downloadGogdl(const GogdlSource &source, QString *error)
{
	const QString target = source.target;
	const QString url = source.baseUrl + source.asset;

	QProgressDialog progress(QObject::tr("Downloading %1...").arg(source.name), QObject::tr("Cancel"), 0, 100, QApplication::activeWindow());
	progress.setFixedSize(360, 120);
	progress.setWindowTitle(QObject::tr("GOG"));
	progress.setWindowModality(Qt::WindowModal);
	progress.setMinimumDuration(0);
	progress.setAutoClose(false);
	progress.setAutoReset(false);

	QNetworkRequest req{QUrl(url)};
	req.setTransferTimeout(120000);
	req.setRawHeader("User-Agent", "Qartridge/" QARTRIDGE_VERSION_STRING);
	req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);

	QNetworkAccessManager nam;
	QNetworkReply *reply = nam.get(req);
	QEventLoop loop;
	bool canceled = false;

	QObject::connect(reply, &QNetworkReply::downloadProgress, &loop, [&](qint64 done, qint64 total)
	{
		if (total > 0)
		{
			progress.setRange(0, 100);
			progress.setValue(int(done * 100 / total));
		}
		else progress.setRange(0, 0);
	});
	QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
	QObject::connect(&progress, &QProgressDialog::canceled, &loop, [&]
	{
		canceled = true;
		reply->abort();
	});

	progress.show();
	QCoreApplication::processEvents();
	loop.exec();

	const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
	const QString replyError = reply->errorString();
	const QByteArray data = reply->readAll();
	const bool ok = !canceled && reply->error() == QNetworkReply::NoError && status == 200 && data.size() > 10000;
	reply->deleteLater();
	progress.close();
	QCoreApplication::processEvents();

	if (!ok)
	{
		if (error) *error = canceled
			? QObject::tr("%1 download cancelled.").arg(source.name)
			: QObject::tr("Could not download %1: %2").arg(source.name,
				status && status != 200 ? QString::number(status) : replyError);
		return {};
	}

	QDir().mkpath(QFileInfo(target).absolutePath());
	QSaveFile f(target);
	if (!f.open(QIODevice::WriteOnly) || f.write(data) < 0 || !f.commit())
	{
		if (error) *error = QObject::tr("Could not save %1 to %2").arg(source.name, target);
		return {};
	}
#ifdef Q_OS_UNIX
	QFile::setPermissions(target, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner
		| QFileDevice::ReadGroup | QFileDevice::ExeGroup | QFileDevice::ReadOther | QFileDevice::ExeOther);
#endif
	if (auto found = executableFile(target); !found.isEmpty()) return found;

	if (error) *error = QObject::tr("The downloaded %1 is not executable: %2").arg(source.name, target);
	return {};
}

QString ensureGogdl(const QString &custom, QString *error)
{
	if (auto found = findGogdl(custom); !found.isEmpty()) return found;

	QStringList errors;
	for (const auto &source : gogdlSources())
	{
		QString sourceError;
		if (auto found = downloadGogdl(source, &sourceError); !found.isEmpty()) return found;
		if (!sourceError.isEmpty()) errors << sourceError;
	}

	if (error) *error = errors.join('\n');
	return {};
}

bool looksExecutable(const QString &path)
{
	if (path.endsWith(".sh", Qt::CaseInsensitive) || path.endsWith(".AppImage", Qt::CaseInsensitive)) return true;
	QFile f(path);
	if (!f.open(QIODevice::ReadOnly)) return false;
	const QByteArray head = f.read(4);
	return head.startsWith("\x7f" "ELF") || head.startsWith("#!");
}

void ensureGameExecutables(const QString &root, const QString &platform)
{
	if (root.isEmpty() || platform != "linux" || !QDir(root).exists()) return;

	executableFile(root + "/start.sh");
	executableFile(root + "/support/postinst.sh");

	QDirIterator it(root, QDir::Files | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
	while (it.hasNext())
	{
		const QString path = it.next();
		const QFileInfo info = it.fileInfo();
		if (info.isSymLink() || info.isExecutable()) continue;
		if (looksExecutable(path)) executableFile(path);
	}
}

QString defaultInstallPath()
{
	return QDir::homePath() + "/Games/Qartridge";
}

struct WineInfo
{
	QString bin, prefixDir, steamPath;
	bool proton = false;
};

WineInfo findWine(const QString &preferred = {})
{
	WineInfo w;
	w.prefixDir = dataPath("gog-prefix");
	w.steamPath = QDir::homePath() + "/.steam/steam";

	auto setBinary = [&](const QString &path)
	{
		auto p = executableFile(path);
		if (p.isEmpty()) return false;
		w.bin = p;
		w.proton = QFileInfo(p).fileName() == "proton" || p.contains("proton", Qt::CaseInsensitive);
		return true;
	};

	if (!preferred.isEmpty() && setBinary(preferred)) return w;

	for (auto name : {"wine", "wine64"})
	{
		if (auto p = QStandardPaths::findExecutable(name); setBinary(p)) return w;
	}

	for (auto rel : {"/.steam/steam/compatibilitytools.d", "/.local/share/Steam/compatibilitytools.d"})
	{
		const QDir dir(QDir::homePath() + rel);
		for (const auto &name : dir.entryList(QDir::Dirs | QDir::NoDotAndDotDot))
		{
			if (setBinary(dir.filePath(name + "/proton"))) return w;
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
	return writeJson(gogdlAuthFile(), {{clientId, creds}}, true);
}

void syncGogdlAuth(Account &a)
{
	auto creds = readJson(gogdlAuthFile())[clientId].toObject();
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
	return readJson(installedFile());
}

void saveInstalled(const QJsonObject &o)
{
	writeJson(installedFile(), o);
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


QString gogdlInfo(const QString &gogdl, const QString &auth, const QString &id, const QString &platform)
{
	const ProcResult r = runProcess(gogdl,
		{"--auth-config-path", auth, "info", id, "--os", platform}, 30000, gogdlEnv());
	return r.ok ? QString::fromUtf8(r.out) : QString();
}

QString detectPlatform(const QVariantMap &)
{
#if defined(Q_OS_MACOS)
	return "osx";
#else
	// c-gogdl currently downloads content-system v2 builds (windows/osx).
	return "windows";
#endif
}

QString prepareGogdl(const QVariantMap &g, QString *error)
{
	const QString gogdl = ensureGogdl(g["gogdl"].toString(), error);
	if (gogdl.isEmpty()) return {};
	Account a = loadAccount();
	if (!writeGogdlAuth(a))
	{
		if (error) *error = QObject::tr("Your GOG session expired. Sign out and in again under Preferences > GOG.");
		return {};
	}
	return gogdl;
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

QString gogUser()
{
	const auto a = loadAccount();
	return a.username.isEmpty() ? a.userId : a.username;
}

QList<QVariantMap> importGog(const PluginHost &host, QString *error)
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
		if (error) *error = QObject::tr("Your GOG session expired. Sign out and in again under Preferences > GOG.");
		return {};
	}
	return fetchLibrary(a, host.window, error);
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

InstallJob gogInstall(const QVariantMap &g, QString *error)
{
	const QString id = g["gogid"].toString();
	const QString gogdl = prepareGogdl(g, error);
	if (gogdl.isEmpty()) return {};

	const QString platform = detectPlatform(g);
	const QString custom = g["gogdir"].toString();
	const QString root = custom.isEmpty() ? defaultInstallPath() : custom;
	const QString support = dataPath("gog-support") + "/" + id;
	QDir().mkpath(root);
	QDir().mkpath(support);

	QString folder;
	const QString info = gogdlInfo(gogdl, gogdlAuthFile(), id, platform);
	if (!info.isEmpty())
	{
		folder = QJsonDocument::fromJson(info.trimmed().toUtf8()).object()["folder_name"].toString();
	}

	auto finish = [=](bool ok)
	{
		Account account = loadAccount();
		syncGogdlAuth(account);
		if (!ok) return;

		QString name = folder;
		const QDir dir(root);
		if (name.isEmpty())
		{
			for (const auto &d : dir.entryList(QDir::Dirs | QDir::NoDotAndDotDot))
			{
				if (QFile::exists(dir.filePath(d + "/goggame-" + id + ".info")))
				{
					name = d;
					break;
				}
			}
		}
		if (name.isEmpty()) name = id;

		auto all = loadInstalled();
		const QString installPath = dir.filePath(name);
		all[id] = QJsonObject{{"path", installPath}, {"platform", platform}, {"folder", name}};
		saveInstalled(all);
		ensureGameExecutables(installPath, platform);
	};

	return {gogdl, {"--auth-config-path", gogdlAuthFile(), "download", id, "--platform", platform,
		"--path", root, "--support", support, "--skip-dlcs"}, gogdlEnv(), finish};
}

Command gogLaunch(const QVariantMap &o, QProcessEnvironment env)
{
	const QString id = o["gogid"].toString();
	const Installed installed = installedInfo(id);
	QString downloadError;
	const QString gogdl = ensureGogdl(o["gogdl"].toString(), &downloadError);
	if (gogdl.isEmpty())
	{
		return {{}, {}, env, downloadError.isEmpty()
			? QObject::tr("gogdl was not found or is not executable. Install gogdl or set a valid binary in Preferences > GOG.")
			: downloadError};
	}
	if (installed.path.isEmpty() || !QDir(installed.path).exists())
	{
		return {{}, {}, env, QObject::tr("The GOG game is not installed.")};
	}

	const QString platform = installed.platform.isEmpty() ? "windows" : installed.platform;
	ensureGameExecutables(installed.path, platform);

	QStringList args{"--auth-config-path", gogdlAuthFile(), "launch", installed.path, id, "--platform", platform};
#ifndef Q_OS_WIN
	if (platform == "windows")
	{
		const WineInfo w = findWine(o["wine"].toString());
		QString prefix = o["prefix"].toString();
		QStringList wrapper;
		const PluginInfo *winePlugin = findPlugin("wine");
		if (winePlugin && !w.bin.isEmpty())
		{
			if (prefix.isEmpty()) prefix = QDir(w.prefixDir).filePath(id);
			QDir().mkpath(prefix);
			auto v = o;
			v["wine"] = w.bin;
			v["prefix"] = prefix;
			v["target"] = "GAME"; // placeholder, gogdl supplies the executable
			v["args"] = QString();
			auto [program, wineArgs, wineEnv, unused] = winePlugin->build(v, env);
			wineArgs.removeLast();
			wrapper = QStringList{program} + wineArgs;
			env = wineEnv;
			if (QFileInfo(w.bin).fileName() == "proton")
			{
				env.insert("STEAM_COMPAT_CLIENT_INSTALL_PATH", w.steamPath);
				env.insert("STEAM_COMPAT_APP_ID", "0");
				env.insert("SteamAppId", "0");
				env.insert("SteamGameId", "qartridge-" + id);
				env.insert("WINEPREFIX", prefix);
				env.insert("PROTONPATH", QFileInfo(w.bin).absolutePath());
			}
		}
		else
		{
			const QString umu = findProgram("umu-run", {QDir::homePath() + "/.local/bin/umu-run"});
			if (umu.isEmpty())
			{
				return {{}, {}, env, QObject::tr("Wine not found. Choose Wine / Proton for this game, or install umu-launcher.")};
			}
			wrapper = QStringList{umu};
			if (!prefix.isEmpty()) env.insert("WINEPREFIX", prefix);
			if (!env.contains("GAMEID")) env.insert("GAMEID", "umu-default");
		}

		// c-gogdl parses --wrapper with QProcess::splitCommand(), which strips
		// double quotes but keeps single quotes as literal characters.
		for (QString &part : wrapper)
		{
			part = "\"" + part + "\"";
		}
		args << "--no-wine" << "--wrapper" << wrapper.join(' ');
	}
#endif
	env.insert("APPIMAGE_EXTRACT_AND_RUN", "1");
	return {gogdl, args, env};
}

QString gogInstalledPath(const QString &id)
{
	const Installed installed = installedInfo(id);
	return !installed.path.isEmpty() && QDir(installed.path).exists() ? installed.path : QString();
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

QString gogPlatform(const QVariantMap &g)
{
	const QString platform = installedInfo(g["gogid"].toString()).platform;
	return platform.isEmpty() ? detectPlatform(g) : platform;
}

QList<DlcEntry> gogDlcs(const QVariantMap &g, QString *error)
{
	QList<DlcEntry> out;
	const QString gogdl = prepareGogdl(g, error);
	if (gogdl.isEmpty()) return out;

	const QString id = g["gogid"].toString();
	const QString info = gogdlInfo(gogdl, gogdlAuthFile(), id, gogPlatform(g));
	Account a = loadAccount();
	syncGogdlAuth(a);

	const auto root = QJsonDocument::fromJson(info.trimmed().section('\n', -1).toUtf8()).object();
	if (root.isEmpty())
	{
		if (error) *error = QObject::tr("gogdl could not read the game information.");
		return out;
	}

	const QJsonObject record = loadInstalled()[id].toObject();
	const QDir dir(installedInfo(id).path);
	for (const auto &v : root["dlcs"].toArray())
	{
		const QJsonObject dlc = v.toObject();
		const QString dlcId = dlc["id"].toVariant().toString();
		if (dlcId.isEmpty()) continue;

		const bool installed = record.contains("dlcs")
			? record["dlcs"].toArray().contains(dlcId)
			: QFile::exists(dir.filePath("goggame-" + dlcId + ".info"));
		out << DlcEntry{dlcId, dlc["title"].toString(dlcId), installed};
	}
	return out;
}

QList<CliCall> gogApplyDlc(const QVariantMap &g, const QList<DlcEntry> &current,
	const QSet<QString> &wanted, QString *error)
{
	const QString id = g["gogid"].toString();
	const QString gogdl = prepareGogdl(g, error);
	if (gogdl.isEmpty()) return {};

	QStringList ids;
	for (const auto &e : current)
	{
		if (wanted.contains(e.id)) ids << e.id;
	}

	const QString support = dataPath("gog-support") + "/" + id;
	QDir().mkpath(support);
	const QString platform = gogPlatform(g);
	const QString path = installedInfo(id).path;

	QStringList args{"--auth-config-path", gogdlAuthFile(), "update", id, "--platform", platform,
		"--path", path, "--support", support};
	if (ids.isEmpty())
	{
		args << "--skip-dlcs";
	}
	else
	{
		args << "--with-dlcs" << "--dlcs" << ids.join(',');
	}

	auto finish = [=](bool ok, const QByteArray &, const QByteArray &)
	{
		Account a = loadAccount();
		syncGogdlAuth(a);
		if (!ok) return QString();
		auto all = loadInstalled();
		auto record = all[id].toObject();
		record["dlcs"] = QJsonArray::fromStringList(ids);
		all[id] = record;
		saveInstalled(all);
		ensureGameExecutables(path, platform);
		return QString();
	};
	return {CliCall{gogdl, args, gogdlEnv(), finish}};
}

CliCall gogSync(const QVariantMap &g, const SaveState &state, SyncMode mode, bool force, QString *error)
{
	const QString gogdl = prepareGogdl(g, error);
	if (gogdl.isEmpty()) return {};

	QStringList args{"--auth-config-path", gogdlAuthFile(), "save-sync", state.dir, g["gogid"].toString(),
		"--os", gogPlatform(g), "--ts", state.timestamp, "--name", state.name};

	if (mode == SyncMode::Download)
	{
		args << (force ? "--force-download" : "--skip-upload");
	}
	else if (mode == SyncMode::Upload)
	{
		args << (force ? "--force-upload" : "--skip-download");
	}

	const QString key = "gogid:" + g["gogid"].toString();
	auto finish = [key](bool ok, const QByteArray &out, const QByteArray &log)
	{
		Account a = loadAccount();
		syncGogdlAuth(a);
		if (!ok) return QString();

		// keeping the old timestamp on conflict stops the next run from treating it as resolved
		if (log.toLower().contains("conflict"))
		{
			return QObject::tr("Conflict: both copies changed. Check your files, then use Download or Upload "
				"with overwrite to pick one.");
		}

		// gogdl prints the new sync timestamp last (plain number or {"timestamp":...})
		QString stamp;
		const QJsonObject obj = QJsonDocument::fromJson(out.trimmed()).object();
		if (obj.contains("timestamp"))
		{
			stamp = QString::number(qint64(obj["timestamp"].toDouble()));
		}
		else
		{
			const QRegularExpression re("(\\d+(?:\\.\\d+)?)\\s*$");
			stamp = re.match(QString::fromUtf8(out)).captured(1);
		}
		if (stamp.isEmpty()) return QObject::tr("No sync timestamp was returned.");

		auto all = readJson(dataPath("store_saves.json"));
		auto saved = all[key].toObject();
		saved["timestamp"] = stamp;
		all[key] = saved;
		writeJson(dataPath("store_saves.json"), all);
		return QString();
	};
	return {gogdl, args, gogdlEnv(), finish};
}

StoreOps gogStore()
{
	return {"gogid", true, [](const QVariantMap &g) { return gogInstalledPath(g["gogid"].toString()); },
		gogDlcs, gogApplyDlc, gogSync};
}

void gogNotify(const PluginHost &host, const QString &title, const QString &text)
{
	QWidget *parent = host.window ? host.window : QApplication::activeWindow();
	QMessageBox::information(parent, title, text);
}

void runGogdlAction(const QVariantMap &game, const QString &command, const QStringList &args,
	const PluginHost &host, const QString &title, const QString &okText)
{
	QString err;
	const QString gogdl = ensureGogdl(game["gogdl"].toString(), &err);
	if (gogdl.isEmpty())
	{
		gogNotify(host, title, err.isEmpty() ? QObject::tr("gogdl was not found.") : err);
		return;
	}

	const QString name = game["name"].toString();
	const QString logPath = Logs::create(name.isEmpty() ? title : QStringLiteral("%1 (%2)").arg(name, title));
	const QStringList fullArgs = QStringList{"--auth-config-path", gogdlAuthFile(), command} + args;
	Logs::write(logPath, QStringLiteral("[qartridge] Running: %1 %2").arg(gogdl, fullArgs.join(" ")));

	QProgressDialog progress(name.isEmpty() ? title : QStringLiteral("%1: %2...").arg(title, name),
		QObject::tr("Cancel"), 0, 0, host.window ? host.window : QApplication::activeWindow());
	progress.setWindowModality(Qt::WindowModal);
	progress.setFixedSize(360, 120);
	progress.setMinimumDuration(0);
	progress.show();

	QProcess proc;
	QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
	const QMap<QString, QString> extra = gogdlEnv();
	for (auto i = extra.begin(); i != extra.end(); ++i) env.insert(i.key(), i.value());
	proc.setProcessEnvironment(env);

	QByteArray outBuf, errBuf;
	bool canceled = false;
	QEventLoop loop;
	QObject::connect(&proc, &QProcess::readyReadStandardOutput, &loop, [&]
	{
		outBuf += proc.readAllStandardOutput();
		int nl;
		while ((nl = outBuf.indexOf('\n')) >= 0)
		{
			const QString line = QString::fromUtf8(outBuf.left(nl)).trimmed();
			outBuf.remove(0, nl + 1);
			if (line.isEmpty()) continue;
			Logs::write(logPath, line);
			if (line.startsWith("Progress:"))
			{
				const QStringList parts = line.mid(9).trimmed().split(' ', Qt::SkipEmptyParts);
				bool ok = false;
				const double pct = parts.isEmpty() ? 0.0 : parts.first().toDouble(&ok);
				if (ok)
				{
					progress.setRange(0, 100);
					progress.setValue(qBound(0, qRound(pct), 100));
				}
			}
		}
	});
	QObject::connect(&proc, &QProcess::readyReadStandardError, &loop, [&]
	{
		const QByteArray chunk = proc.readAllStandardError();
		errBuf += chunk;
		for (const QByteArray &line : chunk.split('\n'))
		{
			if (!line.trimmed().isEmpty()) Logs::write(logPath, QString::fromUtf8(line));
		}
	});
	QObject::connect(&proc, &QProcess::finished, &loop, [&](int code, QProcess::ExitStatus status)
	{
		Logs::write(logPath, QStringLiteral("[qartridge] Exited with code %1%2")
			.arg(code).arg(status == QProcess::CrashExit ? " (crashed)" : ""));
		loop.quit();
	});
	QObject::connect(&progress, &QProgressDialog::canceled, &loop, [&]
	{
		canceled = true;
		Logs::write(logPath, "[qartridge] Canceled by user");
		proc.kill();
		loop.quit();
	});

	proc.start(gogdl, fullArgs);
	loop.exec();
	progress.disconnect();
	progress.close();

	if (canceled) return;
	const bool ok = proc.exitStatus() == QProcess::NormalExit && proc.exitCode() == 0;
	const QString errText = QString::fromUtf8(errBuf).trimmed();
	gogNotify(host, title, ok ? okText : (errText.isEmpty() ? QObject::tr("Operation failed. Check Logs for details.") : errText));
}

bool gogEntryInstalled(const QVariantMap &g)
{
	return !gogInstalledPath(g["gogid"].toString()).isEmpty();
}

void repairGogGame(const PluginHost &host, const QVariantMap &game)
{
	const QString id = game["gogid"].toString();
	const Installed installed = installedInfo(id);
	if (installed.path.isEmpty()) return;
	runGogdlAction(game, "repair", {id, "--platform", installed.platform,
		"--path", QFileInfo(installed.path).absolutePath()},
		host, QObject::tr("Repair"), QObject::tr("Repair complete."));
}

void importLocalGog(const PluginHost &host, const QVariantMap &)
{
	const QString dir = QFileDialog::getExistingDirectory(host.window, QObject::tr("Select GOG game folder"));
	if (dir.isEmpty()) return;
	QString err;
	const QString gogdl = ensureGogdl(QString(), &err);
	if (gogdl.isEmpty())
	{
		gogNotify(host, QObject::tr("Import GOG game"), err);
		return;
	}
	const ProcResult r = runProcess(gogdl,
		{"--auth-config-path", gogdlAuthFile(), "import", "--path", dir}, 30000, gogdlEnv());
	gogNotify(host, QObject::tr("Import GOG game"),
		r.ok ? QString::fromUtf8(r.out) : QString::fromUtf8(r.err));
}

void syncGogOnExit(const PluginHost &host, const QVariantMap &game)
{
	if (!game["autocloudsave"].toBool()) return;
	const QString id = game["gogid"].toString();
	if (id.isEmpty()) return;
	const QJsonObject saved = readJson(dataPath("store_saves.json"))["gogid:" + id].toObject();
	const QString dir = saved["dir"].toString().trimmed();
	if (dir.isEmpty() || !QDir(dir).exists()) return;
	const QString name = saved["name"].toString().isEmpty() ? QStringLiteral("__default") : saved["name"].toString();
	const QString ts = saved["timestamp"].toString("0");
	runGogdlAction(game, "save-sync", {dir, id, "--os", gogPlatform(game), "--ts", ts, "--name", name},
		host, QObject::tr("GOG cloud saves"),
		QObject::tr("Cloud saves synced successfully.\n\nFolder: %1").arg(dir));
}

// MSVC does not allow preprocessors inside macro arguments
#ifdef Q_OS_WIN
#define GOG_FIELDS {{"autocloudsave", QT_TRANSLATE_NOOP("QObject", "Auto-sync cloud saves on exit"), false, {}, true}}
#else
#define GOG_FIELDS {{"wine", QT_TRANSLATE_NOOP("QObject", "Wine / Proton"), false, wines}, {"prefix", QT_TRANSLATE_NOOP("QObject", "Prefix")}, {"autocloudsave", QT_TRANSLATE_NOOP("QObject", "Auto-sync cloud saves on exit"), false, {}, true}}
#endif

REGISTER_PLUGIN(gog,
	.id = "gog", .name = QT_TRANSLATE_NOOP("QObject", "GOG"),
	.fields = GOG_FIELDS,
	.build = gogLaunch,
	.settings = {{"gogdir", QT_TRANSLATE_NOOP("QObject", "Games folder (empty = automatic)")}, {"gogdl", QT_TRANSLATE_NOOP("QObject", "gogdl binary (empty = auto-download)")}},
	.runner = false,
	.idKey = "gogid",
	.managed = true,
	.onExit = syncGogOnExit,
	.importer = importGog,
	.auth = {.signedIn = gogLoggedIn, .user = gogUser, .login = gogLogin, .logout = gogLogout,
		.manage = [] { return storePanel(gogStore()); }},
	.actions = {
		{MenuId::Edit, QT_TRANSLATE_NOOP("QObject", "DLC && cloud saves..."),
			[](const PluginHost &host, const QVariantMap &g) { showStoreDialog(host.window, gogStore(), g["id"].toString()); },
			[](const QVariantMap &g) { return !g["gogid"].toString().isEmpty(); }},
		{MenuId::Tools, QT_TRANSLATE_NOOP("QObject", "Repair"), repairGogGame, gogEntryInstalled},
		{MenuId::Import, QT_TRANSLATE_NOOP("QObject", "Import GOG game from folder..."), importLocalGog},
	},
	.install = gogInstall,
	.artUrls = gogArtUrls,
	.installedPath = [](const QVariantMap &g) { return gogInstalledPath(g["gogid"].toString()); },
	.uninstall = [](const QVariantMap &g, QString *error) { return gogUninstall(g["gogid"].toString(), error); })
} // namespace
