#pragma once
#include "runners/plugin_registry.h"

bool gogLoggedIn();
bool gogLogin(QWidget *parent = nullptr);
void gogLogout();
void gogAccountDialog(QWidget *parent);

QList<QVariantMap> importGog(QWidget *parent = nullptr, QString *error = nullptr);
QMap<QString, QString> gogArtUrls(const QVariantMap &g);

bool gogEnsureInstalled(const QVariantMap &g, QWidget *parent, QString *error = nullptr);
Command gogLaunch(const QVariantMap &o, const QProcessEnvironment &env);
QString gogInstalledPath(const QString &id);
bool gogUninstall(const QString &id, QString *error = nullptr);
