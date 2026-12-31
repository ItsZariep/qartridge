#pragma once
#include "common.h"

struct Field
{
	QString key, label;
	bool multi = false;
	std::function<QStringList()> choices = {};
	bool toggle = false;
};

struct Command
{
	QString program;
	QStringList args;
	QProcessEnvironment env;
	QString error = {}; // shown to the user when program is empty
};

// What the app lets a plugin do
struct PluginHost
{
	QWidget *window = nullptr;
	std::function<QVariantMap()> settings; // global preferences
	std::function<void(const QString &pluginId)> openSettings;
};

enum class MenuId { File, Import, Edit, View, Tools, Help };

struct MenuAction
{
	MenuId menu;
	QString text;
	// game is the selected entry, empty if none
	std::function<void(const PluginHost &, const QVariantMap &game)> run;
	std::function<bool(const QVariantMap &game)> visible = {};
};

// Common login entry point
struct AuthHooks
{
	std::function<bool()> signedIn = {};
	std::function<QString()> user = {};
	std::function<bool(QWidget *)> login = {};
	std::function<void()> logout = {};
	// extra content under the account row
	std::function<QWidget *()> manage = {};
};

using Builder = std::function<Command(const QVariantMap &, QProcessEnvironment)>;

// Every member after name is optional. Designated initializers must keep this order.
struct PluginInfo
{
	QString id, name;
	QList<Field> fields = {}; // per game and global defaults
	Builder build = {};
	QList<Field> settings = {}; // global only, on the plugin's settings page
	bool runner = true; // selectable as a game's runner
	bool required = false; // cannot be disabled
	QString idKey = {}; // game key that marks an entry as this plugin
	bool managed = false; // the store launches it, no override or working dir
	std::function<void(const PluginHost &, const QVariantMap &)> onExit = {};

	// Adds "Import entry >" entry
	std::function<QList<QVariantMap>(const PluginHost &, QString *error)> importer = {};
	AuthHooks auth = {};
	QList<MenuAction> actions = {};

	// Set installedPath and install to get "Install" for entries that are not on disk
	std::function<InstallJob(const QVariantMap &, QString *error)> install = {};
	std::function<QMap<QString, QString>(const QVariantMap &)> artUrls = {};
	std::function<QString(const QVariantMap &)> installedPath = {};
	std::function<bool(const QVariantMap &, QString *error)> uninstall = {};
};

QList<PluginInfo> &registry();
const PluginInfo *findPlugin(const QString &id);
const PluginInfo *sourcePlugin(const QVariantMap &game); // by idKey
bool pluginEnabled(const PluginInfo &p);
void setPluginEnabled(const QString &id, bool on);

struct PluginRegistrar { PluginRegistrar(const PluginInfo &i) { registry().append(i); } };
#define REGISTER_PLUGIN(tag, ...) static const PluginRegistrar g_reg_##tag(PluginInfo{__VA_ARGS__});
