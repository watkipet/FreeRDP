/**
 * FreeRDP: A Remote Desktop Protocol Implementation
 * macOS client: pictures for the window server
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

/* The user interface includes this as well, so nothing of FreeRDP in here. */

#include <memory>
#include <mutex>

#include <IOSurface/IOSurfaceRef.h>

namespace mac
{
	/** A picture for the window server. Nobody draws into the surface while a Frame refers to it.
	 */
	class Frame
	{
	  public:
		explicit Frame(IOSurfaceRef surface);
		~Frame();
		Frame(const Frame&) = delete;
		Frame(Frame&&) = delete;
		Frame& operator=(const Frame&) = delete;
		Frame& operator=(Frame&&) = delete;

		[[nodiscard]] IOSurfaceRef surface() const
		{
			return _surface;
		}

	  private:
		IOSurfaceRef _surface;
	};

	/** Hands the latest frame from the connection to the user interface, older ones are skipped. */
	class FrameMailbox
	{
	  public:
		/** @return false if the previous frame has not been taken yet: no new message is needed */
		[[nodiscard]] bool put(std::shared_ptr<Frame> frame);
		[[nodiscard]] std::shared_ptr<Frame> take();

	  private:
		std::mutex _mutex;
		std::shared_ptr<Frame> _frame;
	};
} // namespace mac
