/**
 * FreeRDP: A Remote Desktop Protocol Implementation
 * RemoteApp: tests of the controller with a windowing system that only takes notes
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

#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <freerdp/client.h>

#include "../RailController.hpp"
#include "check.hpp"

namespace
{
	struct FakeWindow
	{
		railWindow state = {};
		railRect local = {};
		~FakeWindow()
		{
			rail_window_clear(&state);
		}
	};

	class FakeWindowSystem : public RailWindowSystem
	{
	  public:
		std::map<UINT64, std::unique_ptr<FakeWindow>> windows;
		std::string log;
		int acquired = 0;
		bool redraws = false;
		railRect visible = {};
		railRect area = { 0, 25, 1440, 800 };

		FakeWindow& get(const railWindow& w) const
		{
			return *windows.at(w.windowId);
		}
		void note(const std::string& what)
		{
			log += what + ";";
		}
		std::string takeLog()
		{
			return std::exchange(log, {});
		}

		railWindow* acquireWindow(UINT64 id) override
		{
			const auto it = windows.find(id);
			if (it == windows.end())
				return nullptr;
			acquired++;
			return &it->second->state;
		}
		railWindow* createWindow(UINT64 id, const railRect& rect) override
		{
			auto w = std::make_unique<FakeWindow>();
			w->state.windowId = id;
			w->state.surfaceId = UINT32_MAX;
			w->local = rect;
			acquired++;
			return &windows.emplace(id, std::move(w)).first->second->state;
		}
		void releaseWindow(railWindow&) override
		{
			acquired--;
		}
		bool deleteWindow(UINT64 id) override
		{
			return windows.erase(id) == 1;
		}
		bool openWindow(railWindow& w, bool hidden) override
		{
			note(std::string("open ") + w.title + (hidden ? " hidden" : ""));
			return redraws;
		}
		bool moveWindow(railWindow& w, const railRect& r) override
		{
			get(w).local = r;
			note("move " + std::to_string(r.x) + "," + std::to_string(r.y) + " " +
			     std::to_string(r.width) + "x" + std::to_string(r.height));
			return false;
		}
		bool updateArea(railWindow&, const railRect& r) override
		{
			note("area " + std::to_string(r.x) + "," + std::to_string(r.y) + " " +
			     std::to_string(r.width) + "x" + std::to_string(r.height));
			return false;
		}
		bool showWindow(railWindow& w, BYTE state) override
		{
			w.shownState = state;
			note("show " + std::to_string(state));
			return false;
		}
		void redrawWindow(UINT64, UINT32) override
		{
			CHECK(acquired == 0); /* the lock of a client is not held here */
			note("redraw");
		}
		railRect localRect(const railWindow& w) const override
		{
			return get(w).local;
		}
		void updateTitle(railWindow&) override
		{
			note("title");
		}
		void updateStyle(railWindow&) override
		{
			note("style");
		}
		void updateSizeLimits(railWindow&) override
		{
			note("limits");
		}
		void updateVisibleRegion(railWindow&, INT32 x, INT32 y) override
		{
			visible = { x, y, 0, 0 };
		}
		void clearVisibleRegion(railWindow&) override
		{
			note("clear");
		}
		void confirmMaximized(railWindow&) override
		{
			note("maximized");
		}
		void setIcon(railWindow&, const RailIcon& icon, bool) override
		{
			note("icon " + std::to_string(icon.width) + " " + std::to_string(icon.bgra.at(0)));
		}
		void beginLocalMove(railWindow&, UINT16 type, INT32, INT32) override
		{
			note("begin " + std::to_string(type));
		}
		void endLocalMove(railWindow&) override
		{
			note("end");
		}
		bool enterRemoteAppMode() override
		{
			note("enter");
			return true;
		}
		bool leaveRemoteAppMode() override
		{
			note("leave");
			return true;
		}
		bool workArea(railRect& a) override
		{
			a = area;
			return true;
		}
		bool restack(const UINT32* ids, size_t count) override
		{
			note("restack " + std::to_string(count) + " top " + std::to_string(ids[0]));
			return true;
		}
	};

	RailController* controller = nullptr;
	RailController* findController(rdpContext*)
	{
		return controller;
	}

	std::vector<RAIL_WINDOW_MOVE_ORDER> moves;
	std::vector<RAIL_SYSPARAM_ORDER> params;

	UINT onMove(RailClientContext*, const RAIL_WINDOW_MOVE_ORDER* order)
	{
		moves.push_back(*order);
		return CHANNEL_RC_OK;
	}
	UINT onParam(RailClientContext*, const RAIL_SYSPARAM_ORDER* order)
	{
		params.push_back(*order);
		return CHANNEL_RC_OK;
	}

	struct Fixture
	{
		rdpWindowUpdate orders = {};
		rdpUpdate update = {};
		rdpClientContext client = {};
		RailClientContext rail = {};
		FakeWindowSystem system;
		std::unique_ptr<RailController> owner;

		Fixture()
		{
			update.window = &orders;
			client.context.settings = freerdp_settings_new(0);
			client.context.update = &update;
			CHECK(client.context.settings);
			rail.ClientWindowMove = onMove;
			rail.ClientSystemParam = onParam;
			owner = std::make_unique<RailController>(&client.context, &rail, system);
			controller = owner.get();
			RailController::registerOrders<findController>(&update);
		}
		~Fixture()
		{
			CHECK(system.acquired == 0);
			controller = nullptr;
			owner.reset();
			CHECK(!rail.custom);
			freerdp_settings_free(client.context.settings);
		}
		BOOL window(UINT32 id, UINT32 flags, const WINDOW_STATE_ORDER& state)
		{
			const WINDOW_ORDER_INFO info = { id, WINDOW_ORDER_TYPE_WINDOW | flags, 0 };
			return orders.WindowUpdate(&client.context, &info, &state);
		}
		void open(UINT32 id)
		{
			WINDOW_STATE_ORDER state = {};
			state.windowOffsetX = 10;
			state.windowOffsetY = 40;
			state.windowWidth = 300;
			state.windowHeight = 200;
			state.style = WS_VISIBLE | WS_CAPTION;
			state.showState = WINDOW_SHOW;
			CHECK(window(id,
			             WINDOW_ORDER_STATE_NEW | WINDOW_ORDER_FIELD_STYLE |
			                 WINDOW_ORDER_FIELD_SHOW | WINDOW_ORDER_FIELD_WND_OFFSET |
			                 WINDOW_ORDER_FIELD_WND_SIZE,
			             state));
		}
	};

	void lifeCycle()
	{
		Fixture f;
		WINDOW_STATE_ORDER state = {};
		CHECK(!f.window(1, WINDOW_ORDER_FIELD_SHOW, state)); /* not known */

		f.system.redraws = true;
		f.open(1);
		CHECK(f.system.takeLog() ==
		      "open RdpRailWindow;limits;show 5;area 0,0 300x200;style;redraw;");

		/* the same id again is the same window */
		f.system.redraws = false;
		f.open(1);
		CHECK(f.system.windows.size() == 1);
		(void)f.system.takeLog();

		state.windowOffsetX = 70;
		state.windowOffsetY = 80;
		CHECK(f.window(1, WINDOW_ORDER_FIELD_WND_OFFSET, state));
		CHECK(f.system.takeLog() == "move 70,80 300x200;");

		/* a minimized window keeps its place */
		state.showState = WINDOW_SHOW_MINIMIZED;
		state.windowOffsetX = -32000;
		CHECK(f.window(1, WINDOW_ORDER_FIELD_SHOW | WINDOW_ORDER_FIELD_WND_OFFSET, state));
		CHECK(f.system.takeLog() == "limits;show 2;");

		const WINDOW_ORDER_INFO info = { 1, WINDOW_ORDER_TYPE_WINDOW | WINDOW_ORDER_STATE_DELETED,
			                             0 };
		CHECK(f.orders.WindowDelete(&f.client.context, &info));
		CHECK(f.system.windows.empty());
	}

	void userMoves()
	{
		Fixture f;
		f.open(3);
		moves.clear();
		auto& window = *f.system.windows.at(3);
		CHECK(controller->reportRect(window.state));
		CHECK(moves.empty()); /* nothing changed */
		window.local.x += 25;
		CHECK(controller->reportRect(window.state));
		CHECK((moves.size() == 1) && (moves[0].left == 35) && (moves[0].right == 335));

		(void)f.system.takeLog();
		RAIL_LOCALMOVESIZE_ORDER move = {};
		move.windowId = 3;
		move.isMoveSizeStart = TRUE;
		move.moveSizeType = RAIL_WMSZ_KEYMOVE;
		CHECK(f.rail.ServerLocalMoveSize(&f.rail, &move) == CHANNEL_RC_OK);
		CHECK(controller->finishLocalMove(window.state, RAIL_WMSZ_KEYMOVE, 0, 0));
		CHECK((moves.size() == 2) && rail_window_is_at(&window.state, &window.local));
		move.isMoveSizeStart = FALSE;
		CHECK(f.rail.ServerLocalMoveSize(&f.rail, &move) == CHANNEL_RC_OK);
		CHECK(f.system.takeLog() == "begin 10;end;");
		move.windowId = 99;
		CHECK(f.rail.ServerLocalMoveSize(&f.rail, &move) != CHANNEL_RC_OK);
	}

	void content()
	{
		Fixture f;
		f.open(4);
		(void)f.system.takeLog();
		railWindow& window = f.system.windows.at(4)->state;
		(void)controller->paintAcquired(window, { 0, 0, 60, 60 });
		CHECK(f.system.takeLog() == "area 0,0 50x20;");
		CHECK(!controller->paintAcquired(window, { 500, 500, 600, 600 }));
		CHECK(f.system.takeLog().empty());
	}

	void maximized()
	{
		Fixture f;
		f.open(5);
		WINDOW_STATE_ORDER state = {};
		state.visibleOffsetX = 18;
		state.visibleOffsetY = 48;
		state.clientOffsetX = 20;
		state.clientOffsetY = 70;
		state.windowClientDeltaX = 10;
		state.windowClientDeltaY = 30;
		CHECK(f.window(5,
		               WINDOW_ORDER_FIELD_VIS_OFFSET | WINDOW_ORDER_FIELD_CLIENT_AREA_OFFSET |
		                   WINDOW_ORDER_FIELD_WND_CLIENT_DELTA,
		               state));
		CHECK((f.system.visible.x == 8) && (f.system.visible.y == 8));
		(void)f.system.takeLog();

		state.style = WS_VISIBLE | WS_CAPTION | WS_MAXIMIZE;
		state.showState = WINDOW_SHOW_MAXIMIZED;
		state.windowWidth = 1440;
		state.windowHeight = 800;
		/* as if some time had passed, or this would count as a burst of sizes */
		f.system.windows.at(5)->state.lastWndSizeUpdate = 0;
		CHECK(f.window(
		    5, WINDOW_ORDER_FIELD_STYLE | WINDOW_ORDER_FIELD_SHOW | WINDOW_ORDER_FIELD_WND_SIZE,
		    state));
		CHECK(f.system.takeLog() == "limits;show 3;move 10,40 1440x800;clear;maximized;style;");
	}

	void messages()
	{
		Fixture f;
		static RAIL_ACTIVATE_ORDER activated;
		static RAIL_SYSCOMMAND_ORDER command;
		f.rail.ClientActivate = [](RailClientContext*, const RAIL_ACTIVATE_ORDER* order) -> UINT
		{
			activated = *order;
			return CHANNEL_RC_OK;
		};
		f.rail.ClientSystemCommand = [](RailClientContext*,
		                                const RAIL_SYSCOMMAND_ORDER* order) -> UINT
		{
			command = *order;
			return CHANNEL_RC_OK;
		};
		CHECK(controller->activate(7, true) && (activated.windowId == 7) && activated.enabled);
		CHECK(controller->activate(7, false) && !activated.enabled);
		CHECK(controller->systemCommand(7, SC_CLOSE) && (command.windowId == 7) &&
		      (command.command == SC_CLOSE));
		CHECK(!controller->systemCommand(UINT64{ 1 } << 32, SC_CLOSE));

		f.open(7);
		(void)f.system.takeLog();
		RAIL_MINMAXINFO_ORDER limits = {};
		limits.windowId = 7;
		CHECK(f.rail.ServerMinMaxInfo(&f.rail, &limits) == CHANNEL_RC_OK);
		CHECK(f.system.takeLog() == "limits;");
	}

	void desktop()
	{
		Fixture f;
		params.clear();
		UINT32 ids[] = { 8, 9 };
		const MONITORED_DESKTOP_ORDER order = { 8, 2, ids };
		const WINDOW_ORDER_INFO info = { 0,
			                             WINDOW_ORDER_TYPE_DESKTOP |
			                                 WINDOW_ORDER_FIELD_DESKTOP_ARC_COMPLETED |
			                                 WINDOW_ORDER_FIELD_DESKTOP_ZORDER,
			                             0 };
		CHECK(f.orders.MonitoredDesktop(&f.client.context, &info, &order));
		CHECK(f.system.takeLog() == "enter;restack 2 top 8;");
		CHECK((params.size() == 1) && (params[0].workArea.top == 25) &&
		      (params[0].workArea.bottom == 825));
		CHECK(controller->reportWorkArea() && (params.size() == 1)); /* unchanged */
		f.system.area.height = 700;
		CHECK(controller->reportWorkArea() && (params.size() == 2));

		const WINDOW_ORDER_INFO none = {
			0, WINDOW_ORDER_TYPE_DESKTOP | WINDOW_ORDER_FIELD_DESKTOP_NONE, 0
		};
		CHECK(f.orders.NonMonitoredDesktop(&f.client.context, &none));
		CHECK(f.system.takeLog() == "leave;");
	}

	void icons()
	{
		Fixture f;
		f.open(6);
		(void)f.system.takeLog();
		BYTE color[2 * 2 * 4] = {
			11, 12, 13, 255, 11, 12, 13, 255, 11, 12, 13, 255, 11, 12, 13, 255
		};
		BYTE mask[4 * 2] = {};
		ICON_INFO icon = {};
		icon.bpp = 32;
		icon.width = icon.height = 2;
		icon.bitsColor = color;
		icon.cbBitsColor = sizeof(color);
		icon.bitsMask = mask;
		icon.cbBitsMask = sizeof(mask);
		icon.cacheEntry = 1;
		const WINDOW_ORDER_INFO info = { 6, WINDOW_ORDER_TYPE_WINDOW | WINDOW_ORDER_ICON, 0 };
		const WINDOW_ICON_ORDER order = { &icon };
		CHECK(f.orders.WindowIcon(&f.client.context, &info, &order));
		WINDOW_CACHED_ICON_ORDER cached = { { 1, 0 } };
		CHECK(f.orders.WindowCachedIcon(&f.client.context, &info, &cached));
		CHECK(f.system.takeLog() == "icon 2 11;icon 2 11;");
		cached.cachedIcon.cacheId = 200;
		CHECK(!f.orders.WindowCachedIcon(&f.client.context, &info, &cached));

		/* never sent, so empty */
		cached.cachedIcon = { 2, 0 };
		CHECK(f.orders.WindowCachedIcon(&f.client.context, &info, &cached));
		/* larger than its data */
		icon.width = icon.height = 0xFFFF;
		CHECK(!f.orders.WindowIcon(&f.client.context, &info, &order));
		icon.width = 0;
		CHECK(f.orders.WindowIcon(&f.client.context, &info, &order));
		CHECK(f.system.takeLog().empty());
	}
} // namespace

int main()
{
	lifeCycle();
	userMoves();
	content();
	maximized();
	messages();
	desktop();
	icons();
	return 0;
}
