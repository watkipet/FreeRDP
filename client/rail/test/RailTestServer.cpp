/**
 * FreeRDP: A Remote Desktop Protocol Implementation
 * RemoteApp: a small server to test clients with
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

/* Not a test by itself: something to connect a client to without a Windows server.
 *
 *   RailTestServer <port> <certificate.pem> <key.pem> [gfx]
 *
 * It accepts one client after the other, on this computer only, without checking the password. The
 * RemoteApp it starts shows two windows that behave a little like those of Windows:
 *
 *   - the title bar moves a window, an edge resizes it, the two buttons on the right of the title
 *     bar minimize (yellow) and close (red) it
 *   - a click into a window opens a menu, the next click closes it
 *   - every key changes the color of the active window
 *
 * A client that does not want a RemoteApp gets a desktop without any windows, but not with "gfx".
 *
 * With "gfx", every window has a surface of the graphics pipeline, otherwise the windows are parts
 * of the desktop. What the client says goes to the standard output, one line per message. */

#include <algorithm>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <list>
#include <mutex>
#include <string>
#include <vector>

#include <freerdp/channels/wtsvc.h>
#include <freerdp/channels/channels.h>
#include <freerdp/channels/drdynvc.h>
#include <freerdp/crypto/certificate.h>
#include <freerdp/crypto/privatekey.h>
#include <freerdp/freerdp.h>
#include <freerdp/listener.h>
#include <freerdp/peer.h>
#include <freerdp/session.h>
#include <freerdp/server/rail.h>
#include <freerdp/server/rdpgfx.h>
#include <winpr/string.h>
#include <winpr/synch.h>
#include <winpr/user.h>
#include <winpr/winsock.h>

namespace
{
	constexpr INT32 titleHeight = 30;
	constexpr INT32 edge = 8;
	constexpr UINT32 windowLevelSupportedEx = 2; /* MS-RDPERP 2.2.1.1.2 */

	const char* certificateFile = nullptr;
	const char* keyFile = nullptr;
	bool useGraphics = false;

	void say(const char* text)
	{
		(void)puts(text);
		(void)fflush(stdout);
	}

	template <typename... Args> void say(const char* format, Args... args)
	{
		(void)printf(format, args...);
		(void)printf("\n");
		(void)fflush(stdout);
	}

	struct TestWindow
	{
		UINT32 id;
		std::string title;
		RECTANGLE_16 rect; /* on the desktop */
		UINT32 color;
		bool isMenu;
		bool isMinimized = false;
		UINT16 surface = 0;
		bool isFarAway = false; /* a program that runs for every user, and that nobody sees */

		[[nodiscard]] INT32 width() const
		{
			return rect.right - rect.left;
		}
		[[nodiscard]] INT32 height() const
		{
			return rect.bottom - rect.top;
		}
	};

	class Server;
	struct Context
	{
		rdpContext base;
		Server* server;
	};

	class Server
	{
	  public:
		explicit Server(freerdp_peer* peer) : _peer(peer)
		{
		}
		~Server();
		Server(const Server&) = delete;
		Server(Server&&) = delete;
		Server& operator=(const Server&) = delete;
		Server& operator=(Server&&) = delete;

		void run();

	  private:
		using Task = std::function<void()>;

		static Server& of(rdpContext* context)
		{
			return *reinterpret_cast<Context*>(context)->server;
		}
		static Server& of(const RailServerContext* rail)
		{
			return *static_cast<Server*>(rail->custom);
		}

		bool configure();
		void post(Task task);
		void startRail();
		void startGraphics();
		void setRailCallbacks();

		/* the "Windows" */
		void startProgram();
		void open(TestWindow window);
		void close(UINT32 id);
		void moved(TestWindow& window);
		void show(TestWindow& window);
		void draw(TestWindow& window);
		void activate(UINT32 id);
		void sendState(const TestWindow& window, UINT32 flags);
		void sendOrder();
		void sendIcon(UINT32 id, UINT32 color);
		void announceDesktop();
		void showDesktop();
		void ask();
		void answered();
		void sendLogonInfo(UINT32 type);
		void mouse(UINT16 flags, UINT16 x, UINT16 y);
		void key(UINT16 flags, UINT8 code);
		void beginMove(TestWindow& window, UINT16 type, UINT16 x, UINT16 y);
		void endMove(UINT16 x, UINT16 y);
		TestWindow* find(UINT32 id);
		TestWindow* at(UINT16 x, UINT16 y);

		freerdp_peer* _peer;
		HANDLE _channels = nullptr;
		RailServerContext* _rail = nullptr;
		RdpgfxServerContext* _gfx = nullptr;
		bool _isGraphicsReady = false;
		bool _isStarted = false;
		bool _isWanted = false;
		bool _isOver = false;
		bool _isDesktop = false;
		bool _isAsking = false;

		std::mutex _mutex;
		std::deque<Task> _tasks;
		HANDLE _event = CreateEventA(nullptr, TRUE, FALSE, nullptr);

		std::list<TestWindow> _windows; /* from top to bottom */
		UINT32 _active = 0;
		UINT32 _nextId = 0x100;
		UINT16 _nextSurface = 1;
		UINT32 _frame = 0;

