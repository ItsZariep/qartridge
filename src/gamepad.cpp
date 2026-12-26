#include "gamepad.h"

#include <QAbstractButton>
#include <QAbstractItemView>
#include <QApplication>
#include <QComboBox>
#include <QContextMenuEvent>
#include <QDateTime>
#include <QDialog>
#include <QKeyEvent>
#include <QLayout>
#include <QLineEdit>
#include <QListWidget>
#include <QMainWindow>
#include <QMenu>
#include <QMenuBar>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QScrollBar>
#include <QSet>
#include <QStackedWidget>
#include <QTabBar>
#include <QTabWidget>
#include <QTextEdit>
#include <QWheelEvent>
#include <QWindow>

namespace
{

// SDL3 values
constexpr quint32 InitGamepad = 0x2000;
enum { South = 0, East = 1, West = 2, Back = 4, Guide = 5, Start = 6, DpadUp = 11, DpadDown, DpadLeft, DpadRight };
enum { RightStickY = 3, LeftTrigger = 4, RightTrigger = 5 };

constexpr int TriggerPress = 16000, TriggerRelease = 8000; // range 0..32767
constexpr int RepeatDelay = 400, RepeatInterval = 100; // ms, d-pad only
constexpr int StickDeadZone = 8000;
constexpr double ScrollSpeed = 12; // wheel notches per second at full tilt

// deliver a key like the real keyboard does
void sendKey(int key, Qt::KeyboardModifiers mods = Qt::NoModifier, const QString &text = {})
{
	QPointer<QWindow> target = QGuiApplication::focusWindow();
	if (!target) return;
	QKeyEvent press(QEvent::KeyPress, key, mods, text);
	QCoreApplication::sendEvent(target, &press);
	if (!target) return;
	QKeyEvent release(QEvent::KeyRelease, key, mods, text);
	QCoreApplication::sendEvent(target, &release);
}

void moveFocus(bool forward)
{
	if (forward)
	{
		sendKey(Qt::Key_Tab);
	}
	else
	{
		sendKey(Qt::Key_Backtab, Qt::ShiftModifier);
	}
}
}

Gamepad::Gamepad(QMainWindow *w, QListWidget *p, QStackedWidget *v, std::function<void()> logs)
	: QObject(w), window(w), platforms(p), views(v), showLogs(std::move(logs))
{
	QTimer::singleShot(0, this, [this] { focusGames(); });

	if (!load()) return;
	connect(&timer, &QTimer::timeout, this, [this] { poll(); });
	timer.start(16);
}

Gamepad::~Gamepad()
{
	if (!ready) return;
	for (void *pad : std::as_const(pads))
	{
		sdlCloseGamepad(pad);
	}
	sdlQuit();
}

bool Gamepad::load()
{
	if (load(true) || load(false)) return true;
	qInfo("Gamepad support disabled: no usable SDL3 or SDL2");
	return false;
}

bool Gamepad::load(bool useSdl3)
{
	sdl3 = useSdl3;
#ifdef Q_OS_WIN
	sdl.setFileName(sdl3 ? "SDL3" : "SDL2");
#else
	sdl.setFileNameAndVersion(sdl3 ? "SDL3" : "SDL2-2.0", 0);
#endif
	if (!sdl.load()) return false;

	bool ok = true;
	auto resolve = [&](auto &fn, const char *name)
	{
		fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(sdl.resolve(name));
		ok = ok && fn;
	};

	resolve(sdlQuit, "SDL_Quit");
	resolve(sdlSetHint, "SDL_SetHint");
	resolve(sdlPumpEvents, "SDL_PumpEvents");
	resolve(sdlFlushEvents, "SDL_FlushEvents");
	resolve(sdlFree, "SDL_free");
	resolve(sdlCloseGamepad, sdl3 ? "SDL_CloseGamepad" : "SDL_GameControllerClose");
	resolve(sdlGetButton, sdl3 ? "SDL_GetGamepadButton" : "SDL_GameControllerGetButton");
	resolve(sdlGetAxis, sdl3 ? "SDL_GetGamepadAxis" : "SDL_GameControllerGetAxis");

	if (sdl3)
	{
		resolve(sdlInit, "SDL_Init");
		resolve(sdlGetGamepads, "SDL_GetGamepads");
		resolve(sdlOpenGamepad, "SDL_OpenGamepad");
	}
	else
	{
		resolve(sdl2Init, "SDL_Init");
		resolve(sdlNumJoysticks, "SDL_NumJoysticks");
		resolve(sdlIsGameController, "SDL_IsGameController");
		resolve(sdlGetDeviceInstanceID, "SDL_JoystickGetDeviceInstanceID");
		resolve(sdl2Open, "SDL_GameControllerOpen");
	}
	if (!ok) return false;

	sdlSetHint("SDL_JOYSTICK_ALLOW_BACKGROUND_EVENTS", "1");
	sdlSetHint("SDL_NO_SIGNAL_HANDLERS", "1");

	// match SDL3: South/East by position
	if (!sdl3)
	{
		sdlSetHint("SDL_GAMECONTROLLER_USE_BUTTON_LABELS", "0");
	}

	ready = sdl3 ? sdlInit(InitGamepad) : sdl2Init(InitGamepad) == 0; // SDL2: 0 = success
	return ready;
}

