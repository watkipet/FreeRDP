/**
 * FreeRDP: A Remote Desktop Protocol Implementation
 * X11 RAIL
 *
 * Copyright 2011 Marc-Andre Moreau <marcandre.moreau@gmail.com>
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#include <freerdp/config.h>

#include <new>
#include <vector>

#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/Xresource.h>

#include <winpr/cast.h>
#include <winpr/assert.h>
#include <winpr/wlog.h>
#include <winpr/collections.h>

#include <freerdp/client/rail.h>
#include <freerdp/log.h>

#include "../rail/RailController.hpp"

#include "xf_window.h"
#include "xf_rail.h"
#include "xf_utils.h"
#include "xfreerdp.h"

WINPR_ATTR_NODISCARD
static BOOL xf_rail_enable_remoteapp_mode(xfContext* xfc)
{
	WINPR_ASSERT(xfc);

	/* The channel threads (e.g. RDPGFX) use the windows replaced here.
	 * Keep the lock order of BeginPaint/EndPaint: update lock first, X11 lock second */
	rdp_update_lock(xfc->common.context.update);
	xf_lock_x11(xfc);
	if (!xfc->remote_app)
	{
		rdpGdi* gdi = xfc->common.context.gdi;
		WINPR_ASSERT(gdi);

		const BOOL old = gdi->suppressOutput;
		gdi->suppressOutput = TRUE;
		xfc->remote_app = TRUE;
		xfc->drawable = xf_CreateDummyWindow(xfc);
		xf_DestroyDesktopWindow(xfc, xfc->window);
		xfc->window = nullptr;

		gdi->suppressOutput = old;
	}
	xf_unlock_x11(xfc);
	rdp_update_unlock(xfc->common.context.update);
	return TRUE;
}

BOOL xf_rail_disable_remoteapp_mode(xfContext* xfc)
{
	WINPR_ASSERT(xfc);

	/* Also called outside of BeginPaint/EndPaint (logon error info): the window, image, GCs
	 * and pixmaps replaced here are used by DesktopResize and EndPaint on the channel threads.
	 * Keep the lock order of BeginPaint/EndPaint: update lock first, X11 lock second */
	rdp_update_lock(xfc->common.context.update);
	xf_lock_x11(xfc);
	if (xfc->remote_app)
	{
		rdpGdi* gdi = xfc->common.context.gdi;
		WINPR_ASSERT(gdi);

		const BOOL old = gdi->suppressOutput;
		gdi->suppressOutput = TRUE;

		xfc->remote_app = FALSE;
		xf_DestroyDummyWindow(xfc, xfc->drawable);
		xf_destroy_window(xfc);
		xf_create_window(xfc);
		xf_create_image(xfc);

		gdi->suppressOutput = old;
	}
	xf_unlock_x11(xfc);
	rdp_update_unlock(xfc->common.context.update);
	return TRUE;
}

WINPR_ATTR_NODISCARD
static BOOL xf_rail_select_workarea_events(xfContext* xfc)
{
	WINPR_ASSERT(xfc);

	XWindowAttributes attributes = {};
	const Window root = DefaultRootWindow(xfc->display);
	const int rc = LogDynAndXGetWindowAttributes(xfc->log, xfc->display, root, &attributes);
	if (rc != 1)
		return FALSE;

	LogDynAndXSelectInput(xfc->log, xfc->display, root,
	                      attributes.your_event_mask | PropertyChangeMask);
	return TRUE;
}

WINPR_ATTR_NODISCARD
static BOOL xf_rail_get_workarea(xfContext* xfc, xfWorkArea* workArea)
{
	WINPR_ASSERT(xfc);
	WINPR_ASSERT(workArea);

	/* xf_GetWorkArea overwrites xfc->workArea; restore it (RAIL keeps it full). */
	const xfWorkArea saved = xfc->workArea;
	const BOOL rc = xf_GetWorkArea(xfc);
	*workArea = xfc->workArea;
	xfc->workArea = saved;
	return rc;
}

/** Shows remote windows as X11 windows. */
class X11RailWindowSystem : public RailWindowSystem
{
  public:
	explicit X11RailWindowSystem(xfContext* xfc) : _xfc(xfc)
	{
	}

