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

#include "rail_window.h"

#include <algorithm>
#include <cinttypes>
#include <cstdlib>
#include <cstring>
#include <limits>

#include <winpr/assert.h>
#include <winpr/string.h>
#include <winpr/wlog.h>

#include <freerdp/log.h>

#define TAG CLIENT_TAG("rail")

namespace
{
	/* Sizes below this are frames of an animation or of a minimized window. */
	constexpr UINT32 minSaneSize = 32;
	constexpr UINT64 sizeBurstMs = 1000;

	INT16 clamp16(INT64 value)
	{
		return static_cast<INT16>(std::clamp<INT64>(value, INT16_MIN, INT16_MAX));
	}

	UINT16 clampU16(INT64 value)
	{
		return static_cast<UINT16>(std::clamp<INT64>(value, 0, UINT16_MAX));
	}

	INT32 toInt32(UINT32 value)
	{
		return static_cast<INT32>(std::min<UINT32>(value, INT32_MAX));
	}

	bool replaceRects(RECTANGLE_16*& rects, UINT32& count, const RECTANGLE_16* newRects,
	                  UINT32 newCount)
	{
		free(rects);
		rects = nullptr;
		count = 0;
		if (newCount == 0)
			return true;

		rects = static_cast<RECTANGLE_16*>(calloc(newCount, sizeof(RECTANGLE_16)));
		if (!rects)
			return false;
		memcpy(rects, newRects, newCount * sizeof(RECTANGLE_16));
		count = newCount;
		return true;
	}

	bool replaceTitle(railWindow& window, const RAIL_UNICODE_STRING& string)
	{
		char* title = rail_string_to_utf8_string(&string);
		if (!title)
		{
			WLog_ERR(TAG, "failed to duplicate window title string");
			return false;
		}
		free(window.title);
		window.title = title;
		return true;
	}

	/* Coalesce bursts of server side window size updates.
	 *
	 * When a RemoteApp dialog opens, the server sends a sequence of window sizes (~45 frames, ~15ms
	 * apart) - a window open animation performed by rdpshell. The client applies every frame and
	 * reports the resulting geometry back, which makes the server shrink the window again by its
	 * frame size. That feedback loop runs away and collapses the dialog to a 1px wide strip: it
	 * "flashes and disappears".
	 *
	 * Keep only the first update of such a burst (which is close to the real size) and ignore the
	 * rest for a second. Positions are still reported, so mouse input keeps working. */
	void updateSize(railWindow& window, UINT32 width, UINT32 height, UINT64 now)
	{
		const bool burst =
		    (window.lastWndSizeUpdate != 0) && ((now - window.lastWndSizeUpdate) < sizeBurstMs);
		const bool degenerate = (width < minSaneSize) || (height < minSaneSize);
		const bool hadSane =
		    (window.windowWidth >= minSaneSize) && (window.windowHeight >= minSaneSize);

		if ((degenerate && hadSane) || burst)
		{
			WLog_DBG(TAG,
			         "coalescing RAIL window size %" PRIu32 "x%" PRIu32 " (burst=%d degenerate=%d)",
			         width, height, burst, degenerate);
			return;
		}
		window.windowWidth = width;
		window.windowHeight = height;
		window.lastWndSizeUpdate = now;
	}

	struct StyleName
	{
		UINT32 bit;
		const char* name;
	};

#define ENTRY(x) { x, #x }
	/* One name for each single bit; composed styles such as WS_CAPTION show as their parts. */
	const StyleName styleNames[] = {
		ENTRY(WS_BORDER),   ENTRY(WS_CHILD),       ENTRY(WS_CLIPCHILDREN), ENTRY(WS_CLIPSIBLINGS),
		ENTRY(WS_DISABLED), ENTRY(WS_DLGFRAME),    ENTRY(WS_GROUP),        ENTRY(WS_HSCROLL),
		ENTRY(WS_MAXIMIZE), ENTRY(WS_MAXIMIZEBOX), ENTRY(WS_MINIMIZE),     ENTRY(WS_POPUP),
		ENTRY(WS_SIZEBOX),  ENTRY(WS_SYSMENU),     ENTRY(WS_VISIBLE),      ENTRY(WS_VSCROLL)
	};

