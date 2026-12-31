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

#include "RailIconCache.hpp"

#include <utility>

#include <freerdp/codec/color.h>

RailIconCache::RailIconCache(const rdpSettings* settings)
    : _caches(freerdp_settings_get_uint32(settings, FreeRDP_RemoteAppNumIconCaches)),
      _entriesPerCache(freerdp_settings_get_uint32(settings, FreeRDP_RemoteAppNumIconCacheEntries))
{
}

RailIcon* RailIconCache::slot(UINT32 cacheId, UINT32 cacheEntry)
{
	/*
	 * MS-RDPERP 2.2.1.2.3 Icon Info (TS_ICON_INFO)
	 *
	 * CacheId (1 byte):
	 *     If the value is 0xFFFF, the icon SHOULD NOT be cached.
	 *
	 * Yes, the spec says "0xFFFF" in the 2018-03-16 revision,
	 * but the actual protocol field is 1-byte wide.
	 */
	if (cacheId == 0xFF)
		return &_uncached;
	if ((cacheId >= _caches) || (cacheEntry >= _entriesPerCache))
		return nullptr;
	return &_entries[UINT64{ _entriesPerCache } * cacheId + cacheEntry];
}

const RailIcon* RailIconCache::find(UINT32 cacheId, UINT32 cacheEntry)
{
	return slot(cacheId, cacheEntry);
}

const RailIcon* RailIconCache::store(const ICON_INFO& info)
{
	RailIcon* icon = slot(info.cacheId, info.cacheEntry);
	if (!icon || (info.width > UINT16_MAX) || (info.height > UINT16_MAX) ||
	    (info.cbBitsColor > UINT16_MAX) || (info.cbBitsMask > UINT16_MAX) ||
	    (info.cbColorTable > UINT16_MAX))
		return nullptr;

	const size_t pixels = size_t{ info.width } * info.height;
	if (pixels == 0)
	{
		*icon = {};
		return icon;
	}
	/* Every supported format has at least a byte per pixel. Check it before allocating memory for
	 * the size the server claims. */
	if (pixels > info.cbBitsColor)
		return nullptr;

	std::vector<BYTE> bgra(pixels * 4);
	if (!freerdp_image_copy_from_icon_data(
	        bgra.data(), PIXEL_FORMAT_BGRA32, 0, 0, 0, static_cast<UINT16>(info.width),
	        static_cast<UINT16>(info.height), info.bitsColor, static_cast<UINT16>(info.cbBitsColor),
	        info.bitsMask, static_cast<UINT16>(info.cbBitsMask), info.colorTable,
	        static_cast<UINT16>(info.cbColorTable), info.bpp))
		return nullptr;

	icon->width = info.width;
	icon->height = info.height;
	icon->bgra = std::move(bgra);
	return icon;
}