	railWindow* acquireWindow(UINT64 id) override
	{
		return state(xf_rail_get_window(_xfc, id, FALSE, FALSE));
	}

	railWindow* createWindow(UINT64 id, const railRect& rect) override;

	void releaseWindow(railWindow& window) override
	{
		xf_rail_return_window(&app(window), FALSE, FALSE);
	}

	bool deleteWindow(UINT64 id) override
	{
		xf_AppWindowsLock(_xfc, FALSE);
		const BOOL res = _xfc->railWindows && HashTable_Remove(_xfc->railWindows, &id);
		xf_AppWindowsUnlock(_xfc, FALSE);
		return res;
	}

	bool openWindow(railWindow& window, bool hidden) override
	{
		return xf_AppWindowInit(_xfc, &app(window), hidden);
	}

	bool moveWindow(railWindow& window, const railRect& rect) override
	{
		/* Leave maximized windows to the WM, which honors the work area. */
		if ((window.dwStyle & WS_MAXIMIZE) != 0)
			return updateArea(window, { 0, 0, rect.width, rect.height });
		return xf_MoveWindow(_xfc, &app(window), rect.x, rect.y, rect.width, rect.height);
	}

	bool updateArea(railWindow& window, const railRect& area) override
	{
		return xf_UpdateWindowArea(_xfc, &app(window), area.x, area.y, area.width, area.height);
	}

	bool showWindow(railWindow& window, BYTE showState) override
	{
		return xf_ShowWindow(_xfc, &app(window), showState);
	}

	void redrawWindow(UINT64 id, UINT32 surfaceId) override
	{
		xf_AppWindowRepaintFromSurface(_xfc, id, surfaceId, FALSE, FALSE);
	}

	[[nodiscard]] railRect localRect(const railWindow& window) const override
	{
		const auto& appWindow = reinterpret_cast<const xfAppWindow&>(window);
		return { appWindow.x, appWindow.y, appWindow.width, appWindow.height };
	}

	void updateTitle(railWindow& window) override
	{
		if (window.title)
			xf_SetWindowText(_xfc, &app(window), window.title);
	}

	void updateStyle(railWindow& window) override
	{
		xf_SetWindowStyle(_xfc, &app(window), window.dwStyle, window.dwExStyle);
	}

	void updateSizeLimits(railWindow& window) override
	{
		xf_UpdateWindowSizeHints(_xfc, &app(window));
	}

	void updateVisibleRegion(railWindow& window, INT32 offsetX, INT32 offsetY) override
	{
		xf_SetWindowVisibilityRects(_xfc, &app(window), offsetX, offsetY, window.visibilityRects,
		                            window.numVisibilityRects);
	}

	void clearVisibleRegion(railWindow& window) override
	{
		xf_ClearWindowVisibilityRects(_xfc, &app(window));
	}

	void confirmMaximized(railWindow& window) override
	{
		xf_SendClientEvent(_xfc, app(window).handle, _xfc->NET_WM_STATE, 4, NET_WM_STATE_ADD,
		                   _xfc->NET_WM_STATE_MAXIMIZED_VERT, _xfc->NET_WM_STATE_MAXIMIZED_HORZ, 0,
		                   0);
	}

	void setIcon(railWindow& window, const RailIcon& icon, bool isNew) override;
	void beginLocalMove(railWindow& window, UINT16 type, INT32 x, INT32 y) override;

	void endLocalMove(railWindow& window) override
	{
		xf_EndLocalMoveSize(_xfc, &app(window));
	}

	bool enterRemoteAppMode() override
	{
		return xf_rail_enable_remoteapp_mode(_xfc) && xf_rail_select_workarea_events(_xfc);
	}

	bool leaveRemoteAppMode() override
	{
		return xf_rail_disable_remoteapp_mode(_xfc);
	}

	bool workArea(railRect& area) override
	{
		xfWorkArea current = {};
		if (!_xfc->remote_app || !xf_rail_get_workarea(_xfc, &current))
			return false;
		area = { current.x, current.y, WINPR_ASSERTING_INT_CAST(INT32, current.width),
			     WINPR_ASSERTING_INT_CAST(INT32, current.height) };
		return true;
	}

