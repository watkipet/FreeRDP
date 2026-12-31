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

#include "MacRailWindowSystem.hpp"

#include <freerdp/gdi/gdi.h>
#include <freerdp/log.h>
#include <freerdp/update.h>
#include <winpr/sysinfo.h>
#include <winpr/user.h>

#define TAG CLIENT_TAG("macos.rail")

namespace mac
{
	namespace
	{
		/** How long a message of the server about another active window may be out of date. */
		constexpr UINT64 activationTimeout = 1000;

		class UpdateLock
		{
		  public:
			explicit UpdateLock(rdpContext* context) : _update(context->update)
			{
				rdp_update_lock(_update);
			}
			~UpdateLock()
			{
				rdp_update_unlock(_update);
			}
			UpdateLock(const UpdateLock&) = delete;
			UpdateLock(UpdateLock&&) = delete;
			UpdateLock& operator=(const UpdateLock&) = delete;
			UpdateLock& operator=(UpdateLock&&) = delete;

		  private:
			rdpUpdate* _update;
		};

		class PipelineLock
		{
		  public:
			explicit PipelineLock(RdpgfxClientContext* gfx) : _gfx(gfx)
			{
				EnterCriticalSection(&_gfx->mux);
			}
			~PipelineLock()
			{
				LeaveCriticalSection(&_gfx->mux);
			}
			PipelineLock(const PipelineLock&) = delete;
			PipelineLock(PipelineLock&&) = delete;
			PipelineLock& operator=(const PipelineLock&) = delete;
			PipelineLock& operator=(PipelineLock&&) = delete;

		  private:
			RdpgfxClientContext* _gfx;
		};

		WindowState toState(BYTE shownState)
		{
			switch (shownState)
			{
				case WINDOW_HIDE:
					return WindowState::Hidden;
				case WINDOW_SHOW_MINIMIZED:
					return WindowState::Minimized;
				case WINDOW_SHOW_MAXIMIZED:
					return WindowState::Maximized;
				default:
					return WindowState::Normal;
			}
		}

		bool hasSurface(UINT32 surfaceId)
		{
			return surfaceId <= UINT16_MAX;
		}

		/** Many servers leave the alpha channel empty. */
		bool usesAlpha(const gdiGfxSurface& surface, const Region& area)
		{
			for (const auto& rect : area)
			{
				const UINT32 right = std::min<UINT32>(rect.right, surface.width);
				const UINT32 bottom = std::min<UINT32>(rect.bottom, surface.height);
				for (UINT32 y = rect.top; y < bottom; y++)
				{
					const BYTE* row = surface.data + size_t{ y } * surface.scanline;
					for (UINT32 x = rect.left; x < right; x++)
					{
						if (row[size_t{ x } * 4 + 3] != 0)
							return true;
					}
				}
			}
			return false;
		}
	} // namespace

	MacRailWindowSystem::MacRailWindowSystem(rdpContext* context, SessionObserver& observer,
	                                         Post post)
	    : _context(context), _observer(observer), _post(std::move(post))
	{
	}

	MacRailWindowSystem::~MacRailWindowSystem() = default;

	/* --- the list of windows ------------------------------------------------------------------ */

	/* The mutex stays locked from acquireWindow() or createWindow() to releaseWindow(). */

	railWindow* MacRailWindowSystem::acquireWindow(UINT64 id)
	{
		_mutex.lock();
		const auto found = _windows.find(id);
		if (found != _windows.end())
			return found->second.get();
		_mutex.unlock();
		return nullptr;
	}

	railWindow* MacRailWindowSystem::createWindow(UINT64 id, const railRect& rect)
	{
		auto window = std::make_unique<Window>();
		window->windowId = id;
		window->surfaceId = UINT32_MAX;
		window->rect = rect;
		window->frameRevision = 1;

		_mutex.lock();
		auto& slot = _windows[id];
		slot = std::move(window);
		return slot.get();
	}

	void MacRailWindowSystem::releaseWindow(railWindow& /*window*/)
	{
		_mutex.unlock();
	}