		UINT32 _moving = 0;
		UINT16 _moveType = 0;
		UINT16 _grabX = 0;
		UINT16 _grabY = 0;
	};

	Server::~Server()
	{
		if (_gfx)
			rdpgfx_server_context_free(_gfx);
		if (_rail)
		{
			_rail->Stop(_rail);
			rail_server_context_free(_rail);
		}
		if (_channels)
			WTSCloseServer(_channels);
		CloseHandle(_event);
	}

	void Server::post(Task task)
	{
		const std::lock_guard<std::mutex> lock(_mutex);
		_tasks.push_back(std::move(task));
		(void)SetEvent(_event);
	}

	/* --- windows ------------------------------------------------------------------------------ */

	TestWindow* Server::find(UINT32 id)
	{
		for (auto& window : _windows)
		{
			if (window.id == id)
				return &window;
		}
		return nullptr;
	}

	TestWindow* Server::at(UINT16 x, UINT16 y)
	{
		for (auto& window : _windows)
		{
			const RECTANGLE_16& r = window.rect;
			if (!window.isMinimized && (x >= r.left) && (x < r.right) && (y >= r.top) &&
			    (y < r.bottom))
				return &window;
		}
		return nullptr;
	}

	void Server::sendState(const TestWindow& window, UINT32 flags)
	{
		WINDOW_ORDER_INFO info = {};
		info.windowId = window.id;
		info.fieldFlags = WINDOW_ORDER_TYPE_WINDOW | flags;

		WINDOW_STATE_ORDER state = {};
		state.style = window.isMenu ? (WS_POPUP | WS_VISIBLE) : (WS_OVERLAPPEDWINDOW | WS_VISIBLE);
		state.extendedStyle = window.isMenu ? (WS_EX_TOOLWINDOW | WS_EX_TOPMOST) : WS_EX_APPWINDOW;
		state.showState = window.isMinimized ? WINDOW_SHOW_MINIMIZED : WINDOW_SHOW;
		size_t length = 0;
		WCHAR* title = ConvertUtf8ToWCharAlloc(window.title.c_str(), &length);
		state.titleInfo.string = title;
		state.titleInfo.length = static_cast<UINT16>(length * sizeof(WCHAR));
		state.windowOffsetX = window.rect.left;
		state.windowOffsetY = window.rect.top;
		state.windowWidth = static_cast<UINT32>(window.width());
		state.windowHeight = static_cast<UINT32>(window.height());
		state.clientOffsetX = window.rect.left;
		state.clientOffsetY = window.rect.top;
		state.clientAreaWidth = state.windowWidth;
		state.clientAreaHeight = state.windowHeight;
		state.visibleOffsetX = window.rect.left;
		state.visibleOffsetY = window.rect.top;
		RECTANGLE_16 all = { 0, 0, static_cast<UINT16>(window.width()),
			                 static_cast<UINT16>(window.height()) };
		state.numVisibilityRects = 1;
		state.visibilityRects = &all;

		rdpUpdate* update = _peer->context->update;
		(void)update->BeginPaint(_peer->context);
		if ((flags & WINDOW_ORDER_STATE_NEW) != 0)
			(void)update->window->WindowCreate(_peer->context, &info, &state);
		else
			(void)update->window->WindowUpdate(_peer->context, &info, &state);
		(void)update->EndPaint(_peer->context);
		free(title);
	}

	void Server::sendOrder()
	{
		std::vector<UINT32> ids;
		for (const auto& window : _windows)
			ids.push_back(window.id);
		WINDOW_ORDER_INFO info = {};
		info.fieldFlags = WINDOW_ORDER_TYPE_DESKTOP | WINDOW_ORDER_FIELD_DESKTOP_ZORDER |
		                  WINDOW_ORDER_FIELD_DESKTOP_ACTIVE_WND;
		MONITORED_DESKTOP_ORDER desktop = {};
		desktop.activeWindowId = _active;
		desktop.numWindowIds = static_cast<UINT32>(ids.size());
		desktop.windowIds = ids.data();
		rdpUpdate* update = _peer->context->update;
		(void)update->BeginPaint(_peer->context);
		(void)update->window->MonitoredDesktop(_peer->context, &info, &desktop);
		(void)update->EndPaint(_peer->context);
	}

	void Server::sendIcon(UINT32 id, UINT32 color)
	{
		constexpr UINT32 size = 32;
		std::vector<UINT32> pixels(size_t{ size } * size, color);
		std::vector<BYTE> mask(size_t{ size } * size / 8, 0);
		ICON_INFO icon = {};
		icon.cacheEntry = 0xFFFF;
		icon.cacheId = 0xFF;
		icon.bpp = 32;
		icon.width = icon.height = size;
		icon.cbBitsMask = static_cast<UINT32>(mask.size());
		icon.bitsMask = mask.data();
		icon.cbBitsColor = static_cast<UINT32>(pixels.size() * 4);
		icon.bitsColor = reinterpret_cast<BYTE*>(pixels.data());
		const WINDOW_ICON_ORDER order = { &icon };
		WINDOW_ORDER_INFO info = {};
		info.windowId = id;
		info.fieldFlags = WINDOW_ORDER_TYPE_WINDOW | WINDOW_ORDER_ICON | WINDOW_ORDER_FIELD_ICON_BIG;
		rdpUpdate* update = _peer->context->update;
		(void)update->BeginPaint(_peer->context);
		(void)update->window->WindowIcon(_peer->context, &info, &order);
		(void)update->EndPaint(_peer->context);
	}