  private:
	/* rail is the first member of xfAppWindow */
	static xfAppWindow& app(railWindow& window)
	{
		return reinterpret_cast<xfAppWindow&>(window);
	}
	static railWindow* state(xfAppWindow* window)
	{
		return window ? &window->rail : nullptr;
	}

	xfContext* _xfc;
};

struct xf_rail
{
	xf_rail(xfContext* xfc, RailClientContext* rail)
	    : windowSystem(xfc), controller(&xfc->common.context, rail, windowSystem)
	{
	}

	X11RailWindowSystem windowSystem;
	RailController controller;
};

static void rail_window_free(void* value)
{
	auto* appWindow = static_cast<xfAppWindow*>(value);
	if (appWindow)
		xf_DestroyWindow(appWindow->xfc, appWindow);
}

railWindow* X11RailWindowSystem::createWindow(UINT64 id, const railRect& rect)
{
	auto* appWindow = static_cast<xfAppWindow*>(calloc(1, sizeof(xfAppWindow)));
	if (!appWindow)
		return nullptr;

	appWindow->xfc = _xfc;
	appWindow->rail.windowId = id;
	appWindow->rail.surfaceId = UINT32_MAX;
	appWindow->x = rect.x;
	appWindow->y = rect.y;
	appWindow->width = rect.width;
	appWindow->height = rect.height;

	xf_AppWindowsLock(_xfc, FALSE);
	if (xf_AppWindowCreate(_xfc, appWindow) &&
	    HashTable_Insert(_xfc->railWindows, &appWindow->rail.windowId, appWindow))
		return state(appWindow);

	rail_window_free(appWindow);
	xf_AppWindowsUnlock(_xfc, FALSE);
	return nullptr;
}

/*
 * _NET_WM_ICON format is defined as "array of CARDINAL" values which for
 * Xlib must be represented with an array of C's "long" values. Note that
 * "long" != "INT32" on 64-bit systems. Therefore we can't simply cast
 * the bitmap data as (unsigned char*), we have to copy all the pixels.
 *
 * The first two values are width and height followed by actual color data
 * in ARGB format (e.g., 0xFFFF0000L is opaque red), pixels are in normal,
 * left-to-right top-down order.
 */
void X11RailWindowSystem::setIcon(railWindow& window, const RailIcon& icon, bool isNew)
{
	std::vector<long> cardinals = { static_cast<long>(icon.width), static_cast<long>(icon.height) };
	cardinals.reserve(2 + icon.bgra.size() / 4);
	for (size_t i = 0; i + 3 < icon.bgra.size(); i += 4)
	{
		const BYTE* pixel = &icon.bgra[i];
		cardinals.push_back(static_cast<long>((static_cast<unsigned long>(pixel[3]) << 24) |
		                                      (static_cast<unsigned long>(pixel[2]) << 16) |
		                                      (static_cast<unsigned long>(pixel[1]) << 8) |
		                                      pixel[0]));
	}

	LogDynAndXChangeProperty(_xfc->log, _xfc->display, app(window).handle, _xfc->NET_WM_ICON,
	                         XA_CARDINAL, 32, isNew ? PropModeReplace : PropModeAppend,
	                         reinterpret_cast<const unsigned char*>(cardinals.data()),
	                         WINPR_ASSERTING_INT_CAST(int, cardinals.size()));
	LogDynAndXFlush(_xfc->log, _xfc->display);
}