	bool MacRailWindowSystem::deleteWindow(UINT64 id)
	{
		const std::lock_guard<std::recursive_mutex> lock(_mutex);
		const auto found = _windows.find(id);
		if (found == _windows.end())
			return false;
		if (found->second->isPublished)
			_observer.windowClosed(id);
		_windows.erase(found);
		return true;
	}

	void MacRailWindowSystem::removeAll()
	{
		const std::lock_guard<std::recursive_mutex> lock(_mutex);
		for (const auto& [id, window] : _windows)
		{
			if (window->isPublished)
				_observer.windowClosed(id);
		}
		_windows.clear();
		_expectedActivation = 0;
	}

	/* --- one window --------------------------------------------------------------------------- */

	bool MacRailWindowSystem::isShown(const Window& window)
	{
		return window.isOpen && (window.shownState != WINDOW_HIDE) &&
		       (window.shownState != WINDOW_SHOW_MINIMIZED);
	}

	void MacRailWindowSystem::damageAll(Window& window)
	{
		window.damage.clear();
		window.damage.add(0, 0, window.rect.width, window.rect.height);
	}

	WindowInfo MacRailWindowSystem::describe(const Window& window) const
	{
		WindowInfo info;
		info.id = window.windowId;
		info.title = window.title ? window.title : "";
		info.frame = _screens.toLocal(window.rect);
		info.frameRevision = window.frameRevision;
		info.state = toState(window.shownState);
		info.isPopup = rail_window_is_popup(&window);
		info.isTopmost = (window.dwExStyle & WS_EX_TOPMOST) != 0;
		info.isResizable = rail_window_can_resize(&window);

		const railSizeLimits limits = rail_window_size_limits(&window);
		if (limits.kind == RAIL_LIMITS_RANGE)
		{
			info.hasLimits = true;
			info.minimum = { limits.minWidth / _screens.scale(),
				             limits.minHeight / _screens.scale() };
			info.maximum = { limits.maxWidth / _screens.scale(),
				             limits.maxHeight / _screens.scale() };
		}
		return info;
	}

	void MacRailWindowSystem::publish(Window& window)
	{
		if (!window.isOpen)
			return;
		window.isPublished = true;
		_observer.windowChanged(describe(window));
	}

	bool MacRailWindowSystem::openWindow(railWindow& window, bool hidden)
	{
		auto& self = cast(window);
		self.isOpen = true;
		/* A new dialog takes over from the window the user clicked on. */
		_expectedActivation = 0;
		self.shownState = hidden ? WINDOW_HIDE : WINDOW_SHOW;
		damageAll(self);
		publish(self);
		return true;
	}

	bool MacRailWindowSystem::moveWindow(railWindow& window, const railRect& rect)
	{
		auto& self = cast(window);
		const bool isResized = (self.rect.width != rect.width) || (self.rect.height != rect.height);
		self.rect = rect;
		self.frameRevision++;
		publish(self);

		/* The place matters for a window that shows a part of the desktop. */
		if (isResized || !hasSurface(self.surfaceId))
			damageAll(self);
		return true;
	}

	bool MacRailWindowSystem::updateArea(railWindow& window, const railRect& area)
	{
		cast(window).damage.add(area.x, area.y, area.width, area.height);
		return true;
	}

	bool MacRailWindowSystem::showWindow(railWindow& window, BYTE state)
	{
		auto& self = cast(window);
		const bool wasShown = isShown(self);
		self.shownState = state;
		publish(self);
		if (!wasShown)
			damageAll(self);
		return isShown(self);
	}

	railRect MacRailWindowSystem::localRect(const railWindow& window) const
	{
		return static_cast<const Window&>(window).rect;
	}

	void MacRailWindowSystem::updateTitle(railWindow& window)
	{
		publish(cast(window));
	}

	void MacRailWindowSystem::updateStyle(railWindow& window)
	{
		publish(cast(window));
	}

	void MacRailWindowSystem::updateSizeLimits(railWindow& window)
	{
		publish(cast(window));
	}

