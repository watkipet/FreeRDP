/**
 * FreeRDP: A Remote Desktop Protocol Implementation
 * macOS client: remote windows as windows of macOS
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

#include <atomic>
#include <functional>
#include <map>
#include <mutex>

#include <freerdp/client/rdpgfx.h>
#include <freerdp/freerdp.h>
#include <freerdp/gdi/gfx.h>

#include "../../rail/RailWindowSystem.hpp"
#include "FrameRing.hpp"
#include "ScreenLayout.hpp"
#include "SessionObserver.hpp"

namespace mac
{
	/**
	 * Shows remote windows as windows of macOS.
	 *
	 * The user interface runs on the main thread and the connection must not wait for it. So this
	 * class keeps the place and the state of every window, and an observer passes changes on.
	 *
	 * Locks are taken in this order: what protects the pixels (the mutex of the graphics pipeline
	 * or the update lock), then the windows.
	 */
	class MacRailWindowSystem : public RailWindowSystem
	{
	  public:
		/** Runs a task soon on a thread that holds no lock. */
		using Post = std::function<void(std::function<void()>)>;

		MacRailWindowSystem(rdpContext* context, SessionObserver& observer, Post post);
		~MacRailWindowSystem() override;

		/* --- RailWindowSystem --- */

		railWindow* acquireWindow(UINT64 id) override;
		railWindow* createWindow(UINT64 id, const railRect& rect) override;
		void releaseWindow(railWindow& window) override;
		bool deleteWindow(UINT64 id) override;

		bool openWindow(railWindow& window, bool hidden) override;
		bool moveWindow(railWindow& window, const railRect& rect) override;
		bool updateArea(railWindow& window, const railRect& area) override;
		bool showWindow(railWindow& window, BYTE state) override;
		void redrawWindow(UINT64 id, UINT32 surfaceId) override;
		[[nodiscard]] railRect localRect(const railWindow& window) const override;

		void updateTitle(railWindow& window) override;
		void updateStyle(railWindow& window) override;
		void updateSizeLimits(railWindow& window) override;
		void updateVisibleRegion(railWindow& window, INT32 offsetX, INT32 offsetY) override;
		void clearVisibleRegion(railWindow& window) override;
		void confirmMaximized(railWindow& window) override;
		void setIcon(railWindow& window, const RailIcon& icon, bool isNew) override;
		void beginLocalMove(railWindow& window, UINT16 type, INT32 x, INT32 y) override;
		void endLocalMove(railWindow& window) override;

		bool enterRemoteAppMode() override;
		bool leaveRemoteAppMode() override;
		bool workArea(railRect& area) override;
		bool restack(const UINT32* ids, size_t count) override;
		bool activeWindowChanged(UINT32 id) override;
		void applicationFailed(UINT16 result) override;

		/* --- the content --- */

		/** Call it with the mutex of the graphics pipeline held. */
		void surfaceChanged(gdiGfxSurface& surface);
		void surfaceDeleted(const gdiGfxSurface& surface);
		/** Call it with the update lock held. */
		void desktopChanged(const RECTANGLE_16& rect);
		void desktopResized();

		/* --- the user --- */

		void setScreens(const ScreenLayout& screens);
		/** The area of the desktop the server has, which may still be that of other screens. */
		void setDesktop(const railRect& desktop);
		/** A point of the screen on the desktop of the server */
		[[nodiscard]] Pixel toDesktop(const Point& point) const;
		[[nodiscard]] ScreenLayout screens() const;
		/** The user moved or resized a window. */
		void setLocalRect(railWindow& window, const Rect& frame);
		/** The user finished a move. What the server wanted meanwhile does not count. */
		void finishLocalMove(railWindow& window, const Rect& frame);
		/** The user activated a window, the server will confirm it. */
		void expectActivation(UINT64 id);

		[[nodiscard]] bool isRemoteAppMode() const
		{
			return _isRemoteAppMode;
		}
		/** Why the program did not start, empty if it did. */
		[[nodiscard]] std::string failure() const;
		/** The connection is over. */
		void removeAll();

	  private:
		struct Window : railWindow
		{
			Window() : railWindow{}
			{
			}
			~Window()
			{
				rail_window_clear(this);
			}
			Window(const Window&) = delete;
			Window(Window&&) = delete;
			Window& operator=(const Window&) = delete;
			Window& operator=(Window&&) = delete;

			railRect rect = {};
			UINT64 frameRevision = 0;
			bool isOpen = false;
			bool isPublished = false;

			FrameRing ring;
			Region damage;
			Region visible;
			bool hasVisibleRegion = false;
			bool hasAlpha = false;     /**< the surface carries transparency */
			bool showsDesktop = false; /**< a part of the desktop, not a surface */
			UINT32 iconSize = 0;
			std::shared_ptr<FrameMailbox> frames = std::make_shared<FrameMailbox>();
		};

		static Window& cast(railWindow& window)
		{
			return static_cast<Window&>(window);
		}
		static bool isShown(const Window& window);
		static void damageAll(Window& window);

		[[nodiscard]] WindowInfo describe(const Window& window) const;
		void publish(Window& window);
		void draw(Window& window, FrameSource source);
		void adoptSurface(Window& window, RdpgfxClientContext* gfx);
		void useSurface(Window& window, const gdiGfxSurface& surface);
		void drawSurface(Window& window, const gdiGfxSurface& surface);
		void drawFromDesktop(Window& window);
		void drawDesktop();
		void redraw(UINT64 id);
		[[nodiscard]] bool isActivationPending() const;
		void setRemoteAppMode(bool enabled);

		rdpContext* _context;
		SessionObserver& _observer;
		Post _post;
		std::atomic<bool> _isRemoteAppMode = false;

		mutable std::recursive_mutex _mutex;
		std::map<UINT64, std::unique_ptr<Window>> _windows;
		ScreenLayout _screens;
		railRect _desktop = {};
		UINT64 _expectedActivation = 0;
		UINT64 _expectedUntil = 0;
		std::string _failure;

		FrameRing _desktopRing;
		Region _desktopDamage;
		std::shared_ptr<FrameMailbox> _desktopFrames = std::make_shared<FrameMailbox>();
	};
} // namespace mac
