/* FreeRDP: Licensed under the Apache License, Version 2.0. */
#include <freerdp/config.h>
#include <stdio.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <freerdp/window.h>
#include <winpr/collections.h>
#include "../xfreerdp.h"
#include "../xf_rail.h"
#include "../xf_window.h"

/* Read the resize capability of RemoteApp windows back from a real X server, as a window
 * manager sees it: the normal size hints and the allowed actions. */

#define CHECK(condition)                                                          \
	do                                                                            \
	{                                                                             \
		if (!(condition))                                                         \
		{                                                                         \
			(void)fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition); \
			goto out;                                                             \
		}                                                                         \
	} while (0)

static BOOL size_limits(Display* display, Window window, BOOL* limited, int* minWidth,
                        int* minHeight, int* maxWidth, int* maxHeight)
{
	XSizeHints hints = WINPR_C_ARRAY_INIT;
	long supplied = 0;
	*limited = FALSE;
	if (!XGetWMNormalHints(display, window, &hints, &supplied))
		return TRUE;
	if ((hints.flags & (PMinSize | PMaxSize)) != (PMinSize | PMaxSize))
		return (hints.flags & (PMinSize | PMaxSize)) == 0;
	*limited = TRUE;
	*minWidth = hints.min_width;
	*minHeight = hints.min_height;
	*maxWidth = hints.max_width;
	*maxHeight = hints.max_height;
	return TRUE;
}

static BOOL fixed_at(Display* display, Window window, int width, int height)
{
	BOOL limited = FALSE;
	int minWidth = 0;
	int minHeight = 0;
	int maxWidth = 0;
	int maxHeight = 0;
	return size_limits(display, window, &limited, &minWidth, &minHeight, &maxWidth, &maxHeight) &&
	       limited && (minWidth == width) && (maxWidth == width) && (minHeight == height) &&
	       (maxHeight == height);
}

static BOOL unlimited(Display* display, Window window)
{
	BOOL limited = TRUE;
	int unused = 0;
	return size_limits(display, window, &limited, &unused, &unused, &unused, &unused) && !limited;
}

static BOOL resize_allowed(xfContext* xfc, Window window)
{
	Atom type = None;
	int format = 0;
	unsigned long count = 0;
	unsigned long remaining = 0;
	unsigned char* data = nullptr;
	BOOL allowed = FALSE;
	if (XGetWindowProperty(xfc->display, window, xfc->NET_WM_ALLOWED_ACTIONS, 0, 32, False, XA_ATOM,
	                       &type, &format, &count, &remaining, &data) != Success)
		return FALSE;
	const Atom* actions = WINPR_PACKED_ALIGN_CAST(const Atom*, data);
	for (unsigned long i = 0; actions && (i < count); i++)
		allowed |= actions[i] == xfc->NET_WM_ACTION_RESIZE;
	if (data)
		XFree(data);
	return allowed;
}

/* Orders go through the registered RAIL window callback: a server size cached while the window
 * is minimized is published when a show-only order restores it. */
