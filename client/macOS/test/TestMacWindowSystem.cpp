/**
 * FreeRDP: A Remote Desktop Protocol Implementation
 * macOS client: test of remote windows and their content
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

#include <cstring>

#include <freerdp/client.h>
#include <freerdp/gdi/gdi.h>
#include <winpr/user.h>

#include "../Backend/MacRailWindowSystem.hpp"
#include "../../rail/test/check.hpp"
#include "TestObserver.hpp"

using namespace mac;

static UINT32 pixel(const std::shared_ptr<Frame>& frame, size_t x, size_t y)
{
	CHECK(frame);
	IOSurfaceRef surface = frame->surface();
	CHECK(x < IOSurfaceGetWidth(surface));
	CHECK(y < IOSurfaceGetHeight(surface));
	UINT32 value = 0;
	IOSurfaceLock(surface, kIOSurfaceLockReadOnly, nullptr);
	memcpy(&value,
	       static_cast<const BYTE*>(IOSurfaceGetBaseAddress(surface)) +
	           y * IOSurfaceGetBytesPerRow(surface) + x * 4,
	       sizeof(value));
	IOSurfaceUnlock(surface, kIOSurfaceLockReadOnly, nullptr);
	return value;
}

static void testRing()
{
	std::vector<UINT32> content(4 * 2, 0x00111111);
	FrameSource source;
	source.data = reinterpret_cast<const BYTE*>(content.data());
	source.stride = 16;
	source.width = 4;
	source.height = 2;

	FrameRing ring;
	Region damage;
	damage.add(0, 0, 4, 2);
	CHECK(!ring.draw(damage, source)); /* no size */
	ring.resize(4, 2);
	const auto first = ring.draw(damage, source);
	CHECK(pixel(first, 3, 1) == 0xFF111111);

	/* The first one is still in use, so its content must not change... */
	content[0] = 0x00222222;
	damage.clear();
	damage.add(0, 0, 1, 1);
	auto second = ring.draw(damage, source);
	CHECK(second->surface() != first->surface());
	CHECK(pixel(first, 0, 0) == 0xFF111111);
	/* ... and the second one also needs what was drawn before. */
	CHECK(pixel(second, 0, 0) == 0xFF222222);
	CHECK(pixel(second, 3, 1) == 0xFF111111);

	/* A surface that was away for a while catches up. */
	second.reset();
	content[7] = 0x00333333;
	damage.clear();
	damage.add(3, 1, 1, 1);
	const auto third = ring.draw(damage, source);
	CHECK(pixel(third, 0, 0) == 0xFF222222);
	CHECK(pixel(third, 3, 1) == 0xFF333333);

	/* Never out of surfaces, even if the window server keeps all of them. */
	std::vector<std::shared_ptr<Frame>> kept;
	for (int i = 0; i < 6; i++)
		kept.push_back(ring.draw(damage, source));
	CHECK(kept.back());
}

static void testMailbox()
{
	std::vector<UINT32> content(4, 0x00111111);
	FrameSource source;
	source.data = reinterpret_cast<const BYTE*>(content.data());
	source.stride = 8;
	source.width = 2;
	source.height = 2;
	FrameRing ring;
	ring.resize(2, 2);
	Region all;
	all.add(0, 0, 2, 2);

	FrameMailbox mailbox;
	CHECK(mailbox.put(ring.draw(all, source)));
	const auto latest = ring.draw(all, source);
	CHECK(!mailbox.put(latest)); /* the message is already on its way */
	CHECK(mailbox.take() == latest);
	CHECK(!mailbox.take());
}

