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

#include "Frame.hpp"

namespace mac
{
	/* --- Frame -------------------------------------------------------------------------------- */

	Frame::Frame(IOSurfaceRef surface) : _surface(surface)
	{
		CFRetain(_surface);
		IOSurfaceIncrementUseCount(_surface);
	}

	Frame::~Frame()
	{
		IOSurfaceDecrementUseCount(_surface);
		CFRelease(_surface);
	}

	/* --- FrameMailbox ------------------------------------------------------------------------- */

	bool FrameMailbox::put(std::shared_ptr<Frame> frame)
	{
		const std::lock_guard<std::mutex> lock(_mutex);
		const bool wasEmpty = !_frame;
		_frame = std::move(frame);
		return wasEmpty;
	}

	std::shared_ptr<Frame> FrameMailbox::take()
	{
		const std::lock_guard<std::mutex> lock(_mutex);
		return std::move(_frame);
	}
} // namespace mac
