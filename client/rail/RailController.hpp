/**
 * FreeRDP: A Remote Desktop Protocol Implementation
 * RemoteApp: carries out the orders of the server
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

#pragma once

#include <freerdp/client/rail.h>
#include <freerdp/freerdp.h>
#include <freerdp/update.h>

#include "RailIconCache.hpp"
#include "RailWindowSystem.hpp"

/**
 * The RemoteApp logic that all clients share: carries out the orders of the server on a
 * RailWindowSystem and tells the server what the user did to the local windows.
 */
class RailController
{
  public:
	/** @param rail the channel; the controller has to be destroyed before the channel closes */
	RailController(rdpContext* context, RailClientContext* rail, RailWindowSystem& windowSystem);
	~RailController();
	RailController(const RailController&) = delete;
	RailController(RailController&&) = delete;
	RailController& operator=(const RailController&) = delete;
	RailController& operator=(RailController&&) = delete;

	/** Route the window orders of a connection here.
	 *
	 *  @tparam Find where a client keeps the controller of a context, may return nullptr
	 */
	template <RailController* (*Find)(rdpContext*)> static void registerOrders(rdpUpdate* update);

	/* --- what happened to the local windows; false if the server could not be told --- */

	[[nodiscard]] bool activate(UINT64 id, bool active);
	[[nodiscard]] bool systemCommand(UINT64 id, UINT16 command);
	/** The local window may have been moved or resized: tell the server if so. */
	[[nodiscard]] bool reportRect(railWindow& window);
	/** The user ended a move or a change of the size.
	 *
	 *  @param type RAIL_WMSZ_*
	 *  @param x,y the pointer in coordinates of the remote desktop
	 */
	[[nodiscard]] bool finishLocalMove(railWindow& window, UINT16 type, INT32 x, INT32 y);
	/** Tell the server about the usable part of the screen, if it changed. */
	[[nodiscard]] bool reportWorkArea();

	/* --- content --- */

	/** An area of the remote desktop changed: draw the part of it that lies in the window. */
	[[nodiscard]] bool paint(UINT64 id, const RECTANGLE_16& rect);
	/** The same with a window the caller has acquired. @return redraw */
	[[nodiscard]] bool paintAcquired(railWindow& window, const RECTANGLE_16& rect);

  private:
	template <RailController* (*Find)(rdpContext*)> struct Orders;

	/* window orders */
	bool windowOrder(const WINDOW_ORDER_INFO& info, const WINDOW_STATE_ORDER& state);
	bool windowDelete(const WINDOW_ORDER_INFO& info);
	bool windowIcon(const WINDOW_ORDER_INFO& info, const RailIcon* icon);
	bool notifyIcon(const WINDOW_ORDER_INFO& info);
	bool monitoredDesktop(const WINDOW_ORDER_INFO& info, const MONITORED_DESKTOP_ORDER& desktop);
	bool nonMonitoredDesktop(const WINDOW_ORDER_INFO& info);

	bool updateGeometry(railWindow& window);
	bool startApplication();

	/* channel */
	static UINT serverExecuteResult(RailClientContext* rail, const RAIL_EXEC_RESULT_ORDER* result);
	static UINT serverSystemParam(RailClientContext* rail, const RAIL_SYSPARAM_ORDER* param);
	static UINT serverLocalMoveSize(RailClientContext* rail, const RAIL_LOCALMOVESIZE_ORDER* move);
	static UINT serverMinMaxInfo(RailClientContext* rail, const RAIL_MINMAXINFO_ORDER* info);
	static UINT serverLanguageBarInfo(RailClientContext* rail, const RAIL_LANGBAR_INFO_ORDER* info);
	static UINT serverGetAppIdResponse(RailClientContext* rail,
	                                   const RAIL_GET_APPID_RESP_ORDER* response);

	rdpContext* _context;
	RailClientContext* _rail;
	RailWindowSystem& _windowSystem;
	RailIconCache _icons;
	railRect _reportedWorkArea = {};
	bool _applicationStarted = false;
};

template <RailController* (*Find)(rdpContext*)> struct RailController::Orders
{
	static BOOL window(rdpContext* context, const WINDOW_ORDER_INFO* info,
	                   const WINDOW_STATE_ORDER* state)
	{
		auto* controller = Find(context);
		return controller && controller->windowOrder(*info, *state);
	}
	static BOOL remove(rdpContext* context, const WINDOW_ORDER_INFO* info)
	{
		auto* controller = Find(context);
		return controller && controller->windowDelete(*info);
	}
	static BOOL icon(rdpContext* context, const WINDOW_ORDER_INFO* info,
	                 const WINDOW_ICON_ORDER* icon)
	{
		auto* controller = Find(context);
		return controller &&
		       controller->windowIcon(*info, controller->_icons.store(*icon->iconInfo));
	}
	static BOOL cachedIcon(rdpContext* context, const WINDOW_ORDER_INFO* info,
	                       const WINDOW_CACHED_ICON_ORDER* icon)
	{
		auto* controller = Find(context);
		return controller &&
		       controller->windowIcon(*info, controller->_icons.find(icon->cachedIcon.cacheId,
		                                                             icon->cachedIcon.cacheEntry));
	}
	static BOOL notifyIcon(rdpContext* context, const WINDOW_ORDER_INFO* info,
	                       const NOTIFY_ICON_STATE_ORDER* /*state*/)
	{
		auto* controller = Find(context);
		return controller && controller->notifyIcon(*info);
	}
	static BOOL notifyIconDelete(rdpContext* context, const WINDOW_ORDER_INFO* info)
	{
		auto* controller = Find(context);
		return controller && controller->notifyIcon(*info);
	}
	static BOOL monitored(rdpContext* context, const WINDOW_ORDER_INFO* info,
	                      const MONITORED_DESKTOP_ORDER* desktop)
	{
		auto* controller = Find(context);
		return controller && controller->monitoredDesktop(*info, *desktop);
	}
	static BOOL nonMonitored(rdpContext* context, const WINDOW_ORDER_INFO* info)
	{
		auto* controller = Find(context);
		return controller && controller->nonMonitoredDesktop(*info);
	}
};

template <RailController* (*Find)(rdpContext*)>
void RailController::registerOrders(rdpUpdate* update)
{
	using To = Orders<Find>;
	rdpWindowUpdate* window = update->window;
	window->WindowCreate = To::window;
	window->WindowUpdate = To::window;
	window->WindowDelete = To::remove;
	window->WindowIcon = To::icon;
	window->WindowCachedIcon = To::cachedIcon;
	window->NotifyIconCreate = To::notifyIcon;
	window->NotifyIconUpdate = To::notifyIcon;
	window->NotifyIconDelete = To::notifyIconDelete;
	window->MonitoredDesktop = To::monitored;
	window->NonMonitoredDesktop = To::nonMonitored;
}