/** A connection without a server */
struct Fixture
{
	Fixture()
	{
		RDP_CLIENT_ENTRY_POINTS entryPoints = {};
		entryPoints.Size = sizeof(entryPoints);
		entryPoints.Version = RDP_CLIENT_INTERFACE_VERSION;
		entryPoints.ContextSize = sizeof(rdpClientContext);
		context = freerdp_client_context_new(&entryPoints);
		CHECK(context);
		/* gdi_init() needs a connection */
		gdi.context = context;
		gdi.width = 200;
		gdi.height = 100;
		gdi.stride = 200 * 4;
		gdi.primary_buffer = reinterpret_cast<BYTE*>(content.data());
		context->gdi = &gdi;
		windows = std::make_unique<MacRailWindowSystem>(
		    context, observer, [](const std::function<void()>& task) { task(); });
		windows->setScreens(ScreenLayout({ { { 0, 0, 100, 50 }, { 0, 0, 100, 40 } } }, 2));
		windows->setDesktop(windows->screens().desktop());
	}
	~Fixture()
	{
		windows.reset();
		context->gdi = nullptr;
		freerdp_client_context_free(context);
	}
	Fixture(const Fixture&) = delete;
	Fixture(Fixture&&) = delete;
	Fixture& operator=(const Fixture&) = delete;
	Fixture& operator=(Fixture&&) = delete;

	/** @return the window, released */
	railWindow& open(UINT64 id, const railRect& rect, UINT32 style = WS_OVERLAPPEDWINDOW,
	                 UINT32 extendedStyle = 0)
	{
		railWindow* window = windows->createWindow(id, rect);
		CHECK(window);
		rail_window_update_style(window, style, extendedStyle);
		CHECK(windows->openWindow(*window, false));
		windows->releaseWindow(*window);
		windows->redrawWindow(id, window->surfaceId);
		return *window;
	}
	void fill(const RECTANGLE_16& rect, UINT32 color)
	{
		for (size_t y = rect.top; y < rect.bottom; y++)
		{
			for (size_t x = rect.left; x < rect.right; x++)
				content[y * 200 + x] = color;
		}
	}

	std::vector<UINT32> content = std::vector<UINT32>(size_t{ 200 } * 100);
	rdpGdi gdi = {};
	rdpContext* context;
	TestObserver observer;
	std::unique_ptr<MacRailWindowSystem> windows;
};

static void testDesktop()
{
	Fixture f;
	f.fill({ 0, 0, 200, 100 }, 0x00ABCDEF);
	f.windows->desktopResized();
	CHECK(!f.observer.desktop); /* nothing before the first update */
	f.windows->desktopChanged({ 0, 0, 10, 10 });
	CHECK(pixel(f.observer.desktop, 199, 99) == 0xFFABCDEF);

	/* RemoteApp hides it, the secure desktop shows it again. */
	CHECK(f.windows->enterRemoteAppMode());
	CHECK(!f.observer.isDesktopVisible);
	f.observer.desktop.reset();
	f.fill({ 0, 0, 10, 10 }, 0x00000001);
	f.windows->desktopChanged({ 0, 0, 10, 10 });
	CHECK(!f.observer.desktop);
	CHECK(f.windows->leaveRemoteAppMode());
	CHECK(f.observer.isDesktopVisible);
	CHECK(pixel(f.observer.desktop, 0, 0) == 0xFF000001);
	CHECK(pixel(f.observer.desktop, 199, 99) == 0xFFABCDEF);

	railRect area = {};
	CHECK(!f.windows->workArea(area));
}

