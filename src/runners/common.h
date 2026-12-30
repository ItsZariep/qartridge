#pragma once

#include <QtWidgets>
#include <functional>

#ifdef Q_OS_UNIX
#include <signal.h>
#include <unistd.h>
#endif

struct AuthHooks;

struct ProcResult
{
	bool ok = false;
	QByteArray out, err;
};

QString dataDir();
QString dataPath(const QString &name);

QByteArray slurp(const QString &path);
QJsonObject readJson(const QString &path);
bool writeJson(const QString &path, const QJsonObject &o, bool ownerOnly = false);

QString findProgram(const QString &name, const QStringList &fallbacks = {});

ProcResult runProcess(const QString &program, const QStringList &args, int timeoutMs = 60000,
	const QMap<QString, QString> &env = {});

QIcon namedIcon(const QString &s);
QIcon progressIcon(int percent, const QIcon &base = {});

// Faded version of an icon, for non-installed entries
QIcon fadedIcon(const QIcon &icon);

// What a plugin wants run to install a game
struct InstallJob
{
	QString program;
	QStringList args;
	QMap<QString, QString> env = {};
	std::function<void(bool ok)> finish = {}; // record the result
};

// One command run by the store panel
struct CliCall
{
	QString program;
	QStringList args;
	QMap<QString, QString> env = {};
	std::function<QString(bool ok, const QByteArray &out, const QByteArray &log)> finish = {};
};

struct DlcEntry
{
	QString id, title;
	bool installed = false;
};

enum class SyncMode { Both, Download, Upload };

struct SaveState
{
	QString dir, name, timestamp;
};

// What a store provides to the shared DLC / cloud save panel
struct StoreOps
{
	QString idKey; // "epicid", "gogid"
	bool namedSaves = false; // the cloud location has a name
	std::function<QString(const QVariantMap &)> installedPath;
	std::function<QList<DlcEntry>(const QVariantMap &, QString *error)> dlcs;
	std::function<QList<CliCall>(const QVariantMap &, const QList<DlcEntry> &current,
		const QSet<QString> &wanted, QString *error)> applyDlc;
	std::function<CliCall(const QVariantMap &, const SaveState &, SyncMode, bool force, QString *error)> sync;
};

// gameId preselects a library entry
QWidget *storePanel(const StoreOps &ops, const QString &gameId = {});
void showStoreDialog(QWidget *parent, const StoreOps &ops, const QString &gameId);

// Runs install jobs one at a time
class Downloader : public QObject
{
public:
	using Maker = std::function<InstallJob(QString *error)>;
	// bytes and bytes per second
	struct Progress { qint64 done = 0, total = 0; double speed = 0; };
	std::function<void(const QString &id)> changed; // queued, started or new percentage
	// error is empty on success and when cancelled
	std::function<void(const QString &id, const QString &error, bool cancelled)> done;
	std::function<QString(const QString &id)> logFile; // where a job's output goes, optional

	using QObject::QObject;
	~Downloader() override { stopAll(); }

	void add(const QString &id, const Maker &make);
	bool contains(const QString &id) const;
	int percent(const QString &id) const { return id == current ? value : 0; }
	bool busy() const { return !current.isEmpty() || !queue.isEmpty(); }
	void cancel(const QString &id);
	void stopAll();

	Progress progress(const QString &id) const; // the running or last finished job
	QStringList ids() const; // running job first, then the queue
	bool isRunning(const QString &id) const { return !id.isEmpty() && id == current; }
	bool isPaused(const QString &id) const { return isRunning(id) ? paused : held.contains(id); }
	bool canPause(const QString &id) const;
	void setPaused(const QString &id, bool on);

private:
	void next();
	void drain(); // read pending output of the running job
	void end(const QString &error);
	void parseLines(const QByteArray &chunk);
	void parseLine(const QString &line);
	void sample();
	void interrupt(QProcess *p);

	QList<QPair<QString, Maker>> queue;
	QString current;
	QProcess *process = nullptr;
	QByteArray output;
	QByteArray partial; // unfinished line
	Progress stats;
	QString statsId; // job that stats belong to
	QList<QPair<qint64, qint64>> samples; // time in ms, bytes
	QElapsedTimer clock;
	bool sizeSeen = false;
	double reportedSpeed = 0;
	qint64 reportedAt = 0;
	QFile log;
	std::function<void(bool)> finish;
	int value = 0;
	bool cancelled = false;
	bool paused = false; // the running job
	QSet<QString> held; // paused jobs still in the queue
};

QWidget *accountPanel(const AuthHooks &auth);
