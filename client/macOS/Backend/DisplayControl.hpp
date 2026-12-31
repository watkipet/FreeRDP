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

#pragma once

#include <mutex>
#include <optional>
#include <vector>

#include <freerdp/client/disp.h>
#include <freerdp/settings_types.h>

#include "../../rail/rail_window.h"

namespace mac
{
	/** Asks the server for another size of the desktop. */
	class DisplayControl
	{
	  public:
		/** The channel is open. */
		void attach(DispClientContext* channel);
		void detach();

		/** What the server has or was asked for last. */
		void setCurrent(std::vector<rdpMonitor> monitors);
		/** The area these cover. */
		[[nodiscard]] railRect desktop() const;
		/** Takes effect in send(). */
		void request(std::vector<rdpMonitor> monitors);
		/** One monitor of this size. */
		void request(UINT32 width, UINT32 height, UINT32 scalePercent);

		/** Send what was requested. A user who drags the edge of a window asks for many sizes, so
		 *  this takes only one from time to time.
		 *
		 *  @param now a monotonic time in ms
		 *  @return in how many ms to call again, if so
		 */
		std::optional<UINT32> send(UINT64 now);

		[[nodiscard]] static rdpMonitor monitor(UINT32 width, UINT32 height, UINT32 scalePercent);

	  private:
		static UINT capabilities(DispClientContext* channel, UINT32 maxMonitors, UINT32 factorA,
		                         UINT32 factorB);

		mutable std::mutex _mutex;
		DispClientContext* _channel = nullptr;
		bool _isReady = false;
		std::vector<rdpMonitor> _current;
		std::optional<std::vector<rdpMonitor>> _requested;
		UINT64 _sent = 0;
	};
} // namespace mac
