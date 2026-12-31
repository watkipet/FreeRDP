/**
 * FreeRDP: A Remote Desktop Protocol Implementation
 * RemoteApp: what the server says about a window, for every client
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

#ifndef FREERDP_CLIENT_RAIL_WINDOW_H
#define FREERDP_CLIENT_RAIL_WINDOW_H

#include <freerdp/rail.h>
#include <freerdp/types.h>
#include <freerdp/window.h>

/* Plain C, so that clients written in C can embed the state in their own window structure. */

#ifdef __cplusplus
extern "C"
{
#endif

	/** The state of one remote window. No windowing system is involved here: the local window that
	 *  shows it belongs to the client. All coordinates are server pixels. */
	typedef struct
	{
		UINT64 windowId;
		UINT32 surfaceId; /**< UINT32_MAX until the server maps a graphics surface */
		UINT32 ownerWindowId;
		char* title;

		UINT32 dwStyle;
		UINT32 dwExStyle;
		UINT32 showState; /**< WINDOW_SHOW_* the server asked for last */
		BYTE shownState;  /**< WINDOW_SHOW_* the local window is in */
		BOOL windowStyleKnown;
		BOOL resizeCapabilityKnown;
		BOOL canResize;
		BOOL hasServerFrame;
		BOOL minMaxInfoKnown;
		RAIL_MINMAXINFO_ORDER minMaxInfo;

		INT32 clientOffsetX;
		INT32 clientOffsetY;
		UINT32 clientAreaWidth;
		UINT32 clientAreaHeight;

		INT32 windowOffsetX;
		INT32 windowOffsetY;
		INT32 windowClientDeltaX;
		INT32 windowClientDeltaY;
		UINT32 windowWidth;
		UINT32 windowHeight;
		UINT32 numWindowRects;
		RECTANGLE_16* windowRects;

		INT32 visibleOffsetX;
		INT32 visibleOffsetY;
		UINT32 numVisibilityRects;
		RECTANGLE_16* visibilityRects;

		UINT32 resizeMarginLeft;
		UINT32 resizeMarginTop;
		UINT32 resizeMarginRight;
		UINT32 resizeMarginBottom;

		/** Time of the last accepted WINDOW_ORDER_FIELD_WND_SIZE update in ms. */
		UINT64 lastWndSizeUpdate;
	} railWindow;

	typedef struct
	{
		INT32 x;
		INT32 y;
		INT32 width;
		INT32 height;
	} railRect;

	typedef enum
	{
		RAIL_LIMITS_KEEP, /**< nothing new is known, leave the local window as it is */
		RAIL_LIMITS_NONE, /**< any size */
		RAIL_LIMITS_RANGE /**< between the minimum and the maximum */
	} railSizeLimitsKind;

	typedef struct
	{
		railSizeLimitsKind kind;
		INT32 minWidth;
		INT32 minHeight;
		INT32 maxWidth;
		INT32 maxHeight;
	} railSizeLimits;

	/** A part of a graphics surface and where it belongs in the local window. */
	typedef struct
	{
		INT32 srcX;
		INT32 srcY;
		INT32 dstX;
		INT32 dstY;
		INT32 width;
		INT32 height;
	} railBlit;

	/** Free everything the state owns, not the state itself. */
	void rail_window_clear(railWindow* window);

	WINPR_ATTR_NODISCARD
	BOOL rail_window_can_resize(const railWindow* window);

	void rail_window_update_style(railWindow* window, UINT32 style, UINT32 extendedStyle);

	/** Menus, tooltips and the like: never activated, no entry in a window list. */
	WINPR_ATTR_NODISCARD
	BOOL rail_window_is_popup(const railWindow* window);

	void rail_window_update_min_max(railWindow* window, const RAIL_MINMAXINFO_ORDER* minMaxInfo);

	WINPR_ATTR_NODISCARD
	railSizeLimits rail_window_size_limits(const railWindow* window);

	/** Take over the fields an order carries.
	 *
	 *  @param now a monotonic time in ms
	 *  @return FALSE if the order is invalid or memory ran out
	 */
	WINPR_ATTR_NODISCARD
	BOOL rail_window_apply_order(railWindow* window, UINT32 fieldFlags,
	                             const WINDOW_STATE_ORDER* state, UINT64 now);

	WINPR_ATTR_NODISCARD
	railRect rail_window_server_rect(const railWindow* window);

	/** The local window is where the server has it. */
	WINPR_ATTR_NODISCARD
	BOOL rail_window_is_at(const railWindow* window, const railRect* local);

	/** The order that tells the server about the place of the local window. */
	WINPR_ATTR_NODISCARD
	RAIL_WINDOW_MOVE_ORDER rail_window_move_order(const railWindow* window, const railRect* local);

	/** Assume the server's window to be at the place of the local one. */
	void rail_window_adopt_rect(railWindow* window, const railRect* local);

	/** The part of a desktop rectangle that lies in the local window, relative to the window.
	 *
	 *  @return FALSE if they don't overlap
	 */
	WINPR_ATTR_NODISCARD
	BOOL rail_window_intersect(const railRect* local, const RECTANGLE_16* rect, railRect* area);

	/** Where a part of the surface of a window belongs in the local window.
	 *
	 *  @return FALSE if it is not visible there
	 */
	WINPR_ATTR_NODISCARD
	BOOL rail_window_map_surface(const railWindow* window, UINT32 mappedWidth, UINT32 mappedHeight,
	                             UINT32 localWidth, UINT32 localHeight, const RECTANGLE_16* rect,
	                             railBlit* blit);

	const char* rail_window_styles_to_string(UINT32 style, char* buffer, size_t length);
	const char* rail_window_styles_ex_to_string(UINT32 styleEx, char* buffer, size_t length);

#ifdef __cplusplus
}
#endif

#endif /* FREERDP_CLIENT_RAIL_WINDOW_H */
