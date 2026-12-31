/**
 * FreeRDP: A Remote Desktop Protocol Implementation
 * RemoteApp: cache of window icons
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

#include <unordered_map>

#include <freerdp/settings.h>
#include <freerdp/window.h>

#include "RailWindowSystem.hpp"

/** The icons the server can refer to again, MS-RDPERP 2.2.1.2.3 and 2.2.1.2.4. */
class RailIconCache
{
  public:
	explicit RailIconCache(const rdpSettings* settings);

	/** Decode an icon and keep it. @return nullptr if the order is invalid */
	[[nodiscard]] const RailIcon* store(const ICON_INFO& info);
	[[nodiscard]] const RailIcon* find(UINT32 cacheId, UINT32 cacheEntry);

  private:
	[[nodiscard]] RailIcon* slot(UINT32 cacheId, UINT32 cacheEntry);

	UINT32 _caches;
	UINT32 _entriesPerCache;
	/* The server decides how many there may be: only those it uses take memory. */
	std::unordered_map<UINT64, RailIcon> _entries;
	RailIcon _uncached;
};
