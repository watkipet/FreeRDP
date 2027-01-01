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

#include "Session.hpp"

#include <condition_variable>
#include <cmath>
#include <chrono>
#include <csignal>
#include <deque>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>

#include <freerdp/channels/channels.h>
#include <freerdp/channels/cliprdr.h>
#include <freerdp/channels/disp.h>
#include <freerdp/channels/rail.h>
#include <freerdp/channels/rdpgfx.h>
#include <freerdp/client.h>
#include <freerdp/client/cmdline.h>
#include <freerdp/codec/color.h>
#include <freerdp/error.h>
#include <freerdp/event.h>
#include <freerdp/freerdp.h>
#include <freerdp/gdi/gdi.h>
#include <freerdp/graphics.h>
#include <freerdp/locale/keyboard.h>
#include <freerdp/locale/locale.h>
#include <freerdp/log.h>
#include <freerdp/settings.h>
#include <winpr/synch.h>
#include <winpr/sysinfo.h>

#include "../../rail/RailController.hpp"
#include "Clipboard.hpp"
#include "DisplayControl.hpp"
#include "Keyboard.hpp"
#include "MacRailWindowSystem.hpp"
#include "SessionObserver.hpp"
#include "TicketSignIn.hpp"
#include "TrustedServers.hpp"

#define TAG CLIENT_TAG("macos")

namespace mac
{
	namespace
	{
		std::string text(const char* value)
		{
			return value ? value : "";
		}

		/** Hands a string to FreeRDP, which frees it. */
		bool replace(char*& target, const std::string& value)
		{
			char* copy = strdup(value.c_str());
			if (!copy)
				return false;
			free(target);
			target = copy;
			return true;
		}

		/** Lets the thread of the connection wait for an answer of the user. */
		class Questions
		{
		  public:
			/** @param ask gets the function to answer with
			 *  @return nothing if the user cancelled the connection */
			template <typename Answer, typename Ask> std::optional<Answer> ask(Ask ask)
			{
				auto answer = std::make_shared<std::optional<Answer>>();
				{
					const std::lock_guard<std::mutex> lock(_state->mutex);
					if (_state->isCancelled)
						return std::nullopt;
				}
				ask(
				    [state = _state, answer](Answer value)
				    {
					    const std::lock_guard<std::mutex> lock(state->mutex);
					    *answer = std::move(value);
					    state->changed.notify_all();
				    });
				std::unique_lock<std::mutex> lock(_state->mutex);
				_state->changed.wait(lock,
				                     [&] { return answer->has_value() || _state->isCancelled; });
				return *answer;
			}

			void cancel()
			{
				const std::lock_guard<std::mutex> lock(_state->mutex);
				_state->isCancelled = true;
				_state->changed.notify_all();
			}

		  private:
			struct State
			{
				std::mutex mutex;
				std::condition_variable changed;
				bool isCancelled = false;
			};
			/* An answer may come after the end of the session. */
			std::shared_ptr<State> _state = std::make_shared<State>();
		};

		UINT16 buttonFlags(MouseButton button)
		{
			switch (button)
			{
				case MouseButton::Left:
					return PTR_FLAGS_BUTTON1;
				case MouseButton::Right:
					return PTR_FLAGS_BUTTON2;
				case MouseButton::Middle:
					return PTR_FLAGS_BUTTON3;
				case MouseButton::Back:
					return PTR_XFLAGS_BUTTON1;
				case MouseButton::Forward:
					return PTR_XFLAGS_BUTTON2;
			}
			return 0;
		}

		/** The user or the server ended the session on purpose. */
		bool isRegularEnd(UINT32 errorInfo)
		{
			switch (errorInfo)
			{
				case ERRINFO_SUCCESS:
				case ERRINFO_RPC_INITIATED_LOGOFF:
				case ERRINFO_RPC_INITIATED_DISCONNECT_BY_USER:
				case ERRINFO_LOGOFF_BY_USER:
					return true;
				default:
					return false;
			}
		}
	} // namespace

	/** The connection. Everything below configure() and post() runs on the thread of the session or
	 *  is called by FreeRDP. */
	class Session::Impl
	{
	  public:
		explicit Impl(SessionObserver& observer);
		~Impl();
		Impl(const Impl&) = delete;
		Impl(Impl&&) = delete;
		Impl& operator=(const Impl&) = delete;
		Impl& operator=(Impl&&) = delete;

		using Task = std::function<void()>;

		Configuration configure(const ConnectionRequest& request);
		void setScreens(std::vector<Screen> screens, double scale);
		bool start();
		void stop();
		void post(Task task);
		void setView(const Size& view);

		[[nodiscard]] rdpSettings* settings() const
		{
			return _context->settings;
		}
		[[nodiscard]] bool flag(FreeRDP_Settings_Keys_Bool key) const
		{
			return freerdp_settings_get_bool(settings(), key);
		}
		[[nodiscard]] UINT32 number(FreeRDP_Settings_Keys_UInt32 key) const
		{
			return freerdp_settings_get_uint32(settings(), key);
		}

		void sendPointer(UINT16 flags, bool isExtended, const Pointer& pointer);
		void sendWheel(double deltaX, double deltaY, bool isPrecise);
		void sendKeys(const KeyEvents& events);
		void sendFocus();
		void requestDesktop(const Size& view);

		Keyboard keyboard;
		Clipboard clipboard;
		std::unique_ptr<MacRailWindowSystem> windows;
		std::unique_ptr<RailController> rail;

	  private:
		/** FreeRDP allocates it and passes it to all callbacks. */
		struct Context
		{
			rdpClientContext client;
			Impl* self;
		};
		struct CachedPointer
		{
			rdpPointer base;
			std::shared_ptr<const Image>* image;
		};

		static Impl& of(rdpContext* context)
		{
			return *reinterpret_cast<Context*>(context)->self;
		}
		static Impl& of(const freerdp* instance)
		{
			return of(instance->context);
		}
		[[nodiscard]] rdpClientContext* client() const
		{
			return reinterpret_cast<rdpClientContext*>(_context);
		}

		void run();
		/** @return false if the connection broke */
		bool connect();
		std::optional<LoginTicket> findTicket(const std::string& host);
		bool agreeToTicket(const std::string& host, const LoginTicket& ticket);
		bool loop();
		void runTasks();
		std::string endMessage(bool isLost) const;