static BOOL show_restore(Display* display)
{
	BOOL result = FALSE;
	BOOL initialized = FALSE;
	xfContext xfc = WINPR_C_ARRAY_INIT;
	xfAppWindow app = WINPR_C_ARRAY_INIT;
	rdpWindowUpdate windows = WINPR_C_ARRAY_INIT;
	rdpUpdate update = { .window = &windows };
	RailClientContext rail = WINPR_C_ARRAY_INIT;
	xfc.display = display;
	xfc.screen = DefaultScreenOfDisplay(display);
	xfc.drawable = DefaultRootWindow(display);
	xfc.depth = DefaultDepth(display, DefaultScreen(display));
	xfc.remote_app = TRUE;
	xfc.UseXThreads = TRUE;
	xfc.log = WLog_Get("com.freerdp.client.x11.test.size-hints");
	xfc.common.context.settings = freerdp_settings_new(0);
	xfc.common.context.update = &update;
	xfc.NET_WM_STATE = XInternAtom(display, "_NET_WM_STATE", False);
	xfc.NET_WM_STATE_MAXIMIZED_HORZ = XInternAtom(display, "_NET_WM_STATE_MAXIMIZED_HORZ", False);
	xfc.NET_WM_STATE_MAXIMIZED_VERT = XInternAtom(display, "_NET_WM_STATE_MAXIMIZED_VERT", False);
	CHECK(xfc.common.context.settings && xf_rail_init(&xfc, &rail));
	initialized = TRUE;
	app.xfc = &xfc;
	app.rail.windowId = 0x40010;
	app.rail.surfaceId = UINT32_MAX;
	app.handle = XCreateSimpleWindow(display, xfc.drawable, 30, 40, 300, 200, 0, 0, 0);
	CHECK(app.handle);
	app.width = 300;
	app.height = 200;
	app.rail.windowWidth = 300;
	app.rail.windowHeight = 200;
	app.rail.shownState = app.rail.showState = WINDOW_SHOW;
	rail_window_update_style(&app.rail, WS_VISIBLE | WS_CAPTION | WS_SYSMENU, 0);
	xf_UpdateWindowSizeHints(&xfc, &app);
	CHECK(fixed_at(display, app.handle, 300, 200));
	/* The window belongs to this test, the table only refers to it. */
	CHECK(HashTable_Insert(xfc.railWindows, &app.rail.windowId, &app));
	HashTable_ValueObject(xfc.railWindows)->fnObjectFree = nullptr;

	WINDOW_ORDER_INFO info = { .windowId = (UINT32)app.rail.windowId,
		                       .fieldFlags = WINDOW_ORDER_FIELD_SHOW };
	WINDOW_STATE_ORDER state = { .showState = WINDOW_SHOW_MINIMIZED };
	CHECK(windows.WindowUpdate(&xfc.common.context, &info, &state));
	CHECK(app.rail.shownState == WINDOW_SHOW_MINIMIZED);
	CHECK(fixed_at(display, app.handle, 300, 200));

	/* The minimized window keeps the hints of its normal size. */
	info.fieldFlags = WINDOW_ORDER_FIELD_WND_SIZE;
	state.windowWidth = 330;
	state.windowHeight = 215;
	CHECK(windows.WindowUpdate(&xfc.common.context, &info, &state));
	CHECK((app.rail.windowWidth == 330) && (app.rail.windowHeight == 215));
	CHECK(fixed_at(display, app.handle, 300, 200));

	info.fieldFlags = WINDOW_ORDER_FIELD_SHOW;
	state.showState = WINDOW_SHOW;
	CHECK(windows.WindowUpdate(&xfc.common.context, &info, &state));
	CHECK(app.rail.shownState == WINDOW_SHOW);
	CHECK(fixed_at(display, app.handle, 330, 215));
	result = TRUE;
out:
	if (initialized)
		xf_rail_uninit(&xfc, &rail);
	if (app.handle)
		XDestroyWindow(display, app.handle);
	freerdp_settings_free(xfc.common.context.settings);
	return result;
}

