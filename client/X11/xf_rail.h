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

#ifndef FREERDP_CLIENT_X11_RAIL_H
#define FREERDP_CLIENT_X11_RAIL_H

#include <freerdp/client/rail.h>

#include <X11/X.h>
#include <X11/Xlib.h>

#include "../rail/rail_window.h"
#include "xf_types.h"

enum xf_localmove_state
{
	LMS_NOT_ACTIVE,
	LMS_STARTING,
	LMS_ACTIVE,
	LMS_TERMINATING
};

struct xf_localmove
{
	int root_x;
	int root_y;
	int window_x;
	int window_y;
	enum xf_localmove_state state;
	int direction;
};
typedef struct xf_localmove xfLocalMove;

struct xf_app_window
{
	railWindow rail; /* what the server says about the window, has to be the first member */
	xfContext* xfc;

	int x;
	int y;
	int width;
	int height;
	UINT32 localWindowOffsetCorrX;
	UINT32 localWindowOffsetCorrY;

	GC gc;
	int shmid;
	Window handle;
	Window* xfwin;
	BOOL fullscreen;
	BOOL decorations;
	BOOL is_mapped;
	BOOL is_transient;
	BOOL override_redirect;
	xfLocalMove local_move;
	BOOL maxVert;
	BOOL maxHorz;
	BOOL minimized;
	BOOL rail_ignore_configure;
	BOOL rail_fullscreen_normalizing;
	/* Surface updates were skipped while the X window was unmapped, the next
	 * paint has to cover the whole window. */
	BOOL surfaceStale;

	Pixmap pixmap;
	UINT32 pixmapWidth;
	UINT32 pixmapHeight;
	XImage* image;
};
typedef struct xf_app_window xfAppWindow;
/* RemoteApp logic of all clients with X11 as its windowing system, see xf_rail.cpp */
typedef struct xf_rail xfRail;

#ifdef __cplusplus
extern "C"
{
#endif

WINPR_ATTR_NODISCARD
BOOL xf_rail_paint(xfContext* xfc, const RECTANGLE_16* rect);

BOOL xf_rail_paint_surface(xfContext* xfc, UINT64 windowId, const RECTANGLE_16* rect,
                           BOOL haveX11Lock, BOOL haveWindowLock);

WINPR_ATTR_NODISCARD
BOOL xf_rail_send_client_system_command(xfContext* xfc, UINT64 windowId, UINT16 command);

WINPR_ATTR_NODISCARD
BOOL xf_rail_schedule_workarea(xfContext* xfc);

BOOL xf_rail_adjust_position(xfContext* xfc, xfAppWindow* appWindow);

BOOL xf_rail_end_local_move(xfContext* xfc, xfAppWindow* appWindow);

WINPR_ATTR_NODISCARD
BOOL xf_rail_disable_remoteapp_mode(xfContext* xfc);

#define xf_rail_return_window(window, alreadyLocked, keepX11Lock)                           \
	xf_rail_return_windowFrom((window), (alreadyLocked), (keepX11Lock), __FILE__, __func__, \
	                          __LINE__)
void xf_rail_return_windowFrom(xfAppWindow* window, BOOL alreadyLocked, BOOL keepX11Lock,
                               const char* file, const char* fkt, size_t line);

#define xf_rail_get_window(xfc, id, alreadyLocked, haveX11Lock)                             \
	xf_rail_get_windowFrom((xfc), (id), (alreadyLocked), (haveX11Lock), __FILE__, __func__, \
	                       __LINE__)

WINPR_ATTR_MALLOC(xf_rail_return_windowFrom, 1)
xfAppWindow* xf_rail_get_windowFrom(xfContext* xfc, UINT64 id, BOOL alreadyLocked, BOOL haveX11Lock,
                                    const char* file, const char* fkt, size_t line);

int xf_rail_init(xfContext* xfc, RailClientContext* rail);

int xf_rail_uninit(xfContext* xfc, RailClientContext* rail);

#ifdef __cplusplus
}
#endif

#endif /* FREERDP_CLIENT_X11_RAIL_H */