	void Server::draw(TestWindow& window)
	{
		/* not a part of the desktop */
		if (window.isFarAway && !_isGraphicsReady)
			return;
		const auto width = static_cast<UINT32>(window.width());
		const auto height = static_cast<UINT32>(window.height());
		std::vector<UINT32> pixels(size_t{ width } * height, window.color);
		const auto fill = [&](INT32 left, INT32 top, INT32 right, INT32 bottom, UINT32 color)
		{
			for (INT32 y = std::max(top, 0); y < std::min<INT32>(bottom, height); y++)
			{
				for (INT32 x = std::max(left, 0); x < std::min<INT32>(right, width); x++)
					pixels[size_t{ width } * y + x] = color;
			}
		};
		const auto w = static_cast<INT32>(width);
		const auto h = static_cast<INT32>(height);
		if (window.isMenu)
		{
			/* a translucent border, as a shadow */
			fill(0, 0, w, h, 0x40000000);
			fill(5, 5, w - 5, h - 5, window.color);
		}
		else
		{
			fill(0, 0, w, titleHeight, 0xFF303030);
			fill(w - 60, 0, w - 30, titleHeight, 0xFFFFC000);
			fill(w - 30, 0, w, titleHeight, 0xFFE00000);
			/* shows whether the picture is upside down or cut off */
			fill(0, h - 20, 20, h, 0xFF00FF00);
			fill(w - 20, h - 20, w, h, 0xFF0000FF);
		}

		if (_isGraphicsReady)
		{
			if (window.surface != 0)
			{
				const RDPGFX_DELETE_SURFACE_PDU pdu = { window.surface };
				(void)_gfx->DeleteSurface(_gfx, &pdu);
			}
			window.surface = _nextSurface++;
			const RDPGFX_CREATE_SURFACE_PDU create = { window.surface, static_cast<UINT16>(width),
				                                       static_cast<UINT16>(height),
				                                       GFX_PIXEL_FORMAT_ARGB_8888 };
			(void)_gfx->CreateSurface(_gfx, &create);
			const RDPGFX_MAP_SURFACE_TO_WINDOW_PDU map = { window.surface, window.id, width,
				                                           height };
			(void)_gfx->MapSurfaceToWindow(_gfx, &map);

			const RDPGFX_START_FRAME_PDU start = { 0, ++_frame };
			const RDPGFX_END_FRAME_PDU end = { _frame };
			RDPGFX_SURFACE_COMMAND command = {};
			command.surfaceId = window.surface;
			command.codecId = RDPGFX_CODECID_UNCOMPRESSED;
			command.format = PIXEL_FORMAT_BGRA32;
			command.right = command.width = width;
			command.bottom = command.height = height;
			command.length = static_cast<UINT32>(pixels.size() * 4);
			command.data = reinterpret_cast<BYTE*>(pixels.data());
			(void)_gfx->SurfaceFrameCommand(_gfx, &command, &start, &end);
			return;
		}

		/* Bands, because an update has a maximum size. The first row is the lowest one. */
		constexpr UINT32 band = 16;
		for (UINT32 top = 0; top < height; top += band)
		{
			const UINT32 rows = std::min(band, height - top);
			std::vector<UINT32> flipped;
			for (UINT32 row = rows; row > 0; row--)
			{
				const auto begin = pixels.begin() + static_cast<ptrdiff_t>(width) * (top + row - 1);
				flipped.insert(flipped.end(), begin, begin + width);
			}
			SURFACE_BITS_COMMAND command = {};
			command.cmdType = CMDTYPE_SET_SURFACE_BITS;
			command.destLeft = window.rect.left;
			command.destTop = window.rect.top + top;
			command.destRight = command.destLeft + width;
			command.destBottom = command.destTop + rows;
			command.bmp.bpp = 32;
			command.bmp.codecID = RDP_CODEC_ID_NONE;
			command.bmp.width = static_cast<UINT16>(width);
			command.bmp.height = static_cast<UINT16>(rows);
			command.bmp.bitmapDataLength = static_cast<UINT32>(flipped.size() * 4);
			command.bmp.bitmapData = reinterpret_cast<BYTE*>(flipped.data());
			(void)_peer->context->update->SurfaceBits(_peer->context, &command);
		}
	}

	constexpr UINT32 geometry = WINDOW_ORDER_FIELD_WND_OFFSET | WINDOW_ORDER_FIELD_WND_SIZE |
	                            WINDOW_ORDER_FIELD_CLIENT_AREA_OFFSET |
	                            WINDOW_ORDER_FIELD_CLIENT_AREA_SIZE |
	                            WINDOW_ORDER_FIELD_VIS_OFFSET | WINDOW_ORDER_FIELD_VISIBILITY;

	void Server::open(TestWindow window)
	{
		_windows.push_front(std::move(window));
		TestWindow& added = _windows.front();
		sendState(added, WINDOW_ORDER_STATE_NEW | WINDOW_ORDER_FIELD_STYLE |
		                     WINDOW_ORDER_FIELD_TITLE | WINDOW_ORDER_FIELD_SHOW | geometry);
		draw(added);
	}