/** Without the graphics pipeline a window shows a part of the desktop. */
static void testWindowOnDesktop()
{
	Fixture f;
	CHECK(f.windows->enterRemoteAppMode());
	f.fill({ 0, 0, 200, 100 }, 0x00000010);
	f.fill({ 20, 10, 60, 40 }, 0x00000020);
	railWindow& window = f.open(7, { 20, 10, 40, 30 });

	CHECK(f.observer.windows.count(7) == 1);
	const WindowInfo info = f.observer.windows[7];
	CHECK((info.frame.x == 10) && (info.frame.y == 30));
	CHECK((info.frame.width == 20) && (info.frame.height == 15));
	CHECK(info.state == WindowState::Normal);
	CHECK(!info.isPopup);
	CHECK(pixel(f.observer.pictures[7], 0, 0) == 0xFF000020);

	f.fill({ 59, 39, 70, 50 }, 0x00000030);
	f.windows->desktopChanged({ 59, 39, 70, 50 });
	CHECK(pixel(f.observer.pictures[7], 39, 29) == 0xFF000030);
	CHECK(pixel(f.observer.pictures[7], 38, 29) == 0xFF000020);

	/* Somewhere else */
	const int count = f.observer.frameCount;
	f.windows->desktopChanged({ 150, 50, 160, 60 });
	CHECK(f.observer.frameCount == count);

	/* The server moves it, the user interface has to follow. */
	CHECK(f.windows->acquireWindow(7) == &window);
	CHECK(f.windows->moveWindow(window, { 0, 0, 40, 30 }));
	f.windows->releaseWindow(window);
	f.windows->redrawWindow(7, window.surfaceId);
	CHECK(f.observer.windows[7].frameRevision > info.frameRevision);
	CHECK(pixel(f.observer.pictures[7], 0, 0) == 0xFF000010);

	/* The user moves it, the user interface already knows. */
	const uint64_t revision = f.observer.windows[7].frameRevision;
	CHECK(f.windows->acquireWindow(7) == &window);
	f.windows->setLocalRect(window, { 5, 5, 20, 15 });
	const railRect rect = f.windows->localRect(window);
	f.windows->updateTitle(window);
	f.windows->releaseWindow(window);
	CHECK((rect.x == 10) && (rect.y == 60) && (rect.width == 40) && (rect.height == 30));
	CHECK(f.observer.windows[7].frameRevision == revision);

	CHECK(f.windows->deleteWindow(7));
	CHECK(f.observer.windows.empty());
	CHECK(!f.windows->deleteWindow(7));
	CHECK(!f.windows->acquireWindow(7));
}

/** Nothing is drawn for a window that nobody sees, and all of it once it comes back. */
static void testMinimized()
{
	Fixture f;
	CHECK(f.windows->enterRemoteAppMode());
	f.fill({ 0, 0, 200, 100 }, 0x00000010);
	railWindow& window = f.open(7, { 0, 0, 40, 30 });

	CHECK(f.windows->acquireWindow(7));
	CHECK(!f.windows->showWindow(window, WINDOW_SHOW_MINIMIZED));
	f.windows->releaseWindow(window);
	CHECK(f.observer.windows[7].state == WindowState::Minimized);
	const int count = f.observer.frameCount;
	f.fill({ 0, 0, 200, 100 }, 0x00000020);
	f.windows->desktopChanged({ 0, 0, 10, 10 });
	CHECK(f.observer.frameCount == count);

	CHECK(f.windows->acquireWindow(7));
	CHECK(f.windows->showWindow(window, WINDOW_SHOW));
	f.windows->releaseWindow(window);
	f.windows->redrawWindow(7, window.surfaceId);
	CHECK(pixel(f.observer.pictures[7], 39, 29) == 0xFF000020);
}