		bool configureKeyboard();
		bool reconnect();
		bool preConnect();
		bool postConnect();
		bool prepareDesktop();
		void channelConnected(const ChannelConnectedEventArgs& event);
		void channelDisconnected(const ChannelDisconnectedEventArgs& event);
		void attachGraphics(RdpgfxClientContext* gfx);
		bool authenticate(char** user, char** password, char** domain, rdp_auth_reason reason);
		DWORD verifyCertificate(CertificateQuestion question, DWORD flags);
		void endPaint();
		bool resize();
		void setCursor(Cursor cursor);

		static RailController* findRail(rdpContext* context)
		{
			return of(context).rail.get();
		}
		static void onChannelConnected(void* context, const ChannelConnectedEventArgs* event);
		static void onChannelDisconnected(void* context, const ChannelDisconnectedEventArgs* event);
		static int onLogonInfo(freerdp* instance, UINT32 data, UINT32 type);
		static BOOL onEndPaint(rdpContext* context);
		static BOOL onDesktopResize(rdpContext* context);
		static BOOL onPlaySound(rdpContext* context, const PLAY_SOUND_UPDATE* sound);
		static UINT onUpdateWindow(RdpgfxClientContext* gfx, gdiGfxSurface* surface);
		static UINT onDeleteSurface(RdpgfxClientContext* gfx, const RDPGFX_DELETE_SURFACE_PDU* pdu);
		static BOOL onAuthenticate(freerdp* instance, char** user, char** password, char** domain,
		                           rdp_auth_reason reason);
		static DWORD onVerify(freerdp* instance, const char* host, UINT16 port,
		                      const char* commonName, const char* subject, const char* issuer,
		                      const char* fingerprint, DWORD flags);
		static DWORD onVerifyChanged(freerdp* instance, const char* host, UINT16 port,
		                             const char* commonName, const char* subject,
		                             const char* issuer, const char* fingerprint,
		                             const char* oldSubject, const char* oldIssuer,
		                             const char* oldFingerprint, DWORD flags);
		static BOOL onGatewayMessage(freerdp* instance, UINT32 type, BOOL isDisplayMandatory,
		                             BOOL isConsentMandatory, size_t length, const WCHAR* message);
		static BOOL onChooseSmartcard(freerdp* instance, SmartcardCertInfo** certificates,
		                              DWORD count, DWORD* choice, BOOL gateway);
		static SSIZE_T onRetry(freerdp* instance, const char* what, size_t attempt, void* arg);
		static BOOL onAccessToken(freerdp* instance, AccessTokenType type, char** token,
		                          size_t count, ...);
		static BOOL onPointerNew(rdpContext* context, rdpPointer* pointer);
		static void onPointerFree(rdpContext* context, rdpPointer* pointer);
		static BOOL onPointerSet(rdpContext* context, rdpPointer* pointer);
		static BOOL onPointerHide(rdpContext* context);
		static BOOL onPointerDefault(rdpContext* context);

		SessionObserver& _observer;
		rdpContext* _context = nullptr;
		std::thread _thread;
		Questions _questions;
		std::optional<TicketSignIn> _ticket;
		std::atomic<bool> _isStopped = false;
		std::mutex _stopMutex;
		std::condition_variable _stopSignal;
		bool _hasOwnScale = false; /**< from the user, not from the screen */

		std::mutex _taskMutex;
		std::deque<Task> _tasks;
		Size _view; /**< of the desktop, known even while there is no connection */
		HANDLE _taskEvent;
		bool _isReconnecting = false; /**< what the user does now has no meaning later */

		struct RemapFree
		{
			void operator()(FREERDP_REMAP_TABLE* table) const
			{
				freerdp_keyboard_remap_free(table);
			}
		};
		std::unique_ptr<FREERDP_REMAP_TABLE, RemapFree> _remapTable;

		DisplayControl _display;
		Wheel _wheelX;
		Wheel _wheelY;
		UINT (*_deleteSurface)(RdpgfxClientContext*, const RDPGFX_DELETE_SURFACE_PDU*) = nullptr;
	};

	/* --- setup -------------------------------------------------------------------------------- */

	Session::Impl::Impl(SessionObserver& observer)
	    : clipboard(observer), _observer(observer),
	      _taskEvent(CreateEventA(nullptr, TRUE, FALSE, nullptr))
	{
		RDP_CLIENT_ENTRY_POINTS entryPoints = {};
		entryPoints.Size = sizeof(entryPoints);
		entryPoints.Version = RDP_CLIENT_INTERFACE_VERSION;
		entryPoints.ContextSize = sizeof(Context);
		entryPoints.GlobalInit = []() -> BOOL
		{
			/* A server that closes the connection must not end the program. */
			return signal(SIGPIPE, SIG_IGN) != SIG_ERR;
		};
		_context = freerdp_client_context_new(&entryPoints);
		if (!_context || !_taskEvent)
			throw std::bad_alloc();
		reinterpret_cast<Context*>(_context)->self = this;
		windows = std::make_unique<MacRailWindowSystem>(_context, observer, [this](Task task)
		                                                { post(std::move(task)); });

		freerdp* instance = _context->instance;
		instance->PreConnect = [](freerdp* i) -> BOOL { return of(i).preConnect(); };
		instance->PostConnect = [](freerdp* i) -> BOOL { return of(i).postConnect(); };
		instance->PostDisconnect = [](freerdp* i) { gdi_free(i); };
		instance->LogonErrorInfo = onLogonInfo;
		instance->AuthenticateEx = onAuthenticate;
		instance->VerifyCertificateEx = onVerify;
		instance->VerifyChangedCertificateEx = onVerifyChanged;
		instance->PresentGatewayMessage = onGatewayMessage;
		instance->ChooseSmartcard = onChooseSmartcard;
		instance->GetAccessToken = onAccessToken;
		instance->RetryDialog = onRetry;
		if ((PubSub_SubscribeChannelConnected(_context->pubSub, onChannelConnected) < 0) ||
		    (PubSub_SubscribeChannelDisconnected(_context->pubSub, onChannelDisconnected) < 0))
			throw std::bad_alloc();
	}

	Session::Impl::~Impl()
	{
		stop();
		if (_thread.joinable())
			_thread.join();
		rail.reset();
		windows.reset();
		freerdp_client_context_free(_context);
		CloseHandle(_taskEvent);
	}

