#include "logs.h"
#include "runners/common.h"

#include <QSyntaxHighlighter>

namespace
{
constexpr int keepLogs = 30;
constexpr qint64 viewLimit = 1024 * 1024;

QString logDir()
{
	return dataPath("logs");
}

QStringList logNames()
{
	return QDir(logDir()).entryList({"*.log"}, QDir::Files, QDir::Name | QDir::Reversed);
}

// keyword highlight
class Highlighter : public QSyntaxHighlighter
{
public:
	explicit Highlighter(QPlainTextEdit *edit)
		: QSyntaxHighlighter(edit->document()), edit(edit) {}

protected:
	void highlightBlock(const QString &text) override
	{
		static const auto options = QRegularExpression::CaseInsensitiveOption;
		static const QRegularExpression error(R"(\b(errors?|fatal|critical|failed|failure)\b|\berr:)", options);
		static const QRegularExpression warning(R"(\b(warn|warnings?)\b|\bfixme:)", options);
		static const QRegularExpression info(R"(\binfo\b)", options);

		const QPalette pal = edit->palette();
		const bool dark = pal.color(QPalette::Base).lightness() < 128;

		const QColor errorColor = dark ? QColor("#ff3c3c") : QColor("#a62727");
		const QColor warningColor = dark ? QColor("#ffe14a") : QColor("#ad9025");
		const QColor infoColor = pal.color(QPalette::Link);

		QTextCharFormat format;

		if (text.startsWith("[qartridge]"))
		{
			format.setForeground(pal.color(QPalette::Text));
			format.setFontWeight(QFont::Bold);
			setFormat(0, text.size(), format);
		}
		else if (error.match(text).hasMatch())
		{
			format.setForeground(errorColor);
			setFormat(0, text.size(), format);
		}
		else if (warning.match(text).hasMatch())
		{
			format.setForeground(warningColor);
			setFormat(0, text.size(), format);
		}
		else
		{
			format.setForeground(infoColor.isValid() ? infoColor : QColor(dark ? "#79c0ff" : "#0969da"));
			format.setFontWeight(QFont::Bold);
			for (auto it = info.globalMatch(text); it.hasNext();)
			{
				const auto m = it.next();
				setFormat(m.capturedStart(), m.capturedLength(), format);
			}
		}
	}

private:
	const QPlainTextEdit *edit;
};

class LogDialog : public QDialog
{
public:
	explicit LogDialog(QWidget *parent) : QDialog(parent)
	{
		setWindowTitle(QObject::tr("Logs"));
		auto *l = new QVBoxLayout(this);

		runs = new QComboBox;
		view = new QPlainTextEdit;
		view->setReadOnly(true);
		view->setLineWrapMode(QPlainTextEdit::NoWrap);
		view->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
		new Highlighter(view);

		auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close);
		save = buttons->addButton(QObject::tr("Save logs to..."), QDialogButtonBox::ActionRole);
		open = buttons->addButton(QObject::tr("View in text editor"), QDialogButtonBox::ActionRole);
		for (auto *b : buttons->buttons()) static_cast<QPushButton *>(b)->setAutoDefault(false);

		l->addWidget(runs); l->addWidget(view); l->addWidget(buttons);

		connect(runs, &QComboBox::currentIndexChanged, this, [this] { load(); });
		connect(save, &QPushButton::clicked, this, [this] { saveAs(); });
		connect(open, &QPushButton::clicked, this, [this] { openInEditor(); });
		connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::close);
		connect(this, &QDialog::finished, this,
			[this] { QSettings().setValue("dlg/logs", saveGeometry()); });

		// follow the file while the dialog is open
		auto *timer = new QTimer(this);
		connect(timer, &QTimer::timeout, this, [this]
		{
			if (!isVisible()) return;
			rescan(false);
			if (!view->textCursor().hasSelection() && QFileInfo(path()).size() != shownSize) load();
		});
		timer->start(1000);

		resize(760, 480);
		restoreGeometry(QSettings().value("dlg/logs").toByteArray());
	}

	void rescan(bool newest)
	{
		const QStringList names = logNames();
		QStringList shown;
		for (int i = 0; i < runs->count(); ++i) shown << runs->itemData(i).toString();

		if (names != shown)
		{
			const QString selected = runs->currentData().toString();
			const bool follow = newest || runs->currentIndex() <= 0;
			{
				QSignalBlocker block(runs);
				runs->clear();
				for (const QString &name : names) runs->addItem(label(name), name);
				runs->setCurrentIndex(follow ? 0 : qMax(0, runs->findData(selected)));
			}
			if (runs->currentData().toString() != selected) load();
		}
		else if (newest && runs->currentIndex() > 0)
		{
			runs->setCurrentIndex(0);
		}

		const bool any = runs->count() > 0;
		save->setEnabled(any); open->setEnabled(any);
		view->setPlaceholderText(any ? QObject::tr("No output yet") : QObject::tr("Nothing has been launched or downloaded yet"));
	}

