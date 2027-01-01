/**
 * FreeRDP: A Remote Desktop Protocol Implementation
 * macOS client: the connection for the user interface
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

#import "RDPSession.h"

#import <Carbon/Carbon.h>

#include <memory>

#include "../Backend/Frame.hpp"
#include "../Backend/LocalMove.hpp"
#include "../Backend/Session.hpp"
#include "../Backend/SessionObserver.hpp"

/* --- conversions ------------------------------------------------------------------------------ */

static NSString *toString(const std::string &text)
{
	NSString *string = [[NSString alloc] initWithBytes:text.data()
	                                            length:text.size()
	                                          encoding:NSUTF8StringEncoding];
	return string ?: @"";
}

static std::string toStd(NSString *_Nullable text)
{
	const char *utf8 = text.UTF8String;
	return utf8 ? utf8 : "";
}

static mac::Point toPoint(NSPoint point)
{
	return { point.x, point.y };
}

static mac::Rect toRect(NSRect rect)
{
	return { rect.origin.x, rect.origin.y, rect.size.width, rect.size.height };
}

static NSRect toNSRect(const mac::Rect &rect)
{
	return NSMakeRect(rect.x, rect.y, rect.width, rect.height);
}

static NSImage *_Nullable toImage(const mac::Image &image, NSSize size)
{
	if ((image.width == 0) || (image.height == 0))
		return nil;
	NSBitmapImageRep *rep = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:nullptr
	                                                                pixelsWide:image.width
	                                                                pixelsHigh:image.height
	                                                             bitsPerSample:8
	                                                           samplesPerPixel:4
	                                                                  hasAlpha:YES
	                                                                  isPlanar:NO
	                                                            colorSpaceName:NSDeviceRGBColorSpace
	                                                               bytesPerRow:image.width * 4
	                                                              bitsPerPixel:32];
	uint8_t *data = rep.bitmapData;
	for (size_t i = 0; i + 3 < image.bgra.size(); i += 4)
	{
		data[i] = image.bgra[i + 2];
		data[i + 1] = image.bgra[i + 1];
		data[i + 2] = image.bgra[i];
		data[i + 3] = image.bgra[i + 3];
	}
	rep.size = size;
	NSImage *result = [[NSImage alloc] initWithSize:size];
	[result addRepresentation:rep];
	return result;
}

static NSCursor *toCursor(const mac::Cursor &cursor)
{
	if (cursor.kind == mac::Cursor::Kind::Default)
		return NSCursor.arrowCursor;

	NSImage *image = nil;
	if ((cursor.kind == mac::Cursor::Kind::Custom) && cursor.image)
		image = toImage(*cursor.image, NSMakeSize(cursor.size.width, cursor.size.height));
	if (!image)
		/* An empty image instead of +[NSCursor hide], which has to be balanced. */
		return [[NSCursor alloc] initWithImage:[[NSImage alloc] initWithSize:NSMakeSize(1, 1)]
		                               hotSpot:NSZeroPoint];
	return [[NSCursor alloc] initWithImage:image
	                               hotSpot:NSMakePoint(cursor.hotSpot.x, cursor.hotSpot.y)];
}

/* --- data ------------------------------------------------------------------------------------- */

@implementation RDPWindowInfo

- (instancetype)initWithInfo:(const mac::WindowInfo &)info
{
	if (self = [super init])
	{
		_windowID = info.id;
		_title = toString(info.title);
		_frame = toNSRect(info.frame);
		_frameRevision = info.frameRevision;
		_state = static_cast<RDPWindowState>(info.state);
		_popup = info.isPopup;
		_topmost = info.isTopmost;
	}
	return self;
}

@end

@implementation RDPLocalMove
{
	std::unique_ptr<mac::LocalMove> _move;
}

- (instancetype)initWithWindow:(const mac::WindowInfo &)window
                          kind:(mac::MoveKind)kind
                          grab:(const mac::Point &)grab
{
	if (self = [super init])
	{
		_windowID = window.id;
		_kind = static_cast<RDPMoveKind>(kind);
		_grab = NSMakePoint(grab.x, grab.y);
		_move = std::make_unique<mac::LocalMove>(window, kind, grab);
	}
	return self;
}

- (NSRect)frameForPointer:(NSPoint)pointer
{
	return toNSRect(_move->frame(toPoint(pointer)));
}

@end

@implementation RDPFrame
{
	std::shared_ptr<mac::Frame> _frame;
}

- (instancetype)initWithFrame:(std::shared_ptr<mac::Frame>)frame
{
	if (self = [super init])
		_frame = std::move(frame);
	return self;
}

- (IOSurface *)surface
{
	return (__bridge IOSurface *)_frame->surface();
}

@end

@implementation RDPConnectionRequest