	void MacRailWindowSystem::updateVisibleRegion(railWindow& window, INT32 offsetX, INT32 offsetY)
	{
		auto& self = cast(window);
		self.visible.clear();
		for (UINT32 i = 0; i < self.numVisibilityRects; i++)
		{
			const RECTANGLE_16& rect = self.visibilityRects[i];
			self.visible.add(INT64{ rect.left } + offsetX, INT64{ rect.top } + offsetY,
			                 rect.right - rect.left, rect.bottom - rect.top);
		}
		/* Without rectangles the server has not told what is visible. */
		self.hasVisibleRegion = !self.visible.isEmpty();
		damageAll(self);
	}

	void MacRailWindowSystem::clearVisibleRegion(railWindow& window)
	{
		auto& self = cast(window);
		self.visible.clear();
		self.hasVisibleRegion = false;
		damageAll(self);
	}

	void MacRailWindowSystem::confirmMaximized(railWindow& window)
	{
		publish(cast(window));
	}

	void MacRailWindowSystem::setIcon(railWindow& window, const RailIcon& icon, bool isNew)
	{
		/* The server sends a small and a large one. macOS scales, so keep the largest. */
		auto& self = cast(window);
		WLog_DBG(TAG, "icon of window 0x%08" PRIx64 ": %" PRIu32 "x%" PRIu32, self.windowId, icon.width,
		         icon.height);
		if ((icon.width == 0) || (icon.height == 0) || (!isNew && (icon.width < self.iconSize)))
			return;
		self.iconSize = icon.width;

		auto image = std::make_shared<Image>();
		image->width = icon.width;
		image->height = icon.height;
		image->bgra = icon.bgra;
		for (size_t i = 0; i + 3 < image->bgra.size(); i += 4)
		{
			for (size_t channel = 0; channel < 3; channel++)
				image->bgra[i + channel] = static_cast<BYTE>(
				    (UINT32{ image->bgra[i + channel] } * image->bgra[i + 3] + 127) / 255);
		}
		_observer.windowIcon(self.windowId, std::move(image));
	}

	void MacRailWindowSystem::beginLocalMove(railWindow& window, UINT16 type, INT32 x, INT32 y)
	{
		const auto& self = cast(window);
		if ((type < RAIL_WMSZ_LEFT) || (type > RAIL_WMSZ_KEYSIZE))
		{
			WLog_WARN(TAG, "unknown type of a local move: %" PRIu16, type);
			return;
		}

		/* The position is relative to the window when it moves, otherwise it is on the screen. */
		const bool isMove = (type == RAIL_WMSZ_MOVE);
		const Point grab =
		    _screens.toLocal(isMove ? self.rect.x + x : x, isMove ? self.rect.y + y : y);
		_observer.windowMoveBegan(describe(self), static_cast<MoveKind>(type), grab);
	}

	void MacRailWindowSystem::endLocalMove(railWindow& window)
	{
		_observer.windowMoveCancelled(window.windowId);
	}

	void MacRailWindowSystem::setLocalRect(railWindow& window, const Rect& frame)
	{
		auto& self = cast(window);
		const railRect rect = _screens.toServer(frame);
		const bool isResized = (self.rect.width != rect.width) || (self.rect.height != rect.height);
		self.rect = rect;
		if (isResized)
			damageAll(self);
	}

	void MacRailWindowSystem::finishLocalMove(railWindow& window, const Rect& frame)
	{
		auto& self = cast(window);
		setLocalRect(window, frame);
		self.frameRevision++;
		publish(self);
	}

	/* --- all windows -------------------------------------------------------------------------- */

	void MacRailWindowSystem::setRemoteAppMode(bool enabled)
	{
		if (_isRemoteAppMode.exchange(enabled) == enabled)
			return;
		_observer.desktopVisible(!enabled);
		if (enabled)
			return;

		const UpdateLock updateLock(_context);
		const std::lock_guard<std::recursive_mutex> lock(_mutex);
		const rdpGdi* gdi = _context->gdi;
		if (!gdi)
			return;
		_desktopDamage.add(0, 0, gdi->width, gdi->height);
		drawDesktop();
	}

	bool MacRailWindowSystem::enterRemoteAppMode()
	{
		setRemoteAppMode(true);
		return true;
	}

