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

#include "RailController.hpp"

#include <cinttypes>

#include <winpr/assert.h>
#include <winpr/sysinfo.h>
#include <winpr/wlog.h>

#include <freerdp/client.h>
#include <freerdp/log.h>

#define TAG CLIENT_TAG("rail")

#define NAME(x) \
	case x:     \
		return #x

namespace
{
	const char* executeResultName(UINT32 code)
	{
		switch (code)
		{
			NAME(RAIL_EXEC_S_OK);
			NAME(RAIL_EXEC_E_HOOK_NOT_LOADED);
			NAME(RAIL_EXEC_E_DECODE_FAILED);
			NAME(RAIL_EXEC_E_NOT_IN_ALLOWLIST);
			NAME(RAIL_EXEC_E_FILE_NOT_FOUND);
			NAME(RAIL_EXEC_E_FAIL);
			NAME(RAIL_EXEC_E_SESSION_LOCKED);
			default:
				return "RAIL_EXEC_E_UNKNOWN";
		}
	}

	const char* moveTypeName(UINT32 code)
	{
		switch (code)
		{
			NAME(RAIL_WMSZ_LEFT);
			NAME(RAIL_WMSZ_RIGHT);
			NAME(RAIL_WMSZ_TOP);
			NAME(RAIL_WMSZ_TOPLEFT);
			NAME(RAIL_WMSZ_TOPRIGHT);
			NAME(RAIL_WMSZ_BOTTOM);
			NAME(RAIL_WMSZ_BOTTOMLEFT);
			NAME(RAIL_WMSZ_BOTTOMRIGHT);
			NAME(RAIL_WMSZ_MOVE);
			NAME(RAIL_WMSZ_KEYMOVE);
			NAME(RAIL_WMSZ_KEYSIZE);
			default:
				return "RAIL_WMSZ_INVALID";
		}
	}

	void logStyle(const WINDOW_STATE_ORDER& state)
	{
		wLog* log = WLog_Get(TAG);
		if (!WLog_IsLevelActive(log, WLOG_DEBUG))
			return;
		char style[256] = {};
		char styleEx[256] = {};
		WLog_Print(log, WLOG_DEBUG, "windowStyle={%s, %s}",
		           rail_window_styles_to_string(state.style, style, sizeof(style)),
		           rail_window_styles_ex_to_string(state.extendedStyle, styleEx, sizeof(styleEx)));
	}

	/** Releases a window at the end of a scope. */
	class AcquiredWindow
	{
	  public:
		AcquiredWindow(RailWindowSystem& windowSystem, railWindow* window)
		    : _windowSystem(windowSystem), _window(window)
		{
		}
		AcquiredWindow(RailWindowSystem& windowSystem, UINT64 id)
		    : AcquiredWindow(windowSystem, windowSystem.acquireWindow(id))
		{
		}
		~AcquiredWindow()
		{
			release();
		}
		AcquiredWindow(const AcquiredWindow&) = delete;
		AcquiredWindow(AcquiredWindow&&) = delete;
		AcquiredWindow& operator=(const AcquiredWindow&) = delete;
		AcquiredWindow& operator=(AcquiredWindow&&) = delete;

		void release()
		{
			if (_window)
				_windowSystem.releaseWindow(*_window);
			_window = nullptr;
		}
		void reset(railWindow* window)
		{
			release();
			_window = window;
		}
		explicit operator bool() const
		{
			return _window != nullptr;
		}
		railWindow& operator*() const
		{
			return *_window;
		}
		railWindow* operator->() const
		{
			return _window;
		}

	  private:
		RailWindowSystem& _windowSystem;
		railWindow* _window;
	};
} // namespace

RailController::RailController(rdpContext* context, RailClientContext* rail,
                               RailWindowSystem& windowSystem)
    : _context(context), _rail(rail), _windowSystem(windowSystem), _icons(context->settings)
{
	_rail->custom = this;
	_rail->ServerExecuteResult = serverExecuteResult;
	_rail->ServerSystemParam = serverSystemParam;
	_rail->ServerLocalMoveSize = serverLocalMoveSize;
	_rail->ServerMinMaxInfo = serverMinMaxInfo;
	_rail->ServerLanguageBarInfo = serverLanguageBarInfo;
	_rail->ServerGetAppIdResponse = serverGetAppIdResponse;
}

