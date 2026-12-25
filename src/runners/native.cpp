#include "plugin_registry.h"
#include "gog.h"

static Command native(const QVariantMap &o, QProcessEnvironment env)
{
	auto id = o["steamid"].toString(), t = o["target"].toString();

	if (!id.isEmpty()) return steam(id, env);

	if (!o["gogid"].toString().isEmpty()) return gogLaunch(o, env);
	if (t.endsWith(".app")) return {"open", {"-W", t}, env};

	return {t, QProcess::splitCommand(o["args"].toString()), env};
}

REGISTER_PLUGIN(native, "native", "Native", {{"args", "Arguments"}}, native)