	Session::Configuration Session::Impl::configure(const ConnectionRequest& request)
	{
		rdpSettings* s = settings();

		/* What an argument can still turn off */
		if (!freerdp_settings_set_bool(s, FreeRDP_SupportGraphicsPipeline, TRUE) ||
		    !freerdp_settings_set_bool(s, FreeRDP_RedirectClipboard, TRUE) ||
		    /* a Mac that sleeps loses its connections */
		    !freerdp_settings_set_bool(s, FreeRDP_AutoReconnectionEnabled, TRUE))
			return Configuration::Invalid;

		std::vector<std::string> arguments = request.arguments;
		std::vector<char*> argv;
		for (auto& argument : arguments)
			argv.push_back(argument.data());
		const int argc = static_cast<int>(argv.size());
		argv.push_back(nullptr);

		const int status = freerdp_client_settings_parse_command_line(s, argc, argv.data(), FALSE);
		if (status != 0)
		{
			const int rc =
			    freerdp_client_settings_command_line_status_print(s, status, argc, argv.data());
			return (rc == 0) ? Configuration::Printed : Configuration::Invalid;
		}

		if (!request.password.empty())
		{
			if (!freerdp_settings_set_string(s, FreeRDP_Password, request.password.c_str()))
				return Configuration::Invalid;
			if (flag(FreeRDP_GatewayUseSameCredentials) &&
			    !freerdp_settings_set_string(s, FreeRDP_GatewayPassword, request.password.c_str()))
				return Configuration::Invalid;
		}
		_hasOwnScale = number(FreeRDP_DesktopScaleFactor) != 100;
		if (!configureKeyboard())
			return Configuration::Invalid;

		if (!request.remoteAppProgram.empty())
		{
			/* A comma in /app: would end the value. */
			const char* arguments =
			    request.remoteAppArguments.empty() ? nullptr : request.remoteAppArguments.c_str();
			if (!freerdp_settings_set_bool(s, FreeRDP_RemoteApplicationMode, TRUE) ||
			    !freerdp_settings_set_bool(s, FreeRDP_RemoteAppLanguageBarSupported, TRUE) ||
			    !freerdp_settings_set_bool(s, FreeRDP_Workarea, TRUE) ||
			    !freerdp_settings_set_bool(s, FreeRDP_DisableWallpaper, TRUE) ||
			    !freerdp_settings_set_bool(s, FreeRDP_DisableFullWindowDrag, TRUE) ||
			    !freerdp_settings_set_string(s, FreeRDP_RemoteApplicationProgram,
			                                 request.remoteAppProgram.c_str()) ||
			    !freerdp_settings_set_string(s, FreeRDP_RemoteApplicationCmdLine, arguments))
				return Configuration::Invalid;
		}

		if (!flag(FreeRDP_SmartSizing) &&
		    !freerdp_settings_set_bool(s, FreeRDP_DynamicResolutionUpdate, TRUE))
			return Configuration::Invalid;
		return Configuration::Ready;
	}

	bool Session::Impl::configureKeyboard()
	{
		const std::string remap =
		    text(freerdp_settings_get_string(settings(), FreeRDP_KeyboardRemappingList));
		if (!remap.empty())
		{
			_remapTable.reset(freerdp_keyboard_remap_string_to_list(remap.c_str()));
			if (!_remapTable)
				return false;
		}

		/* The keys go to the server by their place, so it has to know what is printed on them. */
		DWORD layout = number(FreeRDP_KeyboardLayout);
		if (layout == 0)
			(void)freerdp_detect_keyboard_layout_from_cf(&layout);
		if (layout == 0)
			(void)freerdp_detect_keyboard_layout_from_system_locale(&layout);
		if (layout == 0)
			layout = ENGLISH_UNITED_STATES;
		return freerdp_settings_set_uint32(settings(), FreeRDP_KeyboardLayout, layout);
	}

	void Session::Impl::setScreens(std::vector<Screen> screens, double scale)
	{
		const ScreenLayout layout(std::move(screens), scale);
		windows->setScreens(layout);
		if (!_thread.joinable())
			return;
		post(
		    [this, layout]
		    {
			    if (!rail)
				    return;
			    _display.request(layout.monitors());
			    if (!rail->reportWorkArea())
				    WLog_WARN(TAG, "could not send the work area");
		    });
	}

	/* --- the thread --------------------------------------------------------------------------- */

	bool Session::Impl::start()
	{
		if (_thread.joinable())
			return false;
		_thread = std::thread([this] { run(); });
		return true;
	}

	void Session::Impl::stop()
	{
		if (_isStopped.exchange(true))
			return;
		{
			const std::lock_guard<std::mutex> lock(_stopMutex);
		}
		_stopSignal.notify_all();
		freerdp_abort_connect_context(_context);
		_questions.cancel();
		_observer.questionsCancelled();
	}

	void Session::Impl::post(Task task)
	{
		const std::lock_guard<std::mutex> lock(_taskMutex);
		if (_isReconnecting)
			return;
		_tasks.push_back(std::move(task));
		(void)SetEvent(_taskEvent);
	}

	void Session::Impl::setView(const Size& view)
	{
		{
			const std::lock_guard<std::mutex> lock(_taskMutex);
			_view = view;
		}
		post([this, view] { requestDesktop(view); });
	}

	void Session::Impl::runTasks()
	{
		std::deque<Task> tasks;
		{
			const std::lock_guard<std::mutex> lock(_taskMutex);
			tasks.swap(_tasks);
			(void)ResetEvent(_taskEvent);
		}
		for (const auto& task : tasks)
			task();
	}

	void Session::Impl::run()
	{
		freerdp* instance = _context->instance;
		const bool isConnected = connect();
		bool isLost = !isConnected;
		if (isConnected && !flag(FreeRDP_AuthenticationOnly))
		{
			_observer.connected();
			isLost = !loop();
		}
		const std::string message = endMessage(isLost);
		if (isConnected)
			freerdp_disconnect(instance);
		windows->removeAll();
		_observer.ended(message);
	}

	/** The domain may be out of reach, and then takes long to find out. Nobody should wait for that. */
	std::optional<LoginTicket> Session::Impl::findTicket(const std::string& host)
	{
		auto result = std::make_shared<std::promise<std::optional<LoginTicket>>>();
		auto future = result->get_future();
		std::thread([result, host] { result->set_value(findLoginTicket(host)); }).detach();

		const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(8);
		while (!_isStopped && (std::chrono::steady_clock::now() < limit))
		{
			if (future.wait_for(std::chrono::milliseconds(50)) == std::future_status::ready)
				return future.get();
		}
		return {};
	}