RailController::~RailController()
{
	_rail->custom = nullptr;
}

/* --- local windows ---------------------------------------------------------------------------- */

bool RailController::activate(UINT64 id, bool active)
{
	WINPR_ASSERT(id <= UINT32_MAX);
	const RAIL_ACTIVATE_ORDER order = { static_cast<UINT32>(id), active };
	return _rail->ClientActivate(_rail, &order) == CHANNEL_RC_OK;
}

bool RailController::systemCommand(UINT64 id, UINT16 command)
{
	if (id > UINT32_MAX)
		return false;
	const RAIL_SYSCOMMAND_ORDER order = { static_cast<UINT32>(id), command };
	return _rail->ClientSystemCommand(_rail, &order) == CHANNEL_RC_OK;
}

bool RailController::reportRect(railWindow& window)
{
	const railRect local = _windowSystem.localRect(window);

	/* NOTE: this geometry report is required - if it is dropped the server no longer knows where
	 * the local window is and all mouse events are routed to the wrong coordinates (buttons stop
	 * responding). The window size feedback loop is handled in rail_window_apply_order(). */
	if (rail_window_is_at(&window, &local))
		return true;
	const RAIL_WINDOW_MOVE_ORDER order = rail_window_move_order(&window, &local);
	return _rail->ClientWindowMove(_rail, &order) == CHANNEL_RC_OK;
}

bool RailController::finishLocalMove(railWindow& window, UINT16 type, INT32 x, INT32 y)
{
	const railRect local = _windowSystem.localRect(window);

	if ((type == RAIL_WMSZ_KEYMOVE) || (type == RAIL_WMSZ_KEYSIZE))
	{
		/* For keyboard moves send an explicit update to the server */
		const RAIL_WINDOW_MOVE_ORDER order = rail_window_move_order(&window, &local);
		if (_rail->ClientWindowMove(_rail, &order) != CHANNEL_RC_OK)
			return false;
	}
	else
	{
		/* Simulate button up at new position to end the local move (per RDP spec) */
		auto* client = reinterpret_cast<rdpClientContext*>(_context);
		if (!freerdp_client_send_button_event(client, FALSE, PTR_FLAGS_BUTTON1, x, y))
			return false;
	}

	/*
	 * Proactively update the RAIL window dimensions.  There is a race condition where
	 * we can start to receive GDI orders for the new window dimensions before we
	 * receive the RAIL ORDER for the new window size.  This avoids that race condition.
	 */
	rail_window_adopt_rect(&window, &local);
	return true;
}

/* Report the real work area so the server maximizes RemoteApp windows within the panel. */
bool RailController::reportWorkArea()
{
	railRect area = {};
	if (!_windowSystem.workArea(area))
	{
		WLog_DBG(TAG, "Suppressing work area update: current value unavailable");
		return true;
	}

	if ((area.x == _reportedWorkArea.x) && (area.y == _reportedWorkArea.y) &&
	    (area.width == _reportedWorkArea.width) && (area.height == _reportedWorkArea.height))
		return true;

	RAIL_SYSPARAM_ORDER order = {};
	order.params = SPI_MASK_SET_WORK_AREA;
	order.workArea.left = static_cast<UINT16>(area.x);
	order.workArea.top = static_cast<UINT16>(area.y);
	order.workArea.right = static_cast<UINT16>(area.x + area.width);
	order.workArea.bottom = static_cast<UINT16>(area.y + area.height);

	WLog_DBG(TAG, "Sending work area %" PRId32 ",%" PRId32 " %" PRId32 "x%" PRId32, area.x, area.y,
	         area.width, area.height);
	if (_rail->ClientSystemParam(_rail, &order) != CHANNEL_RC_OK)
		return false;
	_reportedWorkArea = area;
	return true;
}

/* --- content ---------------------------------------------------------------------------------- */

bool RailController::paintAcquired(railWindow& window, const RECTANGLE_16& rect)
{
	const railRect local = _windowSystem.localRect(window);
	railRect area = {};
	return rail_window_intersect(&local, &rect, &area) && _windowSystem.updateArea(window, area);
}

