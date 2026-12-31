/**
 * FreeRDP: A Remote Desktop Protocol Implementation
 * RemoteApp: tests of the window state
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

#include <cstring>

#include <winpr/string.h>

#include "../rail_window.h"
#include "check.hpp"

namespace
{
	constexpr UINT32 framed = WS_VISIBLE | WS_CAPTION | WS_SYSMENU;

	void sizeBurst()
	{
		railWindow w = {};
		WINDOW_STATE_ORDER state = {};
		const auto resize = [&](UINT32 width, UINT32 height, UINT64 now)
		{
			state.windowWidth = width;
			state.windowHeight = height;
			CHECK(rail_window_apply_order(&w, WINDOW_ORDER_FIELD_WND_SIZE, &state, now));
		};
		resize(400, 300, 5000);
		resize(390, 290, 5015); /* the animation of a dialog that opens */
		CHECK((w.windowWidth == 400) && (w.windowHeight == 300));
		resize(500, 350, 6001);
		CHECK((w.windowWidth == 500) && (w.windowHeight == 350));
		resize(1, 1, 9000); /* a minimized window */
		CHECK((w.windowWidth == 500) && (w.windowHeight == 350));
	}

	void capability()
	{
		railWindow w = {};
		CHECK(rail_window_can_resize(&w));
		rail_window_update_style(&w, framed, 0);
		CHECK(!rail_window_can_resize(&w));
		rail_window_update_style(&w, framed | WS_SIZEBOX, 0);
		CHECK(rail_window_can_resize(&w));
		rail_window_update_style(&w, 0, 0); /* stripped while the activation changes */
		CHECK(rail_window_can_resize(&w));
	}

	void limits()
	{
		railWindow w = {};
		CHECK(rail_window_size_limits(&w).kind == RAIL_LIMITS_KEEP);
		w.windowWidth = 300;
		w.windowHeight = 200;
		rail_window_update_style(&w, framed, 0);
		railSizeLimits l = rail_window_size_limits(&w);
		CHECK((l.kind == RAIL_LIMITS_RANGE) && (l.minWidth == 300) && (l.maxHeight == 200));
		rail_window_update_style(&w, framed | WS_SIZEBOX, 0);
		CHECK(rail_window_size_limits(&w).kind == RAIL_LIMITS_NONE);
		RAIL_MINMAXINFO_ORDER range = {};
		range.minTrackWidth = 100;
		range.maxTrackWidth = 1000;
		rail_window_update_min_max(&w, &range);
		l = rail_window_size_limits(&w);
		CHECK((l.kind == RAIL_LIMITS_RANGE) && (l.minWidth == 100) && (l.maxWidth == 1000));
	}

	void popups()
	{
		struct
		{
			UINT32 style;
			UINT32 styleEx;
			bool popup;
		} const cases[] = {
			{ framed | WS_SIZEBOX, WS_EX_APPWINDOW, false },                   /* application */
			{ WS_POPUP | framed, WS_EX_DLGMODALFRAME, false },                 /* dialog */
			{ WS_POPUP | WS_VISIBLE, WS_EX_TOOLWINDOW | WS_EX_TOPMOST, true }, /* menu */
			{ WS_POPUP | WS_BORDER | WS_VISIBLE, 0, true },    /* menu with a border */
			{ WS_POPUP | WS_SYSMENU, WS_EX_NOACTIVATE, true }, /* list of a combo box */
			{ WS_POPUP | WS_VISIBLE, WS_EX_APPWINDOW, false }, /* own frame */
		};
		for (const auto& c : cases)
		{
			railWindow w = {};
			rail_window_update_style(&w, c.style, c.styleEx);
			CHECK((rail_window_is_popup(&w) != FALSE) == c.popup);
		}
	}

	void moveOrder()
	{
		railWindow w = {};
		w.windowId = 7;
		w.resizeMarginLeft = w.resizeMarginRight = w.resizeMarginBottom = 8;
		const railRect local = { 100, 50, 400, 300 };
		const RAIL_WINDOW_MOVE_ORDER order = rail_window_move_order(&w, &local);
		CHECK((order.windowId == 7) && (order.left == 92) && (order.top == 50));
		CHECK((order.right == 508) && (order.bottom == 358));
		CHECK(!rail_window_is_at(&w, &local));
		rail_window_adopt_rect(&w, &local);
		CHECK(rail_window_is_at(&w, &local));

		const railRect far = { -40000, 0, 100000, 10 };
		const RAIL_WINDOW_MOVE_ORDER clamped = rail_window_move_order(&w, &far);
		CHECK((clamped.left == INT16_MIN) && (clamped.right == INT16_MAX));
	}

	void intersect()
	{
		const railRect local = { -10, 20, 100, 50 };
		railRect area = {};
		const RECTANGLE_16 all = { 0, 0, 1000, 1000 };
		CHECK(rail_window_intersect(&local, &all, &area));
		CHECK((area.x == 10) && (area.y == 0) && (area.width == 90) && (area.height == 50));
		const RECTANGLE_16 beside = { 90, 20, 200, 70 };
		CHECK(!rail_window_intersect(&local, &beside, &area));
	}

	void surface()
	{
		railWindow w = {};
		w.resizeMarginLeft = 8;
		w.resizeMarginTop = 6;
		const RECTANGLE_16 all = { 0, 0, 116, 112 };
		railBlit blit = {};
		CHECK(rail_window_map_surface(&w, 116, 112, 116, 112, &all, &blit));
		CHECK((blit.srcX == 0) && (blit.dstX == 0) && (blit.width == 116));
		/* maximized: the frame is outside of the screen */
		rail_window_update_style(&w, framed | WS_MAXIMIZE, 0);
		CHECK(rail_window_map_surface(&w, 116, 112, 100, 100, &all, &blit));
		CHECK((blit.srcX == 8) && (blit.dstX == 0) && (blit.width == 108));
		CHECK((blit.srcY == 6) && (blit.dstY == 0) && (blit.height == 106));
		const RECTANGLE_16 frame = { 0, 0, 8, 112 };
		CHECK(!rail_window_map_surface(&w, 116, 112, 100, 100, &frame, &blit));
	}

	void ownedMemory()
	{
		railWindow w = {};
		RECTANGLE_16 rects[] = { { 0, 0, 10, 10 }, { 10, 0, 20, 5 } };
		WCHAR text[] = { 'A', 'b' };
		WINDOW_STATE_ORDER state = {};
		state.numVisibilityRects = 2;
		state.visibilityRects = rects;
		state.titleInfo.length = sizeof(text);
		state.titleInfo.string = text;
		const UINT32 flags = WINDOW_ORDER_FIELD_VISIBILITY | WINDOW_ORDER_FIELD_TITLE;
		CHECK(rail_window_apply_order(&w, flags, &state, 1));
		CHECK((w.numVisibilityRects == 2) && (w.visibilityRects[1].right == 20));
		CHECK(strcmp(w.title, "Ab") == 0);
		state.numVisibilityRects = 0;
		CHECK(rail_window_apply_order(&w, WINDOW_ORDER_FIELD_VISIBILITY, &state, 2));
		CHECK((w.numVisibilityRects == 0) && !w.visibilityRects);
		rail_window_clear(&w);
		CHECK(!w.title);

		char buffer[128] = {};
		CHECK(strcmp(rail_window_styles_to_string(WS_VISIBLE | WS_POPUP, buffer, sizeof(buffer)),
		             "style[0x90000000] {WS_POPUP|WS_VISIBLE}") == 0);
	}
} // namespace

int main()
{
	sizeBurst();
	capability();
	limits();
	popups();
	moveOrder();
	intersect();
	surface();
	ownedMemory();
	return 0;
}