void Gamepad::poll()
{
	sdlPumpEvents();
	sdlFlushEvents(0, 0xFFFF); // state is polled, events are not used

	// hotplug
	int count = 0;
	quint32 *ids = sdlGetGamepads(&count);
	QSet<quint32> present;
	for (int i = 0; ids && i < count; ++i)
	{
		present << ids[i];
		if (pads.contains(ids[i])) continue;
		if (void *pad = sdlOpenGamepad(ids[i])) pads.insert(ids[i], pad);
	}
	sdlFree(ids);
	for (auto i = pads.begin(); i != pads.end();)
	{
		if (present.contains(i.key())) { ++i; continue; }
		sdlCloseGamepad(i.value());
		i = pads.erase(i);
	}

	bool down[ActionCount] = {};
	int stick = 0;
	for (void *pad : std::as_const(pads))
	{
		auto button = [&](Action a, int b) { down[a] = down[a] || sdlGetButton(pad, b); };
		auto trigger = [&](Action a, int axis)
		{
			down[a] = down[a] || sdlGetAxis(pad, axis) > (held[a] ? TriggerRelease : TriggerPress);
		};

		button(Up, DpadUp);
		button(Down, DpadDown);
		button(Left, DpadLeft);
		button(Right, DpadRight);
		button(Accept, South);
		button(Cancel, East);
		button(FocusNext, West);
		button(Logs, Back);
		button(Menu, Start);
		trigger(PrevTab, LeftTrigger);
		trigger(NextTab, RightTrigger);
		button(OpenMenu, Guide);

		if (const int y = sdlGetAxis(pad, RightStickY); qAbs(y) > qAbs(stick))
		{
			stick = y;
		}
	}

	// ignore input while another application has focus
	const bool active = QGuiApplication::applicationState() == Qt::ApplicationActive
		&& QGuiApplication::focusWindow();
	const qint64 now = QDateTime::currentMSecsSinceEpoch();

	if (active && qAbs(stick) > StickDeadZone) scroll(stick);

	for (int a = 0; a < ActionCount; ++a)
	{
		const bool pressed = down[a] && !held[a];
		const bool repeat = down[a] && held[a] && a <= Right && now >= repeatAt[a];
		held[a] = down[a];
		if (!pressed && !repeat) continue;
		repeatAt[a] = now + (pressed ? RepeatDelay : RepeatInterval);
		if (!active) continue;

		// queued: an action may open a menu or dialog with its own event loop.
		// this timer would not fire again until it returned.
		QMetaObject::invokeMethod(this, [this, a] { handle(Action(a)); }, Qt::QueuedConnection);
	}
}

void Gamepad::handle(Action action)
{
	// focus the game list at startup
	if (!QApplication::activePopupWidget() && QApplication::activeWindow() == window
		&& !QApplication::focusWidget())
	{
		focusGames();
	}

	switch (action)
	{
	case Up: navigate(Qt::Key_Up); break;
	case Down: navigate(Qt::Key_Down); break;
	case Left: navigate(Qt::Key_Left); break;
	case Right: navigate(Qt::Key_Right); break;
	case Accept: accept(); break;
	case Cancel: cancel(); break;
	case Logs:
		if (!QApplication::activePopupWidget() && !QApplication::activeModalWidget())
		{
			showLogs();
		}
		break;
	case Menu: contextMenu(); break;
	case PrevTab: switchTab(-1); break;
	case NextTab: switchTab(1); break;
	case OpenMenu: openMenuBar(); break;
	case FocusNext: focusNext(); break;
	case ActionCount: break;
	}
}