	const StyleName styleExNames[] = {
		ENTRY(WS_EX_ACCEPTFILES),     ENTRY(WS_EX_APPWINDOW),      ENTRY(WS_EX_CLIENTEDGE),
		ENTRY(WS_EX_COMPOSITED),      ENTRY(WS_EX_CONTEXTHELP),    ENTRY(WS_EX_CONTROLPARENT),
		ENTRY(WS_EX_DLGMODALFRAME),   ENTRY(WS_EX_LAYERED),        ENTRY(WS_EX_LAYOUTRTL),
		ENTRY(WS_EX_LEFTSCROLLBAR),   ENTRY(WS_EX_MDICHILD),       ENTRY(WS_EX_NOACTIVATE),
		ENTRY(WS_EX_NOINHERITLAYOUT), ENTRY(WS_EX_NOPARENTNOTIFY), ENTRY(WS_EX_RIGHT),
		ENTRY(WS_EX_RTLREADING),      ENTRY(WS_EX_STATICEDGE),     ENTRY(WS_EX_TOOLWINDOW),
		ENTRY(WS_EX_TOPMOST),         ENTRY(WS_EX_TRANSPARENT),    ENTRY(WS_EX_WINDOWEDGE)
	};
#undef ENTRY

	template <size_t N>
	const char* stylesToString(const char* prefix, const StyleName (&names)[N], UINT32 style,
	                           char* buffer, size_t length)
	{
		(void)_snprintf(buffer, length, "%s[0x%08" PRIx32 "] {", prefix, style);
		const char* sep = "";
		for (const auto& entry : names)
		{
			if ((style & entry.bit) == 0)
				continue;
			winpr_str_append(entry.name, buffer, length, sep);
			sep = "|";
		}
		winpr_str_append("}", buffer, length, "");
		return buffer;
	}
} // namespace

void rail_window_clear(railWindow* window)
{
	WINPR_ASSERT(window);
	free(window->title);
	free(window->windowRects);
	free(window->visibilityRects);
	window->title = nullptr;
	window->windowRects = nullptr;
	window->visibilityRects = nullptr;
	window->numWindowRects = 0;
	window->numVisibilityRects = 0;
}

BOOL rail_window_can_resize(const railWindow* window)
{
	WINPR_ASSERT(window);
	/* Missing style information is not an explicit fixed-size contract. */
	if (window->resizeCapabilityKnown)
		return window->canResize;
	return !window->windowStyleKnown || ((window->dwStyle & WS_SIZEBOX) != 0);
}

void rail_window_update_style(railWindow* window, UINT32 style, UINT32 extendedStyle)
{
	WINPR_ASSERT(window);
	/* The server can temporarily strip the frame and visibility bits while
	 * updating activation or show state. Retain the last established capability
	 * until a normal style update supplies it again, including genuine changes
	 * from a resizable framed window to a fixed one. */
	const UINT32 frame = WS_CAPTION | WS_SIZEBOX | WS_VISIBLE;
	if (!window->resizeCapabilityKnown || (style & frame))
	{
		window->canResize = (style & WS_SIZEBOX) != 0;
		window->hasServerFrame = (style & WS_CAPTION) != 0;
		window->resizeCapabilityKnown = TRUE;
	}
	window->dwStyle = style;
	window->dwExStyle = extendedStyle;
	window->windowStyleKnown = TRUE;
}

BOOL rail_window_is_popup(const railWindow* window)
{
	WINPR_ASSERT(window);
	const UINT32 style = window->dwStyle;
	const UINT32 styleEx = window->dwExStyle;

	if ((styleEx & WS_EX_APPWINDOW) != 0)
		return FALSE;
	if ((styleEx & WS_EX_NOACTIVATE) != 0)
		return TRUE;

	/* WS_CAPTION has two bits, one of them alone is only a border. */
	const bool captioned = (style & WS_CAPTION) == WS_CAPTION;
	const bool framed =
	    captioned ||
	    ((style & (WS_SYSMENU | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX)) != 0);
	return !framed && (((styleEx & WS_EX_TOOLWINDOW) != 0) || ((style & WS_POPUP) != 0));
}

void rail_window_update_min_max(railWindow* window, const RAIL_MINMAXINFO_ORDER* minMaxInfo)
{
	WINPR_ASSERT(window);
	WINPR_ASSERT(minMaxInfo);
	window->minMaxInfo = *minMaxInfo;
	window->minMaxInfoKnown = TRUE;
}