bool RailController::paint(UINT64 id, const RECTANGLE_16& rect)
{
	AcquiredWindow window(_windowSystem, id);
	if (!window)
		return false;
	const UINT32 surfaceId = window->surfaceId;
	const bool redraw = paintAcquired(*window, rect);
	window.release();
	if (redraw)
		_windowSystem.redrawWindow(id, surfaceId);
	return true;
}

/* --- window orders ---------------------------------------------------------------------------- */

bool RailController::windowOrder(const WINDOW_ORDER_INFO& info, const WINDOW_STATE_ORDER& state)
{
	const UINT32 fieldFlags = info.fieldFlags;
	const bool isNew = (fieldFlags & WINDOW_ORDER_STATE_NEW) != 0;
	bool redraw = false;

	AcquiredWindow window(_windowSystem, info.windowId);
	if (!window)
	{
		if (!isNew)
			return false;
		const railRect rect = { state.windowOffsetX, state.windowOffsetY,
			                    static_cast<INT32>(state.windowWidth),
			                    static_cast<INT32>(state.windowHeight) };
		window.reset(_windowSystem.createWindow(info.windowId, rect));
		if (!window)
			return false;
	}

	if (fieldFlags & WINDOW_ORDER_FIELD_STYLE)
		logStyle(state);

	if (isNew)
	{
		/* Ensure window always gets a window title */
		if (!window->title && !(fieldFlags & WINDOW_ORDER_FIELD_TITLE))
		{
			window->title = _strdup("RdpRailWindow");
			if (!window->title)
				return false;
		}
		/* A new window needs a style, whether the order names it or not. */
		rail_window_update_style(&*window, state.style, state.extendedStyle);
	}

	if (!rail_window_apply_order(&*window, fieldFlags, &state, winpr_GetTickCount64()))
		return false;

	if (isNew)
	{
		const bool hidden =
		    ((fieldFlags & WINDOW_ORDER_FIELD_SHOW) != 0) && (state.showState == WINDOW_HIDE);
		redraw |= _windowSystem.openWindow(*window, hidden);
	}

	/* A show order can restore a window whose size changed while it was minimized. */
	if (fieldFlags & (WINDOW_ORDER_STATE_NEW | WINDOW_ORDER_FIELD_STYLE |
	                  WINDOW_ORDER_FIELD_WND_SIZE | WINDOW_ORDER_FIELD_SHOW))
		_windowSystem.updateSizeLimits(*window);

	if (fieldFlags & WINDOW_ORDER_FIELD_SHOW)
		redraw |= _windowSystem.showWindow(*window, static_cast<BYTE>(window->showState));

	if (fieldFlags & WINDOW_ORDER_FIELD_TITLE)
		_windowSystem.updateTitle(*window);

	if (fieldFlags & (WINDOW_ORDER_FIELD_WND_OFFSET | WINDOW_ORDER_FIELD_WND_SIZE |
	                  WINDOW_ORDER_FIELD_CLIENT_AREA_OFFSET | WINDOW_ORDER_FIELD_CLIENT_AREA_SIZE |
	                  WINDOW_ORDER_FIELD_WND_CLIENT_DELTA | WINDOW_ORDER_FIELD_VIS_OFFSET |
	                  WINDOW_ORDER_FIELD_VISIBILITY))
		redraw |= updateGeometry(*window);

	if (fieldFlags & (WINDOW_ORDER_STATE_NEW | WINDOW_ORDER_FIELD_STYLE))
		_windowSystem.updateStyle(*window);

	const UINT64 windowId = window->windowId;
	const UINT32 surfaceId = window->surfaceId;
	window.release();
	if (redraw)
		_windowSystem.redrawWindow(windowId, surfaceId);
	return true;
}