	bool MacRailWindowSystem::leaveRemoteAppMode()
	{
		setRemoteAppMode(false);
		return true;
	}

	bool MacRailWindowSystem::workArea(railRect& area)
	{
		const std::lock_guard<std::recursive_mutex> lock(_mutex);
		if (!_isRemoteAppMode || _screens.isEmpty())
			return false;
		area = _screens.workArea();
		return true;
	}

	bool MacRailWindowSystem::restack(const UINT32* ids, size_t count)
	{
		const std::lock_guard<std::recursive_mutex> lock(_mutex);
		/* The window the user just clicked on would go down and come back. */
		if (isActivationPending() && (count > 0) && (ids[0] != _expectedActivation))
			return true;
		const std::vector<uint64_t> windows(ids, ids + count);
		_observer.windowsOrdered(windows);
		return true;
	}

	bool MacRailWindowSystem::isActivationPending() const
	{
		return (_expectedActivation != 0) && (winpr_GetTickCount64() < _expectedUntil);
	}

	void MacRailWindowSystem::expectActivation(UINT64 id)
	{
		const std::lock_guard<std::recursive_mutex> lock(_mutex);
		_expectedActivation = id;
		_expectedUntil = winpr_GetTickCount64() + activationTimeout;
	}

	bool MacRailWindowSystem::activeWindowChanged(UINT32 id)
	{
		const std::lock_guard<std::recursive_mutex> lock(_mutex);
		/* The user may already have clicked on the next window when the server confirms the
		 * previous one. Following it would make the two take the keyboard from each other. */
		if (isActivationPending() && (_expectedActivation != id))
			return true;
		_expectedActivation = 0;
		if (_windows.count(id) > 0)
			_observer.windowActivated(id);
		return true;
	}

	void MacRailWindowSystem::applicationFailed(UINT16 result)
	{
		const char* reason = "The server could not start the program.";
		switch (result)
		{
			case RAIL_EXEC_E_NOT_IN_ALLOWLIST:
				reason = "The server does not allow this program as a RemoteApp.";
				break;
			case RAIL_EXEC_E_FILE_NOT_FOUND:
				reason = "The server did not find the program.";
				break;
			case RAIL_EXEC_E_SESSION_LOCKED:
				reason = "The session on the server is locked.";
				break;
			default:
				break;
		}
		const std::lock_guard<std::recursive_mutex> lock(_mutex);
		_failure = reason;
	}

	std::string MacRailWindowSystem::failure() const
	{
		const std::lock_guard<std::recursive_mutex> lock(_mutex);
		return _failure;
	}

	void MacRailWindowSystem::setScreens(const ScreenLayout& screens)
	{
		const std::lock_guard<std::recursive_mutex> lock(_mutex);
		_screens = screens;
	}

	void MacRailWindowSystem::setDesktop(const railRect& desktop)
	{
		const std::lock_guard<std::recursive_mutex> lock(_mutex);
		_desktop = desktop;
	}

	Pixel MacRailWindowSystem::toDesktop(const Point& point) const
	{
		const std::lock_guard<std::recursive_mutex> lock(_mutex);
		return _screens.toDesktop(point, _desktop);
	}

	ScreenLayout MacRailWindowSystem::screens() const
	{
		const std::lock_guard<std::recursive_mutex> lock(_mutex);
		return _screens;
	}

	/* --- the content -------------------------------------------------------------------------- */

	void MacRailWindowSystem::draw(Window& window, FrameSource source)
	{
		/* Nobody sees it. showWindow() asks for the whole window later. */
		if (!isShown(window) || window.damage.isEmpty())
			return;
		if ((window.rect.width <= 0) || (window.rect.height <= 0))
			return;

		if (window.hasVisibleRegion)
			source.visible = &window.visible;
		window.ring.resize(static_cast<UINT32>(window.rect.width),
		                   static_cast<UINT32>(window.rect.height));
		auto frame = window.ring.draw(window.damage, source);
		if (!frame)
			return;
		window.damage.clear();
		if (window.frames->put(std::move(frame)))
			_observer.windowFrame(window.windowId, window.frames);
	}