// arrows
void Gamepad::navigate(int key)
{
	QPointer<QWidget> w = QApplication::focusWidget();
	if (QApplication::activePopupWidget() || !w || w->window() == window) return sendKey(key);

	const bool vertical = key == Qt::Key_Up || key == Qt::Key_Down;
	const bool forward = key == Qt::Key_Down || key == Qt::Key_Right;

	if (qobject_cast<QAbstractButton *>(w)) return moveFocus(forward);
	if (vertical && (qobject_cast<QLineEdit *>(w) || qobject_cast<QComboBox *>(w)
		|| qobject_cast<QTabBar *>(w)))
	{
		return moveFocus(forward);
	}

	// lists and text areas: leave them once the arrow no longer moves anything
	if (auto *view = qobject_cast<QAbstractItemView *>(w.data()); view && vertical)
	{
		const QPersistentModelIndex before = view->currentIndex();
		sendKey(key);
		if (w && before == view->currentIndex()) moveFocus(forward);
		return;
	}
	if (auto *edit = qobject_cast<QPlainTextEdit *>(w.data()); edit && vertical)
	{
		const int before = edit->textCursor().position();
		sendKey(key);
		if (w && before == edit->textCursor().position()) moveFocus(forward);
		return;
	}
	sendKey(key);
}

// Tab to the next widget
void Gamepad::focusNext()
{
	QWidget *w = QApplication::focusWidget();
	if (!QApplication::activePopupWidget())
	{
		// tables use Tab to move between cells
		if (QPointer<QAbstractItemView> view = qobject_cast<QAbstractItemView *>(w))
		{
			const bool tabbed = view->tabKeyNavigation();
			view->setTabKeyNavigation(false);
			moveFocus(true);
			if (view) view->setTabKeyNavigation(tabbed);
			return;
		}

		// editable text areas type a tab character,  Ctrl+Tab leaves them
		auto *plain = qobject_cast<QPlainTextEdit *>(w);
		auto *rich = qobject_cast<QTextEdit *>(w);
		if ((plain && !plain->isReadOnly()) || (rich && !rich->isReadOnly()))
		{
			return sendKey(Qt::Key_Tab, Qt::ControlModifier);
		}
	}
	moveFocus(true);
}

void Gamepad::accept()
{
	QWidget *w = QApplication::focusWidget();
	if (!QApplication::activePopupWidget() && w)
	{
		if (auto *b = qobject_cast<QPushButton *>(w); b && b->menu()) return b->showMenu();
		if (auto *b = qobject_cast<QAbstractButton *>(w)) return b->click();
		if (auto *c = qobject_cast<QComboBox *>(w)) return c->showPopup();
		if (auto *v = qobject_cast<QAbstractItemView *>(w);
			v && v->currentIndex().data(Qt::CheckStateRole).isValid())
		{
			return sendKey(Qt::Key_Space, Qt::NoModifier, " ");
		}
	}
	sendKey(Qt::Key_Return, Qt::NoModifier, "\r");
}

// same as the keyboard Menu key
void Gamepad::contextMenu()
{
	if (QApplication::activePopupWidget()) return sendKey(Qt::Key_Escape);

	QWidget *w = QApplication::focusWidget();
	if (!w) return;
	QWidget *target = w;
	QPoint pos = w->rect().center();

	if (auto *v = qobject_cast<QAbstractItemView *>(w))
	{
		target = v->viewport();
		pos = target->rect().center();
		if (const QModelIndex i = v->currentIndex(); i.isValid())
		{
			v->scrollTo(i);
			pos = v->visualRect(i).center();
		}
	}

	QContextMenuEvent event(QContextMenuEvent::Keyboard, pos, target->mapToGlobal(pos));
	QCoreApplication::sendEvent(target, &event);
}