void X11RailWindowSystem::beginLocalMove(railWindow& window, UINT16 type, INT32 x, INT32 y)
{
	xfAppWindow& appWindow = app(window);
	int rootX = x;
	int rootY = y;
	int direction = NET_WM_MOVERESIZE_SIZE_TOPLEFT;

	switch (type)
	{
		case RAIL_WMSZ_LEFT:
			direction = NET_WM_MOVERESIZE_SIZE_LEFT;
			break;
		case RAIL_WMSZ_RIGHT:
			direction = NET_WM_MOVERESIZE_SIZE_RIGHT;
			break;
		case RAIL_WMSZ_TOP:
			direction = NET_WM_MOVERESIZE_SIZE_TOP;
			break;
		case RAIL_WMSZ_TOPLEFT:
			direction = NET_WM_MOVERESIZE_SIZE_TOPLEFT;
			break;
		case RAIL_WMSZ_TOPRIGHT:
			direction = NET_WM_MOVERESIZE_SIZE_TOPRIGHT;
			break;
		case RAIL_WMSZ_BOTTOM:
			direction = NET_WM_MOVERESIZE_SIZE_BOTTOM;
			break;
		case RAIL_WMSZ_BOTTOMLEFT:
			direction = NET_WM_MOVERESIZE_SIZE_BOTTOMLEFT;
			break;
		case RAIL_WMSZ_BOTTOMRIGHT:
			direction = NET_WM_MOVERESIZE_SIZE_BOTTOMRIGHT;
			break;
		case RAIL_WMSZ_MOVE:
		{
			Window child = 0;
			direction = NET_WM_MOVERESIZE_MOVE;
			XTranslateCoordinates(_xfc->display, appWindow.handle, RootWindowOfScreen(_xfc->screen),
			                      x, y, &rootX, &rootY, &child);
			break;
		}
		case RAIL_WMSZ_KEYMOVE:
			/* FIXME: local keyboard moves not working */
			direction = NET_WM_MOVERESIZE_MOVE_KEYBOARD;
			break;
		case RAIL_WMSZ_KEYSIZE:
			/* FIXME: local keyboard moves not working */
			direction = NET_WM_MOVERESIZE_SIZE_KEYBOARD;
			break;
		default:
			break;
	}
	xf_StartLocalMoveSize(_xfc, &appWindow, direction, rootX, rootY);
}

/* --- used by the event handling and the painting of the X11 client ---------------------------- */

BOOL xf_rail_schedule_workarea(xfContext* xfc)
{
	WINPR_ASSERT(xfc);
	return !xfc->railClient || xfc->railClient->controller.reportWorkArea();
}

BOOL xf_rail_send_client_system_command(xfContext* xfc, UINT64 windowId, UINT16 command)
{
	WINPR_ASSERT(xfc);
	return xfc->railClient && xfc->railClient->controller.systemCommand(windowId, command);
}

/**
 * The position of the X window can become out of sync with the RDP window
 * if the X window is moved locally by the window manager.  In this event
 * send an update to the RDP server informing it of the new window position
 * and size.
 */
BOOL xf_rail_adjust_position(xfContext* xfc, xfAppWindow* appWindow)
{
	WINPR_ASSERT(xfc);
	WINPR_ASSERT(appWindow);

	if (!appWindow->is_mapped || appWindow->local_move.state != LMS_NOT_ACTIVE)
		return FALSE;

	/* Only the server places override-redirect windows. */
	if (appWindow->override_redirect)
		return TRUE;

	return xfc->railClient && xfc->railClient->controller.reportRect(appWindow->rail);
}

BOOL xf_rail_end_local_move(xfContext* xfc, xfAppWindow* appWindow)
{
	WINPR_ASSERT(xfc);
	WINPR_ASSERT(appWindow);

	int x = 0;
	int y = 0;
	int childX = 0;
	int childY = 0;
	unsigned int mask = 0;
	Window root = 0;
	Window child = 0;
	XQueryPointer(xfc->display, appWindow->handle, &root, &child, &x, &y, &childX, &childY, &mask);

	UINT16 type = RAIL_WMSZ_MOVE;
	if (appWindow->local_move.direction == NET_WM_MOVERESIZE_MOVE_KEYBOARD)
		type = RAIL_WMSZ_KEYMOVE;
	else if (appWindow->local_move.direction == NET_WM_MOVERESIZE_SIZE_KEYBOARD)
		type = RAIL_WMSZ_KEYSIZE;

	if (!xfc->railClient ||
	    !xfc->railClient->controller.finishLocalMove(appWindow->rail, type, x, y))
		return FALSE;
	appWindow->local_move.state = LMS_TERMINATING;
	return TRUE;
}

BOOL xf_rail_paint_surface(xfContext* xfc, UINT64 windowId, const RECTANGLE_16* rect,
                           BOOL haveX11Lock, BOOL haveWindowLock)
{
	WINPR_ASSERT(xfc);
	WINPR_ASSERT(rect);

	xfAppWindow* appWindow = xf_rail_get_window(xfc, windowId, haveWindowLock, haveX11Lock);
	if (!appWindow)
		return FALSE;

	const UINT32 surfaceId = appWindow->rail.surfaceId;
	const bool redraw =
	    xfc->railClient && xfc->railClient->controller.paintAcquired(appWindow->rail, *rect);
	xf_rail_return_window(appWindow, haveWindowLock, haveX11Lock);
	if (redraw)
		xf_AppWindowRepaintFromSurface(xfc, windowId, surfaceId, haveWindowLock, haveX11Lock);
	return TRUE;
}