	bool Session::Impl::agreeToTicket(const std::string& host, const LoginTicket& ticket)
	{
		if (TrustedServers::contains(host))
			return true;
		const std::string title = "Sign in to " + host + " without a password?";
		const std::string question =
		    "This signs you in as " + ticket.user + "@" + ticket.realm + ".\n\nWhile you are connected, the computer can sign in to others on "
		    "the network as you. Your password and the key of your Kerberos ticket stay on this Mac. "
		    "Only agree if you trust the computer. You will not be asked again for it.";
		const auto answer = _questions.ask<bool>(
		    [&](const auto& reply) { _observer.askMessage(title, question, true, reply); });
		if (!answer.value_or(false))
			return false;
		TrustedServers::add(host);
		return true;
	}

	bool Session::Impl::connect()
	{
		freerdp* instance = _context->instance;
		_ticket.emplace(
		    settings(), [this](const std::string& host) { return findTicket(host); },
		    [this](const std::string& host, const LoginTicket& ticket)
		    { return agreeToTicket(host, ticket); });
		if (_ticket->begin())
		{
			if (freerdp_connect(instance))
				return true;
			const UINT32 error = freerdp_get_last_error(_context);
			if (_isStopped || !_ticket->isPasswordWorthTrying(error) || !_ticket->giveUp())
				return false;
			WLog_INFO(TAG, "the server does not accept the Kerberos ticket (%s), trying a password",
			          freerdp_get_last_error_name(error));
		}
		return freerdp_connect(instance);
	}

	bool Session::Impl::loop()
	{
		freerdp* instance = _context->instance;
		while (!_isStopped && !freerdp_shall_disconnect_context(_context))
		{
			if (freerdp_focus_required(instance))
			{
				/* Some servers miss the first one, see the X11 client. */
				sendFocus();
				sendFocus();
			}

			HANDLE handles[MAXIMUM_WAIT_OBJECTS] = { _taskEvent };
			const DWORD count =
			    freerdp_get_event_handles(_context, &handles[1], ARRAYSIZE(handles) - 1);
			if (count == 0)
			{
				WLog_ERR(TAG, "freerdp_get_event_handles failed");
				return false;
			}
			const DWORD timeout = _display.send(winpr_GetTickCount64()).value_or(INFINITE);
			windows->setDesktop(_display.desktop());
			if (WaitForMultipleObjects(count + 1, handles, FALSE, timeout) == WAIT_FAILED)
				return false;

			if (!freerdp_check_event_handles(_context))
			{
				if (!reconnect())
					return freerdp_shall_disconnect_context(_context);
				continue;
			}
			runTasks();
		}
		return true;
	}

	/** @return in how many ms to try again, negative to give up */
	SSIZE_T Session::Impl::onRetry(freerdp* instance, const char* what, size_t attempt, void* arg)
	{
		if (text(what) != "connection")
			return client_common_retry_dialog(instance, what, attempt, arg);

		/* FreeRDP would wait after the attempt without noticing that the user gives up. */
		Impl& self = of(instance);
		std::unique_lock<std::mutex> lock(self._stopMutex);
		if (attempt > 0)
			self._stopSignal.wait_for(lock, std::chrono::seconds(5),
			                          [&] { return self._isStopped.load(); });
		return self._isStopped ? -1 : 0;
	}

	bool Session::Impl::reconnect()
	{
		{
			const std::lock_guard<std::mutex> lock(_taskMutex);
			_isReconnecting = true;
			_tasks.clear();
		}
		if (!_isStopped)
			_observer.reconnecting();

		/* The screens may have changed. A RemoteApp asks for all of them from the start. */
		const bool isRemoteApp = flag(FreeRDP_RemoteApplicationMode);
		if (isRemoteApp && !prepareDesktop())
			return false;
		/* It may have expired, for example while the Mac was asleep. */
		if (_ticket && _ticket->isActive() && !hasLoginTicket() && !_ticket->giveUp())
			return false;
		if (!client_auto_reconnect_ex(_context->instance, nullptr))
			return false;

		Size view;
		{
			const std::lock_guard<std::mutex> lock(_taskMutex);
			_isReconnecting = false;
			view = _view;
		}
		/* They, or the size of the window, may have changed again meanwhile. */
		if (isRemoteApp)
			_display.request(windows->screens().monitors());
		else
		{
			_display.setCurrent({ DisplayControl::monitor(number(FreeRDP_DesktopWidth),
			                                              number(FreeRDP_DesktopHeight),
			                                              number(FreeRDP_DesktopScaleFactor)) });
			if ((view.width > 0) && (view.height > 0))
				requestDesktop(view);
		}
		_observer.connected();
		return true;
	}

	std::string Session::Impl::endMessage(bool isLost) const
	{
		const std::string failure = windows->failure();
		if (!failure.empty())
			return failure;
		if (_isStopped)
			return {};

		const UINT32 error = freerdp_get_last_error(_context);
		const UINT32 errorInfo = freerdp_error_info(_context->instance);
		if (!isRegularEnd(errorInfo))
			return text(freerdp_get_error_info_string(errorInfo));
		/* The last error repeats what the server gave as reason. */
		if ((errorInfo != ERRINFO_SUCCESS) || (error == FREERDP_ERROR_CONNECT_CANCELLED))
			return {};
		if (error != FREERDP_ERROR_SUCCESS)
			return text(freerdp_get_last_error_string(error));
		return isLost ? "The connection to the server was lost." : "";
	}

	/* --- connecting --------------------------------------------------------------------------- */

