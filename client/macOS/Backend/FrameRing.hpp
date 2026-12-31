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

#pragma once

#include <array>
#include <memory>

#include "Frame.hpp"
#include "Region.hpp"

namespace mac
{
	/** Where the pixels of a window are. The offset leads from the window to the source. */
	struct FrameSource
	{
		const BYTE* data = nullptr; /**< B G R A */
		UINT32 stride = 0;
		INT32 width = 0;
		INT32 height = 0;
		INT32 offsetX = 0;
		INT32 offsetY = 0;
		bool hasAlpha = false;
		/** The rest of the window is transparent; nullptr if all of it is visible. */
		const Region* visible = nullptr;
	};

	/** A few surfaces of the same content that take turns, so that none is changed on screen. */
	class FrameRing
	{
	  public:
		FrameRing() = default;
		~FrameRing();
		FrameRing(const FrameRing&) = delete;
		FrameRing(FrameRing&&) = delete;
		FrameRing& operator=(const FrameRing&) = delete;
		FrameRing& operator=(FrameRing&&) = delete;

		/** Everything has to be drawn again if the size changes. */
		void resize(UINT32 width, UINT32 height);
		/** @param damage what changed since the last call
		 *  @return nullptr without a size or without memory */
		[[nodiscard]] std::shared_ptr<Frame> draw(const Region& damage, const FrameSource& source);

	  private:
		struct Slot
		{
			IOSurfaceRef surface = nullptr;
			Region damage;
			UINT64 drawn = 0;
		};

		void clear();
		Slot* freeSlot();
		bool allocate(Slot& slot) const;

		/* One on screen, one the window server is about to show, one in the mailbox, one to draw */
		std::array<Slot, 4> _slots;
		UINT32 _width = 0;
		UINT32 _height = 0;
		UINT64 _counter = 0;
	};
} // namespace mac