- (instancetype)init
{
	if (self = [super init])
	{
		_arguments = @[];
		_password = @"";
		_remoteAppProgram = @"";
		_remoteAppArguments = @"";
	}
	return self;
}

@end

/* --- questions -------------------------------------------------------------------------------- */

@implementation RDPCredentialQuestion
{
	mac::SessionObserver::CredentialReply _reply;
}

- (instancetype)initWithQuestion:(const mac::CredentialQuestion &)question
                           reply:(mac::SessionObserver::CredentialReply)reply
{
	if (self = [super init])
	{
		_kind = static_cast<RDPCredentialKind>(question.kind);
		_host = toString(question.host);
		_user = toString(question.suggested.user);
		_domain = toString(question.suggested.domain);
		_reply = std::move(reply);
	}
	return self;
}

- (void)answerWithUser:(NSString *)user domain:(NSString *)domain password:(NSString *)password
{
	_reply(user != nil, { toStd(user), toStd(domain), toStd(password) });
}

@end

@implementation RDPCertificateQuestion
{
	mac::SessionObserver::CertificateReply _reply;
}

- (instancetype)initWithQuestion:(const mac::CertificateQuestion &)question
                           reply:(mac::SessionObserver::CertificateReply)reply
{
	if (self = [super init])
	{
		_host = toString(question.host);
		_port = question.port;
		_commonName = toString(question.commonName);
		_subject = toString(question.subject);
		_issuer = toString(question.issuer);
		_fingerprint = toString(question.fingerprint);
		_gateway = question.isGateway;
		_mismatch = question.isMismatch;
		_changed = question.isChanged;
		_oldFingerprint = toString(question.oldFingerprint);
		_reply = std::move(reply);
	}
	return self;
}

- (void)answer:(RDPCertificateAnswer)answer
{
	_reply(static_cast<mac::CertificateAnswer>(answer));
}

@end

@implementation RDPMessageQuestion
{
	mac::SessionObserver::MessageReply _reply;
}

- (instancetype)initWithTitle:(const std::string &)title
                         text:(const std::string &)text
                 needsConsent:(BOOL)needsConsent
                        reply:(mac::SessionObserver::MessageReply)reply
{
	if (self = [super init])
	{
		_title = toString(title);
		_text = toString(text);
		_needsConsent = needsConsent;
		_reply = std::move(reply);
	}
	return self;
}

- (void)answer:(BOOL)accepted
{
	_reply(accepted);
}

@end

/* --- from the connection to the main thread --------------------------------------------------- */

namespace
{
using Delegate = id<RDPSessionDelegate>;

class MainThreadObserver : public mac::SessionObserver
{
  public:
	explicit MainThreadObserver(RDPSession *session) : _session(session)
	{
	}

	void connected() override
	{
		tell(^(RDPSession *session, Delegate delegate) {
			[delegate sessionDidConnect:session];
		});
	}
	void reconnecting() override
	{
		tell(^(RDPSession *session, Delegate delegate) {
			[delegate sessionWillReconnect:session];
		});
	}
	void ended(const std::string &error) override
	{
		NSString *text = error.empty() ? nil : toString(error);
		tell(^(RDPSession *session, Delegate delegate) {
			[delegate session:session didEndWithError:text];
		});
	}

	void askCredentials(const mac::CredentialQuestion &question, CredentialReply reply) override
	{
		auto *object = [[RDPCredentialQuestion alloc] initWithQuestion:question reply:reply];
		tell(^(RDPSession *session, Delegate delegate) {
			[delegate session:session needsCredentials:object];
		});
	}
	void askCertificate(const mac::CertificateQuestion &question, CertificateReply reply) override
	{
		auto *object = [[RDPCertificateQuestion alloc] initWithQuestion:question reply:reply];
		tell(^(RDPSession *session, Delegate delegate) {
			[delegate session:session needsTrust:object];
		});
	}
	void askMessage(const std::string &title, const std::string &text, bool needsConsent, MessageReply reply) override
	{
		auto *object = [[RDPMessageQuestion alloc] initWithTitle:title
		                                                    text:text
		                                            needsConsent:needsConsent
		                                                   reply:reply];
		tell(^(RDPSession *session, Delegate delegate) {
			[delegate session:session showsMessage:object];
		});
	}
	void questionsCancelled() override
	{
		tell(^(RDPSession *session, Delegate delegate) {
			[delegate sessionCancelledQuestions:session];
		});
	}