	bool Session::Impl::prepareDesktop()
	{
		rdpSettings* s = settings();
		const ScreenLayout screens = windows->screens();
		if (screens.isEmpty())
			return true;

		const auto percent = static_cast<UINT32>(std::lround(screens.scale() * 100));
		if (!_hasOwnScale && !freerdp_settings_set_uint32(s, FreeRDP_DesktopScaleFactor, percent))
			return false;

		std::vector<rdpMonitor> monitors;
		UINT32 width = 0;
		UINT32 height = 0;
		if (flag(FreeRDP_RemoteApplicationMode))
		{
			/* The windows may be anywhere, so the desktop covers all screens. */
			monitors = screens.monitors();
			width = static_cast<UINT32>(screens.desktop().width);
			height = static_cast<UINT32>(screens.desktop().height);
			if (monitors.size() > 1)
			{
				/* Some servers fail when they hear about the layout of a single monitor. */
				if (!freerdp_settings_set_bool(s, FreeRDP_UseMultimon, TRUE) ||
				    !freerdp_settings_set_bool(s, FreeRDP_SupportMonitorLayoutPdu, TRUE) ||
				    !freerdp_settings_set_monitor_def_array_sorted(s, monitors.data(),
				                                                   monitors.size()))
					return false;
			}
			/* left from a connection with more screens */
			else if (!freerdp_settings_set_bool(s, FreeRDP_UseMultimon, FALSE) ||
			         !freerdp_settings_set_uint32(s, FreeRDP_MonitorCount, 0))
				return false;
		}
		else if (flag(FreeRDP_Fullscreen))
		{
			const rdpMonitor main = screens.monitors().front();
			width = static_cast<UINT32>(main.width);
			height = static_cast<UINT32>(main.height);
		}
		else
		{
			/* The size of a window is in points, as everywhere in macOS. */
			const double factor = _hasOwnScale ? 1 : screens.scale();
			width = static_cast<UINT32>(std::lround(number(FreeRDP_DesktopWidth) * factor));
			height = static_cast<UINT32>(std::lround(number(FreeRDP_DesktopHeight) * factor));
		}

		if (monitors.empty())
		{
			monitors = { DisplayControl::monitor(width, height,
				                                 number(FreeRDP_DesktopScaleFactor)) };
			width = static_cast<UINT32>(monitors.front().width);
			height = static_cast<UINT32>(monitors.front().height);
		}
		_display.setCurrent(std::move(monitors));
		windows->setDesktop(_display.desktop());
		return freerdp_settings_set_uint32(s, FreeRDP_DesktopWidth, width) &&
		       freerdp_settings_set_uint32(s, FreeRDP_DesktopHeight, height);
	}

	bool Session::Impl::preConnect()
	{
		/* freerdp_connect() has just forgotten an earlier request to stop. */
		return !_isStopped &&
		       freerdp_settings_set_uint32(settings(), FreeRDP_OsMajorType,
		                                   OSMAJORTYPE_MACINTOSH) &&
		       freerdp_settings_set_uint32(settings(), FreeRDP_OsMinorType,
		                                   OSMINORTYPE_MACINTOSH) &&
		       prepareDesktop();
	}

	bool Session::Impl::postConnect()
	{
		if (!gdi_init(_context->instance, PIXEL_FORMAT_BGRX32))
			return false;

		rdpPointer pointer = {};
		pointer.size = sizeof(CachedPointer);
		pointer.New = onPointerNew;
		pointer.Free = onPointerFree;
		pointer.Set = onPointerSet;
		pointer.SetNull = onPointerHide;
		pointer.SetDefault = onPointerDefault;
		pointer.SetPosition = [](rdpContext*, UINT32, UINT32) -> BOOL { return TRUE; };
		graphics_register_pointer(_context->graphics, &pointer);

		rdpUpdate* update = _context->update;
		update->EndPaint = onEndPaint;
		update->DesktopResize = onDesktopResize;
		update->PlaySound = onPlaySound;

		const bool isRemoteApp = flag(FreeRDP_RemoteApplicationMode);
		if (isRemoteApp)
			(void)windows->enterRemoteAppMode();
		else
			_observer.desktopVisible(true);
		windows->desktopResized();
		return true;
	}

	bool Session::Impl::authenticate(char** user, char** password, char** domain,
	                                 rdp_auth_reason reason)
	{
		CredentialQuestion question;
		switch (reason)
		{
			case AUTH_NLA:
			case AUTH_RDSTLS:
				break;
			case AUTH_TLS:
			case AUTH_RDP:
				/* The server asks again if they are wrong. */
				if (*user && *password)
					return true;
				break;
			case AUTH_SMARTCARD_PIN:
			case AUTH_FIDO_PIN:
				if (*user && *password)
					return true;
				question.kind = CredentialQuestion::Kind::Pin;
				break;
			case GW_AUTH_HTTP:
			case GW_AUTH_RDG:
			case GW_AUTH_RPC:
				question.kind = CredentialQuestion::Kind::Gateway;
				break;
			default:
				return false;
		}

		const bool isGateway = question.kind == CredentialQuestion::Kind::Gateway;
		question.host = text(freerdp_settings_get_string(
		    settings(), isGateway ? FreeRDP_GatewayHostname : FreeRDP_ServerHostname));
		question.suggested = { text(*user), text(*domain), "" };

		const auto answer = _questions.ask<std::optional<Credentials>>(
		    [&](const auto& reply)
		    {
			    _observer.askCredentials(
			        question, [reply](bool accepted, const Credentials& c)
			        { reply(accepted ? std::optional<Credentials>(c) : std::nullopt); });
		    });
		if (!answer || !*answer)
			return false;
		const Credentials& credentials = **answer;
		return replace(*user, credentials.user) && replace(*domain, credentials.domain) &&
		       replace(*password, credentials.password);
	}

	DWORD Session::Impl::verifyCertificate(CertificateQuestion question, DWORD flags)
	{
		if (_ticket && _ticket->vouchesForCertificate(flags))
			return static_cast<DWORD>(CertificateAnswer::Once);
		question.isGateway = (flags & VERIFY_CERT_FLAG_GATEWAY) != 0;
		question.isMismatch = (flags & VERIFY_CERT_FLAG_MISMATCH) != 0;
		const auto answer = _questions.ask<CertificateAnswer>(
		    [&](const auto& reply) { _observer.askCertificate(question, reply); });
		return static_cast<DWORD>(answer.value_or(CertificateAnswer::Reject));
	}

	/* --- channels ----------------------------------------------------------------------------- */

