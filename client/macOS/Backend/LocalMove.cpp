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

#include "LocalMove.hpp"

#include <algorithm>
#include <limits>

namespace mac
{
	namespace
	{
		/* What the server allows is not always known. A window must not vanish. */
		constexpr double smallest = 16;

		bool movesLeft(MoveKind kind)
		{
			return (kind == MoveKind::Left) || (kind == MoveKind::TopLeft) ||
			       (kind == MoveKind::BottomLeft);
		}
		bool movesRight(MoveKind kind)
		{
			return (kind == MoveKind::Right) || (kind == MoveKind::TopRight) ||
			       (kind == MoveKind::BottomRight) || (kind == MoveKind::KeyboardSize);
		}
		bool movesTop(MoveKind kind)
		{
			return (kind == MoveKind::Top) || (kind == MoveKind::TopLeft) ||
			       (kind == MoveKind::TopRight);
		}
		bool movesBottom(MoveKind kind)
		{
			return (kind == MoveKind::Bottom) || (kind == MoveKind::BottomLeft) ||
			       (kind == MoveKind::BottomRight) || (kind == MoveKind::KeyboardSize);
		}
	} // namespace

	LocalMove::LocalMove(const WindowInfo& window, MoveKind kind, const Point& grab)
	    : _start(window.frame), _kind(kind), _grab(grab), _minimum{ smallest, smallest },
	      _maximum{ std::numeric_limits<double>::max(), std::numeric_limits<double>::max() }
	{
		if (!window.hasLimits)
			return;
		_minimum = { std::max(window.minimum.width, smallest),
			         std::max(window.minimum.height, smallest) };
		_maximum = { std::max(window.maximum.width, _minimum.width),
			         std::max(window.maximum.height, _minimum.height) };
	}

	Rect LocalMove::frame(const Point& pointer) const
	{
		const double dx = pointer.x - _grab.x;
		const double dy = pointer.y - _grab.y;
		Rect frame = _start;

		if ((_kind == MoveKind::Move) || (_kind == MoveKind::KeyboardMove))
		{
			frame.x += dx;
			frame.y += dy;
			return frame;
		}

		if (movesRight(_kind) || movesLeft(_kind))
		{
			const double wanted = _start.width + (movesRight(_kind) ? dx : -dx);
			frame.width = std::clamp(wanted, _minimum.width, _maximum.width);
			if (movesLeft(_kind))
				frame.x = _start.x + _start.width - frame.width;
		}
		/* y grows upwards */
		if (movesTop(_kind) || movesBottom(_kind))
		{
			const double wanted = _start.height + (movesTop(_kind) ? dy : -dy);
			frame.height = std::clamp(wanted, _minimum.height, _maximum.height);
			if (movesBottom(_kind))
				frame.y = _start.y + _start.height - frame.height;
		}
		return frame;
	}
} // namespace mac