	void Server::close(UINT32 id)
	{
		TestWindow* window = find(id);
		if (!window)
			return;
		say("closed %" PRIu32, id);
		if (window->surface != 0)
		{
			const RDPGFX_DELETE_SURFACE_PDU pdu = { window->surface };
			(void)_gfx->DeleteSurface(_gfx, &pdu);
		}
		_windows.remove_if([&](const TestWindow& w) { return w.id == id; });

		WINDOW_ORDER_INFO info = {};
		info.windowId = id;
		info.fieldFlags = WINDOW_ORDER_TYPE_WINDOW | WINDOW_ORDER_STATE_DELETED;
		rdpUpdate* update = _peer->context->update;
		(void)update->BeginPaint(_peer->context);
		(void)update->window->WindowDelete(_peer->context, &info);
		(void)update->EndPaint(_peer->context);

		if (std::all_of(_windows.begin(), _windows.end(),
		                [](const TestWindow& w) { return w.isFarAway; }))
		{
			say("the program ends");
			/* as Windows does it, _peer->Close would blame an administrator */
			(void)freerdp_set_error_info(_peer->context->rdp, ERRINFO_LOGOFF_BY_USER);
			(void)freerdp_send_error_info(_peer->context->rdp);
			_isOver = true;
			return;
		}
		if (_active == id)
			activate(_windows.front().id);
		/* Windows would draw what was below; here only windows are visible anyway. */
		for (auto& other : _windows)
		{
			if (!_isGraphicsReady && !other.isMinimized)
				draw(other);
		}
	}

	void Server::moved(TestWindow& window)
	{
		say("window %" PRIu32 " at %" PRIu16 ",%" PRIu16 " %" PRId32 "x%" PRId32, window.id,
		    window.rect.left, window.rect.top, window.width(), window.height());
		sendState(window, geometry);
		draw(window);
	}

	void Server::show(TestWindow& window)
	{
		sendState(window, WINDOW_ORDER_FIELD_SHOW);
		if (!window.isMinimized)
			draw(window);
	}

	void Server::activate(UINT32 id)
	{
		if (id == _active)
			return;
		_active = id;
		for (auto it = _windows.begin(); it != _windows.end(); ++it)
		{
			if (it->id == id)
			{
				_windows.splice(_windows.begin(), _windows, it);
				break;
			}
		}
		sendOrder();
		if (TestWindow* window = find(id); window && !window->isMinimized)
			draw(*window);
	}

	/* --- input -------------------------------------------------------------------------------- */

	void Server::beginMove(TestWindow& window, UINT16 type, UINT16 x, UINT16 y)
	{
		_moving = window.id;
		_moveType = type;
		_grabX = x;
		_grabY = y;
		const bool isMove = type == RAIL_WMSZ_MOVE;
		const RAIL_LOCALMOVESIZE_ORDER order = {
			window.id, TRUE, type, static_cast<INT16>(isMove ? x - window.rect.left : x),
			static_cast<INT16>(isMove ? y - window.rect.top : y)
		};
		(void)_rail->ServerLocalMoveSize(_rail, &order);
	}

	void Server::endMove(UINT16 x, UINT16 y)
	{
		TestWindow* window = find(_moving);
		_moving = 0;
		if (!window)
			return;
		const auto add = [](UINT16& value, INT32 delta)
		{ value = static_cast<UINT16>(std::clamp<INT32>(value + delta, 0, 0x7FFF)); };
		const INT32 dx = x - _grabX;
		const INT32 dy = y - _grabY;
		const auto isOneOf = [&](std::initializer_list<UINT16> types)
		{ return std::find(types.begin(), types.end(), _moveType) != types.end(); };
		if (isOneOf({ RAIL_WMSZ_MOVE, RAIL_WMSZ_LEFT, RAIL_WMSZ_TOPLEFT, RAIL_WMSZ_BOTTOMLEFT }))
			add(window->rect.left, dx);
		if (isOneOf({ RAIL_WMSZ_MOVE, RAIL_WMSZ_RIGHT, RAIL_WMSZ_TOPRIGHT, RAIL_WMSZ_BOTTOMRIGHT }))
			add(window->rect.right, dx);
		if (isOneOf({ RAIL_WMSZ_MOVE, RAIL_WMSZ_TOP, RAIL_WMSZ_TOPLEFT, RAIL_WMSZ_TOPRIGHT }))
			add(window->rect.top, dy);
		if (isOneOf(
		        { RAIL_WMSZ_MOVE, RAIL_WMSZ_BOTTOM, RAIL_WMSZ_BOTTOMLEFT, RAIL_WMSZ_BOTTOMRIGHT }))
			add(window->rect.bottom, dy);

		const RAIL_LOCALMOVESIZE_ORDER order = { window->id, FALSE, _moveType,
			                                     static_cast<INT16>(window->rect.left),
			                                     static_cast<INT16>(window->rect.top) };
		(void)_rail->ServerLocalMoveSize(_rail, &order);
		moved(*window);
	}

