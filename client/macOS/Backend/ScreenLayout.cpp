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

#include "ScreenLayout.hpp"

#include <algorithm>
#include <cmath>

#include <freerdp/settings.h>

namespace mac
{
	namespace
	{
		INT32 toInteger(double value)
		{
			return static_cast<INT32>(std::lround(value));
		}

		Pixel clamp(double x, double y, INT32 width, INT32 height)
		{
			return { std::clamp(static_cast<INT32>(std::floor(x)), 0, std::max(width - 1, 0)),
				     std::clamp(static_cast<INT32>(std::floor(y)), 0, std::max(height - 1, 0)) };
		}
	} // namespace

	ScreenLayout::ScreenLayout(std::vector<Screen> screens, double scale)
	    : _screens(std::move(screens)), _scale(scale > 0 ? scale : 1)
	{
		if (_screens.empty())
			return;

		INT32 left = 0;
		INT32 top = 0;
		INT32 right = 0;
		INT32 bottom = 0;
		for (const auto& screen : _screens)
		{
			const railRect rect = toServer(screen.frame);
			left = std::min(left, rect.x);
			top = std::min(top, rect.y);
			right = std::max(right, rect.x + rect.width);
			bottom = std::max(bottom, rect.y + rect.height);
		}
		_desktop = { left, top, right - left, bottom - top };
	}

	railRect ScreenLayout::toServer(const Rect& rect) const
	{
		/* Round the edges, not the size: windows that touch have to stay in touch. */
		const INT32 left = toInteger(rect.x * _scale);
		const INT32 top = toInteger((height() - rect.y - rect.height) * _scale);
		const INT32 right = toInteger((rect.x + rect.width) * _scale);
		const INT32 bottom = toInteger((height() - rect.y) * _scale);
		return { left, top, right - left, bottom - top };
	}

	Rect ScreenLayout::toLocal(const railRect& rect) const
	{
		return { rect.x / _scale, height() - (rect.y + rect.height) / _scale, rect.width / _scale,
			     rect.height / _scale };
	}

	Point ScreenLayout::toLocal(INT32 x, INT32 y) const
	{
		return { x / _scale, height() - y / _scale };
	}

	Pixel ScreenLayout::toDesktop(const Point& point, const railRect& desktop) const
	{
		return clamp(point.x * _scale - desktop.x, (height() - point.y) * _scale - desktop.y,
		             desktop.width, desktop.height);
	}

	railRect ScreenLayout::workArea() const
	{
		return _screens.empty() ? railRect{} : toServer(_screens.front().visibleFrame);
	}

	std::vector<rdpMonitor> ScreenLayout::monitors() const
	{
		std::vector<rdpMonitor> result;
		for (const auto& screen : _screens)
		{
			const railRect rect = toServer(screen.frame);
			rdpMonitor monitor = {};
			monitor.x = rect.x;
			monitor.y = rect.y;
			monitor.width = rect.width;
			monitor.height = rect.height;
			monitor.is_primary = result.empty();
			monitor.orig_screen = static_cast<UINT32>(result.size());
			/* 1 point is about 1/72 inch */
			monitor.attributes.physicalWidth =
			    static_cast<UINT32>(toInteger(screen.frame.width / 72.0 * 25.4));
			monitor.attributes.physicalHeight =
			    static_cast<UINT32>(toInteger(screen.frame.height / 72.0 * 25.4));
			monitor.attributes.orientation = ORIENTATION_LANDSCAPE;
			monitor.attributes.desktopScaleFactor = static_cast<UINT32>(toInteger(_scale * 100));
			monitor.attributes.deviceScaleFactor = 100;
			result.push_back(monitor);
		}
		return result;
	}

	DesktopViewport::DesktopViewport(const Size& view, UINT32 width, UINT32 height)
	    : _width(static_cast<INT32>(width)), _height(static_cast<INT32>(height))
	{
		if ((view.width <= 0) || (view.height <= 0) || (width == 0) || (height == 0))
			return;
		_factor = std::max(width / view.width, height / view.height);
		_origin = { (view.width - width / _factor) / 2, (view.height - height / _factor) / 2 };
	}

	Pixel DesktopViewport::toDesktop(const Point& point) const
	{
		return clamp((point.x - _origin.x) * _factor, (point.y - _origin.y) * _factor, _width,
		             _height);
	}
} // namespace mac
