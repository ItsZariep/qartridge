#include "plugin_registry.h"

QList<PluginInfo> &registry()
{
	static QList<PluginInfo> items;
	return items;
}
