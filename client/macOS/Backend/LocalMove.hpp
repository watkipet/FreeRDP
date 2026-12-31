/**
 * FreeRDP: A Remote Desktop Protocol Implementation
 * macOS client: moving and resizing a remote window locally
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

#include "Types.hpp"

namespace mac
{
	/** The server lets the client move or resize a window: where it is while the pointer moves. */
	class LocalMove
	{
	  public:
		/** @param grab where the pointer was when the move began */
		LocalMove(const WindowInfo& window, MoveKind kind, const Point& grab);

		[[nodiscard]] MoveKind kind() const
		{
			return _kind;
		}
		[[nodiscard]] Rect frame(const Point& pointer) const;

	  private:
		Rect _start;
		MoveKind _kind;
		Point _grab;
		Size _minimum;
		Size _maximum;
	};
} // namespace mac
