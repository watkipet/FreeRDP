/**
 * FreeRDP: A Remote Desktop Protocol Implementation
 * macOS client: a set of rectangles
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

#include <algorithm>

#include <freerdp/codec/region.h>
#include <winpr/wtypes.h>

namespace mac
{
	/** A REGION16 that cleans up after itself. */
	class Region
	{
	  public:
		Region()
		{
			region16_init(&_region);
		}
		~Region()
		{
			region16_uninit(&_region);
		}
		Region(const Region& other) : Region()
		{
			*this = other;
		}
		Region& operator=(const Region& other)
		{
			if (this != &other)
				(void)region16_copy(&_region, &other._region);
			return *this;
		}

		void clear()
		{
			region16_clear(&_region);
		}
		void add(INT64 x, INT64 y, INT64 width, INT64 height)
		{
			const RECTANGLE_16 rect = { clamp(x), clamp(y), clamp(x + width), clamp(y + height) };
			if ((rect.right > rect.left) && (rect.bottom > rect.top))
				(void)region16_union_rect(&_region, &_region, &rect);
		}
		void add(const Region& other)
		{
			for (const auto& rect : other)
				(void)region16_union_rect(&_region, &_region, &rect);
		}
		[[nodiscard]] Region intersected(const RECTANGLE_16& rect) const
		{
			Region result;
			(void)region16_intersect_rect(&result._region, &_region, &rect);
			return result;
		}
		[[nodiscard]] bool isEmpty() const
		{
			return region16_is_empty(&_region);
		}

		[[nodiscard]] const RECTANGLE_16* begin() const
		{
			return region16_rects(&_region, nullptr);
		}
		[[nodiscard]] const RECTANGLE_16* end() const
		{
			return begin() + region16_n_rects(&_region);
		}

	  private:
		static UINT16 clamp(INT64 value)
		{
			return static_cast<UINT16>(std::clamp<INT64>(value, 0, UINT16_MAX));
		}

		REGION16 _region = {};
	};
} // namespace mac