/** @return redraw */
bool RailController::updateGeometry(railWindow& window)
{
	bool redraw = false;
	/*
	 * The rail server like to set the window to a small size when it is minimized even though
	 * it is hidden in some cases this can cause the window not to restore back to its original
	 * size. Therefore we don't update our local window when that rail window state is minimized
	 */
	if (window.shownState != WINDOW_SHOW_MINIMIZED)
	{
		const railRect local = _windowSystem.localRect(window);
		const railRect server = rail_window_server_rect(&window);
		const bool maximized = (window.dwStyle & WS_MAXIMIZE) != 0;

		if (rail_window_is_at(&window, &local))
			redraw = _windowSystem.updateArea(window, { 0, 0, server.width, server.height });
		else
			redraw = _windowSystem.moveWindow(window, server);

		/* Show a maximized window fully; its frame-inset visibility rects would clip it. */
		if (maximized)
			_windowSystem.clearVisibleRegion(window);
		else
			_windowSystem.updateVisibleRegion(
			    window, window.visibleOffsetX - (window.clientOffsetX - window.windowClientDeltaX),
			    window.visibleOffsetY - (window.clientOffsetY - window.windowClientDeltaY));
	}

	if (window.shownState == WINDOW_SHOW_MAXIMIZED)
		_windowSystem.confirmMaximized(window);
	return redraw;
}

bool RailController::windowDelete(const WINDOW_ORDER_INFO& info)
{
	return _windowSystem.deleteWindow(info.windowId);
}

bool RailController::windowIcon(const WINDOW_ORDER_INFO& info, const RailIcon* icon)
{
	AcquiredWindow window(_windowSystem, info.windowId);
	if (!window)
		return true;
	if (!icon)
	{
		WLog_WARN(TAG, "invalid icon for window 0x%08" PRIx32, info.windowId);
		return false;
	}
	_windowSystem.setIcon(*window, *icon, (info.fieldFlags & WINDOW_ORDER_STATE_NEW) != 0);
	return true;
}

bool RailController::notifyIcon(const WINDOW_ORDER_INFO& /*info*/)
{
	WLog_WARN(TAG, "TODO: implement notification icons");
	return true;
}

bool RailController::startApplication()
{
	const char* app =
	    freerdp_settings_get_string(_context->settings, FreeRDP_RemoteApplicationProgram);
	/* The desktop is also set up again after each secure desktop (UAC): start only once. */
	if (!app || (*app == '\0') || _applicationStarted)
		return true;
	_applicationStarted = client_rail_server_start_cmd(_rail) == CHANNEL_RC_OK;
	return _applicationStarted;
}

bool RailController::monitoredDesktop(const WINDOW_ORDER_INFO& info,
                                      const MONITORED_DESKTOP_ORDER& desktop)
{
	const UINT32 mask = WINDOW_ORDER_TYPE_DESKTOP | WINDOW_ORDER_FIELD_DESKTOP_HOOKED |
	                    WINDOW_ORDER_FIELD_DESKTOP_ARC_BEGAN |
	                    WINDOW_ORDER_FIELD_DESKTOP_ARC_COMPLETED |
	                    WINDOW_ORDER_FIELD_DESKTOP_ACTIVE_WND | WINDOW_ORDER_FIELD_DESKTOP_ZORDER;
	const UINT32 fieldFlags = info.fieldFlags;

	if ((fieldFlags & WINDOW_ORDER_TYPE_DESKTOP) == 0)
	{
		WLog_WARN(TAG, "WINDOW_ORDER_TYPE_DESKTOP flag missing!");
		return false;
	}

	if (fieldFlags & WINDOW_ORDER_FIELD_DESKTOP_HOOKED)
		WLog_WARN(TAG, "TODO: implement WINDOW_ORDER_FIELD_DESKTOP_HOOKED");

	if (fieldFlags & WINDOW_ORDER_FIELD_DESKTOP_ARC_COMPLETED)
	{
		WLog_DBG(TAG, "WINDOW_ORDER_FIELD_DESKTOP_ARC_COMPLETED -> switch to RAILS mode");
		if (!_windowSystem.enterRemoteAppMode() || !startApplication() || !reportWorkArea())
			return false;
	}
	if ((fieldFlags & WINDOW_ORDER_FIELD_DESKTOP_ACTIVE_WND) &&
	    !_windowSystem.activeWindowChanged(desktop.activeWindowId))
		WLog_WARN(TAG, "TODO: implement WINDOW_ORDER_FIELD_DESKTOP_ACTIVE_WND");

	if ((fieldFlags & WINDOW_ORDER_FIELD_DESKTOP_ZORDER) &&
	    !_windowSystem.restack(desktop.windowIds, desktop.numWindowIds))
		WLog_WARN(TAG, "TODO: implement WINDOW_ORDER_FIELD_DESKTOP_ZORDER");

	if (fieldFlags & ~mask)
		WLog_WARN(TAG, "unknown flags 0x%08" PRIx32 "!", fieldFlags);
	return true;
}