	void Server::mouse(UINT16 flags, UINT16 x, UINT16 y)
	{
		if ((flags & (PTR_FLAGS_WHEEL | PTR_FLAGS_HWHEEL)) != 0)
		{
			say("wheel 0x%04" PRIx16, flags);
			return;
		}
		if ((flags & (PTR_FLAGS_BUTTON1 | PTR_FLAGS_BUTTON2 | PTR_FLAGS_BUTTON3)) == 0)
			return;
		const bool isDown = (flags & PTR_FLAGS_DOWN) != 0;
		say("button 0x%04" PRIx16 " at %" PRIu16 ",%" PRIu16, flags, x, y);
		if (_isAsking && !isDown)
			post([this] { answered(); });
		if (_isDesktop)
			return;
		if (!isDown)
		{
			if (_moving != 0)
				endMove(x, y);
			return;
		}

		TestWindow* window = at(x, y);
		for (const auto& other : _windows)
		{
			if (other.isMenu)
			{
				close(other.id);
				return;
			}
		}
		if (!window)
			return;
		activate(window->id);

		const INT32 fromLeft = x - window->rect.left;
		const INT32 fromTop = y - window->rect.top;
		const INT32 fromRight = window->rect.right - x;
		const INT32 fromBottom = window->rect.bottom - y;
		const bool left = fromLeft < edge;
		const bool right = fromRight <= edge;
		const bool bottom = fromBottom <= edge;
		if (bottom)
			beginMove(*window,
			          left ? RAIL_WMSZ_BOTTOMLEFT
			               : (right ? RAIL_WMSZ_BOTTOMRIGHT : RAIL_WMSZ_BOTTOM),
			          x, y);
		else if (left)
			beginMove(*window, RAIL_WMSZ_LEFT, x, y);
		else if (right && (fromTop > titleHeight))
			beginMove(*window, RAIL_WMSZ_RIGHT, x, y);
		else if (fromTop >= titleHeight)
		{
			const RECTANGLE_16 rect = { x, y, static_cast<UINT16>(x + 160),
				                        static_cast<UINT16>(y + 110) };
			/* translucent, with premultiplied colors */
			open({ _nextId++, "Menu", rect, 0xC0B0B0B0, true });
		}
		else if (fromRight <= 30)
			close(window->id);
		else if (fromRight <= 60)
		{
			window->isMinimized = true;
			show(*window);
		}
		else
			beginMove(*window, RAIL_WMSZ_MOVE, x, y);
	}

	void Server::key(UINT16 flags, UINT8 code)
	{
		const bool isDown = (flags & KBD_FLAGS_RELEASE) == 0;
		say("key %s 0x%02" PRIx8 "%s", isDown ? "down" : "up", code,
		    (flags & KBD_FLAGS_EXTENDED) != 0 ? " extended" : "");
		TestWindow* window = find(_active);
		if (isDown && window && !window->isMinimized)
		{
			window->color = 0xFF000000 | (window->color * 5 + 0x123456);
			draw(*window);
		}
	}

	/* --- channels ----------------------------------------------------------------------------- */

	void Server::startProgram()
	{
		if (_isStarted || !_isWanted || (useGraphics && !_isGraphicsReady))
			return;
		_isStarted = true;
		TestWindow hidden = { 3, "Far away", { 20000, 20000, 20300, 20200 }, 0xFF800000, false };
		hidden.isFarAway = true;
		open(hidden);
		open({ 1, "Test \xe2\x80\x93 One", { 120, 120, 720, 520 }, 0xFF4060A0, false });
		open({ 2, "Test \xe2\x80\x93 Two", { 420, 320, 920, 670 }, 0xFF408040, false });
		activate(2);
		sendIcon(1, 0xFF00FF00);
		sendIcon(2, 0xFF0000FF);
		sendIcon(3, 0xFFFF0000);
		/* Windows does this again after a secure desktop: it must not start the program again. */
		announceDesktop();
	}