	void Session::Impl::channelConnected(const ChannelConnectedEventArgs& event)
	{
		const std::string name = text(event.name);
		if (name == RAIL_SVC_CHANNEL_NAME)
		{
			rail = std::make_unique<RailController>(
			    _context, static_cast<RailClientContext*>(event.pInterface), *windows);
			RailController::registerOrders<findRail>(_context->update);
		}
		else if (name == CLIPRDR_SVC_CHANNEL_NAME)
			clipboard.attach(static_cast<CliprdrClientContext*>(event.pInterface),
			                 number(FreeRDP_ClipboardFeatureMask));
		else if (name == DISP_DVC_CHANNEL_NAME)
			_display.attach(static_cast<DispClientContext*>(event.pInterface));

		freerdp_client_OnChannelConnectedEventHandler(_context, &event);
		if (name == RDPGFX_DVC_CHANNEL_NAME)
			attachGraphics(static_cast<RdpgfxClientContext*>(event.pInterface));
	}

	void Session::Impl::channelDisconnected(const ChannelDisconnectedEventArgs& event)
	{
		const std::string name = text(event.name);
		if (name == RAIL_SVC_CHANNEL_NAME)
		{
			rail.reset();
			windows->removeAll();
		}
		else if (name == CLIPRDR_SVC_CHANNEL_NAME)
			clipboard.detach();
		else if (name == DISP_DVC_CHANNEL_NAME)
			_display.detach();
		freerdp_client_OnChannelDisconnectedEventHandler(_context, &event);
	}

	void Session::Impl::attachGraphics(RdpgfxClientContext* gfx)
	{
		_deleteSurface = gfx->DeleteSurface;
		gfx->DeleteSurface = onDeleteSurface;
		gfx->UpdateWindowFromSurface = onUpdateWindow;
	}

	/* --- drawing ------------------------------------------------------------------------------ */

	void Session::Impl::endPaint()
	{
		rdpGdi* gdi = _context->gdi;
		if (gdi->suppressOutput || !gdi->primary->hdc->hwnd)
			return;
		HGDI_WND hwnd = gdi->primary->hdc->hwnd;
		const GDI_RGN& invalid = *hwnd->invalid;
		if (invalid.null)
			return;

		const auto clamp = [](INT32 value)
		{ return static_cast<UINT16>(std::clamp<INT32>(value, 0, UINT16_MAX)); };
		windows->desktopChanged({ clamp(invalid.x), clamp(invalid.y), clamp(invalid.x + invalid.w),
		                          clamp(invalid.y + invalid.h) });
		hwnd->invalid->null = TRUE;
		hwnd->ninvalid = 0;
	}

	bool Session::Impl::resize()
	{
		const UINT32 width = number(FreeRDP_DesktopWidth);
		const UINT32 height = number(FreeRDP_DesktopHeight);
		if (!gdi_resize(_context->gdi, width, height))
			return false;
		windows->desktopResized();
		return true;
	}

	void Session::Impl::setCursor(Cursor cursor)
	{
		_observer.cursorChanged(cursor);
	}

	/* --- input -------------------------------------------------------------------------------- */

	void Session::Impl::sendPointer(UINT16 flags, bool isExtended, const Pointer& pointer)
	{
		Pixel point = {};
		if ((pointer.view.width > 0) && (pointer.view.height > 0))
			point = DesktopViewport(pointer.view, number(FreeRDP_DesktopWidth),
			                        number(FreeRDP_DesktopHeight))
			            .toDesktop(pointer.position);
		else
			point = windows->toDesktop(pointer.position);

		if (isExtended)
			(void)freerdp_client_send_extended_button_event(client(), FALSE, flags, point.x,
			                                                point.y);
		else
			(void)freerdp_client_send_button_event(client(), FALSE, flags, point.x, point.y);
	}

	void Session::Impl::sendWheel(double deltaX, double deltaY, bool isPrecise)
	{
		for (const UINT16 flags : _wheelY.scroll(deltaY, isPrecise))
			(void)freerdp_client_send_wheel_event(client(), PTR_FLAGS_WHEEL | flags);
		/* Windows counts to the right */
		for (const UINT16 flags : _wheelX.scroll(-deltaX, isPrecise))
			(void)freerdp_client_send_wheel_event(client(), PTR_FLAGS_HWHEEL | flags);
	}

	void Session::Impl::sendKeys(const KeyEvents& events)
	{
		if (freerdp_get_state(_context) != CONNECTION_STATE_ACTIVE)
			return;
		for (const auto& event : events)
		{
			const DWORD scancode =
			    _remapTable ? freerdp_keyboard_remap_key(_remapTable.get(), event.scancode)
			                : event.scancode;
			(void)freerdp_input_send_keyboard_event_ex(_context->input, event.down, event.repeat,
			                                           scancode);
		}
	}

	void Session::Impl::sendFocus()
	{
		/* A Mac has no Num Lock, its number pad always types numbers. */
		const UINT16 flags = KBD_SYNC_NUM_LOCK | (keyboard.isCapsLockOn() ? KBD_SYNC_CAPS_LOCK : 0);
		if (freerdp_get_state(_context) == CONNECTION_STATE_ACTIVE)
			(void)freerdp_input_send_focus_in_event(_context->input, flags);
	}

	void Session::Impl::requestDesktop(const Size& view)
	{
		/* A RemoteApp needs the size of the screens, also while the sign-in screen is visible. */
		if (!flag(FreeRDP_DynamicResolutionUpdate) || flag(FreeRDP_RemoteApplicationMode))
			return;
		const double scale = windows->screens().scale();
		_display.request(static_cast<UINT32>(std::lround(std::max(view.width, 0.0) * scale)),
		                 static_cast<UINT32>(std::lround(std::max(view.height, 0.0) * scale)),
		                 number(FreeRDP_DesktopScaleFactor));
	}

	/* --- callbacks of FreeRDP ----------------------------------------------------------------- */

	void Session::Impl::onChannelConnected(void* context, const ChannelConnectedEventArgs* event)
	{
		of(static_cast<rdpContext*>(context)).channelConnected(*event);
	}

	void Session::Impl::onChannelDisconnected(void* context,
	                                          const ChannelDisconnectedEventArgs* event)
	{
		of(static_cast<rdpContext*>(context)).channelDisconnected(*event);
	}

	/** The server shows a message or a question before the program starts, for example that somebody
	 *  is signed in already. It is a part of the desktop, and waits for an answer. */
	int Session::Impl::onLogonInfo(freerdp* instance, UINT32 data, UINT32 type)
	{
		const int rc = client_cli_logon_error_info(instance, data, type);
		Impl& self = of(instance);
		if ((rc > 0) && (type != LOGON_MSG_SESSION_CONTINUE) &&
		    self.flag(FreeRDP_RemoteApplicationMode))
			(void)self.windows->leaveRemoteAppMode();
		return rc;
	}