bool RailController::nonMonitoredDesktop(const WINDOW_ORDER_INFO& info)
{
	const UINT32 mask = WINDOW_ORDER_TYPE_DESKTOP | WINDOW_ORDER_FIELD_DESKTOP_NONE;

	if ((info.fieldFlags & WINDOW_ORDER_TYPE_DESKTOP) == 0)
	{
		WLog_WARN(TAG, "WINDOW_ORDER_TYPE_DESKTOP flag missing!");
		return false;
	}
	if (info.fieldFlags & ~mask)
		WLog_WARN(TAG, "unknown flags 0x%08" PRIx32 "!", info.fieldFlags);
	return _windowSystem.leaveRemoteAppMode();
}

/* --- channel ---------------------------------------------------------------------------------- */

UINT RailController::serverExecuteResult(RailClientContext* rail,
                                         const RAIL_EXEC_RESULT_ORDER* result)
{
	auto* self = static_cast<RailController*>(rail->custom);
	if (!self || (result->execResult == RAIL_EXEC_S_OK))
		return CHANNEL_RC_OK;

	WLog_ERR(TAG, "RAIL exec error: execResult=%s [0x%04" PRIx16 "] NtError=0x%08" PRIx32,
	         executeResultName(result->execResult), result->execResult, result->rawResult);
	if (!freerdp_settings_get_bool(self->_context->settings, FreeRDP_RemoteApplicationExecFromPipe))
	{
		self->_windowSystem.applicationFailed(result->execResult);
		freerdp_abort_connect_context(self->_context);
	}
	return CHANNEL_RC_OK;
}

UINT RailController::serverSystemParam(RailClientContext* /*rail*/,
                                       const RAIL_SYSPARAM_ORDER* /*param*/)
{
	WLog_DBG(TAG, "TODO: apply the system parameters of the server");
	return CHANNEL_RC_OK;
}

UINT RailController::serverLocalMoveSize(RailClientContext* rail,
                                         const RAIL_LOCALMOVESIZE_ORDER* move)
{
	auto* self = static_cast<RailController*>(rail->custom);
	if (!self)
		return CHANNEL_RC_OK;
	AcquiredWindow window(self->_windowSystem, move->windowId);
	if (!window)
		return ERROR_INTERNAL_ERROR;

	WLog_VRB(TAG, "%s [0x%04" PRIx16 "] start=%d", moveTypeName(move->moveSizeType),
	         move->moveSizeType, move->isMoveSizeStart);
	if (move->isMoveSizeStart)
		self->_windowSystem.beginLocalMove(*window, move->moveSizeType, move->posX, move->posY);
	else
		self->_windowSystem.endLocalMove(*window);
	return CHANNEL_RC_OK;
}

UINT RailController::serverMinMaxInfo(RailClientContext* rail, const RAIL_MINMAXINFO_ORDER* info)
{
	auto* self = static_cast<RailController*>(rail->custom);
	if (!self)
		return CHANNEL_RC_OK;
	AcquiredWindow window(self->_windowSystem, info->windowId);
	if (window)
	{
		rail_window_update_min_max(&*window, info);
		self->_windowSystem.updateSizeLimits(*window);
	}
	return CHANNEL_RC_OK;
}

UINT RailController::serverLanguageBarInfo(RailClientContext* /*rail*/,
                                           const RAIL_LANGBAR_INFO_ORDER* /*info*/)
{
	WLog_DBG(TAG, "TODO: implement the language bar");
	return CHANNEL_RC_OK;
}

UINT RailController::serverGetAppIdResponse(RailClientContext* /*rail*/,
                                            const RAIL_GET_APPID_RESP_ORDER* /*response*/)
{
	return CHANNEL_RC_OK;
}
