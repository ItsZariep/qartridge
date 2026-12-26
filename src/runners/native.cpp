#include "plugin_registry.h"

#include <QCoreApplication>

static Command native(const QVariantMap &o, QProcessEnvironment env)
{
	const auto t = o["target"].toString();
	if (t.endsWith(".app")) return {"open", {"-W", t}, env};
	return {t, QProcess::splitCommand(o["args"].toString()), env};
}

REGISTER_PLUGIN(native,
	.id = "native", .name = QT_TRANSLATE_NOOP("QObject", "Native"),
	.fields = {{"args", QT_TRANSLATE_NOOP("QObject", "Arguments")}},
	.build = native,
	.required = true)