railSizeLimits rail_window_size_limits(const railWindow* window)
{
	WINPR_ASSERT(window);
	railSizeLimits limits = {};
	limits.kind = RAIL_LIMITS_KEEP;

	const bool minimized =
	    (window->dwStyle & WS_MINIMIZE) ||
	    ((window->shownState == WINDOW_SHOW_MINIMIZED) && (window->showState != WINDOW_SHOW) &&
	     (window->showState != WINDOW_SHOW_MAXIMIZED));
	if ((!window->windowStyleKnown && !window->minMaxInfoKnown) || minimized)
		return limits;

	if (!rail_window_can_resize(window))
	{
		if (!window->windowWidth || !window->windowHeight)
			return limits;
		/* RAIL min/max ranges alone do not grant resize permission. Publish
		 * the current server size, including later programmatic size changes. */
		limits.kind = RAIL_LIMITS_RANGE;
		limits.minWidth = limits.maxWidth = toInt32(window->windowWidth);
		limits.minHeight = limits.maxHeight = toInt32(window->windowHeight);
	}
	else if (window->minMaxInfoKnown)
	{
		limits.kind = RAIL_LIMITS_RANGE;
		limits.minWidth = window->minMaxInfo.minTrackWidth;
		limits.minHeight = window->minMaxInfo.minTrackHeight;
		limits.maxWidth = window->minMaxInfo.maxTrackWidth;
		limits.maxHeight = window->minMaxInfo.maxTrackHeight;
	}
	else
		limits.kind = RAIL_LIMITS_NONE;
	return limits;
}

BOOL rail_window_apply_order(railWindow* window, UINT32 fieldFlags, const WINDOW_STATE_ORDER* state,
                             UINT64 now)
{
	WINPR_ASSERT(window);
	WINPR_ASSERT(state);

	if (fieldFlags & WINDOW_ORDER_FIELD_WND_OFFSET)
	{
		window->windowOffsetX = state->windowOffsetX;
		window->windowOffsetY = state->windowOffsetY;
	}

	if (fieldFlags & WINDOW_ORDER_FIELD_WND_SIZE)
		updateSize(*window, state->windowWidth, state->windowHeight, now);

	if (fieldFlags & WINDOW_ORDER_FIELD_RESIZE_MARGIN_X)
	{
		window->resizeMarginLeft = state->resizeMarginLeft;
		window->resizeMarginRight = state->resizeMarginRight;
	}

	if (fieldFlags & WINDOW_ORDER_FIELD_RESIZE_MARGIN_Y)
	{
		window->resizeMarginTop = state->resizeMarginTop;
		window->resizeMarginBottom = state->resizeMarginBottom;
	}

	if (fieldFlags & WINDOW_ORDER_FIELD_OWNER)
		window->ownerWindowId = state->ownerWindowId;

	if (fieldFlags & WINDOW_ORDER_FIELD_STYLE)
		rail_window_update_style(window, state->style, state->extendedStyle);

	if (fieldFlags & WINDOW_ORDER_FIELD_SHOW)
		window->showState = state->showState;

	if (fieldFlags & WINDOW_ORDER_FIELD_TITLE)
	{
		if (!replaceTitle(*window, state->titleInfo))
			return FALSE;
	}

	if (fieldFlags & WINDOW_ORDER_FIELD_CLIENT_AREA_OFFSET)
	{
		window->clientOffsetX = state->clientOffsetX;
		window->clientOffsetY = state->clientOffsetY;
	}

	if (fieldFlags & WINDOW_ORDER_FIELD_CLIENT_AREA_SIZE)
	{
		window->clientAreaWidth = state->clientAreaWidth;
		window->clientAreaHeight = state->clientAreaHeight;
	}

	if (fieldFlags & WINDOW_ORDER_FIELD_WND_CLIENT_DELTA)
	{
		window->windowClientDeltaX = state->windowClientDeltaX;
		window->windowClientDeltaY = state->windowClientDeltaY;
	}

	if (fieldFlags & WINDOW_ORDER_FIELD_WND_RECTS)
	{
		if (!replaceRects(window->windowRects, window->numWindowRects, state->windowRects,
		                  state->numWindowRects))
			return FALSE;
	}

	if (fieldFlags & WINDOW_ORDER_FIELD_VIS_OFFSET)
	{
		window->visibleOffsetX = state->visibleOffsetX;
		window->visibleOffsetY = state->visibleOffsetY;
	}

	if (fieldFlags & WINDOW_ORDER_FIELD_VISIBILITY)
	{
		if (!replaceRects(window->visibilityRects, window->numVisibilityRects,
		                  state->visibilityRects, state->numVisibilityRects))
			return FALSE;
	}
	return TRUE;
}