	BOOL Session::Impl::onEndPaint(rdpContext* context)
	{
		of(context).endPaint();
		return TRUE;
	}

	BOOL Session::Impl::onDesktopResize(rdpContext* context)
	{
		return of(context).resize();
	}

	BOOL Session::Impl::onPlaySound(rdpContext* context, const PLAY_SOUND_UPDATE* /*sound*/)
	{
		of(context)._observer.beep();
		return TRUE;
	}

	UINT Session::Impl::onUpdateWindow(RdpgfxClientContext* gfx, gdiGfxSurface* surface)
	{
		of(static_cast<rdpGdi*>(gfx->custom)->context).windows->surfaceChanged(*surface);
		return CHANNEL_RC_OK;
	}

	UINT Session::Impl::onDeleteSurface(RdpgfxClientContext* gfx,
	                                    const RDPGFX_DELETE_SURFACE_PDU* pdu)
	{
		Impl& self = of(static_cast<rdpGdi*>(gfx->custom)->context);
		EnterCriticalSection(&gfx->mux);
		const auto* surface =
		    static_cast<const gdiGfxSurface*>(gfx->GetSurfaceData(gfx, pdu->surfaceId));
		if (surface)
			self.windows->surfaceDeleted(*surface);
		const UINT rc = self._deleteSurface(gfx, pdu);
		LeaveCriticalSection(&gfx->mux);
		return rc;
	}

	BOOL Session::Impl::onAuthenticate(freerdp* instance, char** user, char** password,
	                                   char** domain, rdp_auth_reason reason)
	{
		return of(instance).authenticate(user, password, domain, reason);
	}

	DWORD Session::Impl::onVerify(freerdp* instance, const char* host, UINT16 port,
	                              const char* commonName, const char* subject, const char* issuer,
	                              const char* fingerprint, DWORD flags)
	{
		CertificateQuestion question;
		question.host = text(host);
		question.port = port;
		question.commonName = text(commonName);
		question.subject = text(subject);
		question.issuer = text(issuer);
		question.fingerprint = text(fingerprint);
		return of(instance).verifyCertificate(std::move(question), flags);
	}

	DWORD Session::Impl::onVerifyChanged(freerdp* instance, const char* host, UINT16 port,
	                                     const char* commonName, const char* subject,
	                                     const char* issuer, const char* fingerprint,
	                                     const char* /*oldSubject*/, const char* /*oldIssuer*/,
	                                     const char* oldFingerprint, DWORD flags)
	{
		CertificateQuestion question;
		question.host = text(host);
		question.port = port;
		question.commonName = text(commonName);
		question.subject = text(subject);
		question.issuer = text(issuer);
		question.fingerprint = text(fingerprint);
		question.isChanged = true;
		question.oldFingerprint = text(oldFingerprint);
		return of(instance).verifyCertificate(std::move(question), flags);
	}

	BOOL Session::Impl::onGatewayMessage(freerdp* instance, UINT32 type, BOOL isDisplayMandatory,
	                                     BOOL isConsentMandatory, size_t length,
	                                     const WCHAR* message)
	{
		if (!isDisplayMandatory && !isConsentMandatory)
			return TRUE;
		char* utf8 = ConvertWCharNToUtf8Alloc(message, length / sizeof(WCHAR), nullptr);
		const std::string content = text(utf8);
		free(utf8);

		Impl& self = of(instance);
		const bool needsConsent = isConsentMandatory && (type == GATEWAY_MESSAGE_CONSENT);
		return self._questions
		    .ask<bool>([&](const auto& reply)
		               { self._observer.askMessage("Message of the gateway", content, needsConsent, reply); })
		    .value_or(false);
	}

	BOOL Session::Impl::onChooseSmartcard(freerdp* /*instance*/,
	                                      SmartcardCertInfo** /*certificates*/, DWORD count,
	                                      DWORD* choice, BOOL /*gateway*/)
	{
		WLog_WARN(TAG, "%" PRIu32 " smartcard certificates, using the first", count);
		*choice = 0;
		return count > 0;
	}

	BOOL Session::Impl::onAccessToken(freerdp* /*instance*/, AccessTokenType /*type*/,
	                                  char** /*token*/, size_t /*count*/, ...)
	{
		WLog_ERR(TAG, "signing in with Microsoft Entra ID is not supported");
		return FALSE;
	}

	BOOL Session::Impl::onPointerNew(rdpContext* context, rdpPointer* pointer)
	{
		auto image = std::make_shared<Image>();
		image->width = pointer->width;
		image->height = pointer->height;
		image->bgra.resize(size_t{ pointer->width } * pointer->height * 4);
		if (!freerdp_image_copy_from_pointer_data(
		        image->bgra.data(), PIXEL_FORMAT_BGRA32, 0, 0, 0, pointer->width, pointer->height,
		        pointer->xorMaskData, pointer->lengthXorMask, pointer->andMaskData,
		        pointer->lengthAndMask, pointer->xorBpp, &context->gdi->palette))
			return FALSE;
		for (size_t i = 0; i + 3 < image->bgra.size(); i += 4)
		{
			for (size_t channel = 0; channel < 3; channel++)
				image->bgra[i + channel] = static_cast<BYTE>(
				    (UINT32{ image->bgra[i + channel] } * image->bgra[i + 3] + 127) / 255);
		}
		reinterpret_cast<CachedPointer*>(pointer)->image =
		    new std::shared_ptr<const Image>(std::move(image));
		return TRUE;
	}

	void Session::Impl::onPointerFree(rdpContext* /*context*/, rdpPointer* pointer)
	{
		auto* cached = reinterpret_cast<CachedPointer*>(pointer);
		delete cached->image;
		cached->image = nullptr;
	}

	BOOL Session::Impl::onPointerSet(rdpContext* context, rdpPointer* pointer)
	{
		const auto* cached = reinterpret_cast<const CachedPointer*>(pointer);
		if (!cached->image)
			return FALSE;
		Impl& self = of(context);
		const double scale = self.windows->screens().scale();
		Cursor cursor;
		cursor.kind = Cursor::Kind::Custom;
		cursor.image = *cached->image;
		cursor.hotSpot = { pointer->xPos / scale, pointer->yPos / scale };
		cursor.size = { pointer->width / scale, pointer->height / scale };
		self.setCursor(std::move(cursor));
		return TRUE;
	}