	void desktopVisible(bool visible) override
	{
		tell(^(RDPSession *session, Delegate delegate) {
			[delegate session:session setDesktopVisible:visible];
		});
	}
	void desktopResized(uint32_t width, uint32_t height, double scale) override
	{
		tell(^(RDPSession *session, Delegate delegate) {
			[delegate session:session
			    didResizeDesktop:NSMakeSize(width / scale, height / scale)
			               scale:scale];
		});
	}
	void desktopFrame(std::shared_ptr<mac::FrameMailbox> frames) override
	{
		tell(^(RDPSession *session, Delegate delegate) {
			if (auto frame = frames->take())
				[delegate session:session
				    didDrawDesktop:[[RDPFrame alloc] initWithFrame:std::move(frame)]];
		});
	}

	void windowChanged(const mac::WindowInfo &window) override
	{
		auto *info = [[RDPWindowInfo alloc] initWithInfo:window];
		tell(^(RDPSession *session, Delegate delegate) {
			[delegate session:session didChangeWindow:info];
		});
	}
	void windowClosed(uint64_t id) override
	{
		tell(^(RDPSession *session, Delegate delegate) {
			[delegate session:session didCloseWindow:id];
		});
	}
	void windowFrame(uint64_t id, std::shared_ptr<mac::FrameMailbox> frames) override
	{
		tell(^(RDPSession *session, Delegate delegate) {
			if (auto frame = frames->take())
				[delegate session:session
				          didDraw:[[RDPFrame alloc] initWithFrame:std::move(frame)]
				         inWindow:id];
		});
	}
	void windowIcon(uint64_t id, std::shared_ptr<const mac::Image> icon) override
	{
		tell(^(RDPSession *session, Delegate delegate) {
			NSImage *image = toImage(*icon, NSMakeSize(icon->width, icon->height));
			if (image)
				[delegate session:session didSetIcon:image ofWindow:id];
		});
	}
	void windowMoveBegan(const mac::WindowInfo &window, mac::MoveKind kind,
	                     const mac::Point &grab) override
	{
		auto *move = [[RDPLocalMove alloc] initWithWindow:window kind:kind grab:grab];
		tell(^(RDPSession *session, Delegate delegate) {
			[delegate session:session didBeginMove:move];
		});
	}
	void windowMoveCancelled(uint64_t id) override
	{
		tell(^(RDPSession *session, Delegate delegate) {
			[delegate session:session didCancelMoveOfWindow:id];
		});
	}
	void windowsOrdered(const std::vector<uint64_t> &idsFromTop) override
	{
		NSMutableArray<NSNumber *> *ids = [NSMutableArray array];
		for (const uint64_t id : idsFromTop)
			[ids addObject:@(id)];
		tell(^(RDPSession *session, Delegate delegate) {
			[delegate session:session didOrderWindows:ids];
		});
	}
	void windowActivated(uint64_t id) override
	{
		tell(^(RDPSession *session, Delegate delegate) {
			[delegate session:session didActivateWindow:id];
		});
	}

	void cursorChanged(const mac::Cursor &cursor) override
	{
		const mac::Cursor copy = cursor;
		tell(^(RDPSession *session, Delegate delegate) {
			[delegate session:session didChangeCursor:toCursor(copy)];
		});
	}
	void beep() override
	{
		tell(^(RDPSession *, Delegate) {
			NSBeep();
		});
	}
	void clipboardReceived(mac::ClipboardKind kind, std::string data) override
	{
		const std::string copy = std::move(data);
		tell(^(RDPSession *session, Delegate delegate) {
			if (kind == mac::ClipboardKind::Text)
			{
				[delegate session:session didCopyText:toString(copy)];
				return;
			}
			NSData *bitmap = [NSData dataWithBytes:copy.data() length:copy.size()];
			NSImage *image = [[NSImage alloc] initWithData:bitmap];
			if (image)
				[delegate session:session didCopyImage:image];
		});
	}
	void clipboardWanted(mac::ClipboardKind kind, ClipboardReply reply) override
	{
		__weak RDPSession *weak = _session;
		dispatch_async(dispatch_get_main_queue(), ^{
			RDPSession *session = weak;
			Delegate delegate = session.delegate;
			if (!delegate)
			{
				reply({});
				return;
			}
			if (kind == mac::ClipboardKind::Text)
			{
				reply(toStd([delegate textForSession:session]));
				return;
			}
			NSData *bitmap = [delegate bitmapForSession:session];
			reply(std::string(static_cast<const char *>(bitmap.bytes), bitmap.length));
		});
	}

  private:
	using Message = void (^)(RDPSession *, Delegate);

	void tell(Message message)
	{
		__weak RDPSession *weak = _session;
		dispatch_async(dispatch_get_main_queue(), ^{
			RDPSession *session = weak;
			Delegate delegate = session.delegate;
			if (delegate)
				message(session, delegate);
		});
	}