/** With the graphics pipeline every window has a surface of its own. */
static void testSurface()
{
	Fixture f;
	CHECK(f.windows->enterRemoteAppMode());
	railWindow& window = f.open(7, { 0, 0, 16, 16 });

	std::vector<UINT32> content(32 * 32, 0x00445566);
	gdiGfxSurface surface = {};
	surface.surfaceId = 3;
	surface.width = surface.mappedWidth = 32;
	surface.height = surface.mappedHeight = 32;
	surface.scanline = 32 * 4;
	surface.data = reinterpret_cast<BYTE*>(content.data());
	surface.windowMapped = TRUE;
	surface.windowId = 7;
	region16_init(&surface.invalidRegion);

	/* All of the window, although the server only mentions one corner */
	const RECTANGLE_16 corner = { 0, 0, 1, 1 };
	CHECK(region16_union_rect(&surface.invalidRegion, &surface.invalidRegion, &corner));
	f.windows->surfaceChanged(surface);
	CHECK(window.surfaceId == 3);
	CHECK(pixel(f.observer.pictures[7], 15, 15) == 0xFF445566);
	CHECK(region16_is_empty(&surface.invalidRegion));

	/* The desktop no longer matters */
	const int count = f.observer.frameCount;
	f.windows->desktopChanged({ 0, 0, 16, 16 });
	CHECK(f.observer.frameCount == count);

	/* Only a part is visible */
	window.numVisibilityRects = 1;
	window.visibilityRects = static_cast<RECTANGLE_16*>(calloc(1, sizeof(RECTANGLE_16)));
	window.visibilityRects[0] = { 0, 0, 8, 16 };
	CHECK(f.windows->acquireWindow(7));
	f.windows->updateVisibleRegion(window, 4, 0);
	f.windows->releaseWindow(window);
	f.windows->surfaceChanged(surface);
	CHECK(pixel(f.observer.pictures[7], 3, 8) == 0);
	CHECK(pixel(f.observer.pictures[7], 4, 8) == 0xFF445566);
	CHECK(pixel(f.observer.pictures[7], 11, 8) == 0xFF445566);
	CHECK(pixel(f.observer.pictures[7], 12, 8) == 0);

	/* A maximized window has a frame outside of the screen */
	content[8 * 32 + 8] = 0x00FF0000;
	CHECK(f.windows->acquireWindow(7));
	window.dwStyle |= WS_MAXIMIZE;
	window.resizeMarginLeft = window.resizeMarginTop = 8;
	f.windows->clearVisibleRegion(window);
	f.windows->releaseWindow(window);
	f.windows->surfaceChanged(surface);
	CHECK(pixel(f.observer.pictures[7], 0, 0) == 0xFFFF0000);

	f.windows->surfaceDeleted(surface);
	CHECK(window.surfaceId == UINT32_MAX);
	region16_uninit(&surface.invalidRegion);
}

static std::vector<gdiGfxSurface*> surfaces;

/** The graphics pipeline can be faster than the window orders. */
static void testSurfaceBeforeWindow()
{
	Fixture f;
	CHECK(f.windows->enterRemoteAppMode());
	std::vector<UINT32> content(16 * 16, 0x00778899);
	gdiGfxSurface surface = {};
	surface.surfaceId = 5;
	surface.width = surface.mappedWidth = 16;
	surface.height = surface.mappedHeight = 16;
	surface.scanline = 16 * 4;
	surface.data = reinterpret_cast<BYTE*>(content.data());
	surface.windowMapped = TRUE;
	surface.windowId = 9;
	region16_init(&surface.invalidRegion);
	f.windows->surfaceChanged(surface);

	surfaces = { &surface };
	RdpgfxClientContext gfx = {};
	InitializeCriticalSection(&gfx.mux);
	gfx.GetSurfaceIds = [](RdpgfxClientContext*, UINT16** ids, UINT16* count) -> UINT
	{
		*ids = static_cast<UINT16*>(calloc(1, sizeof(UINT16)));
		(*ids)[0] = 5;
		*count = 1;
		return CHANNEL_RC_OK;
	};
	gfx.GetSurfaceData = [](RdpgfxClientContext*, UINT16 id) -> void*
	{ return (id == 5) ? surfaces[0] : nullptr; };
	f.gdi.gfx = &gfx;
	const railWindow& window = f.open(9, { 0, 0, 16, 16 });
	CHECK(window.surfaceId == 5);
	CHECK(pixel(f.observer.pictures[9], 15, 15) == 0xFF778899);
	f.gdi.gfx = nullptr;
	DeleteCriticalSection(&gfx.mux);
	region16_uninit(&surface.invalidRegion);
}