	void MacRailWindowSystem::drawSurface(Window& window, const gdiGfxSurface& surface)
	{
		/* A blit of the whole surface tells the offset between window and surface. */
		const RECTANGLE_16 all = { 0, 0, static_cast<UINT16>(std::min(surface.width, 0xFFFFu)),
			                       static_cast<UINT16>(std::min(surface.height, 0xFFFFu)) };
		railBlit blit = {};
		if (!rail_window_map_surface(&window, surface.mappedWidth, surface.mappedHeight,
		                             static_cast<UINT32>(window.rect.width),
		                             static_cast<UINT32>(window.rect.height), &all, &blit))
			return;

		/* Only menus and layered windows are translucent, the others leave garbage in there. */
		const bool canBeTranslucent =
		    rail_window_is_popup(&window) || ((window.dwExStyle & WS_EX_LAYERED) != 0);
		if (canBeTranslucent && !window.hasAlpha && usesAlpha(surface, window.damage))
		{
			window.hasAlpha = true;
			damageAll(window);
		}

		FrameSource source;
		source.data = surface.data;
		source.stride = surface.scanline;
		source.width = static_cast<INT32>(std::min(surface.mappedWidth, surface.width));
		source.height = static_cast<INT32>(std::min(surface.mappedHeight, surface.height));
		source.offsetX = blit.srcX - blit.dstX;
		source.offsetY = blit.srcY - blit.dstY;
		source.hasAlpha = canBeTranslucent && window.hasAlpha;
		draw(window, source);
	}

	void MacRailWindowSystem::drawFromDesktop(Window& window)
	{
		const rdpGdi* gdi = _context->gdi;
		if (!gdi || !gdi->primary_buffer)
			return;
		const railRect& desktop = _desktop;
		FrameSource source;
		source.data = gdi->primary_buffer;
		source.stride = gdi->stride;
		source.width = gdi->width;
		source.height = gdi->height;
		source.offsetX = window.rect.x - desktop.x;
		source.offsetY = window.rect.y - desktop.y;
		draw(window, source);
	}

	void MacRailWindowSystem::redrawWindow(UINT64 id, UINT32 /*surfaceId*/)
	{
		/* A window order arrives with the update lock held. The graphics pipeline takes that lock
		 * while it holds its own mutex, so waiting for the mutex here could last forever. */
		_post([this, id] { redraw(id); });
	}

	/** The surface may have been there before the window. */
	void MacRailWindowSystem::adoptSurface(Window& window, RdpgfxClientContext* gfx)
	{
		UINT16* ids = nullptr;
		UINT16 count = 0;
		if (!gfx->GetSurfaceIds || (gfx->GetSurfaceIds(gfx, &ids, &count) != CHANNEL_RC_OK))
			return;
		for (UINT16 i = 0; i < count; i++)
		{
			const auto* surface =
			    static_cast<const gdiGfxSurface*>(gfx->GetSurfaceData(gfx, ids[i]));
			if (surface && surface->windowMapped && (surface->windowId == window.windowId))
				useSurface(window, *surface);
		}
		free(ids);
	}

	void MacRailWindowSystem::useSurface(Window& window, const gdiGfxSurface& surface)
	{
		if (window.surfaceId == surface.surfaceId)
			return;
		window.surfaceId = surface.surfaceId;
		window.showsDesktop = false;
		window.hasAlpha = false;
		damageAll(window);
	}

	void MacRailWindowSystem::redraw(UINT64 id)
	{
		rdpGdi* gdi = _context->gdi;
		if (!gdi)
			return;

		if (RdpgfxClientContext* gfx = gdi->gfx)
		{
			const PipelineLock pipelineLock(gfx);
			const std::lock_guard<std::recursive_mutex> lock(_mutex);
			const auto found = _windows.find(id);
			if (found == _windows.end())
				return;
			if (!hasSurface(found->second->surfaceId))
				adoptSurface(*found->second, gfx);
			const UINT32 surfaceId = found->second->surfaceId;
			if (hasSurface(surfaceId))
			{
				const auto* surface = static_cast<const gdiGfxSurface*>(
				    gfx->GetSurfaceData(gfx, static_cast<UINT16>(surfaceId)));
				if (surface && surface->windowMapped && (surface->windowId == id))
					drawSurface(*found->second, *surface);
				return;
			}
			/* The surface follows, there is nothing on the desktop. */
			if (!found->second->showsDesktop)
				return;
		}

		const UpdateLock updateLock(_context);
		const std::lock_guard<std::recursive_mutex> lock(_mutex);
		const auto found = _windows.find(id);
		if ((found != _windows.end()) && !hasSurface(found->second->surfaceId))
			drawFromDesktop(*found->second);
	}