typedef struct
{
	xfContext* xfc;
	const RECTANGLE_16* rect;
} rail_paint_fn_arg_t;

WINPR_ATTR_NODISCARD
static BOOL rail_paint_fn(const void* pvkey, WINPR_ATTR_UNUSED void* value, void* pvarg)
{
	auto* arg = static_cast<rail_paint_fn_arg_t*>(pvarg);
	WINPR_ASSERT(pvkey);
	WINPR_ASSERT(arg);

	const UINT64 key = *static_cast<const UINT64*>(pvkey);
	return xf_rail_paint_surface(arg->xfc, key, arg->rect, TRUE, TRUE);
}

BOOL xf_rail_paint(xfContext* xfc, const RECTANGLE_16* rect)
{
	WINPR_ASSERT(xfc);
	WINPR_ASSERT(rect);

	rail_paint_fn_arg_t arg = { xfc, rect };
	BOOL rc = FALSE;
	xf_AppWindowsLock(xfc, TRUE);
	if (xfc->railWindows)
		rc = HashTable_Foreach(xfc->railWindows, rail_paint_fn, &arg);
	xf_AppWindowsUnlock(xfc, TRUE);
	return rc;
}

/* --- setup ------------------------------------------------------------------------------------ */

WINPR_ATTR_NODISCARD
static BOOL rail_window_key_equals(const void* key1, const void* key2)
{
	const auto* k1 = static_cast<const UINT64*>(key1);
	const auto* k2 = static_cast<const UINT64*>(key2);

	if (!k1 || !k2)
		return FALSE;

	return *k1 == *k2;
}

WINPR_ATTR_NODISCARD
static UINT32 rail_window_key_hash(const void* key)
{
	return static_cast<UINT32>(*static_cast<const UINT64*>(key));
}

static RailController* xf_rail_controller(rdpContext* context)
{
	auto* xfc = reinterpret_cast<xfContext*>(context);
	return xfc->railClient ? &xfc->railClient->controller : nullptr;
}

int xf_rail_init(xfContext* xfc, RailClientContext* rail)
{
	if (!xfc || !rail)
		return 0;

	xf_lock_x11(xfc);
	xfc->rail = rail;
	xfc->railClient = new (std::nothrow) xf_rail(xfc, rail);
	xfc->railWindowContext = XUniqueContext();
	xfc->railWindows = HashTable_New(TRUE);

	const bool ok = xfc->railClient && xfc->railWindows &&
	                HashTable_SetHashFunction(xfc->railWindows, rail_window_key_hash);
	if (ok)
	{
		HashTable_KeyObject(xfc->railWindows)->fnObjectEquals = rail_window_key_equals;
		HashTable_ValueObject(xfc->railWindows)->fnObjectFree = rail_window_free;
		RailController::registerOrders<xf_rail_controller>(xfc->common.context.update);
	}
	xf_unlock_x11(xfc);

	if (!ok)
		xf_rail_uninit(xfc, rail);
	return ok ? 1 : 0;
}

int xf_rail_uninit(xfContext* xfc, RailClientContext* rail)
{
	WINPR_UNUSED(rail);

	xf_lock_x11(xfc);
	delete xfc->railClient;
	xfc->railClient = nullptr;
	xfc->rail = nullptr;

	if (xfc->railWindows)
	{
		HashTable_Free(xfc->railWindows);
		xfc->railWindows = nullptr;
	}
	xf_unlock_x11(xfc);

	return 1;
}

void xf_rail_return_windowFrom(xfAppWindow* window, BOOL alreadyLocked, BOOL keepX11Lock,
                               const char* file, const char* fkt, size_t line)
{
	if (!window)
		return;

	if (alreadyLocked)
		return;

	xfAppWindowsUnlockFrom(window->xfc, keepX11Lock, file, fkt, line);
}