	void Server::setRailCallbacks()
	{
		_rail->custom = this;
		_rail->ClientHandshake = [](RailServerContext*, const RAIL_HANDSHAKE_ORDER*) -> UINT
		{ return CHANNEL_RC_OK; };
		_rail->ClientClientStatus = [](RailServerContext*, const RAIL_CLIENT_STATUS_ORDER*) -> UINT
		{ return CHANNEL_RC_OK; };
		_rail->ClientSysparam = [](RailServerContext*, const RAIL_SYSPARAM_ORDER* param) -> UINT
		{
			if ((param->params & SPI_MASK_SET_WORK_AREA) != 0)
				say("work area %" PRIu16 ",%" PRIu16 " to %" PRIu16 ",%" PRIu16,
				    param->workArea.left, param->workArea.top, param->workArea.right,
				    param->workArea.bottom);
			return CHANNEL_RC_OK;
		};
		_rail->ClientExec = [](RailServerContext* rail, const RAIL_EXEC_ORDER* exec) -> UINT
		{
			const std::string program =
			    exec->RemoteApplicationProgram ? exec->RemoteApplicationProgram : "";
			say("start %s", program.c_str());
			Server& self = of(rail);
			self.post(
			    [&self, program]
			    {
				    RAIL_EXEC_RESULT_ORDER result = {};
				    const bool isMissing = program == "||missing";
				    result.execResult = isMissing ? RAIL_EXEC_E_FILE_NOT_FOUND : RAIL_EXEC_S_OK;
				    WCHAR name[64] = {};
				    const SSIZE_T length =
				        ConvertUtf8ToWChar(program.c_str(), name, ARRAYSIZE(name));
				    result.exeOrFile.string = name;
				    result.exeOrFile.length = static_cast<UINT16>(std::max<SSIZE_T>(length, 0) * 2);
				    (void)self._rail->ServerExecResult(self._rail, &result);
				    self._isWanted = !isMissing;
				    self.startProgram();
			    });
			return CHANNEL_RC_OK;
		};
		_rail->ClientActivate = [](RailServerContext* rail,
		                           const RAIL_ACTIVATE_ORDER* order) -> UINT
		{
			say("activate %" PRIu32 " %s", order->windowId, order->enabled ? "yes" : "no");
			Server& self = of(rail);
			if (order->enabled)
				self.post([&self, id = order->windowId] { self.activate(id); });
			return CHANNEL_RC_OK;
		};
		_rail->ClientSyscommand = [](RailServerContext* rail,
		                             const RAIL_SYSCOMMAND_ORDER* order) -> UINT
		{
			say("command 0x%04" PRIx16 " for %" PRIu32, order->command, order->windowId);
			Server& self = of(rail);
			self.post(
			    [&self, id = order->windowId, command = order->command]
			    {
				    if (command == SC_CLOSE)
				    {
					    self.close(id);
					    return;
				    }
				    TestWindow* window = self.find(id);
				    if (!window)
					    return;
				    window->isMinimized = command == SC_MINIMIZE;
				    self.show(*window);
			    });
			return CHANNEL_RC_OK;
		};
		_rail->ClientWindowMove = [](RailServerContext* rail,
		                             const RAIL_WINDOW_MOVE_ORDER* order) -> UINT
		{
			say("move %" PRIu32 " to %" PRId16 ",%" PRId16 " %d,%d", order->windowId, order->left,
			    order->top, order->right, order->bottom);
			Server& self = of(rail);
			self.post(
			    [&self, copy = *order]
			    {
				    if (TestWindow* window = self.find(copy.windowId))
				    {
					    window->rect = { static_cast<UINT16>(std::max<INT16>(copy.left, 0)),
						                 static_cast<UINT16>(std::max<INT16>(copy.top, 0)),
						                 static_cast<UINT16>(copy.right),
						                 static_cast<UINT16>(copy.bottom) };
					    self.moved(*window);
				    }
			    });
			return CHANNEL_RC_OK;
		};
		_rail->ClientSysmenu = [](RailServerContext*, const RAIL_SYSMENU_ORDER*) -> UINT
		{ return CHANNEL_RC_OK; };
		_rail->ClientLangbarInfo = [](RailServerContext*, const RAIL_LANGBAR_INFO_ORDER*) -> UINT
		{ return CHANNEL_RC_OK; };
		_rail->ClientLanguageImeInfo = [](RailServerContext*,
		                                  const RAIL_LANGUAGEIME_INFO_ORDER*) -> UINT
		{ return CHANNEL_RC_OK; };
	}

	void Server::announceDesktop()
	{
		WINDOW_ORDER_INFO info = {};
		info.fieldFlags = WINDOW_ORDER_TYPE_DESKTOP | WINDOW_ORDER_FIELD_DESKTOP_ARC_BEGAN |
		                  WINDOW_ORDER_FIELD_DESKTOP_ARC_COMPLETED;
		const MONITORED_DESKTOP_ORDER desktop = {};
		rdpUpdate* update = _peer->context->update;
		(void)update->BeginPaint(_peer->context);
		(void)update->window->MonitoredDesktop(_peer->context, &info, &desktop);
		(void)update->EndPaint(_peer->context);
	}

	/** A single thing that looks like a window and does nothing but tell where the clicks are. */
	void Server::showDesktop()
	{
		const rdpSettings* settings = _peer->context->settings;
		_isDesktop = true;
		_windows.clear();
		_windows.push_back(
		    { 0,
		      "Desktop",
		      { 0, 0,
		        static_cast<UINT16>(freerdp_settings_get_uint32(settings, FreeRDP_DesktopWidth)),
		        static_cast<UINT16>(freerdp_settings_get_uint32(settings, FreeRDP_DesktopHeight)) },
		      0xFF4060A0,
		      false });
		post([this] { draw(_windows.front()); });
	}

	void Server::sendLogonInfo(UINT32 type)
	{
		logon_info_ex info = {};
		info.haveErrorInfo = TRUE;
		info.ErrorNotificationType = type;
		info.ErrorNotificationData = LOGON_WARNING;
		(void)_peer->context->update->SaveSessionInfo(_peer->context, INFO_TYPE_LOGON_EXTENDED_INF,
		                                              &info);
	}

	/** Windows asks on its sign-in screen, for example when the user is signed in already. The
	 *  program has to wait for the answer. */
	void Server::ask()
	{
		say("the server asks");
		_isAsking = true;
		sendLogonInfo(LOGON_MSG_BUMP_OPTIONS);
		showDesktop();
	}

	void Server::answered()
	{
		if (!_isAsking)
			return;
		say("the user answers");
		_isAsking = _isDesktop = false;
		_windows.clear();
		sendLogonInfo(LOGON_MSG_SESSION_CONTINUE);
		announceDesktop();
	}