private:
	QComboBox *runs;
	QPlainTextEdit *view;
	QPushButton *save, *open;
	qint64 shownSize = 0;

	// format dates
	static QString label(const QString &name)
	{
		const QDateTime time = QDateTime::fromString(name.left(19), "yyyyMMdd-HHmmss-zzz");
		return name.mid(20).chopped(4) + " (" + time.toString("yyyy-MM-dd HH:mm:ss") + ")";
	}

	QString path() const
	{
		const QString name = runs->currentData().toString();
		return name.isEmpty() ? QString() : logDir() + "/" + name;
	}

	void load()
	{
		QFile f(path());
		QByteArray data;
		shownSize = 0;
		if (!path().isEmpty() && f.open(QIODevice::ReadOnly))
		{
			shownSize = f.size();
			const bool cut = shownSize > viewLimit;
			if (cut) f.seek(shownSize - viewLimit);
			data = f.read(viewLimit);
			if (cut) data = "[qartridge] Showing the end only. Save the log to get all of it.\n"
				+ data.mid(data.indexOf('\n') + 1);
		}

		auto *bar = view->verticalScrollBar();
		const bool atEnd = bar->value() >= bar->maximum();
		const int position = bar->value();
		view->setPlainText(QString::fromUtf8(data));
		bar->setValue(atEnd ? bar->maximum() : position);
	}

	bool copyTo(QIODevice &out) const
	{
		QFile in(path());
		if (!in.open(QIODevice::ReadOnly)) return false;
		while (!in.atEnd())
		{
			const QByteArray chunk = in.read(65536);
			if (chunk.isEmpty()) break;
			if (out.write(chunk) != chunk.size()) return false;
		}
		return true;
	}

	void saveAs()
	{
		const QString source = path();
		if (source.isEmpty()) return;
		const QString target = QFileDialog::getSaveFileName(this, QObject::tr("Save logs"),
			QDir::homePath() + "/" + QFileInfo(source).fileName(), QObject::tr("Log files (*.log *.txt);;All files (*)"));
		if (target.isEmpty()) return;

		QSaveFile out(target);
		if (!out.open(QIODevice::WriteOnly) || !copyTo(out) || !out.commit())
		{
			QMessageBox::warning(this, QObject::tr("Logs"), QObject::tr("Could not save %1").arg(target));
		}
	}

	void openInEditor()
	{
		if (path().isEmpty()) return;
		QTemporaryFile out(QDir::tempPath() + "/qartridge-XXXXXX.txt");
		out.setAutoRemove(false);
		if (!out.open() || !copyTo(out))
		{
			QMessageBox::warning(this, QObject::tr("Logs"), QObject::tr("Could not write a temporary file."));
			return;
		}
		out.close();
		if (!QDesktopServices::openUrl(QUrl::fromLocalFile(out.fileName())))
		{
			QMessageBox::warning(this, QObject::tr("Logs"), QObject::tr("No text editor could be opened. The log is at %1").arg(out.fileName()));
		}
	}
};
}

QString Logs::create(const QString &title)
{
	QDir().mkpath(logDir());

	// keep room for the new one
	const QStringList old = logNames();
	for (int i = keepLogs - 1; i < old.size(); ++i)
	{
		QFile::remove(logDir() + "/" + old[i]);
	}

	QString safe = title.left(60);
	safe.replace(QRegularExpression("[\\\\/:*?\"<>|\\x00-\\x1f]"), "_");
	const QString path = logDir() + "/" + QDateTime::currentDateTime().toString("yyyyMMdd-HHmmss-zzz")
		+ "_" + safe + ".log";
	(void)QFile(path).open(QIODevice::WriteOnly);
	return path;
}

void Logs::write(const QString &path, const QString &line)
{
	QFile f(path);
	if (f.open(QIODevice::WriteOnly | QIODevice::Append))
	{
		f.write("[qartridge] " + line.toUtf8() + "\n");
	}
}

void Logs::show(QWidget *parent)
{
	static QPointer<LogDialog> dialog;
	if (!dialog) dialog = new LogDialog(parent);
	dialog->rescan(true);
	dialog->show(); dialog->raise(); dialog->activateWindow();
}