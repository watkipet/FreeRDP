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

#import <AppKit/AppKit.h>
#import <IOSurface/IOSurfaceObjC.h>

/* The connection as the Swift code sees it. There is no logic in the bridge: it converts types and
 * moves messages to the main thread. */

NS_ASSUME_NONNULL_BEGIN

typedef NS_ENUM(NSInteger, RDPWindowState) {
	RDPWindowStateHidden,
	RDPWindowStateNormal,
	RDPWindowStateMinimized,
	RDPWindowStateMaximized
};

/** The values are those of mac::MoveKind. */
typedef NS_ENUM(NSInteger, RDPMoveKind) {
	RDPMoveKindLeft = 1,
	RDPMoveKindRight,
	RDPMoveKindTop,
	RDPMoveKindTopLeft,
	RDPMoveKindTopRight,
	RDPMoveKindBottom,
	RDPMoveKindBottomLeft,
	RDPMoveKindBottomRight,
	RDPMoveKindMove,
	RDPMoveKindKeyboardMove,
	RDPMoveKindKeyboardSize
};

/** The values are those of mac::CertificateAnswer. */
typedef NS_ENUM(NSInteger, RDPCertificateAnswer) {
	RDPCertificateAnswerReject,
	RDPCertificateAnswerAlways,
	RDPCertificateAnswerOnce
};

typedef NS_ENUM(NSInteger, RDPCredentialKind) {
	RDPCredentialKindAccount,
	RDPCredentialKindGateway,
	RDPCredentialKindPin
};

typedef NS_ENUM(NSInteger, RDPMouseButton) {
	RDPMouseButtonLeft,
	RDPMouseButtonRight,
	RDPMouseButtonMiddle,
	RDPMouseButtonBack,
	RDPMouseButtonForward
};

typedef NS_ENUM(NSInteger, RDPConfiguration) {
	RDPConfigurationReady,
	RDPConfigurationPrinted, /**< a help text or the like, there is nothing to connect to */
	RDPConfigurationInvalid
};

/** The state of a remote window at one moment. */
NS_SWIFT_SENDABLE
@interface RDPWindowInfo : NSObject
@property(readonly) uint64_t windowID;
@property(readonly, copy) NSString *title;
@property(readonly) NSRect frame;
/** Changes when the server moved or resized the window. */
@property(readonly) uint64_t frameRevision;
@property(readonly) RDPWindowState state;
@property(readonly, getter=isPopup) BOOL popup;
@property(readonly, getter=isTopmost) BOOL topmost;
- (instancetype)init NS_UNAVAILABLE;
@end

/** The user moves or resizes a remote window. */
@interface RDPLocalMove : NSObject
@property(readonly) uint64_t windowID;
@property(readonly) RDPMoveKind kind;
/** Where the server says that the pointer took hold of the window */
@property(readonly) NSPoint grab;
- (NSRect)frameForPointer:(NSPoint)pointer;
- (instancetype)init NS_UNAVAILABLE;
@end

/** A picture. Keep the object as long as the surface is shown. */
@interface RDPFrame : NSObject
@property(readonly) IOSurface *surface;
- (instancetype)init NS_UNAVAILABLE;
@end

@interface RDPConnectionRequest : NSObject
/** The same as for xfreerdp, with the name of the program first. */
@property(copy) NSArray<NSString *> *arguments;
@property(copy) NSString *password;
@property(copy) NSString *remoteAppProgram;
@property(copy) NSString *remoteAppArguments;
@end

@interface RDPCredentialQuestion : NSObject
@property(readonly) RDPCredentialKind kind;
@property(readonly, copy) NSString *host;
@property(readonly, copy) NSString *user;
@property(readonly, copy) NSString *domain;
/** Without a user name the connection is given up. */
- (void)answerWithUser:(nullable NSString *)user
                domain:(NSString *)domain
              password:(NSString *)password;
- (instancetype)init NS_UNAVAILABLE;
@end

@interface RDPCertificateQuestion : NSObject
@property(readonly, copy) NSString *host;
@property(readonly) NSInteger port;
@property(readonly, copy) NSString *commonName;
@property(readonly, copy) NSString *subject;
@property(readonly, copy) NSString *issuer;
@property(readonly, copy) NSString *fingerprint;
@property(readonly, getter=isGateway) BOOL gateway;
@property(readonly, getter=isMismatch) BOOL mismatch;
@property(readonly, getter=isChanged) BOOL changed;
@property(readonly, copy) NSString *oldFingerprint;
- (void)answer:(RDPCertificateAnswer)answer;
- (instancetype)init NS_UNAVAILABLE;
@end

