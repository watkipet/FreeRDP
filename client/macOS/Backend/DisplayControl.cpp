/**
 * FreeRDP: A Remote Desktop Protocol Implementation
 * macOS client: the size of the remote desktop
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

#include "DisplayControl.hpp"

#include <algorithm>
#include <cmath>

#include <freerdp/channels/log.h>
#include <freerdp/log.h>
#include <freerdp/settings.h>

#define TAG CLIENT_TAG("macos.disp")

namespace mac
{
	namespace
	{
		constexpr UINT64 minimumDelay = 500;

		bool isSame(const rdpMonitor& a, const rdpMonitor& b)
		{
			return (a.x == b.x) && (a.y == b.y) && (a.width == b.width) && (a.height == b.height) &&
			       (a.attributes.desktopScaleFactor == b.attributes.desktopScaleFactor);
		}

		DISPLAY_CONTROL_MONITOR_LAYOUT toLayout(const rdpMonitor& monitor)
		{
			DISPLAY_CONTROL_MONITOR_LAYOUT layout = {};
			layout.Flags = monitor.is_primary ? DISPLAY_CONTROL_MONITOR_PRIMARY : 0;
			layout.Left = monitor.x;
			layout.Top = monitor.y;
			layout.Width = static_cast<UINT32>(monitor.width);
			layout.Height = static_cast<UINT32>(monitor.height);
			layout.PhysicalWidth = monitor.attributes.physicalWidth;
			layout.PhysicalHeight = monitor.attributes.physicalHeight;
			layout.Orientation = ORIENTATION_LANDSCAPE;
			layout.DesktopScaleFactor = monitor.attributes.desktopScaleFactor;
			layout.DeviceScaleFactor = monitor.attributes.deviceScaleFactor;
			return layout;
		}
	} // namespace

	rdpMonitor DisplayControl::monitor(UINT32 width, UINT32 height, UINT32 scalePercent)
	{
		rdpMonitor monitor = {};
		/* The protocol wants an even width between 200 and 8192. */
		monitor.width = static_cast<INT32>(std::clamp<UINT32>(width, 200, 8192) & ~1u);
		monitor.height = static_cast<INT32>(std::clamp<UINT32>(height, 200, 8192));
		monitor.is_primary = TRUE;
		const double perPixel = 25.4 / 72.0 * 100.0 / std::max<UINT32>(scalePercent, 1);
		monitor.attributes.physicalWidth =
		    static_cast<UINT32>(std::lround(monitor.width * perPixel));
		monitor.attributes.physicalHeight =
		    static_cast<UINT32>(std::lround(monitor.height * perPixel));
		monitor.attributes.desktopScaleFactor = scalePercent;
		monitor.attributes.deviceScaleFactor = 100;
		return monitor;
	}

	void DisplayControl::attach(DispClientContext* channel)
	{
		const std::lock_guard<std::mutex> lock(_mutex);
		_channel = channel;
		_isReady = false;
		channel->custom = this;
		channel->DisplayControlCaps = capabilities;
	}

	void DisplayControl::detach()
	{
		const std::lock_guard<std::mutex> lock(_mutex);
		if (_channel)
			_channel->custom = nullptr;
		_channel = nullptr;
		_isReady = false;
	}

	UINT DisplayControl::capabilities(DispClientContext* channel, UINT32 maxMonitors,
	                                  UINT32 /*factorA*/, UINT32 /*factorB*/)
	{
		auto* self = static_cast<DisplayControl*>(channel->custom);
		if (!self)
			return CHANNEL_RC_OK;
		WLog_DBG(TAG, "the server supports up to %" PRIu32 " monitors", maxMonitors);
		const std::lock_guard<std::mutex> lock(self->_mutex);
		self->_isReady = true;
		return CHANNEL_RC_OK;
	}

	void DisplayControl::setCurrent(std::vector<rdpMonitor> monitors)
	{
		const std::lock_guard<std::mutex> lock(_mutex);
		_current = std::move(monitors);
	}

	railRect DisplayControl::desktop() const
	{
		const std::lock_guard<std::mutex> lock(_mutex);
		if (_current.empty())
			return {};
		INT32 left = INT32_MAX;
		INT32 top = INT32_MAX;
		INT32 right = INT32_MIN;
		INT32 bottom = INT32_MIN;
		for (const auto& monitor : _current)
		{
			left = std::min(left, monitor.x);
			top = std::min(top, monitor.y);
			right = std::max(right, monitor.x + monitor.width);
			bottom = std::max(bottom, monitor.y + monitor.height);
		}
		return { left, top, right - left, bottom - top };
	}

	void DisplayControl::request(std::vector<rdpMonitor> monitors)
	{
		const std::lock_guard<std::mutex> lock(_mutex);
		_requested = std::move(monitors);
	}

	void DisplayControl::request(UINT32 width, UINT32 height, UINT32 scalePercent)
	{
		request(std::vector<rdpMonitor>{ monitor(width, height, scalePercent) });
	}

	std::optional<UINT32> DisplayControl::send(UINT64 now)
	{
		const std::lock_guard<std::mutex> lock(_mutex);
		if (!_requested || !_channel)
			return std::nullopt;
		if (std::equal(_requested->begin(), _requested->end(), _current.begin(), _current.end(),
		               isSame))
		{
			_requested.reset();
			return std::nullopt;
		}
		/* Nothing wakes up the caller when the capabilities arrive, so let it ask again. */
		if (!_isReady)
			return static_cast<UINT32>(minimumDelay);
		if ((_sent != 0) && (now < _sent + minimumDelay))
			return static_cast<UINT32>(_sent + minimumDelay - now);

		std::vector<DISPLAY_CONTROL_MONITOR_LAYOUT> layouts;
		for (const auto& monitor : *_requested)
			layouts.push_back(toLayout(monitor));
		if (_channel->SendMonitorLayout(_channel, static_cast<UINT32>(layouts.size()),
		                                layouts.data()) != CHANNEL_RC_OK)
			WLog_WARN(TAG, "could not send the layout of the monitors");
		_current = std::move(*_requested);
		_requested.reset();
		_sent = now;
		return std::nullopt;
	}
} // namespace mac
