#pragma once
#include <QtWidgets>
#include <functional>

struct Field
{
	QString key, label;
	bool multi = false;
	std::function<QStringList()> choices = {};
};

struct Command
{
	QString program;
	QStringList args;
	QProcessEnvironment env;
};

using Builder = std::function<Command(const QVariantMap &, QProcessEnvironment)>;
struct PluginInfo { QString id, name; QList<Field> fields; Builder build; };

QList<PluginInfo> &registry();
struct PluginRegistrar { PluginRegistrar(const PluginInfo &i) { registry().append(i); } };
#define REGISTER_PLUGIN(tag, ...) static const PluginRegistrar g_reg_##tag(PluginInfo{__VA_ARGS__});

inline QByteArray slurp(const QString &p)
{
	QFile f(p);
	return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

// Launches a Steam entry (used by the native runner)
Command steam(const QString &id, const QProcessEnvironment &env);
QList<QVariantMap> importSteam();
QList<QVariantMap> importRetroArch();
