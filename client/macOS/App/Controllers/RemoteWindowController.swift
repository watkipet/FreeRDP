/**
 * FreeRDP: A Remote Desktop Protocol Implementation
 * Native macOS client: a window of a RemoteApp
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

import AppKit
import Carbon.HIToolbox

/// Where the pointer is right now. A test replaces it, so that it need not move the real one.
@MainActor
enum Pointer {
	static var location: () -> NSPoint = { NSEvent.mouseLocation }
	static var isPressed: () -> Bool = { NSEvent.pressedMouseButtons & 1 != 0 }
}

/// Shows one window of a RemoteApp and tells the server what the user does to it.
@MainActor
final class RemoteWindowController: NSWindowController, NSWindowDelegate {
	private let session: RDPSession
	private let remoteWindow: RemoteWindow
	private let remoteView: RemoteWindowView
	private let backdrop: BackdropView?
	private(set) var info: RDPWindowInfo

	private var frameRevision: UInt64 = 0
	private var hasContent = false
	private var isShown = false
	private var isFollowingServer = false
	private var move: RDPLocalMove?
	private var moveMonitor: Any?
	private var startFrame = NSRect.zero
	/// Between the pointer and the place it stands for
	private var offset = NSSize.zero

	init(session: RDPSession, info: RDPWindowInfo, cursor: NSCursor) {
		self.session = session
		self.info = info
		remoteWindow = RemoteWindow(isPopup: info.isPopup)
		remoteView = RemoteWindowView(session: session)
		backdrop = info.isPopup ? BackdropView(picture: remoteView) : nil
		super.init(window: remoteWindow)

		remoteView.setCursor(cursor)
		remoteWindow.contentView = backdrop ?? remoteView
		remoteWindow.initialFirstResponder = remoteView
		remoteWindow.delegate = self
		remoteWindow.requestClose = { [unowned self] in self.session.closeWindow(self.info.windowID) }
		remoteWindow.requestMinimize = { [unowned self] in self.session.minimizeWindow(self.info.windowID) }
		apply(info)
	}

	@available(*, unavailable)
	required init?(coder: NSCoder) {
		fatalError("not used")
	}

	var isPopup: Bool { remoteWindow.isPopup }
	var isOnScreen: Bool { isShown && !remoteWindow.isMiniaturized }

	func remove() {
		endMove()
		remoteWindow.delegate = nil
		remoteWindow.orderOut(nil)
		remoteWindow.close()
	}

	// MARK: - From the server

	func apply(_ info: RDPWindowInfo) {
		let isStateNew = info.state != self.info.state
		self.info = info
		remoteWindow.title = info.title
		remoteWindow.level = isPopup ? .popUpMenu : (info.isTopmost ? .floating : .normal)
		if info.frameRevision != frameRevision && move == nil {
			frameRevision = info.frameRevision
			followServer { remoteWindow.setFrame(info.frame, display: false) }
		}
		updateVisibility(isStateNew: isStateNew)
	}

	func show(_ frame: RDPFrame, scale: CGFloat) {
		let isResized = remoteView.remoteFrame.map { $0.surface.width != frame.surface.width || $0.surface.height != frame.surface.height } ?? true
		remoteView.show(frame, scale: scale)
		backdrop?.pictureChanged(scale: scale)
		hasContent = true
		updateVisibility(isStateNew: false)
		if isResized {
			remoteView.fillsEmptyArea = move != nil
			/* It follows the shape of the content. */
			remoteWindow.invalidateShadow()
		}
	}

	func setCursor(_ cursor: NSCursor) {
		remoteView.setCursor(cursor)
	}

	/// The server made this the active window.
	func activate() {
		guard isOnScreen, !isPopup, !remoteWindow.isKeyWindow, NSApp.isActive else { return }
		followServer { remoteWindow.makeKeyAndOrderFront(nil) }
	}

	/// Only a new state minimizes or restores the window. The user may just have done the opposite, and
	/// the server not know it yet.
	private func updateVisibility(isStateNew: Bool) {
		switch info.state {
		case .hidden:
			if isShown {
				isShown = false
				remoteWindow.orderOut(nil)
			}
		case .minimized:
			/* A window that starts minimized needs its place in the Dock too. */
			if !remoteWindow.isMiniaturized && (isStateNew || !isShown) {
				isShown = true
				followServer { remoteWindow.miniaturize(nil) }
			}
		default:
			if isStateNew && remoteWindow.isMiniaturized {
				followServer { remoteWindow.deminiaturize(nil) }
			}
			/* Before the first picture there would be only a shadow. */
			if !isShown && hasContent {
				isShown = true
				remoteWindow.orderFront(nil)
			}
		}
	}

	/// Changes the window without telling the server what it already knows.
	private func followServer(_ change: () -> Void) {
		let wasFollowing = isFollowingServer
		isFollowingServer = true
		change()
		isFollowingServer = wasFollowing
	}

	// MARK: - Moving and resizing

	/* The user pressed the button on the title bar or an edge. The server leaves it to the client to
	 * move the window until the button is released. */

	func begin(_ move: RDPLocalMove) {
		endMove()
		let usesKeyboard = move.kind == .keyboardMove || move.kind == .keyboardSize
		self.move = move
		if !usesKeyboard && !Pointer.isPressed() {
			finishMove()
			return
		}
		startFrame = remoteWindow.frame
		/* A move with the keyboard begins wherever the pointer happens to be. */
		let pointer = Pointer.location()
		offset = usesKeyboard ? NSSize(width: move.grab.x - pointer.x, height: move.grab.y - pointer.y) : .zero

		let events: NSEvent.EventTypeMask = [.leftMouseDragged, .leftMouseUp, .mouseMoved, .leftMouseDown, .keyDown, .keyUp]
		moveMonitor = NSEvent.addLocalMonitorForEvents(matching: events) { [weak self] event in
			let type = event.type
			let keyCode = type == .keyDown || type == .keyUp ? event.keyCode : nil
			let isTaken = MainActor.assumeIsolated { self?.continueMove(with: type, keyCode: keyCode, usesKeyboard: usesKeyboard) ?? false }
			return isTaken ? nil : event
		}
		track()
	}

	/// - Returns: whether the server must not see the event
	private func continueMove(with type: NSEvent.EventType, keyCode: UInt16?, usesKeyboard: Bool) -> Bool {
		guard move != nil else { return false }
		if let keyCode {
			/* The server still has to hear that the key that started the move went up. */
			guard usesKeyboard, type == .keyDown else { return false }
			pressDuringMove(keyCode)
			return true
		}
		track()
		if type != .leftMouseDragged && type != .mouseMoved {
			finishMove()
		}
		return true
	}

	/// The same keys as on Windows
	private func pressDuringMove(_ keyCode: UInt16) {
		let step: CGFloat = 10
		switch Int(keyCode) {
		case kVK_LeftArrow: offset.width -= step
		case kVK_RightArrow: offset.width += step
		case kVK_UpArrow: offset.height += step
		case kVK_DownArrow: offset.height -= step
		case kVK_Return, kVK_ANSI_KeypadEnter:
			finishMove()
			return
		case kVK_Escape:
			followServer { remoteWindow.setFrame(startFrame, display: true) }
			finishMove()
			return
		default:
			return
		}
		track()
	}

	func cancelMove() {
		guard move != nil else { return }
		endMove()
		session.moveWindow(info.windowID, to: remoteWindow.frame)
	}

	private func track() {
		guard let move else { return }
		let pointer = Pointer.location()
		let frame = move.frame(forPointer: NSPoint(x: pointer.x + offset.width, y: pointer.y + offset.height))
		if frame.size != remoteWindow.frame.size {
			remoteView.fillsEmptyArea = true
		}
		followServer { remoteWindow.setFrame(frame, display: true) }
	}

	private func finishMove() {
		guard let move else { return }
		endMove()
		session.end(move, frame: remoteWindow.frame, pointer: Pointer.location())
	}

	private func endMove() {
		if let moveMonitor {
			NSEvent.removeMonitor(moveMonitor)
		}
		moveMonitor = nil
		move = nil
	}

	// MARK: - From the user

	func windowDidBecomeKey(_ notification: Notification) {
		if !isFollowingServer {
			session.activateWindow(info.windowID, active: true)
		}
	}

	func windowDidDeminiaturize(_ notification: Notification) {
		if !isFollowingServer && info.state == .minimized {
			session.restoreWindow(info.windowID)
		}
	}

	func windowDidMiniaturize(_ notification: Notification) {
		if !isFollowingServer && info.state != .minimized {
			session.minimizeWindow(info.windowID)
		}
	}

	/* macOS can move a window too, for example when a screen goes away. */
	func windowDidMove(_ notification: Notification) { reportFrame() }
	func windowDidResize(_ notification: Notification) { reportFrame() }

	private func reportFrame() {
		if !isFollowingServer && move == nil && !isPopup && isOnScreen {
			session.moveWindow(info.windowID, to: remoteWindow.frame)
		}
	}
}