	__weak RDPSession *_session;
};

/** The session has to go before its observer. */
struct Connection
{
	explicit Connection(RDPSession *session) : observer(session), session(observer)
	{
	}
	MainThreadObserver observer;
	mac::Session session;
};

bool isIsoKeyboard()
{
	return KBGetLayoutType(LMGetKbdType()) == kKeyboardISO;
}
} // namespace

/* --- RDPSession ------------------------------------------------------------------------------- */

@implementation RDPSession
{
	std::unique_ptr<Connection> _connection;
}

- (instancetype)init
{
	if (self = [super init])
		_connection = std::make_unique<Connection>(self);
	return self;
}

- (void)dealloc
{
	/* The destructor waits for the thread of the connection. */
	Connection *connection = _connection.release();
	dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
		delete connection;
	});
}

- (RDPConfiguration)configure:(RDPConnectionRequest *)request
{
	mac::ConnectionRequest native;
	for (NSString *argument in request.arguments)
		native.arguments.push_back(toStd(argument));
	native.password = toStd(request.password);
	native.remoteAppProgram = toStd(request.remoteAppProgram);
	native.remoteAppArguments = toStd(request.remoteAppArguments);
	return static_cast<RDPConfiguration>(_connection->session.configure(native));
}

- (NSString *)host
{
	return toString(_connection->session.host());
}

- (BOOL)isRemoteApp
{
	return _connection->session.isRemoteApp();
}

- (BOOL)isFullScreen
{
	return _connection->session.isFullScreen();
}

- (void)setScreens:(NSArray<NSScreen *> *)screens
{
	std::vector<mac::Screen> native;
	for (NSScreen *screen in screens)
		native.push_back({ toRect(screen.frame), toRect(screen.visibleFrame) });
	NSScreen *main = screens.firstObject;
	_connection->session.setScreens(std::move(native), main ? main.backingScaleFactor : 1);
}

- (void)start
{
	(void)_connection->session.start();
}

- (void)stop
{
	_connection->session.stop();
}

- (void)movePointerTo:(NSPoint)position
{
	_connection->session.movePointer({ toPoint(position), {} });
}

- (void)pressButton:(RDPMouseButton)button down:(BOOL)down at:(NSPoint)position
{
	_connection->session.pressButton(static_cast<mac::MouseButton>(button), down,
	                                 { toPoint(position), {} });
}

- (void)movePointerTo:(NSPoint)position inDesktopView:(NSSize)size
{
	_connection->session.movePointer({ toPoint(position), { size.width, size.height } });
}

- (void)pressButton:(RDPMouseButton)button
               down:(BOOL)down
                 at:(NSPoint)position
      inDesktopView:(NSSize)size
{
	_connection->session.pressButton(static_cast<mac::MouseButton>(button), down,
	                                 { toPoint(position), { size.width, size.height } });
}

- (void)scroll:(NSEvent *)event
{
	_connection->session.scroll(event.scrollingDeltaX, event.scrollingDeltaY,
	                            event.hasPreciseScrollingDeltas);
}

- (void)pressKey:(uint16_t)keyCode down:(BOOL)down repeat:(BOOL)repeat
{
	_connection->session.pressKey(keyCode, down, repeat, isIsoKeyboard());
}

- (void)changeModifiers:(NSEventModifierFlags)flags
{
	_connection->session.changeModifiers(flags);
}

- (void)sendControlShortcut:(uint16_t)keyCode
{
	_connection->session.sendControlShortcut(keyCode);
}

- (void)focusGained:(NSEventModifierFlags)flags
{
	_connection->session.focusGained(flags);
}

- (void)focusLost
{
	_connection->session.focusLost();
}

- (void)resizeDesktop:(NSSize)size
{
	_connection->session.resizeDesktop({ size.width, size.height });
}

- (void)moveWindow:(uint64_t)windowID to:(NSRect)frame
{
	_connection->session.moveWindow(windowID, toRect(frame));
}

- (void)endMove:(RDPLocalMove *)move frame:(NSRect)frame pointer:(NSPoint)pointer
{
	_connection->session.endLocalMove(move.windowID, static_cast<mac::MoveKind>(move.kind),
	                                  toRect(frame), toPoint(pointer));
}

- (void)activateWindow:(uint64_t)windowID active:(BOOL)active
{
	_connection->session.activateWindow(windowID, active);
}

- (void)minimizeWindow:(uint64_t)windowID
{
	_connection->session.minimizeWindow(windowID);
}

- (void)restoreWindow:(uint64_t)windowID
{
	_connection->session.restoreWindow(windowID);
}

- (void)closeWindow:(uint64_t)windowID
{
	_connection->session.closeWindow(windowID);
}

- (void)clipboardChangedWithText:(BOOL)hasText image:(BOOL)hasImage
{
	_connection->session.clipboardChanged(hasText, hasImage);
}

@end
