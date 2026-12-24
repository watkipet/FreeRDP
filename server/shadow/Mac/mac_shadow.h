/**
 * FreeRDP: A Remote Desktop Protocol Implementation
 *
 * Copyright 2011-2014 Marc-Andre Moreau <marcandre.moreau@gmail.com>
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

#ifndef FREERDP_SERVER_SHADOW_MAC_SHADOW_H
#define FREERDP_SERVER_SHADOW_MAC_SHADOW_H

#include <freerdp/server/shadow.h>

typedef struct mac_shadow_subsystem macShadowSubsystem;

#include <winpr/crt.h>
#include <winpr/synch.h>
#include <winpr/thread.h>
#include <winpr/stream.h>
#include <winpr/collections.h>

#include <freerdp/codec/region.h>

#include <CoreGraphics/CoreGraphics.h>
#include <CoreVideo/CoreVideo.h>
#include <IOKit/pwr_mgt/IOPMLib.h>

#include "mac_capture.h"
#include "mac_clipboard.h"
#include "mac_cursor.h"

#define MAC_SHADOW_MAX_DISPLAYS 16

/* a client that may interact, and the size it asked for last */
typedef struct
{
	rdpShadowClient *client;
	UINT32 width;
	UINT32 height;
} macShadowInteractive;

struct mac_shadow_subsystem
{
	rdpShadowSubsystem common;

	/* the display shared, in global display coordinates (points) */
	CGDirectDisplayID display;
	CGRect bounds;
	/* its size in pixels, and its pixels per point: 2 for a Retina display at its full size */
	UINT32 displayWidth;
	UINT32 displayHeight;
	double displayScale;
	/* the size of the picture of it, which is that of the captured frames: scaled to fit in the
	 * surface, which has the size the client asked for (mac_shadow_fit). The margins to the left
	 * and above are what centres it. All in pixels, and changed only on the subsystem thread. */
	UINT32 width;
	UINT32 height;
	UINT32 surfaceWidth;
	UINT32 surfaceHeight;
	UINT32 marginX;
	UINT32 marginY;
	BOOL scaled;
	/* pixels of the picture per point */
	double pixelScale;

	/* the stream, how it was made (to make it again) and the event its end
	 * sets: it ends when the display turns off, and starts again once the
	 * display is back */
	macCapture *capture;
	macCaptureConfig config;
	HANDLE lostEvent;
	/* when the displays were last looked at */
	UINT64 displaysChecked;
	HANDLE thread;
	HANDLE stopEvent;

	/* the newest frame and what changed since it was last sent, under frameLock */
	CRITICAL_SECTION frameLock;
	CVPixelBufferRef frame;
	REGION16 pending;
	HANDLE frameEvent;
	BOOL sizeWarned;

	/* input state: mouse buttons down, modifiers down, the last click */
	UINT32 buttonsDown;
	CGEventFlags modifiers;
	UINT64 lastClickTime;
	CGMouseButton lastClickButton;
	CGPoint lastClickPoint;
	int64_t clickCount;
	INT32 wheelRemainder[2];

	/* the general pasteboard, shared with the clients */
	macClipboard *clipboard;

	/* sound: samples gathered into messages of 20 ms */
	wStream *audioStream;

	/* sound statistics, logged every few seconds at debug level */
	UINT64 audioFrames;
	UINT64 audioMessages;
	float audioPeak;
	UINT64 audioLogged;

	/* the cursor: the clients draw it themselves, from its shape and position */
	UINT32 cursorHash;
	BOOL cursorKnown;
	UINT64 cursorNext;
	/* the Accessibility pointer size, and when it was last read */
	double cursorScale;
	UINT64 cursorScaleRead;

	/* under clientLock: the clients connected (the display stays awake while
	 * there are any), when one last moved the pointer, and whether a client
	 * asked for the whole screen, cursor included */
	CRITICAL_SECTION clientLock;
	UINT32 clients;
	IOPMAssertionID awake;
	UINT64 pointerInput;
	CGPoint pointerSent; /* where the last move of a client put the pointer */
	UINT32 pointerSentX; /* and what that client said, in pixels of the surface */
	UINT32 pointerSentY;
	CGPoint pointerSeen; /* where the last look found the pointer */
	BOOL cursorResend;
	BOOL cursorBackground; /* this session is not the one on the screen */
	BOOL cursorHidden;     /* the cursor WindowServer draws itself */
	UINT64 cursorConsoleNext;

	/* the display takes the size of the client (FREERDP_SHADOW_MAC_RESIZE). Under
	 * clientLock: the interactive clients and the one whose size the display has.
	 * The interactive clients are the ones counted when they connected: a client
	 * can lose or gain its right to interact meanwhile (ENCOMSP), so it is looked
	 * up when it leaves instead of being judged again.
	 * Only on the subsystem thread: the mode the display had before (set again when
	 * the last interactive client leaves) and the mode set for a client */
	BOOL resize;
	BOOL resizeBackground; /* only while the session is not the one on the screen */
	BOOL onConsole;        /* it was, at the last look */
	UINT64 consoleNext;
	BOOL displaysSet;  /* one of several displays was made the only desktop */
	UINT64 followNext; /* when to do that again if it came undone */
	BOOL large;        /* the client whose size counts shows everything large */
	/* the picture has the size of the client: the one below, 0 before the first client */
	BOOL follow;
	UINT32 shapeWidth;
	UINT32 shapeHeight;
	wArrayList *interactive; /* macShadowInteractive, oldest first */
	rdpShadowClient *sizeClient;
	CGDirectDisplayID originalDisplay;
	CGDisplayModeRef originalMode;
	CGDisplayModeRef clientMode;
	/* the size requests posted to the subsystem thread, and the last one it handled */
	volatile LONG sizeRequested;
	volatile LONG sizeHandled;
};

#endif /* FREERDP_SERVER_SHADOW_MAC_SHADOW_H */