@interface RDPMessageQuestion : NSObject
@property(readonly, copy) NSString *title;
@property(readonly, copy) NSString *text;
@property(readonly) BOOL needsConsent;
- (void)answer:(BOOL)accepted;
- (instancetype)init NS_UNAVAILABLE;
@end

@class RDPSession;

/** All messages arrive on the main thread, in the order of the server. */
NS_SWIFT_UI_ACTOR
@protocol RDPSessionDelegate <NSObject>

- (void)sessionDidConnect:(RDPSession *)session;
- (void)sessionWillReconnect:(RDPSession *)session;
/** The last message. @param error nil if the user or the server ended the session */
- (void)session:(RDPSession *)session didEndWithError:(nullable NSString *)error;

- (void)session:(RDPSession *)session needsCredentials:(RDPCredentialQuestion *)question;
- (void)session:(RDPSession *)session needsTrust:(RDPCertificateQuestion *)question;
- (void)session:(RDPSession *)session showsMessage:(RDPMessageQuestion *)question;
- (void)sessionCancelledQuestions:(RDPSession *)session;

- (void)session:(RDPSession *)session setDesktopVisible:(BOOL)visible;
/** @param size in points */
- (void)session:(RDPSession *)session didResizeDesktop:(NSSize)size scale:(CGFloat)scale;
- (void)session:(RDPSession *)session didDrawDesktop:(RDPFrame *)frame;

- (void)session:(RDPSession *)session didChangeWindow:(RDPWindowInfo *)window;
- (void)session:(RDPSession *)session didCloseWindow:(uint64_t)windowID;
- (void)session:(RDPSession *)session didDraw:(RDPFrame *)frame inWindow:(uint64_t)windowID;
- (void)session:(RDPSession *)session didSetIcon:(NSImage *)icon ofWindow:(uint64_t)windowID;
- (void)session:(RDPSession *)session didBeginMove:(RDPLocalMove *)move;
- (void)session:(RDPSession *)session didCancelMoveOfWindow:(uint64_t)windowID;
/** From top to bottom */
- (void)session:(RDPSession *)session didOrderWindows:(NSArray<NSNumber *> *)windowIDs;
- (void)session:(RDPSession *)session didActivateWindow:(uint64_t)windowID;

- (void)session:(RDPSession *)session didChangeCursor:(NSCursor *)cursor;
- (void)session:(RDPSession *)session didCopyText:(NSString *)text;
- (void)session:(RDPSession *)session didCopyImage:(NSImage *)image;
/** The server wants the content of the clipboard. Text is a string, an image is a BMP file. */
- (nullable NSString *)textForSession:(RDPSession *)session;
- (nullable NSData *)bitmapForSession:(RDPSession *)session;

@end

/** One connection. No function waits for the server. */
NS_SWIFT_UI_ACTOR
@interface RDPSession : NSObject

@property(weak, nullable) id<RDPSessionDelegate> delegate;

- (RDPConfiguration)configure:(RDPConnectionRequest *)request;
@property(readonly, copy) NSString *host;
@property(readonly, getter=isRemoteApp) BOOL remoteApp;
@property(readonly, getter=isFullScreen) BOOL fullScreen;

- (void)setScreens:(NSArray<NSScreen *> *)screens;
- (void)start;
- (void)stop;

/* The pointer is on the screen, in the coordinates of NSEvent.mouseLocation... */
- (void)movePointerTo:(NSPoint)position;
- (void)pressButton:(RDPMouseButton)button down:(BOOL)down at:(NSPoint)position;
/* ... or in a view with the desktop, from its upper left corner. */
- (void)movePointerTo:(NSPoint)position inDesktopView:(NSSize)size;
- (void)pressButton:(RDPMouseButton)button
               down:(BOOL)down
                 at:(NSPoint)position
      inDesktopView:(NSSize)size;
- (void)scroll:(NSEvent *)event;

- (void)pressKey:(uint16_t)keyCode down:(BOOL)down repeat:(BOOL)repeat;
- (void)changeModifiers:(NSEventModifierFlags)flags;
/** Press Control and a key. */
- (void)sendControlShortcut:(uint16_t)keyCode;
- (void)focusGained:(NSEventModifierFlags)flags;
- (void)focusLost;

- (void)resizeDesktop:(NSSize)size;

- (void)moveWindow:(uint64_t)windowID to:(NSRect)frame;
- (void)endMove:(RDPLocalMove *)move frame:(NSRect)frame pointer:(NSPoint)pointer;
- (void)activateWindow:(uint64_t)windowID active:(BOOL)active;
- (void)minimizeWindow:(uint64_t)windowID;
- (void)restoreWindow:(uint64_t)windowID;
- (void)closeWindow:(uint64_t)windowID;

- (void)clipboardChangedWithText:(BOOL)hasText image:(BOOL)hasImage;

@end

NS_ASSUME_NONNULL_END
