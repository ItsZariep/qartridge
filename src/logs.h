#pragma once
#include <QString>
#include <QPalette>

class QWidget;

namespace Logs
{
	QString create(const QString &title);
	void write(const QString &path, const QString &line);
	void show(QWidget *parent);
}
