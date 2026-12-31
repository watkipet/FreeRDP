/**
 * FreeRDP: A Remote Desktop Protocol Implementation
 * macOS client: one connection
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

#include <memory>
#include <string>
#include <vector>

#include "Types.hpp"

namespace mac
{
	class SessionObserver;

	/** Where the pointer is: on the screen, or in the view that shows the desktop. */
	struct Pointer
	{
		Point position;
		/** Without a size the position is on the screen, otherwise it counts from the upper left
		 *  corner of a view of this size. */
		Size view;
	};

	/**
	 * One connection to a server, from start() to SessionObserver::ended().
	 *
	 * All functions return at once, the thread of the connection does the work. Only the destructor
	 * waits for that thread.
	 */
	class Session
	{
	  public:
		/** @param observer has to outlive the session */
		explicit Session(SessionObserver& observer);
		~Session();
		Session(const Session&) = delete;
		Session(Session&&) = delete;
		Session& operator=(const Session&) = delete;
		Session& operator=(Session&&) = delete;

		enum class Configuration
		{
			Ready,
			Printed, /**< the arguments asked for a help text or the like, there is nothing to do */
			Invalid
		};
		[[nodiscard]] Configuration configure(const ConnectionRequest& request);
		[[nodiscard]] std::string host() const;
		[[nodiscard]] bool isRemoteApp() const;
		[[nodiscard]] bool isFullScreen() const;

		/** Call it before start() and whenever the screens change.
		 *  @param screens the main screen first; @param scale pixels per point */
		void setScreens(std::vector<Screen> screens, double scale);
		[[nodiscard]] bool start();
		/** Disconnect or give up connecting. */
		void stop();

		/* --- input --- */

		void movePointer(const Pointer& pointer);
		void pressButton(MouseButton button, bool down, const Pointer& pointer);
		/** Upwards and to the left are positive, as in NSEvent.
		 *  @param isPrecise in points instead of lines */
		void scroll(double deltaX, double deltaY, bool isPrecise);
		void pressKey(uint16_t keyCode, bool down, bool repeat, bool isIso);
		void changeModifiers(uint64_t flags);
		/** Control and a key, for the shortcuts in the menu. */
		void sendControlShortcut(uint16_t keyCode);
		void focusGained(uint64_t modifierFlags);
		void focusLost();

		/* --- the desktop --- */

		/** The user changed the size of the view, in points. */
		void resizeDesktop(const Size& view);

		/* --- the windows of RemoteApp --- */

		void moveWindow(uint64_t id, const Rect& frame);
		void endLocalMove(uint64_t id, MoveKind kind, const Rect& frame, const Point& pointer);
		void activateWindow(uint64_t id, bool active);
		void minimizeWindow(uint64_t id);
		void restoreWindow(uint64_t id);
		void closeWindow(uint64_t id);

		/* --- the clipboard --- */

		void clipboardChanged(bool hasText, bool hasImage);

	  private:
		class Impl;
		std::unique_ptr<Impl> _impl;
	};
} // namespace mac