/** Menus have rounded corners and shadows, but not every server tells how opaque they are. */
static void testTransparency()
{
	Fixture f;
	CHECK(f.windows->enterRemoteAppMode());
	f.open(8, { 0, 0, 16, 16 }, WS_POPUP, WS_EX_TOOLWINDOW | WS_EX_TOPMOST);
	CHECK(f.observer.windows[8].isPopup);
	CHECK(f.observer.windows[8].isTopmost);

	std::vector<UINT32> content(16 * 16, 0x00101010);
	gdiGfxSurface surface = {};
	surface.surfaceId = 4;
	surface.width = surface.mappedWidth = 16;
	surface.height = surface.mappedHeight = 16;
	surface.scanline = 16 * 4;
	surface.data = reinterpret_cast<BYTE*>(content.data());
	surface.windowMapped = TRUE;
	surface.windowId = 8;
	region16_init(&surface.invalidRegion);
	f.windows->surfaceChanged(surface);
	CHECK(pixel(f.observer.pictures[8], 0, 0) == 0xFF101010);

	content[1] = 0x80101010;
	const RECTANGLE_16 all = { 0, 0, 16, 16 };
	CHECK(region16_union_rect(&surface.invalidRegion, &surface.invalidRegion, &all));
	f.windows->surfaceChanged(surface);
	CHECK(pixel(f.observer.pictures[8], 0, 0) == 0x00101010);
	CHECK(pixel(f.observer.pictures[8], 1, 0) == 0x80101010);
	region16_uninit(&surface.invalidRegion);
}

static void testActivation()
{
	Fixture f;
	f.open(1, { 0, 0, 10, 10 });
	f.open(2, { 0, 0, 10, 10 });
	CHECK(f.windows->activeWindowChanged(1));
	CHECK(f.observer.activated == 1);

	/* The user clicks on 1 and then on 2: the answer to the first click comes too late. */
	f.observer.activated = 0;
	f.windows->expectActivation(1);
	f.windows->expectActivation(2);
	CHECK(f.windows->activeWindowChanged(1));
	CHECK(f.observer.activated == 0);
	CHECK(f.windows->activeWindowChanged(2));
	/* From now on the server decides again. */
	CHECK(f.windows->activeWindowChanged(1));
	CHECK(f.observer.activated == 1);

	const UINT32 ids[] = { 2, 1 };
	CHECK(f.windows->restack(ids, 2));
	CHECK((f.observer.order == std::vector<uint64_t>{ 2, 1 }));
}

static void testLocalMove()
{
	Fixture f;
	railWindow& window = f.open(1, { 20, 10, 40, 30 });
	CHECK(f.windows->acquireWindow(1));
	/* relative to the window */
	f.windows->beginLocalMove(window, RAIL_WMSZ_MOVE, 4, 6);
	CHECK(f.observer.moveKind == MoveKind::Move);
	CHECK((f.observer.grab.x == 12) && (f.observer.grab.y == 42));
	/* on the screen */
	f.windows->beginLocalMove(window, RAIL_WMSZ_BOTTOMRIGHT, 60, 40);
	CHECK(f.observer.moveKind == MoveKind::BottomRight);
	CHECK((f.observer.grab.x == 30) && (f.observer.grab.y == 30));
	f.windows->releaseWindow(window);
}

static void testIcon()
{
	Fixture f;
	railWindow& window = f.open(1, { 0, 0, 10, 10 });
	CHECK(f.windows->acquireWindow(1));
	f.windows->setIcon(window, { 2, 1, { 200, 100, 50, 128, 1, 2, 3, 255 } }, true);
	CHECK(f.observer.icon && (f.observer.icon->width == 2));
	/* premultiplied */
	CHECK((f.observer.icon->bgra == std::vector<uint8_t>{ 100, 50, 25, 128, 1, 2, 3, 255 }));
	/* The small one does not replace the large one. */
	f.windows->setIcon(window, { 1, 1, { 0, 0, 0, 0 } }, false);
	CHECK(f.observer.icon->width == 2);
	f.windows->releaseWindow(window);
}

int main()
{
	testRing();
	testMailbox();
	testDesktop();
	testWindowOnDesktop();
	testMinimized();
	testSurface();
	testSurfaceBeforeWindow();
	testTransparency();
	testActivation();
	testLocalMove();
	testIcon();
	return 0;
}