	void Server::startRail()
	{
		if (!WTSVirtualChannelManagerIsChannelJoined(_channels, RAIL_SVC_CHANNEL_NAME))
		{
			say("the client wants the desktop");
			showDesktop();
			return;
		}
		_rail = rail_server_context_new(_channels);
		setRailCallbacks();
		if (_rail->Start(_rail) != CHANNEL_RC_OK)
			return;
		RAIL_HANDSHAKE_ORDER handshake = { 7601 };
		(void)_rail->ServerHandshake(_rail, &handshake);

		const char* user = freerdp_settings_get_string(_peer->context->settings, FreeRDP_Username);
		if (user && (strcmp(user, "question") == 0))
			ask();
		else
			announceDesktop();
	}

	void Server::startGraphics()
	{
		_gfx = rdpgfx_server_context_new(_channels);
		_gfx->rdpcontext = _peer->context;
		_gfx->custom = this;
		_gfx->CapsAdvertise = [](RdpgfxServerContext* gfx,
		                         const RDPGFX_CAPS_ADVERTISE_PDU* advertise) -> UINT
		{
			auto& self = *static_cast<Server*>(gfx->custom);
			RDPGFX_CAPSET caps = advertise->capsSets[0];
			caps.version = RDPGFX_CAPVERSION_8;
			caps.length = 4;
			/* the client insists on the cache size it asked for */
			caps.flags &= RDPGFX_CAPS_FLAG_THINCLIENT | RDPGFX_CAPS_FLAG_SMALL_CACHE;
			const RDPGFX_CAPS_CONFIRM_PDU confirm = { &caps };
			const UINT rc = gfx->CapsConfirm(gfx, &confirm);
			self.post(
			    [&self]
			    {
				    if (self._isGraphicsReady)
					    return;
				    const rdpSettings* settings = self._peer->context->settings;
				    MONITOR_DEF monitor = {};
				    monitor.right = static_cast<INT32>(freerdp_settings_get_uint32(
				                        settings, FreeRDP_DesktopWidth)) -
				                    1;
				    monitor.bottom = static_cast<INT32>(freerdp_settings_get_uint32(
				                         settings, FreeRDP_DesktopHeight)) -
				                     1;
				    monitor.flags = MONITOR_PRIMARY;
				    const RDPGFX_RESET_GRAPHICS_PDU reset = {
					    static_cast<UINT32>(monitor.right + 1),
					    static_cast<UINT32>(monitor.bottom + 1), 1, &monitor
				    };
				    (void)self._gfx->ResetGraphics(self._gfx, &reset);
				    self._isGraphicsReady = true;
				    self.startProgram();
			    });
			return rc;
		};
		_gfx->FrameAcknowledge = [](RdpgfxServerContext*,
		                            const RDPGFX_FRAME_ACKNOWLEDGE_PDU*) -> UINT
		{ return CHANNEL_RC_OK; };
		_gfx->QoeFrameAcknowledge = [](RdpgfxServerContext*,
		                               const RDPGFX_QOE_FRAME_ACKNOWLEDGE_PDU*) -> UINT
		{ return CHANNEL_RC_OK; };
		_gfx->CacheImportOffer = [](RdpgfxServerContext*,
		                            const RDPGFX_CACHE_IMPORT_OFFER_PDU*) -> UINT
		{ return CHANNEL_RC_OK; };
		if (!_gfx->Open(_gfx))
			say("the graphics pipeline does not open");
	}

	/* --- connection --------------------------------------------------------------------------- */