	void MacRailWindowSystem::surfaceChanged(gdiGfxSurface& surface)
	{
		const std::lock_guard<std::recursive_mutex> lock(_mutex);
		const auto found = _windows.find(surface.windowId);
		if (found == _windows.end())
		{
			region16_clear(&surface.invalidRegion);
			return;
		}

		Window& window = *found->second;
		useSurface(window, surface);

		UINT32 count = 0;
		const RECTANGLE_16* rects = region16_rects(&surface.invalidRegion, &count);
		for (UINT32 i = 0; i < count; i++)
		{
			railBlit blit = {};
			if (rail_window_map_surface(&window, surface.mappedWidth, surface.mappedHeight,
			                            static_cast<UINT32>(window.rect.width),
			                            static_cast<UINT32>(window.rect.height), &rects[i], &blit))
				window.damage.add(blit.dstX, blit.dstY, blit.width, blit.height);
		}
		region16_clear(&surface.invalidRegion);
		drawSurface(window, surface);
	}

	void MacRailWindowSystem::surfaceDeleted(const gdiGfxSurface& surface)
	{
		if (!surface.windowMapped)
			return;
		const std::lock_guard<std::recursive_mutex> lock(_mutex);
		const auto found = _windows.find(surface.windowId);
		/* The server may already have mapped another surface to the window. */
		if ((found != _windows.end()) && (found->second->surfaceId == surface.surfaceId))
			found->second->surfaceId = UINT32_MAX;
	}

	void MacRailWindowSystem::drawDesktop()
	{
		const rdpGdi* gdi = _context->gdi;
		if (!gdi || !gdi->primary_buffer || _desktopDamage.isEmpty())
			return;
		_desktopRing.resize(static_cast<UINT32>(gdi->width), static_cast<UINT32>(gdi->height));

		FrameSource source;
		source.data = gdi->primary_buffer;
		source.stride = gdi->stride;
		source.width = gdi->width;
		source.height = gdi->height;
		auto frame = _desktopRing.draw(_desktopDamage, source);
		if (!frame)
			return;
		_desktopDamage.clear();
		if (_desktopFrames->put(std::move(frame)))
			_observer.desktopFrame(_desktopFrames);
	}

	void MacRailWindowSystem::desktopChanged(const RECTANGLE_16& rect)
	{
		const std::lock_guard<std::recursive_mutex> lock(_mutex);
		if (!_isRemoteAppMode)
		{
			_desktopDamage.add(rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top);
			drawDesktop();
			return;
		}

		const railRect& desktop = _desktop;
		for (const auto& [id, window] : _windows)
		{
			if (hasSurface(window->surfaceId))
				continue;
			const railRect onDesktop = { window->rect.x - desktop.x, window->rect.y - desktop.y,
				                         window->rect.width, window->rect.height };
			railRect area = {};
			if (!rail_window_intersect(&onDesktop, &rect, &area))
				continue;
			window->showsDesktop = true;
			window->damage.add(area.x, area.y, area.width, area.height);
			drawFromDesktop(*window);
		}
	}

	void MacRailWindowSystem::desktopResized()
	{
		const std::lock_guard<std::recursive_mutex> lock(_mutex);
		const rdpGdi* gdi = _context->gdi;
		if (!gdi)
			return;
		_observer.desktopResized(static_cast<uint32_t>(gdi->width),
		                         static_cast<uint32_t>(gdi->height), _screens.scale());
		/* The new buffer is white. It is shown with the first update from the server. */
		_desktopDamage.clear();
		_desktopDamage.add(0, 0, gdi->width, gdi->height);
	}
} // namespace mac