	BOOL Session::Impl::onPointerHide(rdpContext* context)
	{
		Cursor cursor;
		cursor.kind = Cursor::Kind::Hidden;
		of(context).setCursor(cursor);
		return TRUE;
	}

	BOOL Session::Impl::onPointerDefault(rdpContext* context)
	{
		of(context).setCursor({});
		return TRUE;
	}

	/* --- Session ------------------------------------------------------------------------------ */

	Session::Session(SessionObserver& observer) : _impl(std::make_unique<Impl>(observer))
	{
	}

	Session::~Session() = default;

	Session::Configuration Session::configure(const ConnectionRequest& request)
	{
		return _impl->configure(request);
	}

	std::string Session::host() const
	{
		return text(freerdp_settings_get_string(_impl->settings(), FreeRDP_ServerHostname));
	}

	bool Session::isRemoteApp() const
	{
		return _impl->flag(FreeRDP_RemoteApplicationMode);
	}

	bool Session::isFullScreen() const
	{
		return _impl->flag(FreeRDP_Fullscreen);
	}

	void Session::setScreens(std::vector<Screen> screens, double scale)
	{
		_impl->setScreens(std::move(screens), scale);
	}

	bool Session::start()
	{
		return _impl->start();
	}

	void Session::stop()
	{
		_impl->stop();
	}

	void Session::movePointer(const Pointer& pointer)
	{
		_impl->post([impl = _impl.get(), pointer]
		            { impl->sendPointer(PTR_FLAGS_MOVE, false, pointer); });
	}

	void Session::pressButton(MouseButton button, bool down, const Pointer& pointer)
	{
		const bool isExtended = (button == MouseButton::Back) || (button == MouseButton::Forward);
		const UINT16 downFlag = isExtended ? PTR_XFLAGS_DOWN : PTR_FLAGS_DOWN;
		const auto flags = static_cast<UINT16>(buttonFlags(button) | (down ? downFlag : 0));
		_impl->post([impl = _impl.get(), flags, isExtended, pointer]
		            { impl->sendPointer(flags, isExtended, pointer); });
	}

	void Session::scroll(double deltaX, double deltaY, bool isPrecise)
	{
		_impl->post([=, impl = _impl.get()] { impl->sendWheel(deltaX, deltaY, isPrecise); });
	}

	void Session::pressKey(uint16_t keyCode, bool down, bool repeat, bool isIso)
	{
		_impl->post([=, impl = _impl.get()]
		            { impl->sendKeys(impl->keyboard.key(keyCode, down, repeat, isIso)); });
	}

	void Session::changeModifiers(uint64_t flags)
	{
		_impl->post([=, impl = _impl.get()] { impl->sendKeys(impl->keyboard.modifiers(flags)); });
	}

	void Session::sendControlShortcut(uint16_t keyCode)
	{
		_impl->post([=, impl = _impl.get()]
		            { impl->sendKeys(impl->keyboard.controlShortcut(keyCode)); });
	}

	void Session::focusGained(uint64_t modifierFlags)
	{
		_impl->post(
		    [=, impl = _impl.get()]
		    {
			    /* The state of Caps Lock goes along with the focus, there is no key to press. */
			    (void)impl->keyboard.modifiers(modifierFlags);
			    (void)impl->keyboard.releaseAll();
			    impl->sendFocus();
			    impl->sendKeys(impl->keyboard.modifiers(modifierFlags));
		    });
	}

	void Session::focusLost()
	{
		_impl->post([impl = _impl.get()] { impl->sendKeys(impl->keyboard.releaseAll()); });
	}

	void Session::resizeDesktop(const Size& view)
	{
		_impl->setView(view);
	}

	/** Runs a function with a window that still exists. */
	template <typename Impl, typename Function>
	static void withWindow(Impl* impl, uint64_t id, Function function)
	{
		if (!impl->rail)
			return;
		railWindow* window = impl->windows->acquireWindow(id);
		if (!window)
			return;
		if (!function(*window))
			WLog_WARN(TAG, "could not tell the server about window 0x%" PRIx64, id);
		impl->windows->releaseWindow(*window);
	}

	void Session::moveWindow(uint64_t id, const Rect& frame)
	{
		_impl->post(
		    [=, impl = _impl.get()]
		    {
			    withWindow(impl, id,
			               [&](railWindow& window)
			               {
				               impl->windows->setLocalRect(window, frame);
				               return impl->rail->reportRect(window);
			               });
		    });
	}

	void Session::endLocalMove(uint64_t id, MoveKind kind, const Rect& frame, const Point& pointer)
	{
		_impl->post(
		    [=, impl = _impl.get()]
		    {
			    withWindow(impl, id,
			               [&](railWindow& window)
			               {
				               const Pixel point = impl->windows->toDesktop(pointer);
				               impl->windows->finishLocalMove(window, frame);
				               return impl->rail->finishLocalMove(window, static_cast<UINT16>(kind),
				                                                  point.x, point.y);
			               });
		    });
	}

	void Session::activateWindow(uint64_t id, bool active)
	{
		_impl->post(
		    [=, impl = _impl.get()]
		    {
			    if (!impl->rail)
				    return;
			    if (active)
				    impl->windows->expectActivation(id);
			    (void)impl->rail->activate(id, active);
		    });
	}

	void Session::minimizeWindow(uint64_t id)
	{
		_impl->post(
		    [=, impl = _impl.get()]
		    {
			    if (impl->rail)
				    (void)impl->rail->systemCommand(id, SC_MINIMIZE);
		    });
	}

	void Session::restoreWindow(uint64_t id)
	{
		_impl->post(
		    [=, impl = _impl.get()]
		    {
			    if (impl->rail)
				    (void)impl->rail->systemCommand(id, SC_RESTORE);
		    });
	}

	void Session::closeWindow(uint64_t id)
	{
		_impl->post(
		    [=, impl = _impl.get()]
		    {
			    if (impl->rail)
				    (void)impl->rail->systemCommand(id, SC_CLOSE);
		    });
	}

	void Session::clipboardChanged(bool hasText, bool hasImage)
	{
		_impl->clipboard.localChanged(hasText, hasImage);
	}
} // namespace mac
