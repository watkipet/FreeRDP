/**
 * FreeRDP: A Remote Desktop Protocol Implementation
 * macOS client: test of screens, moves and the display channel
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

#include "../Backend/DisplayControl.hpp"
#include "../Backend/LocalMove.hpp"
#include "../Backend/ScreenLayout.hpp"
#include "../../rail/test/check.hpp"

using namespace mac;

static bool operator==(const railRect& a, const railRect& b)
{
	return (a.x == b.x) && (a.y == b.y) && (a.width == b.width) && (a.height == b.height);
}
static bool operator==(const Rect& a, const Rect& b)
{
	return (a.x == b.x) && (a.y == b.y) && (a.width == b.width) && (a.height == b.height);
}

/* A Retina main screen, another one to the left of it and 100 points higher. */
static ScreenLayout twoScreens()
{
	return ScreenLayout({ { { 0, 0, 1440, 900 }, { 0, 70, 1440, 805 } },
	                      { { -1920, 100, 1920, 1080 }, { -1920, 100, 1920, 1055 } } },
	                    2);
}

static void testScreens()
{
	const ScreenLayout screens = twoScreens();
	CHECK(screens.toServer({ 0, 0, 1440, 900 }) == (railRect{ 0, 0, 2880, 1800 }));
	/* 10 points below the upper edge */
	CHECK(screens.toServer({ 100, 790, 200, 100 }) == (railRect{ 200, 20, 400, 200 }));
	CHECK(screens.toLocal(railRect{ 200, 20, 400, 200 }) == (Rect{ 100, 790, 200, 100 }));
	CHECK(screens.desktop() == (railRect{ -3840, -560, 6720, 2360 }));
	/* below the menu bar, above the Dock */
	CHECK(screens.workArea() == (railRect{ 0, 50, 2880, 1610 }));

	/* The pointer counts from the corner of the whole desktop. */
	const Pixel corner = screens.toDesktop({ 0, 900 }, screens.desktop());
	CHECK((corner.x == 3840) && (corner.y == 560));
	const Pixel outside = screens.toDesktop({ 5000, -5000 }, screens.desktop());
	CHECK((outside.x == 6719) && (outside.y == 2359));

	const auto monitors = screens.monitors();
	CHECK(monitors.size() == 2);
	CHECK(monitors[0].is_primary && !monitors[1].is_primary);
	CHECK((monitors[1].x == -3840) && (monitors[1].y == -560) && (monitors[1].width == 3840));
	CHECK(monitors[0].attributes.desktopScaleFactor == 200);

	CHECK(ScreenLayout().isEmpty());
	CHECK(ScreenLayout().monitors().empty());
}

/** Windows that touch on the server also touch here, and nothing gets lost on the way back. */
static void testRoundTrip()
{
	const ScreenLayout screens({ { { 0, 0, 1440, 900 }, { 0, 0, 1440, 900 } } }, 2);
	for (INT32 x = -3; x < 4; x++)
	{
		const railRect rect = { x, 7 - x, 101 + x, 33 };
		CHECK(screens.toServer(screens.toLocal(rect)) == rect);
	}
}

static void testViewport()
{
	/* Twice as large, with bars at the sides */
	const DesktopViewport viewport({ 1000, 400 }, 400, 200);
	Pixel point = viewport.toDesktop({ 100, 0 });
	CHECK((point.x == 0) && (point.y == 0));
	point = viewport.toDesktop({ 500, 200 });
	CHECK((point.x == 200) && (point.y == 100));
	point = viewport.toDesktop({ 0, 400 });
	CHECK((point.x == 0) && (point.y == 199));
}

static void testMove()
{
	WindowInfo window;
	window.frame = { 100, 100, 300, 200 };
	window.hasLimits = true;
	window.minimum = { 200, 150 };
	window.maximum = { 400, 1000 };

	const Point grab = { 150, 290 };
	CHECK(LocalMove(window, MoveKind::Move, grab).frame({ 160, 280 }) ==
	      (Rect{ 110, 90, 300, 200 }));
	CHECK(LocalMove(window, MoveKind::Right, grab).frame({ 170, 0 }) ==
	      (Rect{ 100, 100, 320, 200 }));
	CHECK(LocalMove(window, MoveKind::Left, grab).frame({ 140, 0 }) == (Rect{ 90, 100, 310, 200 }));
	CHECK(LocalMove(window, MoveKind::Top, grab).frame({ 0, 300 }) == (Rect{ 100, 100, 300, 210 }));
	/* The upper edge stays where it is */
	CHECK(LocalMove(window, MoveKind::Bottom, grab).frame({ 0, 280 }) ==
	      (Rect{ 100, 90, 300, 210 }));
	/* The limits hold, and the opposite edge does not move */
	CHECK(LocalMove(window, MoveKind::Left, grab).frame({ 9999, 0 }) ==
	      (Rect{ 200, 100, 200, 200 }));
	CHECK(LocalMove(window, MoveKind::BottomRight, grab).frame({ 9999, 9999 }) ==
	      (Rect{ 100, 150, 400, 150 }));
	window.hasLimits = false;
	CHECK(LocalMove(window, MoveKind::Right, grab).frame({ -9999, 0 }).width > 0);
}

static std::vector<DISPLAY_CONTROL_MONITOR_LAYOUT> sent;

static void testDisplayControl()
{
	DispClientContext channel = {};
	channel.SendMonitorLayout = [](DispClientContext*, UINT32 count,
	                               DISPLAY_CONTROL_MONITOR_LAYOUT* monitors) -> UINT
	{
		sent.assign(monitors, monitors + count);
		return CHANNEL_RC_OK;
	};

	DisplayControl control;
	control.setCurrent({ DisplayControl::monitor(1024, 768, 100) });
	control.request(1301, 800, 100);
	CHECK(!control.send(1000)); /* no channel */

	control.attach(&channel);
	CHECK(control.send(1000).has_value());
	CHECK(sent.empty()); /* the server has not said that it is ready */
	CHECK(channel.DisplayControlCaps(&channel, 1, 1, 1) == CHANNEL_RC_OK);
	CHECK(!control.send(1000));
	CHECK((sent.size() == 1) && (sent[0].Width == 1300) && (sent[0].Height == 800));

	/* Not too often, and only the last one */
	sent.clear();
	control.request(1310, 800, 100);
	CHECK(control.send(1100) == std::optional<UINT32>(400));
	control.request(1400, 900, 100);
	CHECK(!control.send(1500));
	CHECK((sent.size() == 1) && (sent[0].Width == 1400));

	/* Not without a change */
	sent.clear();
	control.request(1400, 900, 100);
	CHECK(!control.send(9000));
	CHECK(sent.empty());
	control.detach();
}

int main()
{
	testScreens();
	testRoundTrip();
	testViewport();
	testMove();
	testDisplayControl();
	return 0;
}
