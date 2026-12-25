#include "plugin_registry.h"

QList<PluginInfo> &registry()
{
	static QList<PluginInfo> items;
	return items;
}

const PluginInfo *findPlugin(const QString &id)
{
	for (const auto &p : std::as_const(registry()))
	{
		if (p.id == id) return &p;
	}
	return nullptr;
}

const PluginInfo *sourcePlugin(const QVariantMap &game)
{
	for (const auto &p : std::as_const(registry()))
	{
		if (!p.idKey.isEmpty() && !game[p.idKey].toString().isEmpty()) return &p;
	}
	return nullptr;
}

bool pluginEnabled(const PluginInfo &p)
{
	return p.required || !QSettings().value("disabledPlugins").toStringList().contains(p.id);
}

void setPluginEnabled(const QString &id, bool on)
{
	QSettings s;
	auto off = s.value("disabledPlugins").toStringList();
	off.removeAll(id);
	if (!on) off << id;
	s.setValue("disabledPlugins", off);
}
