#pragma once

#include <QHash>
#include <QLibrary>
#include <QObject>
#include <QTimer>
#include <functional>

class QListWidget;
class QMainWindow;
class QStackedWidget;

class Gamepad : public QObject
{
public:
	Gamepad(QMainWindow *window, QListWidget *platforms, QStackedWidget *views,
		std::function<void()> showLogs);
	~Gamepad() override;

	void focusGames();

private:
	enum Action { Up, Down, Left, Right, Accept, Cancel, Logs, Menu, PrevTab, NextTab, OpenMenu, FocusNext, ActionCount };

	bool load();
	bool load(bool useSdl3);
	void poll();
	void handle(Action action);
	void navigate(int key);
	void accept();
	void focusNext();
	void contextMenu();
	void switchTab(int delta);
	void openMenuBar();
	void closeMenuBar();
	void cancel();
	void scroll(int axis);

	QMainWindow *window;
	QListWidget *platforms;
	QStackedWidget *views;
	std::function<void()> showLogs;

	QLibrary sdl;
	QTimer timer;
	bool sdl3 = false;
	bool ready = false;
	bool held[ActionCount] = {};
	qint64 repeatAt[ActionCount] = {};

	// minimal SDL3 ABI
	bool (*sdlInit)(quint32) = nullptr;
	void (*sdlQuit)() = nullptr;
	bool (*sdlSetHint)(const char *, const char *) = nullptr;
	void (*sdlPumpEvents)() = nullptr;
	void (*sdlFlushEvents)(quint32, quint32) = nullptr;
	void (*sdlFree)(void *) = nullptr;
	quint32 *(*sdlGetGamepads)(int *) = nullptr;
	void *(*sdlOpenGamepad)(quint32) = nullptr;
	void (*sdlCloseGamepad)(void *) = nullptr;
	quint8 (*sdlGetButton)(void *, int) = nullptr;
	qint16 (*sdlGetAxis)(void *, int) = nullptr;

	// SDL2 ABI Fallback

	int (*sdl2Init)(quint32) = nullptr;
	int (*sdlNumJoysticks)() = nullptr;
	int (*sdlIsGameController)(int) = nullptr;
	qint32 (*sdlGetDeviceInstanceID)(int) = nullptr;
	void *(*sdl2Open)(int) = nullptr;

	QHash<quint32, void *> pads;
};