#include "plugin_registry.h"

static Command native(const QVariantMap &o, QProcessEnvironment env)
{
	const auto t = o["target"].toString();
	if (t.endsWith(".app")) return {"open", {"-W", t}, env};
	return {t, QProcess::splitCommand(o["args"].toString()), env};
}

REGISTER_PLUGIN(native,
	.id = "native", .name = "Native",
	.fields = {{"args", "Arguments"}},
	.build = native,
	.required = true)
