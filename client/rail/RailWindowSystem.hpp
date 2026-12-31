/**
 * FreeRDP: A Remote Desktop Protocol Implementation
 * RemoteApp: what a windowing system has to provide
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

#include <vector>

#include "rail_window.h"

/** A decoded icon, B G R A in memory, top row first. */
struct RailIcon
{
	UINT32 width = 0;
	UINT32 height = 0;
	std::vector<BYTE> bgra;
};

/**
 * The windowing system that shows the remote windows. RailController decides what has to happen to
 * a window, an implementation makes it happen: X11RailWindowSystem and MacRailWindowSystem.
 *
 * All of these are called by the threads of the connection. A window stays valid between
 * acquireWindow() or createWindow() and releaseWindow(). Functions that return "redraw" ask for
 * redrawWindow() once the window has been released.
 */
class RailWindowSystem
{
  public:
	RailWindowSystem() = default;
	virtual ~RailWindowSystem() = default;
	RailWindowSystem(const RailWindowSystem&) = delete;
	RailWindowSystem(RailWindowSystem&&) = delete;
	RailWindowSystem& operator=(const RailWindowSystem&) = delete;
	RailWindowSystem& operator=(RailWindowSystem&&) = delete;

	/* --- the list of windows --- */

	[[nodiscard]] virtual railWindow* acquireWindow(UINT64 id) = 0;
	[[nodiscard]] virtual railWindow* createWindow(UINT64 id, const railRect& rect) = 0;
	virtual void releaseWindow(railWindow& window) = 0;
	[[nodiscard]] virtual bool deleteWindow(UINT64 id) = 0;

	/* --- one window --- */

	/** Style and title of a new window are known. @return redraw */
	[[nodiscard]] virtual bool openWindow(railWindow& window, bool hidden) = 0;
	/** Must not disturb a local move. A window manager that decides where a maximized window is has
	 *  to skip the move for these. @return redraw */
	[[nodiscard]] virtual bool moveWindow(railWindow& window, const railRect& rect) = 0;
	/** Draw an area, relative to the window, again. @return redraw */
	[[nodiscard]] virtual bool updateArea(railWindow& window, const railRect& area) = 0;
	/** Has to set window.shownState. @return redraw */
	[[nodiscard]] virtual bool showWindow(railWindow& window, BYTE state) = 0;
	virtual void redrawWindow(UINT64 id, UINT32 surfaceId) = 0;

	[[nodiscard]] virtual railRect localRect(const railWindow& window) const = 0;

	virtual void updateTitle(railWindow& window) = 0;
	virtual void updateStyle(railWindow& window) = 0;
	virtual void updateSizeLimits(railWindow& window) = 0;
	/** The visible part of the window: its visibilityRects at an offset. */
	virtual void updateVisibleRegion(railWindow& window, INT32 offsetX, INT32 offsetY) = 0;
	virtual void clearVisibleRegion(railWindow& window) = 0;
	/** The geometry of a maximized window changed, it has to stay maximized. */
	virtual void confirmMaximized(railWindow& window) = 0;
	/** @param isNew the window has no other icon yet */
	virtual void setIcon(railWindow& window, const RailIcon& icon, bool isNew) = 0;

	/** @param type RAIL_WMSZ_*, x and y are what the server sent */
	virtual void beginLocalMove(railWindow& window, UINT16 type, INT32 x, INT32 y) = 0;
	virtual void endLocalMove(railWindow& window) = 0;

	/* --- all windows --- */

	[[nodiscard]] virtual bool enterRemoteAppMode() = 0;
	[[nodiscard]] virtual bool leaveRemoteAppMode() = 0;
	/** The part of the screen that no panel covers. */
	[[nodiscard]] virtual bool workArea(railRect& area) = 0;

	/** Windows from top to bottom. @return false if not supported */
	virtual bool restack(const UINT32* /*ids*/, size_t /*count*/)
	{
		return false;
	}
	/** @return false if not supported */
	virtual bool activeWindowChanged(UINT32 /*id*/)
	{
		return false;
	}
	/** The server could not start the program, the connection ends. @param result RAIL_EXEC_E_* */
	virtual void applicationFailed(UINT16 /*result*/)
	{
	}
};
