/**
 * FreeRDP: A Remote Desktop Protocol Implementation
 * macOS client: drawing pictures for the window server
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

#include "FrameRing.hpp"

#include <cstring>

#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOReturn.h>

namespace mac
{
	namespace
	{
		constexpr UINT32 bytesPerPixel = 4;

		void copyRow(BYTE* dst, const BYTE* src, size_t pixels, bool hasAlpha)
		{
			if (hasAlpha)
			{
				memcpy(dst, src, pixels * bytesPerPixel);
				return;
			}
			for (size_t i = 0; i < pixels; i++)
			{
				UINT32 pixel = 0;
				memcpy(&pixel, src + i * bytesPerPixel, sizeof(pixel));
				pixel |= 0xFF000000u;
				memcpy(dst + i * bytesPerPixel, &pixel, sizeof(pixel));
			}
		}

		void copyRect(BYTE* dst, size_t stride, const RECTANGLE_16& rect, const FrameSource& source)
		{
			const INT32 left = std::max<INT32>(rect.left, -source.offsetX);
			const INT32 right = std::min<INT32>(rect.right, source.width - source.offsetX);
			const INT32 top = std::max<INT32>(rect.top, -source.offsetY);
			const INT32 bottom = std::min<INT32>(rect.bottom, source.height - source.offsetY);
			if (right <= left)
				return;
			for (INT32 y = top; y < bottom; y++)
			{
				const BYTE* src = source.data +
				                  static_cast<size_t>(y + source.offsetY) * source.stride +
				                  static_cast<size_t>(left + source.offsetX) * bytesPerPixel;
				copyRow(dst + static_cast<size_t>(y) * stride +
				            static_cast<size_t>(left) * bytesPerPixel,
				        src, static_cast<size_t>(right - left), source.hasAlpha);
			}
		}

		void clearRect(BYTE* dst, size_t stride, const RECTANGLE_16& rect)
		{
			for (size_t y = rect.top; y < rect.bottom; y++)
				memset(dst + y * stride + size_t{ rect.left } * bytesPerPixel, 0,
				       size_t{ bytesPerPixel } * (rect.right - rect.left));
		}
	} // namespace

	FrameRing::~FrameRing()
	{
		clear();
	}

	void FrameRing::clear()
	{
		for (auto& slot : _slots)
		{
			if (slot.surface)
				CFRelease(slot.surface);
			slot = {};
		}
	}

	void FrameRing::resize(UINT32 width, UINT32 height)
	{
		if ((width == _width) && (height == _height))
			return;
		clear();
		_width = width;
		_height = height;
	}

	bool FrameRing::allocate(Slot& slot) const
	{
		const auto number = [](size_t value)
		{
			const auto number = static_cast<int64_t>(value);
			return CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt64Type, &number);
		};
		const size_t stride =
		    IOSurfaceAlignProperty(kIOSurfaceBytesPerRow, size_t{ _width } * bytesPerPixel);
		const void* keys[] = { kIOSurfaceWidth, kIOSurfaceHeight, kIOSurfaceBytesPerElement,
			                   kIOSurfaceBytesPerRow, kIOSurfacePixelFormat };
		const void* values[] = { number(_width), number(_height), number(bytesPerPixel),
			                     number(stride), number('BGRA') };
		CFDictionaryRef properties =
		    CFDictionaryCreate(kCFAllocatorDefault, keys, values, std::size(keys),
		                       &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
		slot.surface = IOSurfaceCreate(properties);
		CFRelease(properties);
		for (const void* value : values)
			CFRelease(value);

		slot.damage.clear();
		slot.damage.add(0, 0, _width, _height);
		return slot.surface != nullptr;
	}

	FrameRing::Slot* FrameRing::freeSlot()
	{
		Slot* oldest = nullptr;
		for (auto& slot : _slots)
		{
			if (!slot.surface)
				return allocate(slot) ? &slot : oldest;
			if (!IOSurfaceIsInUse(slot.surface))
				return &slot;
			if (!oldest || (slot.drawn < oldest->drawn))
				oldest = &slot;
		}
		return oldest;
	}

	std::shared_ptr<Frame> FrameRing::draw(const Region& damage, const FrameSource& source)
	{
		if ((_width == 0) || (_height == 0) || !source.data)
			return nullptr;

		for (auto& slot : _slots)
		{
			if (slot.surface)
				slot.damage.add(damage);
		}
		Slot* slot = freeSlot();
		if (!slot || (IOSurfaceLock(slot->surface, 0, nullptr) != kIOReturnSuccess))
			return nullptr;

		auto* dst = static_cast<BYTE*>(IOSurfaceGetBaseAddress(slot->surface));
		const size_t stride = IOSurfaceGetBytesPerRow(slot->surface);
		const RECTANGLE_16 bounds = { 0, 0, static_cast<UINT16>(std::min(_width, 0xFFFFu)),
			                          static_cast<UINT16>(std::min(_height, 0xFFFFu)) };
		const Region dirty = slot->damage.intersected(bounds);
		for (const auto& rect : dirty)
		{
			if (!source.visible)
			{
				copyRect(dst, stride, rect, source);
				continue;
			}
			clearRect(dst, stride, rect);
			for (const auto& visible : source.visible->intersected(rect))
				copyRect(dst, stride, visible, source);
		}
		IOSurfaceUnlock(slot->surface, 0, nullptr);

		slot->damage.clear();
		slot->drawn = ++_counter;
		return std::make_shared<Frame>(slot->surface);
	}
} // namespace mac