	bool Server::configure()
	{
		_peer->ContextSize = sizeof(Context);
		if (!freerdp_peer_context_new(_peer))
			return false;
		reinterpret_cast<Context*>(_peer->context)->server = this;
		_channels = WTSOpenServerA(reinterpret_cast<LPSTR>(_peer->context));
		if (!_channels || (_channels == INVALID_HANDLE_VALUE))
			return false;

		rdpSettings* settings = _peer->context->settings;
		rdpPrivateKey* key = freerdp_key_new_from_file_enc(keyFile, nullptr);
		rdpCertificate* certificate = freerdp_certificate_new_from_file(certificateFile);
		if (!key || !certificate ||
		    !freerdp_settings_set_pointer_len(settings, FreeRDP_RdpServerRsaKey, key, 1) ||
		    !freerdp_settings_set_pointer_len(settings, FreeRDP_RdpServerCertificate, certificate,
		                                      1))
			return false;
		if (!freerdp_settings_set_bool(settings, FreeRDP_RdpSecurity, FALSE) ||
		    !freerdp_settings_set_bool(settings, FreeRDP_TlsSecurity, TRUE) ||
		    !freerdp_settings_set_bool(settings, FreeRDP_NlaSecurity, FALSE) ||
		    !freerdp_settings_set_bool(settings, FreeRDP_ExtSecurity, FALSE) ||
		    !freerdp_settings_set_bool(settings, FreeRDP_RemoteApplicationMode, TRUE) ||
		    !freerdp_settings_set_uint32(settings, FreeRDP_RemoteApplicationSupportLevel,
		                                 RAIL_LEVEL_SUPPORTED) ||
		    !freerdp_settings_set_uint32(settings, FreeRDP_RemoteWndSupportLevel,
		                                 windowLevelSupportedEx) ||
		    !freerdp_settings_set_bool(settings, FreeRDP_SupportGraphicsPipeline, useGraphics) ||
		    !freerdp_settings_set_bool(settings, FreeRDP_SurfaceCommandsEnabled, TRUE) ||
		    !freerdp_settings_set_uint32(settings, FreeRDP_ColorDepth, 32) ||
		    !freerdp_settings_set_uint32(settings, FreeRDP_MultifragMaxRequestSize, 0xFFFFFF))
			return false;

		_peer->PostConnect = [](freerdp_peer*) -> BOOL { return TRUE; };
		_peer->Activate = [](freerdp_peer* peer) -> BOOL
		{
			const rdpSettings* settings = peer->context->settings;
			say("keyboard layout 0x%08" PRIx32,
			    freerdp_settings_get_uint32(settings, FreeRDP_KeyboardLayout));
			say("client %" PRIu32 "x%" PRIu32 " scale %" PRIu32,
			    freerdp_settings_get_uint32(settings, FreeRDP_DesktopWidth),
			    freerdp_settings_get_uint32(settings, FreeRDP_DesktopHeight),
			    freerdp_settings_get_uint32(settings, FreeRDP_DesktopScaleFactor));
			Server& self = of(peer->context);
			if (!self._rail)
				self.startRail();
			return TRUE;
		};
		rdpInput* input = _peer->context->input;
		input->MouseEvent = [](rdpInput* i, UINT16 flags, UINT16 x, UINT16 y) -> BOOL
		{
			of(i->context).mouse(flags, x, y);
			return TRUE;
		};
		input->KeyboardEvent = [](rdpInput* i, UINT16 flags, UINT8 code) -> BOOL
		{
			of(i->context).key(flags, code);
			return TRUE;
		};
		input->SynchronizeEvent = [](rdpInput*, UINT32 flags) -> BOOL
		{
			say("synchronize 0x%" PRIx32, flags);
			return TRUE;
		};
		return _peer->Initialize(_peer);
	}

	void Server::run()
	{
		if (!configure())
		{
			say("could not set up the connection");
			return;
		}

		while (!_isOver)
		{
			HANDLE handles[MAXIMUM_WAIT_OBJECTS] = { _event, WTSVirtualChannelManagerGetEventHandle(
				                                                 _channels) };
			const DWORD count = _peer->GetEventHandles(_peer, &handles[2], ARRAYSIZE(handles) - 2);
			if ((count == 0) ||
			    (WaitForMultipleObjects(count + 2, handles, FALSE, INFINITE) == WAIT_FAILED))
				break;
			if (!_peer->CheckFileDescriptor(_peer))
				break;
			/* It opens the dynamic channels just once, so not before the client joined them. */
			if (_rail && !WTSVirtualChannelManagerCheckFileDescriptor(_channels))
				break;
			if (useGraphics && !_gfx && _rail &&
			    WTSVirtualChannelManagerIsChannelJoined(_channels, DRDYNVC_SVC_CHANNEL_NAME) &&
			    (WTSVirtualChannelManagerGetDrdynvcState(_channels) == DRDYNVC_STATE_READY))
				startGraphics();

			std::deque<Task> tasks;
			{
				const std::lock_guard<std::mutex> lock(_mutex);
				tasks.swap(_tasks);
				(void)ResetEvent(_event);
			}
			for (const auto& task : tasks)
			{
				if (!_isOver)
					task();
			}
		}
		say("disconnected");
		_peer->Disconnect(_peer);
	}

	BOOL accepted(freerdp_listener* /*listener*/, freerdp_peer* peer)
	{
		{
			Server server(peer);
			server.run();
		}
		freerdp_peer_context_free(peer);
		freerdp_peer_free(peer);
		return TRUE;
	}
} // namespace

int main(int argc, char* argv[])
{
	if ((argc < 4) || (argc > 5))
	{
		(void)fprintf(stderr, "%s <port> <certificate.pem> <key.pem> [gfx]\n", argv[0]);
		return EXIT_FAILURE;
	}
	certificateFile = argv[2];
	keyFile = argv[3];
	useGraphics = (argc == 5) && (strcmp(argv[4], "gfx") == 0);

	WSADATA data = {};
	if (!WTSRegisterWtsApiFunctionTable(FreeRDP_InitWtsApi()) || (WSAStartup(0x0202, &data) != 0))
		return EXIT_FAILURE;

	freerdp_listener* listener = freerdp_listener_new();
	listener->PeerAccepted = accepted;
	const auto port = static_cast<UINT16>(strtoul(argv[1], nullptr, 10));
	if (!listener->Open(listener, "127.0.0.1", port))
		return EXIT_FAILURE;
	say("listening on 127.0.0.1:%" PRIu16, port);

	for (;;)
	{
		HANDLE handles[MAXIMUM_WAIT_OBJECTS] = {};
		const DWORD count = listener->GetEventHandles(listener, handles, ARRAYSIZE(handles));
		if ((count == 0) ||
		    (WaitForMultipleObjects(count, handles, FALSE, INFINITE) == WAIT_FAILED) ||
		    !listener->CheckFileDescriptor(listener))
			break;
	}
	freerdp_listener_free(listener);
	return EXIT_SUCCESS;
}