int main(int argc, char* argv[])
{
	WINPR_UNUSED(argc);
	WINPR_UNUSED(argv);
	int result = 1;
	xfContext xfc = WINPR_C_ARRAY_INIT;
	xfAppWindow app = WINPR_C_ARRAY_INIT;
	xfAppWindow plain = WINPR_C_ARRAY_INIT;
	Display* display = XOpenDisplay(nullptr);
	if (!display)
		return 77;
	xfc.display = display;
	xfc.log = WLog_Get("com.freerdp.client.x11.test.size-hints");
	xfc.NET_WM_ALLOWED_ACTIONS = XInternAtom(display, "_NET_WM_ALLOWED_ACTIONS", False);
	xfc.NET_WM_ACTION_RESIZE = XInternAtom(display, "_NET_WM_ACTION_RESIZE", False);
	xfc.NET_WM_ACTION_MOVE = XInternAtom(display, "_NET_WM_ACTION_MOVE", False);
	const Window root = DefaultRootWindow(display);
	app.handle = XCreateSimpleWindow(display, root, 10, 10, 300, 200, 0, 0, 0);
	plain.handle = XCreateSimpleWindow(display, root, 10, 10, 300, 200, 0, 0, 0);
	CHECK(app.handle && plain.handle);
	app.rail.windowWidth = plain.rail.windowWidth = 300;
	app.rail.windowHeight = plain.rail.windowHeight = 200;

	/* Without a style or RAIL limits nothing is known: publish no limits. */
	CHECK(rail_window_can_resize(&app.rail));
	xf_UpdateWindowSizeHints(&xfc, &app);
	CHECK(unlimited(display, app.handle));

	/* A fixed-size style arriving after creation pins the current server size. */
	rail_window_update_style(&app.rail, WS_VISIBLE | WS_CAPTION | WS_SYSMENU, 0);
	CHECK(!rail_window_can_resize(&app.rail));
	xf_UpdateWindowSizeHints(&xfc, &app);
	xf_SetWindowActions(&xfc, &app);
	CHECK(fixed_at(display, app.handle, 300, 200));
	CHECK(!resize_allowed(&xfc, app.handle));

	/* RAIL min/max ranges do not make a fixed-size window resizable. */
	{
		const RAIL_MINMAXINFO_ORDER range = { .minTrackWidth = 100,
			                                  .minTrackHeight = 80,
			                                  .maxTrackWidth = 1000,
			                                  .maxTrackHeight = 700 };
		rail_window_update_min_max(&app.rail, &range);
	}
	xf_UpdateWindowSizeHints(&xfc, &app);
	CHECK(fixed_at(display, app.handle, 300, 200));

	/* A programmatic server size change moves the pinned size along. */
	app.rail.windowWidth = 320;
	app.rail.windowHeight = 210;
	xf_UpdateWindowSizeHints(&xfc, &app);
	CHECK(fixed_at(display, app.handle, 320, 210));

	/* Updates that strip the frame bits, such as activation changes, keep the capability. */
	rail_window_update_style(&app.rail, 0, 0);
	CHECK(!rail_window_can_resize(&app.rail));
	xf_UpdateWindowSizeHints(&xfc, &app);
	CHECK(fixed_at(display, app.handle, 320, 210));

	/* A minimized window keeps its hints; restoring publishes the current size. */
	rail_window_update_style(&app.rail, WS_VISIBLE | WS_CAPTION | WS_SYSMENU | WS_MINIMIZE, 0);
	app.rail.windowWidth = 160;
	app.rail.windowHeight = 30;
	xf_UpdateWindowSizeHints(&xfc, &app);
	CHECK(fixed_at(display, app.handle, 320, 210));
	rail_window_update_style(&app.rail, WS_VISIBLE | WS_CAPTION | WS_SYSMENU, 0);
	app.rail.windowWidth = 330;
	app.rail.windowHeight = 215;
	xf_UpdateWindowSizeHints(&xfc, &app);
	CHECK(fixed_at(display, app.handle, 330, 215));

	/* A genuine change to a resizable frame publishes the RAIL limits instead. */
	rail_window_update_style(&app.rail, WS_VISIBLE | WS_CAPTION | WS_SYSMENU | WS_SIZEBOX, 0);
	CHECK(rail_window_can_resize(&app.rail));
	xf_UpdateWindowSizeHints(&xfc, &app);
	xf_SetWindowActions(&xfc, &app);
	{
		BOOL limited = FALSE;
		int minWidth = 0;
		int minHeight = 0;
		int maxWidth = 0;
		int maxHeight = 0;
		CHECK(size_limits(display, app.handle, &limited, &minWidth, &minHeight, &maxWidth,
		                  &maxHeight));
		CHECK(limited && (minWidth == 100) && (minHeight == 80) && (maxWidth == 1000) &&
		      (maxHeight == 700));
	}
	CHECK(resize_allowed(&xfc, app.handle));

	/* Stripped updates keep a resizable window resizable as well. */
	rail_window_update_style(&app.rail, 0, 0);
	CHECK(rail_window_can_resize(&app.rail));
	xf_UpdateWindowSizeHints(&xfc, &app);
	xf_SetWindowActions(&xfc, &app);
	CHECK(!fixed_at(display, app.handle, 330, 215));
	CHECK(resize_allowed(&xfc, app.handle));

	/* A resizable window without RAIL limits stays unlimited. */
	rail_window_update_style(&plain.rail, WS_VISIBLE | WS_CAPTION | WS_SIZEBOX, 0);
	xf_UpdateWindowSizeHints(&xfc, &plain);
	CHECK(unlimited(display, plain.handle));

	CHECK(show_restore(display));
	result = 0;
out:
	if (app.handle)
		XDestroyWindow(display, app.handle);
	if (plain.handle)
		XDestroyWindow(display, plain.handle);
	XCloseDisplay(display);
	return result;
}
