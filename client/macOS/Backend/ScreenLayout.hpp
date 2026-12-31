/**
 * FreeRDP: A Remote Desktop Protocol Implementation
 * macOS client: points of the screen and pixels of the server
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

#include <freerdp/settings_types.h>

#include "../../rail/rail_window.h"
#include "Types.hpp"

namespace mac
{
	/** A pixel of the remote desktop, from its upper left corner. */
	struct Pixel
	{
		INT32 x = 0;
		INT32 y = 0;
	};

	/**
	 * Translates between the points of macOS and the pixels of the server.
	 *
	 * macOS counts upwards from the lower left corner of the main screen. The server counts
	 * downwards: windows from the upper left corner of the primary monitor, the pointer and the
	 * content from the upper left corner of the whole desktop.
	 *
	 * There is one scale for all screens, that of the main screen: with one per screen, the screens
	 * would overlap or leave gaps on the server.
	 */
	class ScreenLayout
	{
	  public:
		ScreenLayout() = default;
		/** @param screens the main screen first; @param scale pixels per point */
		ScreenLayout(std::vector<Screen> screens, double scale);

		[[nodiscard]] bool isEmpty() const
		{
			return _screens.empty();
		}
		[[nodiscard]] double scale() const
		{
			return _scale;
		}

		[[nodiscard]] railRect toServer(const Rect& rect) const;
		[[nodiscard]] Rect toLocal(const railRect& rect) const;
		/** From a position relative to the primary monitor. */
		[[nodiscard]] Point toLocal(INT32 x, INT32 y) const;

		/** The whole desktop, relative to the primary monitor. */
		[[nodiscard]] railRect desktop() const
		{
			return _desktop;
		}
		/** Relative to the whole desktop and inside of it. */
		[[nodiscard]] Pixel toDesktop(const Point& point, const railRect& desktop) const;
		[[nodiscard]] railRect workArea() const;
		[[nodiscard]] std::vector<rdpMonitor> monitors() const;

	  private:
		[[nodiscard]] double height() const
		{
			return _screens.empty() ? 0 : _screens.front().frame.height;
		}

		std::vector<Screen> _screens;
		double _scale = 1;
		railRect _desktop = {};
	};

	/** The remote desktop in a view: as large as possible, centered, not distorted. */
	class DesktopViewport
	{
	  public:
		DesktopViewport() = default;
		/** @param view in points; @param width,height of the remote desktop */
		DesktopViewport(const Size& view, UINT32 width, UINT32 height);

		/** @param point in the view, from its upper left corner */
		[[nodiscard]] Pixel toDesktop(const Point& point) const;

	  private:
		double _factor = 1; /**< pixels per point */
		Point _origin;
		INT32 _width = 0;
		INT32 _height = 0;
	};
} // namespace mac