railRect rail_window_server_rect(const railWindow* window)
{
	WINPR_ASSERT(window);
	return { window->windowOffsetX, window->windowOffsetY, toInt32(window->windowWidth),
		     toInt32(window->windowHeight) };
}

BOOL rail_window_is_at(const railWindow* window, const railRect* local)
{
	WINPR_ASSERT(local);
	const railRect server = rail_window_server_rect(window);
	return (local->x == server.x) && (local->y == server.y) && (local->width == server.width) &&
	       (local->height == server.height);
}

RAIL_WINDOW_MOVE_ORDER rail_window_move_order(const railWindow* window, const railRect* local)
{
	WINPR_ASSERT(window);
	WINPR_ASSERT(window->windowId <= UINT32_MAX);
	WINPR_ASSERT(local);

	/* The server counts the invisible margins, in which its frame can be grabbed, as a part of the
	 * window. The right and bottom edges are one past the window. */
	const INT64 left = local->x;
	const INT64 top = local->y;
	RAIL_WINDOW_MOVE_ORDER order = {};
	order.windowId = static_cast<UINT32>(window->windowId);
	order.left = clamp16(left - window->resizeMarginLeft);
	order.top = clamp16(top - window->resizeMarginTop);
	order.right = clamp16(left + local->width + window->resizeMarginRight);
	order.bottom = clamp16(top + local->height + window->resizeMarginBottom);
	return order;
}

void rail_window_adopt_rect(railWindow* window, const railRect* local)
{
	WINPR_ASSERT(window);
	WINPR_ASSERT(local);
	window->windowOffsetX = local->x;
	window->windowOffsetY = local->y;
	window->windowWidth = static_cast<UINT32>(std::max(local->width, 0));
	window->windowHeight = static_cast<UINT32>(std::max(local->height, 0));
}

BOOL rail_window_intersect(const railRect* local, const RECTANGLE_16* rect, railRect* area)
{
	WINPR_ASSERT(local);
	WINPR_ASSERT(rect);
	WINPR_ASSERT(area);

	const INT32 left = std::max<INT32>(clampU16(local->x), rect->left);
	const INT32 top = std::max<INT32>(clampU16(local->y), rect->top);
	const INT32 right = std::min<INT32>(clampU16(INT64{ local->x } + local->width), rect->right);
	const INT32 bottom = std::min<INT32>(clampU16(INT64{ local->y } + local->height), rect->bottom);
	if ((right <= left) || (bottom <= top))
		return FALSE;

	*area = { left - local->x, top - local->y, right - left, bottom - top };
	return TRUE;
}

BOOL rail_window_map_surface(const railWindow* window, UINT32 mappedWidth, UINT32 mappedHeight,
                             UINT32 localWidth, UINT32 localHeight, const RECTANGLE_16* rect,
                             railBlit* blit)
{
	WINPR_ASSERT(window);
	WINPR_ASSERT(rect);
	WINPR_ASSERT(blit);

	/* Skip the off-screen resize-margin frame a maximized surface carries: shift the blit by the
	 * real left/top margin so content fills from (0,0). */
	const bool maximized = (window->dwStyle & WS_MAXIMIZE) != 0;
	const INT32 insetX =
	    (maximized && (mappedWidth > localWidth)) ? toInt32(window->resizeMarginLeft) : 0;
	const INT32 insetY =
	    (maximized && (mappedHeight > localHeight)) ? toInt32(window->resizeMarginTop) : 0;

	const INT32 left = std::max<INT32>(rect->left, insetX);
	const INT32 top = std::max<INT32>(rect->top, insetY);
	*blit = { left, top, left - insetX, top - insetY, rect->right - left, rect->bottom - top };
	return (blit->width > 0) && (blit->height > 0);
}

const char* rail_window_styles_to_string(UINT32 style, char* buffer, size_t length)
{
	return stylesToString("style", styleNames, style, buffer, length);
}

const char* rail_window_styles_ex_to_string(UINT32 styleEx, char* buffer, size_t length)
{
	return stylesToString("styleEx", styleExNames, styleEx, buffer, length);
}