void Gamepad::switchTab(int delta)
{
	if (QApplication::activePopupWidget()) return;
	QWidget *active = QApplication::activeWindow();
	if (!active) return;

	if (active == window)
	{
		if (const int n = platforms->count())
		{
			platforms->setCurrentRow((platforms->currentRow() + delta + n) % n);
			focusGames();
		}
		return;
	}

	auto *tabs = active->findChild<QTabWidget *>();
	if (!tabs || !tabs->count()) return;
	tabs->setCurrentIndex((tabs->currentIndex() + delta + tabs->count()) % tabs->count());

	QWidget *page = tabs->currentWidget();
	QList<QWidget *> candidates{page};
	candidates += page->findChildren<QWidget *>();
	for (QWidget *c : std::as_const(candidates))
	{
		if ((c->focusPolicy() & Qt::TabFocus) && c->isEnabled() && c->isVisibleTo(page))
		{
			c->setFocus(Qt::TabFocusReason);
			break;
		}
	}
}

void Gamepad::cancel()
{
	const QAction *current = window->menuBar()->activeAction();
	QWidget *popup = QApplication::activePopupWidget();
	if (current && (!popup || popup == current->menu())) return closeMenuBar();
	sendKey(Qt::Key_Escape);
}

void Gamepad::closeMenuBar()
{
	while (QWidget *popup = QApplication::activePopupWidget())
	{
		if (!popup->close()) return;
	}
	window->menuBar()->setActiveAction(nullptr);
	sendKey(Qt::Key_Escape);
	focusGames();
}

// focus the menubar
void Gamepad::openMenuBar()
{
	QMenuBar *bar = window->menuBar();

	if (bar->activeAction()) return closeMenuBar();

	if (QApplication::activePopupWidget() || QApplication::activeWindow() != window
		|| bar->actions().isEmpty())
	{
		return;
	}
	bar->setVisible(true);
	window->layout()->activate(); // place the bar before the menu pops up under it
	bar->setActiveAction(bar->actions().first());

	if (QApplication::activePopupWidget())
	{
		sendKey(Qt::Key_Down);
	}
}

// scroll with the right stick
void Gamepad::scroll(int axis)
{
	QWidget *root = QApplication::activePopupWidget();
	if (!root) root = QApplication::activeModalWidget();
	if (!root) root = QApplication::activeWindow();
	if (!root) return;

	auto scrollable = [](QAbstractScrollArea *a)
	{
		return a && a->isVisible() && a->verticalScrollBar()->maximum() > a->verticalScrollBar()->minimum();
	};

	QList<QAbstractScrollArea *> areas = root->findChildren<QAbstractScrollArea *>();

	if (auto *self = qobject_cast<QAbstractScrollArea *>(root))
	{
		areas << self;
	}

	QAbstractScrollArea *text = nullptr, *largest = nullptr;
	auto size = [](QWidget *w) { return w->width() * w->height(); };
	for (auto *a : std::as_const(areas))
	{
		if (!scrollable(a) || a->window() != root->window()) continue;
		if (!largest || size(a) > size(largest)) largest = a;

		auto *plain = qobject_cast<QPlainTextEdit *>(a);
		auto *rich = qobject_cast<QTextEdit *>(a);
		const bool readOnly = (plain && plain->isReadOnly()) || (rich && rich->isReadOnly());
		if (readOnly && (!text || size(a) > size(text))) text = a;
	}

	QAbstractScrollArea *target = text;
	for (QWidget *w = QApplication::focusWidget(); w && !target; w = w->parentWidget())
	{
		if (auto *a = qobject_cast<QAbstractScrollArea *>(w); scrollable(a)) target = a;
	}
	if (!target) target = largest;
	if (!target) return;

	const double tilt = double(qAbs(axis) - StickDeadZone) / (32767 - StickDeadZone);
	const int delta = qMax(1, qRound(tilt * tilt * ScrollSpeed * 120 * timer.interval() / 1000.0));

	QScrollBar *bar = target->verticalScrollBar();
	QWheelEvent wheel({}, bar->mapToGlobal(QPointF()), {}, QPoint(0, axis > 0 ? -delta : delta),
		Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
	QCoreApplication::sendEvent(bar, &wheel);
}

void Gamepad::focusGames()
{
	QWidget *current = views->currentWidget();
	if (!current) return;

	if (auto *view = qobject_cast<QAbstractItemView *>(current))
	{
		if (!view->currentIndex().isValid() && view->model()->rowCount())
		{
			view->setCurrentIndex(view->model()->index(0, 0));
		}
		view->setFocus(Qt::OtherFocusReason);
	}
	else if (auto *button = current->findChild<QPushButton *>()) // empty library
	{
		button->setFocus(Qt::OtherFocusReason);
	}
}
